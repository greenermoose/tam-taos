/* SPDX-License-Identifier: GPL-3.0-or-later */
/* tam-taos: open a PDF on tam-pane, render pages, search text, select
 * and copy text, jump by page number or label, and follow links.
 *
 * Opening, rendering, searching, text selection and link extraction run
 * on one persistent worker thread that owns its PopplerDocument between
 * jobs; finished results publish through a pipe watched by the atom
 * main loop, so the UI thread never touches Poppler and never blocks on
 * it. View changes while busy replace queued render jobs (latest wins);
 * long searches check search_gen between pages and abort immediately
 * when superseded or cancelled.
 *
 * Modes:
 *   tam-taos [FILE.pdf]                  the viewer window
 *   tam-taos --binds                     print active keybindings
 *   tam-taos --screenshot OUT.ppm [FILE] offscreen window to a PPM
 *   tam-taos --exit-after MS             (with a window) quit timer,
 *                                        for the headless check
 */
#define _GNU_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <atom/atom.h>
#include <tam_proc.h>

#include "binds.h"
#include "document.h"
#include "viewer.h"
#include "taos/version.h"

#define TAOS_NOMINAL_WIDTH 1000.0
#define TAOS_NOMINAL_HEIGHT 680.0
#define COMMANDS_MAX 64

static double nominal_fit_scale(double page_w_pt, double page_h_pt)
{
	double sx = TAOS_NOMINAL_WIDTH / page_w_pt;
	double sy = TAOS_NOMINAL_HEIGHT / page_h_pt;
	return sx < sy ? sx : sy;
}

/* ---- worker jobs and results --------------------------------------- */

enum job_kind {
	JOB_OPEN = 0,
	JOB_RENDER,
	JOB_SEARCH,
	JOB_SELECT,
	JOB_LINKS,
	JOB_GOTO_RESOLVE
};

enum bar_mode {
	BAR_NONE = 0,
	BAR_FIND,
	BAR_GOTO
};

struct job {
	enum job_kind kind;
	char *path;     /* JOB_OPEN only */
	char *password; /* JOB_OPEN only; dropped after open attempt */
	char *query;    /* JOB_SEARCH / JOB_GOTO_RESOLVE */
	int page;       /* 0-based */
	int tile_x, tile_y;
	bool tile;
	double scale;
	int rotation;
	bool want_sizes;
	struct taos_rect_pt sel_rect; /* JOB_SELECT */
	unsigned generation;
	unsigned revision;
	unsigned search_gen;
	unsigned select_gen;
};

struct result {
	enum job_kind kind;
	enum taos_open_status status;
	char err[256];
	char *path;
	struct taos_image image;
	int pages;
	int page;
	int tile_x, tile_y;
	int page_dw, page_dh;
	bool tile;
	double scale;
	int rotation;
	double page_w_pt, page_h_pt;
	double *page_ws, *page_hs;
	bool can_copy;
	char *page_label;

	/* JOB_SEARCH */
	char *query;
	bool doc_has_text;
	struct taos_find_match *matches;
	int match_n;
	struct taos_rect_pt *rects;
	int rect_n;

	/* JOB_SELECT */
	struct taos_rect_pt sel_rect;
	bool page_has_text;
	char *sel_text;

	/* JOB_LINKS */
	struct taos_link *links;
	int link_n;

	/* JOB_GOTO_RESOLVE */
	bool goto_ok;
	int goto_page;

	unsigned generation;
	unsigned revision;
	unsigned search_gen;
	unsigned select_gen;
};

static struct {
	pthread_mutex_t lock;
	pthread_cond_t work_cond;
	pthread_cond_t done_cond;
	bool quitting;
	pthread_t worker;
	struct result *pending;
	struct job **queue;
	int queue_n, queue_cap;
	unsigned generation;
	atomic_uint search_gen;
	unsigned select_gen;
	char *doc_path;
	int pipe_read, pipe_write;
	atom_widget *win;
	atom_widget *header;
	struct taos_viewer viewer;
	tam_tui_actions_t *actions;
	int keys_fd;
	enum bar_mode bar_mode;
	char last_find[256];
	int pending_search_dir;
	char *pending_uri;
} app;

static void free_job(struct job *job)
{
	if (job == NULL)
		return;
	free(job->path);
	free(job->password);
	free(job->query);
	free(job);
}

static bool queue_push_locked(struct job *job)
{
	if (app.queue_n == app.queue_cap) {
		int cap = app.queue_cap > 0 ? app.queue_cap * 2 : 8;
		struct job **items = realloc(app.queue,
			(size_t)cap * sizeof(*items));
		if (items == NULL) {
			free_job(job);
			return false;
		}
		app.queue = items;
		app.queue_cap = cap;
	}
	app.queue[app.queue_n++] = job;
	return true;
}

static struct job *queue_pop_locked(void)
{
	if (app.queue_n <= 0)
		return NULL;
	struct job *job = app.queue[0];
	memmove(app.queue, app.queue + 1,
		(size_t)(app.queue_n - 1) * sizeof(*app.queue));
	app.queue_n--;
	return job;
}

/* Drop queued jobs matching kind, or all jobs when drop_all is true. */
static void drop_queued_kind(bool drop_all, enum job_kind kind)
{
	pthread_mutex_lock(&app.lock);
	int keep = 0;
	for (int i = 0; i < app.queue_n; i++) {
		if (drop_all || app.queue[i]->kind == kind) {
			free_job(app.queue[i]);
		} else {
			app.queue[keep++] = app.queue[i];
		}
	}
	app.queue_n = keep;
	pthread_mutex_unlock(&app.lock);
}

static void free_queued(void)
{
	drop_queued_kind(true, JOB_OPEN);
}

static void free_result(struct result *res)
{
	if (res == NULL)
		return;
	free(res->path);
	free(res->query);
	free(res->page_label);
	taos_image_free(&res->image);
	free(res->page_ws);
	free(res->page_hs);
	free(res->matches);
	free(res->rects);
	free(res->sel_text);
	taos_links_free(res->links, res->link_n);
	free(res);
}

