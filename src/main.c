/* SPDX-License-Identifier: GPL-3.0-or-later */
/* tam-taos: open a PDF on tam-pane and render pages from it.
 *
 * Opening and rendering run on a worker thread that owns its
 * PopplerDocument for the duration of one job; the finished image
 * is published through a pipe watched by the atom main loop, so the
 * UI thread never touches Poppler and never blocks on it. One job
 * runs at a time. View changes while busy replace the queued batch
 * (latest wins; visible pages first, then neighbours), every batch
 * carries one generation, and results from older generations are
 * discarded, never displayed. The first job of an open also returns
 * the all-pages size table the viewer's stack layout needs.
 *
 * Modes:
 *   tam-taos [FILE.pdf]                  the viewer window
 *   tam-taos --screenshot OUT.ppm [FILE] offscreen window to a PPM
 *   tam-taos --exit-after MS             (with a window) quit timer,
 *                                        for the headless check
 */
#define _GNU_SOURCE 1
#include <fcntl.h>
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
	char *path;
	char *password;
	int page;    /* 0-based */
	double scale; /* <= 0: worker fits to the nominal box */
	bool want_sizes; /* attach the all-pages size table to the result */
	unsigned generation; /* shared by every job in one wanted batch */
};

struct result {
	enum taos_open_status status;
	char err[256];
	char *path;
	char *password; /* committed only on a current-generation OK */
	struct taos_image image;
	int pages;
	int page;
	double scale;
	double page_w_pt, page_h_pt;
	double *page_ws, *page_hs; /* all sizes, when want_sizes */
	unsigned generation;
};

static struct {
	pthread_mutex_t lock;
	bool busy;
	struct result *pending;
	struct job **queue; /* waiting jobs, visible pages first */
	int queue_n, queue_cap;
	unsigned generation;
	char *doc_path;     /* last successfully opened document */
	char *doc_password;
	int pipe_read, pipe_write;
	struct taos_viewer viewer;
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

static void *worker_main(void *arg)
{
	struct job *job = arg;
	struct result *res = calloc(1, sizeof(*res));
	if (res == NULL) {
		free(job->path);
		free(job->password);
		free(job);
		return NULL;
	}
	res->path = job->path;
	res->password = job->password; /* ownership moves to the result */
	res->page = job->page;
	res->generation = job->generation;
	char err[256] = "";
	taos_document *doc = NULL;
	res->status = taos_document_open(job->path, job->password, &doc, err,
		sizeof(err));
	snprintf(res->err, sizeof(res->err), "%s", err);
	if (res->status == TAOS_OPEN_OK) {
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
			double scale = job->scale > 0
				? job->scale
				: nominal_fit_scale(res->page_w_pt,
					res->page_h_pt);
			res->scale = scale;
			if (!taos_document_render(doc, page, scale, &res->image,
				    err, sizeof(err))) {
				res->status = TAOS_OPEN_ERROR;
				snprintf(res->err, sizeof(res->err), "%s", err);
			}
		}
		taos_document_free(doc);
	}
	free(job);
	pthread_mutex_lock(&app.lock);
	app.pending = res;
	pthread_mutex_unlock(&app.lock);
	char byte = 1;
	ssize_t ignored = write(app.pipe_write, &byte, 1);
	(void)ignored;
	return NULL;
}

static void on_worker_done(int fd, unsigned events, void *data);

static void free_job(struct job *job)
{
	if (job == NULL)
		return;
	free(job->path);
	free(job->password);
	free(job);
}

/* Start job on the worker. Caller has established nothing is
 * running; app.busy is set here. Returns false if the thread could
 * not be created (job already freed). */
static bool start_job(struct job *job)
{
	pthread_mutex_lock(&app.lock);
	app.busy = true;
	pthread_mutex_unlock(&app.lock);
	pthread_t thread;
	if (pthread_create(&thread, NULL, worker_main, job) == 0) {
		pthread_detach(thread);
		return true;
	}
	pthread_mutex_lock(&app.lock);
	app.busy = false;
	pthread_mutex_unlock(&app.lock);
	free_job(job);
	return false;
}

/* Start the next queued job when the worker is idle. */
static void start_next(void)
{
	pthread_mutex_lock(&app.lock);
	if (app.busy || app.queue_n <= 0) {
		pthread_mutex_unlock(&app.lock);
		return;
	}
	struct job *job = queue_pop();
	pthread_mutex_unlock(&app.lock);
	if (job != NULL && !start_job(job))
		taos_viewer_set_status(&app.viewer, "Could not start worker.");
}

/* Queue renders of pages[0..n) at scale for path/password, visible
 * pages first (the caller orders them). A newer batch replaces any
 * queued batch; a running job is left to finish and its result is
 * discarded by generation in take_result. All jobs in one batch
 * share one generation. */
