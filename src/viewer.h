/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The viewer window: path and password entries, an Open button, a
 * navigation bar, a status line and a page canvas.
 *
 * The viewer owns the view state (current page, fit/zoom mode and
 * scale, scroll offsets) but never calls Poppler. When the desired
 * view changes it invokes on_view on the UI thread; main.c turns
 * that into a worker render job. main.c owns opening documents on a
 * worker thread and hands finished images to taos_viewer_set_image. */
#ifndef TAOS_VIEWER_H
#define TAOS_VIEWER_H

#include <atom/atom.h>

#include "document.h"

typedef void (*taos_view_cb)(void *data);

enum taos_fit_mode {
	TAOS_FIT_PAGE = 0, /* whole page inside the canvas */
	TAOS_FIT_WIDTH,    /* page width = canvas width */
	TAOS_ZOOM          /* explicit device scale */
};

struct taos_viewer {
	atom_widget *path_entry;
	atom_widget *password_entry;
	atom_widget *status;
	atom_widget *canvas;
	atom_widget *page_label;
	atom_widget *zoom_label;
	struct taos_image image; /* owned; replaced by set_image */

	int pages;      /* 0 = no document yet */
	int page;       /* current page, 0-based */
	double page_w_pt, page_h_pt; /* current page size, or 0 */

	enum taos_fit_mode mode;
	double zoom_scale; /* device pixels per point (TAOS_ZOOM) */
	int scroll_x, scroll_y; /* device-pixel offsets into the image */
	int view_w, view_h;     /* last canvas draw area, device px */

	int rendered_page;     /* page the image shows, -1 = none */
	double rendered_scale; /* scale the image was rendered at */

	taos_view_cb on_view;
	void *view_data;
	int notified_page;       /* coalescing state for on_view */
	double notified_scale;
};

/* Build the viewer inside win. initial_path may be NULL. on_open is
 * called (with data) when Open is activated (button or Enter).
 * on_view (with view_data) is called when the desired view changes. */
void taos_viewer_build(struct taos_viewer *v, atom_widget *win,
	const char *initial_path, atom_cb on_open, void *data,
	taos_view_cb on_view, void *view_data);
void taos_viewer_free(struct taos_viewer *v);

/* Take ownership of img's pixels (the struct is consumed) and record
 * which page and scale it was rendered at. */
void taos_viewer_set_image(struct taos_viewer *v, struct taos_image *img,
	int page, double scale);
void taos_viewer_set_status(struct taos_viewer *v, const char *text);
void taos_viewer_set_path(struct taos_viewer *v, const char *text);
const char *taos_viewer_path(const struct taos_viewer *v);
const char *taos_viewer_password(const struct taos_viewer *v);

/* Document and view state. */
void taos_viewer_reset_view(struct taos_viewer *v);
void taos_viewer_set_document(struct taos_viewer *v, int pages);
void taos_viewer_set_page_size(struct taos_viewer *v, double w_pt,
	double h_pt);
int taos_viewer_page(const struct taos_viewer *v);
/* Device pixels per point the current view wants rendered at, or
 * 0 when it cannot be known yet (no page size). Fit modes fall back
 * to a nominal 1000x680 canvas before the first draw records one. */
double taos_viewer_desired_scale(const struct taos_viewer *v);

/* Navigation and zoom. Each notifies on_view when the desired view
 * actually changes. */
void taos_viewer_goto_page(struct taos_viewer *v, int page);
void taos_viewer_set_fit_mode(struct taos_viewer *v,
	enum taos_fit_mode mode);
void taos_viewer_zoom_step(struct taos_viewer *v, int steps);
void taos_viewer_scroll_by(struct taos_viewer *v, int dx, int dy);
/* Record a canvas size (the draw callback does this; tests may too)
 * and notify if a fit mode now wants a different scale. */
void taos_viewer_set_view_size(struct taos_viewer *v, int w, int h);
/* Handle a canvas key code (ATOM_KEY_*). Returns true if consumed. */
bool taos_viewer_key(struct taos_viewer *v, uint32_t key, unsigned mods);

#endif