static struct result *run_search_job(struct job *job, taos_document *doc)
{
	struct result *res = calloc(1, sizeof(*res));
	if (res == NULL)
		return NULL;
	res->kind = JOB_SEARCH;
	res->revision = job->revision;
	res->search_gen = job->search_gen;
	res->query = job->query != NULL ? strdup(job->query) : NULL;
	if (doc == NULL || job->query == NULL || job->query[0] == '\0') {
		res->status = TAOS_OPEN_ERROR;
		return res;
	}
	res->status = TAOS_OPEN_OK;
	int n_pages = taos_document_n_pages(doc);
	int match_cap = 0, rect_cap = 0;
	for (int p = 0; p < n_pages; p++) {
		if (atomic_load(&app.search_gen) != job->search_gen)
			break;
		pthread_mutex_lock(&app.lock);
		bool quit = app.quitting;
		pthread_mutex_unlock(&app.lock);
		if (quit)
			break;
		if (!res->doc_has_text && taos_document_page_has_text(doc, p))
			res->doc_has_text = true;
		struct taos_find_match *pm = NULL;
		struct taos_rect_pt *pr = NULL;
		int pmn = 0, prn = 0;
		if (!taos_document_find_page(doc, p, job->query, &pm, &pmn,
				&pr, &prn))
			continue;
		if (pmn > 0 && prn > 0) {
			res->doc_has_text = true;
			if (res->rect_n + prn > rect_cap) {
				int ncap = rect_cap > 0 ? rect_cap * 2 : 32;
				while (ncap < res->rect_n + prn)
					ncap *= 2;
				struct taos_rect_pt *nr = realloc(res->rects,
					(size_t)ncap * sizeof(*nr));
				if (nr == NULL) {
					free(pm);
					free(pr);
					break;
				}
				res->rects = nr;
				rect_cap = ncap;
			}
			if (res->match_n + pmn > match_cap) {
				int ncap = match_cap > 0 ? match_cap * 2 : 16;
				while (ncap < res->match_n + pmn)
					ncap *= 2;
				struct taos_find_match *nm =
					realloc(res->matches,
						(size_t)ncap * sizeof(*nm));
				if (nm == NULL) {
					free(pm);
					free(pr);
					break;
				}
				res->matches = nm;
				match_cap = ncap;
			}
			int base_r = res->rect_n;
			memcpy(res->rects + base_r, pr,
				(size_t)prn * sizeof(*pr));
			res->rect_n += prn;
			for (int i = 0; i < pmn; i++) {
				pm[i].first_rect += base_r;
				res->matches[res->match_n++] = pm[i];
			}
		}
		free(pm);
		free(pr);
	}
	return res;
}

static struct result *run_job(struct job *job, taos_document **doc_io,
	char **doc_path_io)
{
	if (job->kind == JOB_SEARCH)
		return run_search_job(job, *doc_io);

	struct result *res = calloc(1, sizeof(*res));
	if (res == NULL)
		return NULL;
	res->kind = job->kind;
	res->page = job->page;
	res->tile = job->tile;
	res->tile_x = job->tile_x;
	res->tile_y = job->tile_y;
	res->rotation = job->rotation;
	res->generation = job->generation;
	res->revision = job->revision;
	res->search_gen = job->search_gen;
	res->select_gen = job->select_gen;
	res->sel_rect = job->sel_rect;

	if (job->kind == JOB_SELECT) {
		if (*doc_io == NULL) {
			res->status = TAOS_OPEN_ERROR;
			return res;
		}
		res->status = TAOS_OPEN_OK;
		res->page_has_text = taos_document_page_has_text(*doc_io,
			job->page);
		if (res->page_has_text) {
			(void)taos_document_selection_rects(*doc_io, job->page,
				job->sel_rect, &res->rects, &res->rect_n);
			res->sel_text = taos_document_selected_text(*doc_io,
				job->page, job->sel_rect);
		}
		return res;
	}

	if (job->kind == JOB_LINKS) {
		if (*doc_io == NULL) {
			res->status = TAOS_OPEN_ERROR;
			return res;
		}
		res->status = TAOS_OPEN_OK;
		(void)taos_document_page_links(*doc_io, job->page, &res->links,
			&res->link_n);
		res->page_label = taos_document_page_label(*doc_io, job->page);
		return res;
	}

	if (job->kind == JOB_GOTO_RESOLVE) {
		res->query = job->query != NULL ? strdup(job->query) : NULL;
		if (*doc_io == NULL || job->query == NULL) {
			res->status = TAOS_OPEN_ERROR;
			return res;
		}
		res->status = TAOS_OPEN_OK;
		res->goto_ok = taos_document_resolve_page(*doc_io, job->query,
			&res->goto_page);
		return res;
	}

	char err[256] = "";
	if (job->kind == JOB_OPEN) {
		taos_document_free(*doc_io);
		*doc_io = NULL;
		free(*doc_path_io);
		*doc_path_io = NULL;
		res->path = job->path != NULL ? strdup(job->path) : NULL;
		res->status = taos_document_open(job->path, job->password,
			doc_io, err, sizeof(err));
		if (res->status == TAOS_OPEN_OK)
			*doc_path_io = strdup(job->path);
		snprintf(res->err, sizeof(res->err), "%s", err);
	} else if (*doc_io == NULL) {
		res->status = TAOS_OPEN_ERROR;
		snprintf(res->err, sizeof(res->err), "%s",
			"document is not open");
	} else {
		res->status = TAOS_OPEN_OK;
	}
	taos_document *doc = *doc_io;
	if (res->status == TAOS_OPEN_OK && doc != NULL) {
		res->can_copy = taos_document_can_copy(doc);
		res->pages = taos_document_n_pages(doc);
		if (job->want_sizes &&
			!taos_document_page_sizes(doc, &res->page_ws,
				&res->page_hs, &res->pages)) {
			res->status = TAOS_OPEN_ERROR;
			snprintf(res->err, sizeof(res->err), "%s",
				"page has no size");
		}
		int page = job->page;
		if (page > res->pages - 1)
			page = res->pages - 1;
		if (page < 0)
			page = 0;
		res->page = page;
		res->page_label = taos_document_page_label(doc, page);
		if (!taos_document_page_size(doc, page, &res->page_w_pt,
			    &res->page_h_pt) ||
			!(res->page_w_pt > 0) || !(res->page_h_pt > 0)) {
			res->status = TAOS_OPEN_ERROR;
			snprintf(res->err, sizeof(res->err), "%s",
				"page has no size");
		} else {
			double fit_w = res->page_w_pt, fit_h = res->page_h_pt;
			if (job->rotation == 90 || job->rotation == 270) {
				fit_w = res->page_h_pt;
				fit_h = res->page_w_pt;
			}
			double scale = job->scale > 0
				? job->scale
				: nominal_fit_scale(fit_w, fit_h);
			res->scale = scale;
			bool rendered;
			if (job->tile) {
				double udw = ceil(res->page_w_pt * scale);
				double udh = ceil(res->page_h_pt * scale);
				bool swapped = job->rotation == 90 ||
					job->rotation == 270;
				res->page_dw = (int)(swapped ? udh : udw);
				res->page_dh = (int)(swapped ? udw : udh);
				int tw = res->page_dw - job->tile_x;
				int th = res->page_dh - job->tile_y;
				if (tw > TAOS_TILE_PX)
					tw = TAOS_TILE_PX;
				if (th > TAOS_TILE_PX)
					th = TAOS_TILE_PX;
				rendered = tw >= 1 && th >= 1 &&
					taos_document_render_tile(doc, page,
						scale, job->rotation,
						job->tile_x, job->tile_y, tw,
						th, &res->image, err,
						sizeof(err));
			} else {
				rendered = taos_document_render(doc, page,
					scale, job->rotation, &res->image,
					err, sizeof(err));
				res->page_dw = res->image.w;
				res->page_dh = res->image.h;
			}
			if (!rendered) {
				res->status = TAOS_OPEN_ERROR;
				snprintf(res->err, sizeof(res->err), "%s",
					err[0] != '\0' ? err
						: "tile is outside the page");
			}
		}
	}
	return res;
}

