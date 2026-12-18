/* SPDX-License-Identifier: GPL-3.0-or-later */
/* tam-taos: open a PDF on tam-pane and render its first page.
 *
 * Opening and rendering run on a worker thread that owns its
 * PopplerDocument; the finished image is published through a pipe
 * watched by the atom main loop, so the UI thread never touches
 * Poppler and never blocks on it. One job runs at a time in 0.1.0;
 * further Open activations are ignored while busy.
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

/* The first page is fitted into this box (pixels) for 0.1.0. Fitting
 * to the live canvas and scrolling arrive with PH02. */
#define TAOS_FIT_WIDTH 1000.0
#define TAOS_FIT_HEIGHT 680.0

static double fit_scale(double page_w_pt, double page_h_pt)
{
	double sx = TAOS_FIT_WIDTH / page_w_pt;
	double sy = TAOS_FIT_HEIGHT / page_h_pt;
	return sx < sy ? sx : sy;
}

/* ---- worker job ---------------------------------------------------- */

struct job {
	char *path;
	char *password;
};

struct result {
	enum taos_open_status status;
	char err[256];
	char *path;
	struct taos_image image;
	int pages;
	double page_w_pt, page_h_pt;
};

static struct {
	pthread_mutex_t lock;
	bool busy;
	struct result *pending;
	int pipe_read, pipe_write;
	struct taos_viewer viewer;
} app;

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
	char err[256] = "";
	taos_document *doc = NULL;
	res->status = taos_document_open(job->path, job->password, &doc, err,
		sizeof(err));
	snprintf(res->err, sizeof(res->err), "%s", err);
	if (res->status == TAOS_OPEN_OK) {
		res->pages = taos_document_n_pages(doc);
		taos_document_page_size(doc, 0, &res->page_w_pt,
			&res->page_h_pt);
		double scale = fit_scale(res->page_w_pt, res->page_h_pt);
		if (!taos_document_render(doc, 0, scale, &res->image, err,
				sizeof(err))) {
			res->status = TAOS_OPEN_ERROR;
			snprintf(res->err, sizeof(res->err), "%s", err);
		}
		taos_document_free(doc);
	}
	free(job->password);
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

static void start_open(void)
{
	const char *path = taos_viewer_path(&app.viewer);
	if (path == NULL || path[0] == '\0') {
		taos_viewer_set_status(&app.viewer, "Type a PDF path first.");
		return;
	}
	pthread_mutex_lock(&app.lock);
	bool busy = app.busy;
	pthread_mutex_unlock(&app.lock);
	if (busy) {
		taos_viewer_set_status(&app.viewer, "Please wait…");
		return;
	}
	struct job *job = calloc(1, sizeof(*job));
	if (job == NULL)
		return;
	job->path = strdup(path);
	const char *pw = taos_viewer_password(&app.viewer);
	job->password = pw != NULL && pw[0] != '\0' ? strdup(pw) : NULL;
	pthread_mutex_lock(&app.lock);
	app.busy = true;
	pthread_mutex_unlock(&app.lock);
	taos_viewer_set_status(&app.viewer, "Opening…");
	pthread_t thread;
	if (pthread_create(&thread, NULL, worker_main, job) == 0)
		pthread_detach(thread);
	else {
		pthread_mutex_lock(&app.lock);
		app.busy = false;
		pthread_mutex_unlock(&app.lock);
		free(job->path);
		free(job->password);
		free(job);
		taos_viewer_set_status(&app.viewer, "Could not start worker.");
	}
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
	if (res == NULL)
		return;
	char status[512];
	if (res->status == TAOS_OPEN_OK) {
		taos_viewer_set_image(&app.viewer, &res->image);
		snprintf(status, sizeof(status), "%s — page %d of %d (%.0f × %.0f pt)",
			res->path != NULL ? res->path : "PDF", 1, res->pages,
			res->page_w_pt, res->page_h_pt);
	} else if (res->status == TAOS_OPEN_NEEDS_PASSWORD) {
		snprintf(status, sizeof(status),
			"%s is password-protected. Type its password and click Open again.",
			res->path != NULL ? res->path : "This PDF");
		if (app.viewer.password_entry != NULL)
			atom_focus(app.viewer.password_entry);
	} else {
		snprintf(status, sizeof(status), "Could not open %s: %s",
			res->path != NULL ? res->path : "PDF",
			res->err[0] != '\0' ? res->err : "unknown error");
	}
	taos_viewer_set_status(&app.viewer, status);
	free(res->path);
	free(res);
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
	unsigned scale120)
{
	atom_widget *win = atom_win_offscreen(1040, 760, scale120);
	if (win == NULL) {
		fprintf(stderr, "tam-taos: cannot make an offscreen window\n");
		return 1;
	}
	struct taos_viewer v;
	taos_viewer_build(&v, win, pdf_path, NULL, NULL);
	int rc = 1;
	if (pdf_path != NULL) {
		char err[256] = "";
		taos_document *doc = NULL;
		enum taos_open_status st =
			taos_document_open(pdf_path, NULL, &doc, err, sizeof(err));
		if (st != TAOS_OPEN_OK) {
			fprintf(stderr, "tam-taos: %s: %s\n", pdf_path, err);
		} else {
			double pw = 0, ph = 0;
			taos_document_page_size(doc, 0, &pw, &ph);
			struct taos_image img = { 0 };
			if (taos_document_render(doc, 0, fit_scale(pw, ph), &img,
					err, sizeof(err)))
				taos_viewer_set_image(&v, &img);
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
		"usage: tam-taos [--version] [--screenshot FILE.ppm [--scale N]]\n"
		"                [--exit-after MS] [FILE.pdf]\n");
}

int main(int argc, char **argv)
{
	const char *shot = NULL;
	const char *pdf_path = NULL;
	unsigned scale120 = 120;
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
		return screenshot(shot, pdf_path, scale120);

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
	taos_viewer_build(&app.viewer, win, pdf_path, on_open_clicked, NULL);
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
		taos_image_free(&app.pending->image);
		free(app.pending);
	}
	atom_shutdown();
	return rc;
}
