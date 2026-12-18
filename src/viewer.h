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
 * finished images back through taos_viewer_set_image into a
 * byte-accounted cache keyed by revision, page, scale and rotation. */
#ifndef TAOS_VIEWER_H
#define TAOS_VIEWER_H

#include <stddef.h>

#include <atom/atom.h>

#include "document.h"

typedef void (*taos_view_cb)(void *data);

enum taos_fit_mode {
	TAOS_FIT_PAGE = 0, /* whole reference page inside the canvas */
	TAOS_FIT_WIDTH,    /* reference page width = canvas width */
	TAOS_ZOOM          /* explicit device scale */
};

/* Byte budget for the page cache (128 MiB of ARGB32 pixels). One
 * image larger than the budget is retained alone rather than
 * dropped, so the screenshot path still works at extreme scales. */
#define TAOS_CACHE_MAX_BYTES ((size_t)128 * 1024 * 1024)

/* Displayed-space tile edge in device pixels: oversized pages
 * render and cache in tiles of at most this size (edges clipped
 * to the page), so no single image exceeds about 4 MiB. */
#define TAOS_TILE_PX 1024

/* One wanted tile: the TAOS_TILE_PX square at (tx, ty) in the
 * displayed page image (post-rotation device pixels). */
struct taos_tile {
	int page; /* 0-based */
	int tx, ty;
};

struct taos_slot {
	struct taos_image image; /* owned */
	int page;                /* 0-based */
	double scale;            /* device pixels per point */
	unsigned revision;       /* document revision the image belongs to */
	int rotation;            /* view rotation, degrees clockwise */
	int tx, ty;              /* tile origin in the displayed page */
	int page_w, page_h;      /* displayed page size the tile came from */
	size_t bytes;            /* stride * height * 4, overflow-checked */
	unsigned long last_used; /* LRU tick */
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

	struct taos_slot *cache; /* dynamic array, cache_n entries */
	int cache_n, cache_cap;
	size_t cache_bytes;   /* sum of entry bytes */
	size_t cache_budget;  /* TAOS_CACHE_MAX_BYTES unless a test sets it */
	unsigned long cache_tick; /* LRU clock */
	unsigned revision;    /* bumped by reset/set_page_sizes */
	int rotation;         /* view rotation, degrees clockwise (0/90/180/270) */

	taos_view_cb on_view;
	void *view_data;
	int notified_first, notified_last; /* visible range coalescing */
	double notified_scale;
	int notified_rotation;
	/* Intra-page scroll and viewport size: with tiles, moving
	 * inside one page changes the wanted tiles even when the
	 * visible page range and scale do not change. */
	int notified_scroll_x, notified_scroll_y;
	int notified_view_w, notified_view_h;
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

/* Take ownership of img's pixels (the struct is consumed) into
 * the cache under the current revision and rotation at page and
 * scale, evicting least-recently-used entries (wanted pages last)
 * until the byte budget holds again. */
void taos_viewer_set_image(struct taos_viewer *v, struct taos_image *img,
	int page, double scale);
/* Take ownership of one tile image (the struct is consumed) into
 * the cache under (page, scale, rotation, tx, ty) for a displayed
 * page of page_w by page_h device pixels, with the same eviction
 * rules. A page that fits one tile is one tile at (0, 0). */
void taos_viewer_set_tile(struct taos_viewer *v, struct taos_image *img,
	int page, double scale, int tx, int ty, int page_w, int page_h);
bool taos_viewer_has_tile(const struct taos_viewer *v, int page,
	double scale, int tx, int ty);
/* Current document revision and cache occupancy. The revision
 * changes on every reset/set_page_sizes, so results rendered for
 * a superseded document can be recognised and discarded. */
unsigned taos_viewer_revision(const struct taos_viewer *v);
size_t taos_viewer_cache_bytes(const struct taos_viewer *v);
int taos_viewer_cache_count(const struct taos_viewer *v);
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
/* Tiles main.c should render, in priority order: tiles of the
 * visible pages intersecting the viewport, then the previous
 * page's viewport-height band nearest the viewport, then the
 * next page's top band. Fills out[0..max) when out is non-NULL
 * and always returns the full wanted count. *scale_out receives
 * the desired scale when non-NULL. */
int taos_viewer_wanted_tiles(const struct taos_viewer *v,
	struct taos_tile *out, int max, double *scale_out);

/* Navigation and zoom. Each notifies on_view when the wanted set
 * or desired scale actually changes. goto_page aligns the target
 * page top with the viewport top (and refits fit modes against
 * the target). */
void taos_viewer_goto_page(struct taos_viewer *v, int page);
void taos_viewer_set_fit_mode(struct taos_viewer *v,
	enum taos_fit_mode mode);
void taos_viewer_zoom_step(struct taos_viewer *v, int steps);
/* View rotation, degrees clockwise. set_rotation normalises to
 * 0/90/180/270 (truncating to the step below) and preserves the
 * centre page and the centre's fraction within it; rotate_step
 * turns by 90 degrees per step. Both notify on_view when the
 * rotation actually changes. Rotation is display-only: page
 * sizes stay as Poppler reports them, effective sizes swap at
 * 90/270, and it persists across documents. */
int taos_viewer_rotation(const struct taos_viewer *v);
void taos_viewer_set_rotation(struct taos_viewer *v, int degrees);
void taos_viewer_rotate_step(struct taos_viewer *v, int steps);
void taos_viewer_scroll_by(struct taos_viewer *v, int dx, int dy);
/* Record a canvas size (the draw callback does this; tests may too)
 * and notify if the wanted set or fit scale changes. */
void taos_viewer_set_view_size(struct taos_viewer *v, int w, int h);
/* Handle a canvas key code (ATOM_KEY_*). Returns true if consumed. */
bool taos_viewer_key(struct taos_viewer *v, uint32_t key, unsigned mods);

#endif