static void *worker_main(void *arg)
{
	(void)arg;
	taos_document *doc = NULL;
	char *doc_path = NULL;
	for (;;) {
		pthread_mutex_lock(&app.lock);
		while (app.queue_n <= 0 && !app.quitting)
			pthread_cond_wait(&app.work_cond, &app.lock);
		if (app.quitting && app.queue_n <= 0) {
			pthread_mutex_unlock(&app.lock);
			break;
		}
		struct job *job = queue_pop_locked();
		bool quit = app.quitting;
		pthread_mutex_unlock(&app.lock);
		if (quit) {
			free_job(job);
			break;
		}
		if (job == NULL)
			continue;
		struct result *res = run_job(job, &doc, &doc_path);
		free_job(job);
		if (res == NULL)
			continue;
		pthread_mutex_lock(&app.lock);
		while (app.pending != NULL && !app.quitting)
			pthread_cond_wait(&app.done_cond, &app.lock);
		if (app.quitting) {
			pthread_mutex_unlock(&app.lock);
			free_result(res);
			break;
		}
		app.pending = res;
		pthread_mutex_unlock(&app.lock);
		char byte = 1;
		ssize_t ignored = write(app.pipe_write, &byte, 1);
		(void)ignored;
	}
	taos_document_free(doc);
	free(doc_path);
	return NULL;
}

/* ---- scheduling helpers (UI thread) -------------------------------- */

static void schedule_batch(const char *path, const char *password,
	const struct taos_tile *tiles, int n, double scale, int rotation,
	bool want_sizes, bool open_new, bool tile_jobs)
{
	if (tiles == NULL || n <= 0)
		return;
	if (open_new && (path == NULL || path[0] == '\0'))
		return;
	if (open_new)
		free_queued();
	else
		drop_queued_kind(false, JOB_RENDER);
	unsigned revision = taos_viewer_revision(&app.viewer);
	pthread_mutex_lock(&app.lock);
	unsigned generation = ++app.generation;
	for (int i = 0; i < n; i++) {
		struct job *job = calloc(1, sizeof(*job));
		if (job == NULL)
			continue;
		if (open_new) {
			job->path = strdup(path);
			job->password =
				password != NULL && password[0] != '\0'
					? strdup(password)
					: NULL;
			if (job->path == NULL) {
				free_job(job);
				continue;
			}
		}
		job->kind = open_new ? JOB_OPEN : JOB_RENDER;
		job->page = tiles[i].page;
		job->tile = tile_jobs;
		job->tile_x = tiles[i].tx;
		job->tile_y = tiles[i].ty;
		job->scale = scale;
		job->rotation = rotation;
		job->want_sizes = want_sizes;
		job->generation = generation;
		job->revision = revision;
		(void)queue_push_locked(job);
	}
	pthread_cond_broadcast(&app.work_cond);
	pthread_mutex_unlock(&app.lock);
}

static void schedule_search(const char *query, int dir)
{
	if (app.doc_path == NULL || query == NULL || query[0] == '\0')
		return;
	drop_queued_kind(false, JOB_SEARCH);
	unsigned sgen = atomic_fetch_add(&app.search_gen, 1) + 1;
	app.pending_search_dir = dir;
	struct job *job = calloc(1, sizeof(*job));
	if (job == NULL)
		return;
	job->kind = JOB_SEARCH;
	job->query = strdup(query);
	if (job->query == NULL) {
		free_job(job);
		return;
	}
	job->revision = taos_viewer_revision(&app.viewer);
	job->search_gen = sgen;
	taos_viewer_set_status(&app.viewer, "Searching…");
	pthread_mutex_lock(&app.lock);
	(void)queue_push_locked(job);
	pthread_cond_broadcast(&app.work_cond);
	pthread_mutex_unlock(&app.lock);
}

static void schedule_select(int page, struct taos_rect_pt anchor)
{
	if (app.doc_path == NULL || page < 0)
		return;
	drop_queued_kind(false, JOB_SELECT);
	struct job *job = calloc(1, sizeof(*job));
	if (job == NULL)
		return;
	job->kind = JOB_SELECT;
	job->page = page;
	job->sel_rect = anchor;
	job->revision = taos_viewer_revision(&app.viewer);
	job->select_gen = ++app.select_gen;
	pthread_mutex_lock(&app.lock);
	(void)queue_push_locked(job);
	pthread_cond_broadcast(&app.work_cond);
	pthread_mutex_unlock(&app.lock);
}

