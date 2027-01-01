/* SPDX-License-Identifier: GPL-3.0-or-later */
/* tam-taos: open a PDF on tam-pane and render pages from it.
 *
 * Opening and rendering run on one persistent worker thread that
 * owns its PopplerDocument between jobs, so a document is opened
 * once per file, not once per page; finished images are published
 * through a pipe watched by the atom main loop, so the UI thread
 * never touches Poppler and never blocks on it. One job runs at a
 * time and at most one result waits unconsumed. View changes while
 * busy replace the queued batch (latest wins; visible pages first,
 * then neighbours); every batch carries one generation, the
 * viewer's document revision and view rotation, and results from
 * older generations, revisions or rotations are discarded, never
 * displayed. The open job of a file also returns the all-pages
 * size table the stack needs.
 *
 * Modes:
 *   tam-taos [FILE.pdf]                  the viewer window
 *   tam-taos --screenshot OUT.ppm [FILE] offscreen window to a PPM
 *   tam-taos --exit-after MS             (with a window) quit timer,
 *                                        for the headless check
 */
#define _GNU_SOURCE 1
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <atom/atom.h>

#include "document.h"
#include "viewer.h"
#include "taos/version.h"

/* Nominal box used only when a job must render before the first
 * canvas draw has recorded a real size; the UI re-requests at the
 * live fit scale as soon as the size and page size are known. */
#define TAOS_NOMINAL_WIDTH 1000.0
#define TAOS_NOMINAL_HEIGHT 680.0

static double nominal_fit_scale(double page_w_pt, double page_h_pt)
{
	double sx = TAOS_NOMINAL_WIDTH / page_w_pt;
	double sy = TAOS_NOMINAL_HEIGHT / page_h_pt;
	return sx < sy ? sx : sy;
}

/* ---- worker job ---------------------------------------------------- */

struct job {
	char *path;     /* open jobs only; NULL for renders */
	char *password; /* open jobs only; dropped after the open attempt */
	bool open_new;  /* close the worker's document and open this file */
	int page;       /* 0-based */
	int tile_x, tile_y; /* displayed-space tile origin, if tile */
	bool tile;      /* render one tile, not the whole page */
	double scale;   /* <= 0: worker fits to the nominal box */
	int rotation;   /* view rotation, degrees clockwise */
	bool want_sizes; /* attach the all-pages size table to the result */
	unsigned generation; /* shared by every job in one wanted batch */
	unsigned revision;   /* viewer revision when the batch was queued */
};

struct result {
	enum taos_open_status status;
	char err[256];
	char *path; /* open jobs only, for status messages */
	bool open_new;
	struct taos_image image;
	int pages;
	int page;
	int tile_x, tile_y; /* displayed-space tile origin, if tile */
	int page_dw, page_dh; /* displayed page size in device px */
	bool tile;
	double scale;
	int rotation;
	double page_w_pt, page_h_pt;
	double *page_ws, *page_hs; /* all sizes, when want_sizes */
	unsigned generation;
	unsigned revision;
};

static struct {
	pthread_mutex_t lock;
	pthread_cond_t work_cond; /* signalled when jobs arrive / quitting */
	pthread_cond_t done_cond; /* signalled when pending is consumed */
	bool quitting;
	pthread_t worker;
	struct result *pending; /* at most one unconsumed result */
	struct job **queue;     /* waiting jobs, visible pages first */
	int queue_n, queue_cap;
	unsigned generation;
	char *doc_path; /* last successfully opened document (UI side) */
	int pipe_read, pipe_write;
	struct taos_viewer viewer;
	atom_widget *header;
} app;

/* Append job to the waiting queue. Caller holds app.lock and has
 * set job->generation. Returns false on allocation failure (job
 * already freed). */
static bool queue_push(struct job *job)
{
	if (app.queue_n == app.queue_cap) {
		int cap = app.queue_cap > 0 ? app.queue_cap * 2 : 8;
		struct job **items = realloc(app.queue,
			(size_t)cap * sizeof(*items));
		if (items == NULL) {
			free(job->path);
			free(job->password);
			free(job);
			return false;
		}
		app.queue = items;
		app.queue_cap = cap;
	}
	app.queue[app.queue_n++] = job;
	return true;
}

