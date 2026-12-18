/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The viewer window: path and password entries, an Open button, a
 * navigation bar, a status line and a page canvas.
 *
 * Pages form one continuous vertical stack at a single scale, each
 * page centred horizontally. The viewer owns the view state (stack
 * scroll offsets, fit/zoom mode and scale, derived current page)
 * but never calls Poppler. When the wanted pages or the desired
 * scale change it invokes on_view on the UI thread; main.c turns
 * that into worker render jobs (taos_viewer_wanted_pages) and hands
 * finished images back through taos_viewer_set_image, which retains
 * only the visible pages plus one neighbour on each side. */
#ifndef TAOS_VIEWER_H
#define TAOS_VIEWER_H

#include <atom/atom.h>

#include "document.h"

typedef void (*taos_view_cb)(void *data);

enum taos_fit_mode {
	TAOS_FIT_PAGE = 0, /* whole reference page inside the canvas */
	TAOS_FIT_WIDTH,    /* reference page width = canvas width */
	TAOS_ZOOM          /* explicit device scale */
};

/* Interim retention bound: visible pages plus one neighbour on each
 * side, capped at this many slots. The byte-accounted page cache is
 * a later PH02 slice. */
#define TAOS_MAX_SLOTS 8

struct taos_slot {
	struct taos_image image; /* owned; valid when page >= 0 */
	int page;                /* 0-based, -1 = empty */
	double scale;            /* device pixels per point */
};

struct taos_viewer {
	atom_widget *path_entry;
	atom_widget *password_entry;
	atom_widget *status;
	atom_widget *canvas;
	atom_widget *page_label;
	atom_widget *zoom_label;

	int pages;                 /* 0 = no document yet */
	double *page_ws, *page_hs; /* per-page points, owned arrays */
	double *page_top_pt;       /* stack top per page, points */

	int page;      /* page at the viewport centre, 0-based */
	int fit_ref;   /* page fit modes size against */
	enum taos_fit_mode mode;
	double zoom_scale; /* device pixels per point (TAOS_ZOOM) */
	int scroll_x, scroll_y; /* device px: x into oversized pages,
				   y = stack offset of viewport top */
	int view_w, view_h;     /* last canvas draw area, device px */

	struct taos_slot slots[TAOS_MAX_SLOTS];

	taos_view_cb on_view;
	void *view_data;
	int notified_first, notified_last; /* visible range coalescing */
	double notified_scale;
	bool notified_valid;
};

/* Build the viewer inside win. initial_path may be NULL. on_open is
 * called (with data) when Open is activated (button or Enter).
 * on_view (with view_data) is called when the wanted pages or the
 * desired scale change. */
void taos_viewer_build(struct taos_viewer *v, atom_widget *win,
	const char *initial_path, atom_cb on_open, void *data,
	taos_view_cb on_view, void *view_data);
void taos_viewer_free(struct taos_viewer *v);

/* Take ownership of img's pixels (the struct is consumed) into the
 * slot for page at scale, evicting slots outside the visible range
 * plus one neighbour (at that scale) and any over the slot cap. */
void taos_viewer_set_image(struct taos_viewer *v, struct taos_image *img,
	int page, double scale);
bool taos_viewer_has_page(const struct taos_viewer *v, int page,
	double scale);
void taos_viewer_set_status(struct taos_viewer *v, const char *text);
void taos_viewer_set_path(struct taos_viewer *v, const char *text);
const char *taos_viewer_path(const struct taos_viewer *v);
const char *taos_viewer_password(const struct taos_viewer *v);

/* Document and view state. set_page_sizes copies both arrays,
 * resets scroll/current page/fit reference and all slots, and
 * drops notification coalescing so the next size/scale event
 * re-requests. It does not itself notify. */
void taos_viewer_reset_view(struct taos_viewer *v);
void taos_viewer_set_page_sizes(struct taos_viewer *v, int pages,
	const double *widths_pt, const double *heights_pt);
int taos_viewer_page(const struct taos_viewer *v);
/* Device pixels per point the current view wants rendered at, or
 * 0 when it cannot be known yet (no page sizes). Fit modes size
 * against fit_ref and fall back to a nominal 1000x680 canvas
 * before the first draw records one. */
double taos_viewer_desired_scale(const struct taos_viewer *v);
/* Pages main.c should render, in priority order: pages intersecting
 * the viewport (at the desired scale), then the previous page,
 * then the next. Fills out[0..max) when out is non-NULL and always
 * returns the full wanted count. *scale_out receives the desired
 * scale when non-NULL. */
int taos_viewer_wanted_pages(const struct taos_viewer *v, int *out,
	int max, double *scale_out);

/* Navigation and zoom. Each notifies on_view when the wanted set
 * or desired scale actually changes. goto_page aligns the target
 * page top with the viewport top (and refits fit modes against
 * the target). */
void taos_viewer_goto_page(struct taos_viewer *v, int page);
void taos_viewer_set_fit_mode(struct taos_viewer *v,
	enum taos_fit_mode mode);
void taos_viewer_zoom_step(struct taos_viewer *v, int steps);
void taos_viewer_scroll_by(struct taos_viewer *v, int dx, int dy);
/* Record a canvas size (the draw callback does this; tests may too)
 * and notify if the wanted set or fit scale changes. */
void taos_viewer_set_view_size(struct taos_viewer *v, int w, int h);
/* Handle a canvas key code (ATOM_KEY_*). Returns true if consumed. */
bool taos_viewer_key(struct taos_viewer *v, uint32_t key, unsigned mods);

#endif