static void schedule_links(int first, int last)
{
	if (app.doc_path == NULL || first < 0 || last < first)
		return;
	unsigned rev = taos_viewer_revision(&app.viewer);
	pthread_mutex_lock(&app.lock);
	for (int p = first; p <= last; p++) {
		if (taos_viewer_has_page_links(&app.viewer, p))
			continue;
		bool queued = false;
		for (int i = 0; i < app.queue_n; i++) {
			if (app.queue[i]->kind == JOB_LINKS &&
				app.queue[i]->page == p &&
				app.queue[i]->revision == rev) {
				queued = true;
				break;
			}
		}
		if (queued)
			continue;
		struct job *job = calloc(1, sizeof(*job));
		if (job == NULL)
			continue;
		job->kind = JOB_LINKS;
		job->page = p;
		job->revision = rev;
		(void)queue_push_locked(job);
	}
	pthread_cond_broadcast(&app.work_cond);
	pthread_mutex_unlock(&app.lock);
}

static void schedule_goto_resolve(const char *query)
{
	if (app.doc_path == NULL || query == NULL || query[0] == '\0')
		return;
	drop_queued_kind(false, JOB_GOTO_RESOLVE);
	struct job *job = calloc(1, sizeof(*job));
	if (job == NULL)
		return;
	job->kind = JOB_GOTO_RESOLVE;
	job->query = strdup(query);
	if (job->query == NULL) {
		free_job(job);
		return;
	}
	job->revision = taos_viewer_revision(&app.viewer);
	pthread_mutex_lock(&app.lock);
	(void)queue_push_locked(job);
	pthread_cond_broadcast(&app.work_cond);
	pthread_mutex_unlock(&app.lock);
}

static void request_view(void *data)
{
	(void)data;
	if (app.doc_path == NULL)
		return;
	int n = taos_viewer_wanted_tiles(&app.viewer, NULL, 0, NULL);
	if (n <= 0)
		return;
	struct taos_tile *tiles = malloc((size_t)n * sizeof(*tiles));
	if (tiles == NULL)
		return;
	double scale = 0;
	n = taos_viewer_wanted_tiles(&app.viewer, tiles, n, &scale);
	int kept = 0;
	for (int i = 0; i < n; i++)
		if (!taos_viewer_has_tile(&app.viewer, tiles[i].page,
			    scale, tiles[i].tx, tiles[i].ty))
			tiles[kept++] = tiles[i];
	if (kept > 0)
		schedule_batch(NULL, NULL, tiles, kept, scale,
			taos_viewer_rotation(&app.viewer), false, false,
			true);
	free(tiles);
}

static void start_open(void)
{
	const char *path = taos_viewer_path(&app.viewer);
	if (path == NULL || path[0] == '\0') {
		taos_viewer_set_status(&app.viewer, "Type a PDF path first.");
		return;
	}
	const char *pw = taos_viewer_password(&app.viewer);
	free(app.doc_path);
	app.doc_path = NULL;
	atomic_fetch_add(&app.search_gen, 1);
	app.select_gen++;
	taos_viewer_reset_view(&app.viewer);
	free_queued();
	taos_viewer_set_status(&app.viewer, "Opening…");
	struct taos_tile first_page = { 0, 0, 0 };
	schedule_batch(path, pw, &first_page, 1, 0,
		taos_viewer_rotation(&app.viewer), true, true, false);
}

static void on_open_clicked(atom_widget *w, void *data)
{
	(void)w;
	(void)data;
	start_open();
}

static atom_widget *window_header(atom_widget *win, atom_widget **header)
{
	atom_style(win, "flush");
	atom_widget *all = atom_box_add(win, ATOM_VERTICAL);
	atom_box_padding_set(all, 0);
	atom_box_spacing_set(all, 0);
	atom_expand(all, 1, 1);
	*header = atom_win_header_add(all, "tam-taos", TAOS_VERSION_STRING);
	atom_widget *below = atom_box_add(all, ATOM_VERTICAL);
	atom_box_padding_set(below, 10);
	atom_expand(below, 1, 1);
	return below;
}

static void header_name(atom_widget *header, const char *path)
{
	const char *slash = path != NULL ? strrchr(path, '/') : NULL;
	atom_win_header_subject_set(header, slash != NULL ? slash + 1 : path);
}

/* ---- worker result handler ----------------------------------------- */