static struct job *queue_pop(void)
{
	if (app.queue_n <= 0)
		return NULL;
	struct job *job = app.queue[0];
	memmove(app.queue, app.queue + 1,
		(size_t)(app.queue_n - 1) * sizeof(*app.queue));
	app.queue_n--;
	return job;
}

static void free_queued(void)
{
	pthread_mutex_lock(&app.lock);
	struct job **items = app.queue;
	int n = app.queue_n;
	app.queue = NULL;
	app.queue_n = 0;
	app.queue_cap = 0;
	pthread_mutex_unlock(&app.lock);
	for (int i = 0; i < n; i++) {
		free(items[i]->path);
		free(items[i]->password);
		free(items[i]);
	}
	free(items);
}

static void free_job(struct job *job)
{
	if (job == NULL)
		return;
	free(job->path);
	free(job->password);
	free(job);
}

static void free_result(struct result *res)
{
	if (res == NULL)
		return;
	free(res->path);
	taos_image_free(&res->image);
	free(res->page_ws);
	free(res->page_hs);
	free(res);
}

/* Run one job against the worker-owned document (which the caller
 * thread owns exclusively). Returns the result to publish. */
static struct result *run_job(struct job *job, taos_document **doc_io,
	char **doc_path_io)
{
	struct result *res = calloc(1, sizeof(*res));
	if (res == NULL)
		return NULL;
	res->page = job->page;
	res->tile = job->tile;
	res->tile_x = job->tile_x;
	res->tile_y = job->tile_y;
	res->rotation = job->rotation;
	res->generation = job->generation;
	res->revision = job->revision;
	res->open_new = job->open_new;
	char err[256] = "";
	if (job->open_new) {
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
		if (!taos_document_page_size(doc, page, &res->page_w_pt,
			    &res->page_h_pt) ||
			!(res->page_w_pt > 0) || !(res->page_h_pt > 0)) {
			res->status = TAOS_OPEN_ERROR;
			snprintf(res->err, sizeof(res->err), "%s",
				"page has no size");
		} else {
			/* The nominal fit uses the effective size at
			 * the job's rotation, like the viewer's fit. */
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
				/* Displayed device size at this scale
				 * and rotation; the tile is clipped
				 * to the page edge. */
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

/* The persistent worker: pops jobs, renders them against its own
 * document, and publishes each result, waiting until the UI has
 * consumed the previous one so app.pending is never overwritten.
 * Exits on app.quitting, freeing its document on the way out. */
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
		struct job *job = queue_pop();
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

static void on_worker_done(int fd, unsigned events, void *data);

/* Queue renders of tiles[0..n) at scale, visible tiles first
 * (the caller orders them). Batches are either tile jobs (the
 * worker renders that tile of the page) or, for the open batch,
 * one whole-page job that also carries the path/password and
 * the size table. A newer batch replaces any queued batch; a
 * running job is left to finish and its result is discarded by
 * generation and revision in take_result. All jobs in one batch
 * share one generation. Runs on the UI thread. */
static void schedule_batch(const char *path, const char *password,
	const struct taos_tile *tiles, int n, double scale, int rotation,
	bool want_sizes, bool open_new, bool tile_jobs)
{
	if (tiles == NULL || n <= 0)
		return;
	if (open_new && (path == NULL || path[0] == '\0'))
		return;
	free_queued();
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
		job->open_new = open_new;
		job->page = tiles[i].page;
		job->tile = tile_jobs;
		job->tile_x = tiles[i].tx;
		job->tile_y = tiles[i].ty;
		job->scale = scale;
		job->rotation = rotation;
		job->want_sizes = want_sizes;
		job->generation = generation;
		job->revision = revision;
		(void)queue_push(job);
	}
	pthread_cond_broadcast(&app.work_cond);
	pthread_mutex_unlock(&app.lock);
}

/* The viewer's on_view callback: render the wanted tiles for
 * the committed document, skipping tiles already retained at
 * this scale. Runs on the UI thread. */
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
	/* A new open supersedes the displayed document immediately:
	 * navigation must not render the old file into the new view. */
	free(app.doc_path);
	app.doc_path = NULL;
	taos_viewer_reset_view(&app.viewer);
	free_queued();
	taos_viewer_set_status(&app.viewer, "Opening…");
	/* Page sizes are unknown until the worker opens the file, so
	 * desired scale is 0 here and the worker fits nominally and
	 * returns the all-pages size table; the result handler then
	 * re-requests the wanted pages at the live scale. */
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

/* The header every Tamlinux window has, with the place for the viewer below. */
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

static void take_result(void)
{
	pthread_mutex_lock(&app.lock);
	struct result *res = app.pending;
	app.pending = NULL;
	pthread_cond_broadcast(&app.done_cond);
	pthread_mutex_unlock(&app.lock);
	if (res == NULL)
		return;
	char status[512];
	if (res->generation != app.generation ||
		res->revision != taos_viewer_revision(&app.viewer) ||
		res->rotation != taos_viewer_rotation(&app.viewer)) {
		/* Superseded while rendering: never display it. The
		 * queued newer batch carries the current view. */
	} else if (res->status == TAOS_OPEN_OK) {
		if (res->open_new && res->path != NULL) {
			free(app.doc_path);
			app.doc_path = res->path; /* ownership moves */
			res->path = NULL;
			header_name(app.header, app.doc_path);
		}
		if (res->page_ws != NULL && res->page_hs != NULL)
			taos_viewer_set_page_sizes(&app.viewer, res->pages,
				res->page_ws, res->page_hs);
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
		/* The first-open job rendered at the nominal fit, or
		 * neighbours are still wanted: re-request at the live
		 * scale (cached pages are filtered out, and any
		 * queued nominal jobs are replaced). */
		request_view(NULL);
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
			/* One render pass records the canvas size in
			 * the viewer, so the fit scale below is the
			 * live offscreen fit, not the nominal box. */
			(void)atom_win_render(win);
			/* Fit and scroll against the requested page. */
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
		"usage: tam-taos [--version] [--screenshot FILE.ppm [--scale N]\n"
		"                [--page N]] [--exit-after MS] [FILE.pdf]\n");
}

static void show_guide(void *data)
{
	static const tam_tui_action_t rows[] = {
		{"next", "Next page", {"Page Down", "Space"}, 0},
		{"prior", "Previous page", {"Page Up"}, 0},
		{"ends", "First or last page", {"Home", "End"}, 0},
		{"scroll", "Scroll across pages", {"Up", "Down"}, 0},
		{"side", "Scroll sideways; at an edge, previous or next page", {"Left", "Right"}, 0},
		{"zoom-in", "Zoom in", {"+", "="}, 0},
		{"zoom-out", "Zoom out", {"-"}, 0},
		{"fit", "Fit the page", {"0"}, 0},
		{"rotate", "Turn the page a quarter turn", {"R"}, 0},
	};
	atom_guide_open(data, &(tam_guide_t){
		.program = "tam-taos", .version = TAOS_VERSION_STRING,
		.context = "Reading a PDF",
		.intro = "Open a file, then scroll or jump through its pages.",
		.extra = rows, .count = sizeof rows / sizeof rows[0] });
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
			printf("tam-taos %s\n", TAOS_VERSION_STRING);
			return 0;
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
	taos_viewer_build(&app.viewer, window_header(win, &app.header), pdf_path,
		on_open_clicked, NULL, request_view, NULL);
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
	/* Stop the worker before freeing anything it might touch:
	 * it wakes, drops queued work, and frees its document. */
	pthread_mutex_lock(&app.lock);
	app.quitting = true;
	pthread_cond_broadcast(&app.work_cond);
	pthread_cond_broadcast(&app.done_cond);
	pthread_mutex_unlock(&app.lock);
	pthread_join(app.worker, NULL);
	taos_viewer_free(&app.viewer);
	free_result(app.pending);
	app.pending = NULL;
	free_queued();
	free(app.queue);
	free(app.doc_path);
	atom_shutdown();
	return rc;
}