static void schedule_batch(const char *path, const char *password,
	const int *pages, int n, double scale, bool want_sizes)
{
	if (path == NULL || path[0] == '\0' || pages == NULL || n <= 0)
		return;
	free_queued();
	pthread_mutex_lock(&app.lock);
	unsigned generation = ++app.generation;
	for (int i = 0; i < n; i++) {
		struct job *job = calloc(1, sizeof(*job));
		if (job == NULL)
			continue;
		job->path = strdup(path);
		job->password = password != NULL && password[0] != '\0'
			? strdup(password)
			: NULL;
		if (job->path == NULL) {
			free_job(job);
			continue;
		}
		job->page = pages[i];
		job->scale = scale;
		job->want_sizes = want_sizes;
		job->generation = generation;
		(void)queue_push(job);
	}
	pthread_mutex_unlock(&app.lock);
	start_next();
}

/* The viewer's on_view callback: render the wanted pages for the
 * committed document, skipping pages already retained at this
 * scale. Runs on the UI thread. */
static void request_view(void *data)
{
	(void)data;
	if (app.doc_path == NULL)
		return;
	int n = taos_viewer_wanted_pages(&app.viewer, NULL, 0, NULL);
	if (n <= 0)
		return;
	int *pages = malloc((size_t)n * sizeof(int));
	if (pages == NULL)
		return;
	double scale = 0;
	n = taos_viewer_wanted_pages(&app.viewer, pages, n, &scale);
	int kept = 0;
	for (int i = 0; i < n; i++)
		if (!taos_viewer_has_page(&app.viewer, pages[i], scale))
			pages[kept++] = pages[i];
	if (kept > 0)
		schedule_batch(app.doc_path, app.doc_password, pages, kept,
			scale, false);
	free(pages);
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
	free(app.doc_password);
	app.doc_path = NULL;
	app.doc_password = NULL;
	taos_viewer_reset_view(&app.viewer);
	free_queued();
	taos_viewer_set_status(&app.viewer, "Opening…");
	/* Page sizes are unknown until the worker opens the file, so
	 * desired scale is 0 here and the worker fits nominally and
	 * returns the all-pages size table; the result handler then
	 * re-requests the wanted pages at the live scale. */
	int first_page = 0;
	schedule_batch(path, pw, &first_page, 1, 0, true);
}

static void on_open_clicked(atom_widget *w, void *data)
{
	(void)w;
	(void)data;
	start_open();
}

static void take_result(void)
{
	pthread_mutex_lock(&app.lock);
	struct result *res = app.pending;
	app.pending = NULL;
	app.busy = false;
	pthread_mutex_unlock(&app.lock);
	if (res == NULL) {
		start_next();
		return;
	}
	char status[512];
	if (res->generation != app.generation) {
		/* Superseded while rendering: never display it. The
		 * queued newer batch carries the current view. */
	} else if (res->status == TAOS_OPEN_OK) {
		free(app.doc_path);
		free(app.doc_password);
		app.doc_path = res->path; /* ownership moves */
		app.doc_password = res->password;
		res->path = NULL;
		res->password = NULL;
		if (res->page_ws != NULL && res->page_hs != NULL)
			taos_viewer_set_page_sizes(&app.viewer, res->pages,
				res->page_ws, res->page_hs);
		taos_viewer_set_image(&app.viewer, &res->image, res->page,
			res->scale);
		snprintf(status, sizeof(status),
			"%s — page %d of %d (%.0f × %.0f pt, %d%%)",
			app.doc_path != NULL ? app.doc_path : "PDF",
			res->page + 1, res->pages, res->page_w_pt,
			res->page_h_pt, (int)(res->scale * 100.0 + 0.5));
		taos_viewer_set_status(&app.viewer, status);
		/* The first-open job rendered at the nominal fit, or
		 * neighbours are still wanted: re-request at the live
		 * scale (rendered pages are filtered out, and any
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
			res->path != NULL ? res->path : "PDF",
			res->err[0] != '\0' ? res->err : "unknown error");
		taos_viewer_set_status(&app.viewer, status);
		free_queued();
	}
	taos_image_free(&res->image);
	free(res->path);
	free(res->password);
	free(res->page_ws);
	free(res->page_hs);
	free(res);
	start_next();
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
	taos_viewer_build(&v, win, pdf_path, NULL, NULL, NULL, NULL);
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
			if (taos_document_render(doc, page, scale, &img,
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
	taos_viewer_build(&app.viewer, win, pdf_path, on_open_clicked, NULL,
		request_view, NULL);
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
	taos_viewer_free(&app.viewer);
	if (app.pending != NULL) {
		free(app.pending->path);
		free(app.pending->password);
		free(app.pending->page_ws);
		free(app.pending->page_hs);
		taos_image_free(&app.pending->image);
		free(app.pending);
	}
	free_queued();
	free(app.queue);
	free(app.doc_path);
	free(app.doc_password);
	atom_shutdown();
	return rc;
}