static void take_result(void)
{
	pthread_mutex_lock(&app.lock);
	struct result *res = app.pending;
	app.pending = NULL;
	pthread_cond_broadcast(&app.done_cond);
	pthread_mutex_unlock(&app.lock);
	if (res == NULL)
		return;

	unsigned cur_rev = taos_viewer_revision(&app.viewer);
	char status[512];

	if (res->kind == JOB_SEARCH) {
		if (res->revision == cur_rev &&
			res->search_gen == atomic_load(&app.search_gen)) {
			taos_viewer_set_search_results(&app.viewer, res->query,
				res->doc_has_text, res->matches, res->match_n,
				res->rects, res->rect_n);
			res->matches = NULL;
			res->rects = NULL;
			if (res->match_n > 0 && app.pending_search_dir < 0)
				(void)taos_viewer_step_match(&app.viewer, -1);
			app.pending_search_dir = 0;
		}
		free_result(res);
		return;
	}

	if (res->kind == JOB_SELECT) {
		if (res->revision == cur_rev &&
			res->select_gen == app.select_gen) {
			taos_viewer_set_selection(&app.viewer, res->page,
				res->sel_rect, res->page_has_text, res->rects,
				res->rect_n, res->sel_text);
			res->rects = NULL;
			res->sel_text = NULL;
		}
		free_result(res);
		return;
	}

	if (res->kind == JOB_LINKS) {
		if (res->revision == cur_rev) {
			taos_viewer_set_page_links(&app.viewer, res->page,
				res->links, res->link_n);
			res->links = NULL;
			taos_viewer_set_page_label(&app.viewer, res->page,
				res->page_label);
		}
		free_result(res);
		return;
	}

	if (res->kind == JOB_GOTO_RESOLVE) {
		if (res->revision == cur_rev) {
			if (res->goto_ok) {
				taos_viewer_goto_page_recorded(&app.viewer,
					res->goto_page, -1.0);
				if (app.bar_mode == BAR_GOTO) {
					app.bar_mode = BAR_NONE;
					atom_find_bar_close(
						app.viewer.find_bar);
				}
				snprintf(status, sizeof(status),
					"Jumped to page %d.",
					res->goto_page + 1);
				taos_viewer_set_status(&app.viewer, status);
			} else {
				snprintf(status, sizeof(status),
					"No such page: %s",
					res->query != NULL ? res->query : "");
				taos_viewer_set_status(&app.viewer, status);
				if (app.bar_mode == BAR_GOTO &&
					atom_find_bar_is_open(
						app.viewer.find_bar))
					atom_find_bar_note_set(
						app.viewer.find_bar,
						"Not found");
			}
		}
		free_result(res);
		return;
	}

	if (res->generation != app.generation ||
		res->revision != cur_rev ||
		res->rotation != taos_viewer_rotation(&app.viewer)) {
		free_result(res);
		return;
	}

	if (res->status == TAOS_OPEN_OK) {
		bool first_open = res->kind == JOB_OPEN;
		if (first_open && res->path != NULL) {
			free(app.doc_path);
			app.doc_path = res->path;
			res->path = NULL;
			header_name(app.header, app.doc_path);
			taos_viewer_set_permissions(&app.viewer, res->can_copy);
		}
		if (res->page_ws != NULL && res->page_hs != NULL)
			taos_viewer_set_page_sizes(&app.viewer, res->pages,
				res->page_ws, res->page_hs);
		taos_viewer_set_page_label(&app.viewer, res->page,
			res->page_label);
		if (res->tile)
			taos_viewer_set_tile(&app.viewer, &res->image,
				res->page, res->scale, res->tile_x,
				res->tile_y, res->page_dw, res->page_dh);
		else
			taos_viewer_set_image(&app.viewer, &res->image,
				res->page, res->scale);
		snprintf(status, sizeof(status),
			"%s — page %d of %d (%.0f × %.0f pt, %d%%)",
			app.doc_path != NULL ? app.doc_path : "PDF",
			res->page + 1, res->pages, res->page_w_pt,
			res->page_h_pt, (int)(res->scale * 100.0 + 0.5));
		taos_viewer_set_status(&app.viewer, status);
		request_view(NULL);
		if (first_open)
			schedule_links(0, res->pages > 1 ? 1 : 0);
	} else if (res->status == TAOS_OPEN_NEEDS_PASSWORD) {
		snprintf(status, sizeof(status),
			"%s is password-protected. Type its password and click Open again.",
			res->path != NULL ? res->path : "This PDF");
		taos_viewer_set_status(&app.viewer, status);
		free_queued();
		if (app.viewer.password_entry != NULL)
			atom_focus(app.viewer.password_entry);
	} else {
		snprintf(status, sizeof(status), "Could not open %s: %s",
			res->path != NULL ? res->path
				: (app.doc_path != NULL ? app.doc_path : "PDF"),
			res->err[0] != '\0' ? res->err : "unknown error");
		taos_viewer_set_status(&app.viewer, status);
		free_queued();
	}
	free_result(res);
}

static void on_worker_done(int fd, unsigned events, void *data)
{
	(void)events;
	(void)data;
	char buf[64];
	ssize_t n;
	while ((n = read(fd, buf, sizeof(buf))) > 0)
		;
	take_result();
}

/* ---- Find bar, links, Commands menu, Guide and key reload ---------- */

static void open_find_bar(void)
{
	if (app.doc_path == NULL) {
		taos_viewer_set_status(&app.viewer, "Open a PDF first.");
		return;
	}
	app.bar_mode = BAR_FIND;
	atom_find_bar_open(app.viewer.find_bar, "Find", app.last_find, true);
}

static void open_goto_bar(void)
{
	if (app.doc_path == NULL) {
		taos_viewer_set_status(&app.viewer, "Open a PDF first.");
		return;
	}
	app.bar_mode = BAR_GOTO;
	atom_find_bar_open(app.viewer.find_bar, "Page", "", false);
}

static void find_bar_done(atom_widget *bar, const char *text, void *data)
{
	(void)bar;
	(void)data;
	if (text == NULL) {
		app.bar_mode = BAR_NONE;
		return;
	}
	if (app.bar_mode == BAR_GOTO) {
		schedule_goto_resolve(text);
		return;
	}
	if (app.bar_mode == BAR_FIND) {
		if (text[0] == '\0') {
			taos_viewer_clear_search(&app.viewer);
			taos_viewer_set_status(&app.viewer, "Search cleared.");
			return;
		}
		if (!app.viewer.search_active ||
			app.viewer.search_query == NULL ||
			strcmp(text, app.viewer.search_query) != 0) {
			snprintf(app.last_find, sizeof(app.last_find), "%s",
				text);
			schedule_search(text, 1);
		} else {
			(void)taos_viewer_step_match(&app.viewer, 1);
		}
	}
}

static void find_bar_step(atom_widget *bar, bool back, void *data)
{
	(void)data;
	if (app.bar_mode != BAR_FIND)
		return;
	const char *text = atom_find_bar_text_get(bar);
	if (text == NULL || text[0] == '\0')
		return;
	if (!app.viewer.search_active || app.viewer.search_query == NULL ||
		strcmp(text, app.viewer.search_query) != 0) {
		snprintf(app.last_find, sizeof(app.last_find), "%s", text);
		schedule_search(text, back ? -1 : 1);
	} else {
		(void)taos_viewer_step_match(&app.viewer, back ? -1 : 1);
	}
}

static void on_external_confirm(atom_widget *owner, bool accepted, void *data)
{
	(void)owner;
	(void)data;
	char *uri = app.pending_uri;
	app.pending_uri = NULL;
	if (!accepted || uri == NULL) {
		free(uri);
		taos_viewer_set_status(&app.viewer,
			"External link not opened.");
		return;
	}
	const char *const argv[] = { "tam-open", "--", uri, NULL };
	char msg[512];
	if (tam_spawn_detached(argv) == 0) {
		snprintf(msg, sizeof(msg), "Opening %s", uri);
		taos_viewer_set_status(&app.viewer, msg);
	} else if (errno == ENOENT) {
		taos_viewer_set_status(&app.viewer,
			"Cannot open external link: tam-open is not installed.");
	} else {
		snprintf(msg, sizeof(msg), "Cannot start tam-open: %s",
			strerror(errno));
		taos_viewer_set_status(&app.viewer, msg);
	}
	free(uri);
}

static void on_link_activated(const struct taos_link *link, void *data)
{
	(void)data;
	if (link == NULL)
		return;
	if (link->kind == TAOS_LINK_GOTO_PAGE) {
		taos_viewer_goto_page_recorded(&app.viewer, link->dest_page,
			link->dest_y_pt);
		if (link->note != NULL) {
			char msg[160];
			snprintf(msg, sizeof(msg), "Followed link to %s",
				link->note);
			taos_viewer_set_status(&app.viewer, msg);
		}
	} else if (link->kind == TAOS_LINK_URI && link->uri != NULL) {
		free(app.pending_uri);
		app.pending_uri = strdup(link->uri);
		if (app.pending_uri == NULL)
			return;
		char msg[512];
		snprintf(msg, sizeof(msg), "Open this external link?\n\n%s",
			link->uri);
		if (atom_confirm(app.win, "Open external link?", msg,
				"Open link", on_external_confirm, NULL) != 0) {
			free(app.pending_uri);
			app.pending_uri = NULL;
			taos_viewer_set_status(&app.viewer,
				"Could not open confirmation dialog.");
		}
	} else {
		taos_viewer_set_status(&app.viewer,
			link->note != NULL ? link->note
					   : "Unsupported PDF link.");
	}
}

static void on_select_requested(int page, struct taos_rect_pt anchor,
	void *data)
{
	(void)data;
	schedule_select(page, anchor);
}

static void on_links_needed(int first, int last, void *data)
{
	(void)data;
	schedule_links(first, last);
}

static void make_hints(void)
{
	static const char *const ids[] = {
		"find", "goto", "copy", "execute", "guidance"
	};
	static const char *const names[] = {
		"Find", "Page", "Copy", "Commands", "Guide"
	};
	char buf[256] = "";
	for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		char key[32];
		size_t used = strlen(buf);
		if (app.actions != NULL &&
			tam_tui_actions_key(app.actions, TAOS_TUI_VIEW, ids[i],
				key, sizeof(key)))
			snprintf(buf + used, sizeof(buf) - used, "%s%s %s",
				used > 0 ? "  " : "", key, names[i]);
	}
	taos_viewer_set_hints(&app.viewer, buf);
}

static void reload_keys(void)
{
	char err[160] = "";
	if (app.actions == NULL)
		return;
	if (tam_tui_actions_reload(app.actions, err, sizeof(err)) == 0)
		taos_viewer_set_status(&app.viewer, "Keys reloaded.");
	else
		taos_viewer_set_status(&app.viewer,
			err[0] != '\0' ? err : "Could not reload keys.");
	make_hints();
	atom_guide_refresh(app.win);
}

static void show_guide(void *data)
{
	atom_guide_open(data, &(tam_guide_t){
		.program = "tam-taos",
		.version = TAOS_VERSION_STRING " (preview)",
		.context = "Reading a PDF (preview)",
		.intro = "Preview release for Tamlinux 0.9. Open a PDF, "
			 "scroll or jump to a page, search with Ctrl+F, drag "
			 "to select text and press Ctrl+C to copy, or click links.",
		.actions = app.actions,
		.view = TAOS_TUI_VIEW,
	});
}

static void on_viewer_action(const char *id, void *data);

static void on_command_chosen(atom_widget *owner, const char *id, void *data)
{
	(void)owner;
	(void)data;
	on_viewer_action(id, NULL);
}

static void open_commands(void)
{
	if (app.actions == NULL)
		return;
	const tam_tui_action_t *list[COMMANDS_MAX];
	size_t n = tam_tui_actions_list(app.actions, TAOS_TUI_VIEW, list,
		COMMANDS_MAX);
	struct atom_command commands[COMMANDS_MAX];
	char keys[COMMANDS_MAX][32];
	size_t count = 0;
	for (size_t i = 0; i < n && count < COMMANDS_MAX; i++) {
		const char *id = list[i]->id;
		if (strcmp(id, "execute") == 0 || strcmp(id, "guidance") == 0)
			continue;
		bool bound = tam_tui_actions_key(app.actions, TAOS_TUI_VIEW, id,
			keys[count], sizeof(keys[count]));
		commands[count] = (struct atom_command){
			.id = id,
			.label = list[i]->title,
			.keys = bound ? keys[count] : NULL,
		};
		count++;
	}
	if (atom_commands_open_for(app.viewer.canvas, "tam-taos commands",
			commands, count, on_command_chosen, NULL) < 0)
		taos_viewer_set_status(&app.viewer,
			"Cannot open the commands menu.");
}

static void on_viewer_action(const char *id, void *data)
{
	(void)data;
	if (id == NULL)
		return;
	if (strcmp(id, "find") == 0) {
		open_find_bar();
	} else if (strcmp(id, "goto") == 0) {
		open_goto_bar();
	} else if (strcmp(id, "select-all") == 0) {
		int p = taos_viewer_page(&app.viewer);
		if (app.doc_path == NULL || p < 0 ||
			p >= app.viewer.pages) {
			taos_viewer_set_status(&app.viewer, "Open a PDF first.");
			return;
		}
		struct taos_rect_pt whole = {
			0, 0, app.viewer.page_ws[p], app.viewer.page_hs[p]
		};
		schedule_select(p, whole);
	} else if (strcmp(id, "execute") == 0) {
		open_commands();
	} else if (strcmp(id, "open") == 0) {
		if (app.viewer.path_entry != NULL)
			atom_focus(app.viewer.path_entry);
	} else if (strcmp(id, "guidance") == 0) {
		show_guide(app.win);
	} else if (strcmp(id, "quit") == 0) {
		atom_quit(0);
	} else if (strcmp(id, "reload-keys") == 0) {
		reload_keys();
	} else if (strcmp(id, "next-page") == 0 ||
		strcmp(id, "prev-page") == 0 ||
		strcmp(id, "first-page") == 0 ||
		strcmp(id, "last-page") == 0 ||
		strcmp(id, "zoom-in") == 0 ||
		strcmp(id, "zoom-out") == 0 ||
		strcmp(id, "fit-page") == 0 ||
		strcmp(id, "fit-width") == 0 ||
		strcmp(id, "rotate") == 0 ||
		strcmp(id, "find-next") == 0 ||
		strcmp(id, "find-prev") == 0 ||
		strcmp(id, "copy") == 0 ||
		strcmp(id, "link-back") == 0) {
		if (strcmp(id, "next-page") == 0)
			taos_viewer_goto_page(&app.viewer,
				app.viewer.page + 1);
		else if (strcmp(id, "prev-page") == 0)
			taos_viewer_goto_page(&app.viewer,
				app.viewer.page - 1);
		else if (strcmp(id, "first-page") == 0)
			taos_viewer_goto_page(&app.viewer, 0);
		else if (strcmp(id, "last-page") == 0)
			taos_viewer_goto_page(&app.viewer,
				app.viewer.pages - 1);
		else if (strcmp(id, "zoom-in") == 0)
			taos_viewer_zoom_step(&app.viewer, 1);
		else if (strcmp(id, "zoom-out") == 0)
			taos_viewer_zoom_step(&app.viewer, -1);
		else if (strcmp(id, "fit-page") == 0)
			taos_viewer_set_fit_mode(&app.viewer, TAOS_FIT_PAGE);
		else if (strcmp(id, "fit-width") == 0)
			taos_viewer_set_fit_mode(&app.viewer, TAOS_FIT_WIDTH);
		else if (strcmp(id, "rotate") == 0)
			taos_viewer_rotate_step(&app.viewer, 1);
		else if (strcmp(id, "find-next") == 0)
			(void)taos_viewer_step_match(&app.viewer, 1);
		else if (strcmp(id, "find-prev") == 0)
			(void)taos_viewer_step_match(&app.viewer, -1);
		else if (strcmp(id, "copy") == 0)
			(void)taos_viewer_copy_selection(&app.viewer);
		else if (strcmp(id, "link-back") == 0)
			(void)taos_viewer_jump_back(&app.viewer);
	}
}

static void win_find_key(atom_widget *w, void *data)
{
	(void)w;
	(void)data;
	open_find_bar();
}

static void win_exec_key(atom_widget *w, void *data)
{
	(void)w;
	(void)data;
	open_commands();
}

static void win_quit_key(atom_widget *w, void *data)
{
	(void)w;
	(void)data;
	atom_quit(0);
}

static void win_open_key(atom_widget *w, void *data)
{
	(void)w;
	(void)data;
	if (app.viewer.path_entry != NULL)
		atom_focus(app.viewer.path_entry);
}

static void on_keys_file(int fd, unsigned events, void *data)
{
	(void)events;
	(void)data;
	if (app.actions != NULL && tam_tui_keys_signaled(app.actions, fd))
		reload_keys();
}

/* ---- screenshot mode ----------------------------------------------- */

static int screenshot(const char *out_path, const char *pdf_path,
	unsigned scale120, int page_1based)
{
	atom_widget *win = atom_win_offscreen(1040, 760, scale120);
	if (win == NULL) {
		fprintf(stderr, "tam-taos: cannot make an offscreen window\n");
		return 1;
	}
	struct taos_viewer v;
	atom_widget *header;
	taos_viewer_build(&v, window_header(win, &header), pdf_path, NULL, NULL,
		NULL, NULL);
	header_name(header, pdf_path);
	int rc = 1;
	if (pdf_path != NULL) {
		char err[256] = "";
		taos_document *doc = NULL;
		enum taos_open_status st =
			taos_document_open(pdf_path, NULL, &doc, err, sizeof(err));
		if (st != TAOS_OPEN_OK) {
			fprintf(stderr, "tam-taos: %s: %s\n", pdf_path, err);
		} else {
			int pages = taos_document_n_pages(doc);
			int page = page_1based - 1;
			if (page < 0)
				page = 0;
			if (pages > 0 && page > pages - 1)
				page = pages - 1;
			double *ws = NULL, *hs = NULL;
			int npages = 0;
			double pw = 0, ph = 0;
			if (!taos_document_page_sizes(doc, &ws, &hs, &npages) ||
				npages <= 0) {
				fprintf(stderr, "tam-taos: %s: page has no size\n",
					pdf_path);
				taos_document_free(doc);
				taos_viewer_free(&v);
				atom_shutdown();
				return 1;
			}
			pw = ws[page];
			ph = hs[page];
			taos_viewer_set_page_sizes(&v, npages, ws, hs);
			free(ws);
			free(hs);
			(void)atom_win_render(win);
			taos_viewer_goto_page(&v, page);
			double scale = taos_viewer_desired_scale(&v);
			if (!(scale > 0))
				scale = nominal_fit_scale(pw, ph);
			struct taos_image img = { 0 };
			if (taos_document_render(doc, page, scale, 0, &img,
				    err, sizeof(err)))
				taos_viewer_set_image(&v, &img, page, scale);
			else
				fprintf(stderr, "tam-taos: %s\n", err);
			taos_document_free(doc);
		}
	}
	const struct atom_surface *s = atom_win_render(win);
	FILE *f = fopen(out_path, "wb");
	if (s == NULL || f == NULL) {
		fprintf(stderr, "tam-taos: cannot write %s\n", out_path);
		if (f != NULL)
			fclose(f);
		taos_viewer_free(&v);
		atom_shutdown();
		return 1;
	}
	fprintf(f, "P6\n%d %d\n255\n", s->w, s->h);
	for (int y = 0; y < s->h; y++) {
		for (int x = 0; x < s->w; x++) {
			uint32_t p =
				s->px[(size_t)y * (size_t)s->stride + (size_t)x];
			unsigned char rgb[3] = { (unsigned char)(p >> 16),
				(unsigned char)(p >> 8), (unsigned char)p };
			fwrite(rgb, 1, 3, f);
		}
	}
	rc = fclose(f) != 0;
	taos_viewer_free(&v);
	atom_shutdown();
	return rc;
}

static bool quit_timer(void *data)
{
	(void)data;
	atom_quit(0);
	return false;
}

static void usage(FILE *out)
{
	fprintf(out,
		"tam-taos %s (preview) — PDF reader (unfinished preview)\n"
		"usage: tam-taos [--version] [--binds] [--screenshot FILE.ppm\n"
		"                [--scale N] [--page N]] [--exit-after MS] [FILE.pdf]\n",
		TAOS_VERSION_STRING);
}

int main(int argc, char **argv)
{
	const char *shot = NULL;
	const char *pdf_path = NULL;
	unsigned scale120 = 120;
	int page_1based = 1;
	long exit_after = -1;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--version") == 0 ||
			strcmp(argv[i], "-v") == 0) {
			printf("tam-taos %s (preview)\n", TAOS_VERSION_STRING);
			return 0;
		} else if (strcmp(argv[i], "--binds") == 0) {
			return taos_binds_print(stdout) == 0 ? 0 : 1;
		} else if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
			shot = argv[++i];
		} else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
			scale120 = (unsigned)strtoul(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "--page") == 0 && i + 1 < argc) {
			page_1based = (int)strtol(argv[++i], NULL, 10);
		} else if (strcmp(argv[i], "--exit-after") == 0 && i + 1 < argc) {
			exit_after = strtol(argv[++i], NULL, 10);
		} else if (argv[i][0] != '-' && pdf_path == NULL) {
			pdf_path = argv[i];
		} else {
			usage(stderr);
			return strcmp(argv[i], "--help") == 0 ? 0 : 2;
		}
	}
	if (atom_init() != 0)
		return 1;
	if (shot != NULL)
		return screenshot(shot, pdf_path, scale120, page_1based);

	memset(&app, 0, sizeof(app));
	app.keys_fd = -1;
	pthread_mutex_init(&app.lock, NULL);
	pthread_cond_init(&app.work_cond, NULL);
	pthread_cond_init(&app.done_cond, NULL);
	int fds[2];
	if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) {
		fprintf(stderr, "tam-taos: pipe failed\n");
		return 1;
	}
	app.pipe_read = fds[0];
	app.pipe_write = fds[1];

	atom_widget *win = atom_win_add("tam-taos", "org.tamlinux.tam-taos",
		1040, 760);
	if (win == NULL) {
		fprintf(stderr, "tam-taos: %s\n", atom_error());
		return 1;
	}
	app.win = win;
	taos_viewer_build(&app.viewer, window_header(win, &app.header), pdf_path,
		on_open_clicked, NULL, request_view, NULL);

	char key_err[160] = "";
	app.actions = taos_binds_new(true, key_err, sizeof(key_err));
	if (app.actions != NULL) {
		taos_viewer_set_actions(&app.viewer, app.actions);
		make_hints();
		if (key_err[0] != '\0')
			taos_viewer_set_status(&app.viewer, key_err);
		app.keys_fd = tam_tui_keys_watch(app.actions);
		if (app.keys_fd >= 0)
			atom_loop_watch(atom_main_loop(), app.keys_fd,
				ATOM_FD_READ, on_keys_file, NULL);
	}

	const struct atom_find_bar_model fmodel = {
		.done = find_bar_done,
		.step = find_bar_step,
		.data = NULL,
	};
	taos_viewer_set_find_bar(&app.viewer, &fmodel);

	const struct taos_viewer_hooks hooks = {
		.on_action = on_viewer_action,
		.on_select = on_select_requested,
		.on_link = on_link_activated,
		.on_copy = NULL,
		.on_links_needed = on_links_needed,
		.data = NULL,
	};
	taos_viewer_set_hooks(&app.viewer, &hooks);

	atom_win_key(win, ATOM_MOD_CTRL, ATOM_KEY_F, win_find_key, NULL);
	atom_win_key(win, ATOM_MOD_CTRL, ATOM_KEY_E, win_exec_key, NULL);
	atom_win_key(win, ATOM_MOD_CTRL, ATOM_KEY_Q, win_quit_key, NULL);
	atom_win_key(win, ATOM_MOD_CTRL, ATOM_KEY_O, win_open_key, NULL);
	atom_guide_bind(win, show_guide, win);

	if (pthread_create(&app.worker, NULL, worker_main, NULL) != 0) {
		fprintf(stderr, "tam-taos: cannot start worker thread\n");
		return 1;
	}
	if (atom_loop_watch(atom_main_loop(), app.pipe_read, ATOM_FD_READ,
			on_worker_done, NULL) != 0) {
		fprintf(stderr, "tam-taos: cannot watch worker pipe\n");
		return 1;
	}
	if (exit_after >= 0)
		atom_loop_timer(atom_main_loop(), (uint64_t)exit_after,
			quit_timer, NULL);
	if (pdf_path != NULL)
		start_open();
	int rc = atom_run();

	pthread_mutex_lock(&app.lock);
	app.quitting = true;
	pthread_cond_broadcast(&app.work_cond);
	pthread_cond_broadcast(&app.done_cond);
	pthread_mutex_unlock(&app.lock);
	pthread_join(app.worker, NULL);
	if (app.keys_fd >= 0) {
		atom_loop_unwatch(atom_main_loop(), app.keys_fd);
		close(app.keys_fd);
		app.keys_fd = -1;
	}
	taos_viewer_free(&app.viewer);
	tam_tui_actions_free(app.actions);
	free_result(app.pending);
	app.pending = NULL;
	free_queued();
	free(app.queue);
	free(app.doc_path);
	free(app.pending_uri);
	atom_shutdown();
	return rc;
}
