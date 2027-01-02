/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The viewer window: path and password entries, an Open button, a
 * navigation bar, a find/go-to bar, a status line and a page canvas.
 *
 * Pages form one continuous vertical stack at a single scale, each
 * page centred horizontally (or placed by scroll_x when wider than
 * the viewport). The viewer owns the view state (stack scroll offsets,
 * fit/zoom mode and scale, derived current page, search highlights,
 * active text selection, link hit boxes, and jump history) but never
 * calls Poppler. */
#ifndef TAOS_VIEWER_H
#define TAOS_VIEWER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <atom/atom.h>
#include <tam_tui.h>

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

#define TAOS_JUMP_HIST_MAX 32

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

struct taos_page_links {
	bool loaded;
	struct taos_link *items;
	int count;
};

struct taos_jump_pos {
	int page;
	int scroll_x, scroll_y;
};

struct taos_viewer_hooks {
	void (*on_action)(const char *id, void *data);
	void (*on_select)(int page, struct taos_rect_pt selection, void *data);
	void (*on_link)(const struct taos_link *link, void *data);
	void (*on_copy)(const char *text, void *data);
	void (*on_links_needed)(int first_page, int last_page, void *data);
	void *data;
};

struct taos_viewer {
	atom_widget *path_entry;
	atom_widget *password_entry;
	atom_widget *find_bar;
	atom_widget *status;
	atom_widget *canvas;
	atom_widget *page_btn;
	atom_widget *zoom_label;

	int pages;                 /* 0 = no document yet */
	double *page_ws, *page_hs; /* per-page points, owned arrays */
	double *page_top_pt;       /* stack top per page, points */
	char *current_page_label;  /* optional /PageLabels label for v->page */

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

	/* Document permissions and search state. */
	bool copy_allowed;
	bool doc_has_text;
	bool search_active;
	char *search_query;
	struct taos_find_match *matches;
	int match_n;
	struct taos_rect_pt *match_rects;
	int match_rect_n;
	int current_match; /* -1 when none */

	/* Text selection state (canonical top-down points on sel_page). */
	bool has_selection;
	int sel_page;
	struct taos_rect_pt sel_anchor; /* (x1, y1) start -> (x2, y2) end */
	struct taos_rect_pt *sel_rects;
	int sel_rect_n;
	char *sel_text;
	bool sel_page_has_text;

	/* Pointer drag vs. link click tracking on canvas. */
	bool pointer_down;
	bool pointer_dragged;
	int press_x, press_y;
	int hover_link_page;
	int hover_link_idx;

	/* Per-page cached links (indexed 0..pages-1). */
	struct taos_page_links *page_links;
	int page_links_n;

	/* Jump back history stack for links and Go-to-page jumps. */
	struct taos_jump_pos jump_hist[TAOS_JUMP_HIST_MAX];
	int jump_hist_n;

	/* Keybindings, find bar model, hints and hooks. */
	tam_tui_actions_t *actions;
	bool owns_actions;
	tam_tui_press_t press;
	struct atom_find_bar_model find_model;
	char hints[256];
	struct taos_viewer_hooks hooks;

	taos_view_cb on_view;
	void *view_data;
	int notified_first, notified_last; /* visible range coalescing */
	double notified_scale;
	int notified_rotation;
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

/* Attach an action table (borrowed; caller frees) and optional find-bar
 * model / viewer hooks. */
void taos_viewer_set_actions(struct taos_viewer *v,
	tam_tui_actions_t *actions);
void taos_viewer_set_find_bar(struct taos_viewer *v,
	const struct atom_find_bar_model *model);
void taos_viewer_set_hooks(struct taos_viewer *v,
	const struct taos_viewer_hooks *hooks);
void taos_viewer_set_hints(struct taos_viewer *v, const char *hints);

/* Take ownership of img's pixels (the struct is consumed) into
 * the cache under the current revision and rotation at page and
 * scale, evicting least-recently-used entries (wanted pages last)
 * until the byte budget holds again. */
void taos_viewer_set_image(struct taos_viewer *v, struct taos_image *img,
	int page, double scale);
void taos_viewer_set_tile(struct taos_viewer *v, struct taos_image *img,
	int page, double scale, int tx, int ty, int page_w, int page_h);
bool taos_viewer_has_tile(const struct taos_viewer *v, int page,
	double scale, int tx, int ty);

unsigned taos_viewer_revision(const struct taos_viewer *v);
size_t taos_viewer_cache_bytes(const struct taos_viewer *v);
int taos_viewer_cache_count(const struct taos_viewer *v);
bool taos_viewer_has_page(const struct taos_viewer *v, int page,
	double scale);
void taos_viewer_set_status(struct taos_viewer *v, const char *text);
void taos_viewer_set_path(struct taos_viewer *v, const char *text);
const char *taos_viewer_path(const struct taos_viewer *v);
const char *taos_viewer_password(const struct taos_viewer *v);

void taos_viewer_reset_view(struct taos_viewer *v);
void taos_viewer_set_page_sizes(struct taos_viewer *v, int pages,
	const double *widths_pt, const double *heights_pt);
void taos_viewer_set_permissions(struct taos_viewer *v, bool copy_allowed);
void taos_viewer_set_page_label(struct taos_viewer *v, int page,
	const char *label);
int taos_viewer_page(const struct taos_viewer *v);
double taos_viewer_desired_scale(const struct taos_viewer *v);
int taos_viewer_wanted_pages(const struct taos_viewer *v, int *out,
	int max, double *scale_out);
int taos_viewer_wanted_tiles(const struct taos_viewer *v,
	struct taos_tile *out, int max, double *scale_out);

/* Centralized coordinate transforms between canonical top-down displayed
 * page points (0..pw, 0..ph) and canvas-local device pixels (0..view_w,
 * 0..view_h). */
bool taos_viewer_pt_to_canvas(const struct taos_viewer *v, int page,
	double px, double py, double *cx_out, double *cy_out);
bool taos_viewer_rect_to_canvas(const struct taos_viewer *v, int page,
	struct taos_rect_pt rect_pt, struct atom_rect *out);
bool taos_viewer_canvas_to_pt(const struct taos_viewer *v, int cx, int cy,
	int lock_page, int *page_out, double *px_out, double *py_out);

/* Navigation, zoom and rotation. */
void taos_viewer_goto_page(struct taos_viewer *v, int page);
void taos_viewer_goto_page_recorded(struct taos_viewer *v, int page,
	double dest_y_pt);
bool taos_viewer_jump_back(struct taos_viewer *v);
void taos_viewer_scroll_to_rect(struct taos_viewer *v, int page,
	struct taos_rect_pt rect_pt);
void taos_viewer_set_fit_mode(struct taos_viewer *v,
	enum taos_fit_mode mode);
void taos_viewer_zoom_step(struct taos_viewer *v, int steps);
int taos_viewer_rotation(const struct taos_viewer *v);
void taos_viewer_set_rotation(struct taos_viewer *v, int degrees);
void taos_viewer_rotate_step(struct taos_viewer *v, int steps);
void taos_viewer_scroll_by(struct taos_viewer *v, int dx, int dy);
void taos_viewer_set_view_size(struct taos_viewer *v, int w, int h);

/* Search results and match stepping (takes ownership of matches/rects). */
void taos_viewer_set_search_results(struct taos_viewer *v, const char *query,
	bool doc_has_text, struct taos_find_match *matches, int match_n,
	struct taos_rect_pt *rects, int rect_n);
bool taos_viewer_step_match(struct taos_viewer *v, int dir);
void taos_viewer_clear_search(struct taos_viewer *v);

/* Selection & clipboard copy (set_selection takes ownership of rects/text). */
void taos_viewer_set_selection(struct taos_viewer *v, int page,
	struct taos_rect_pt anchor, bool page_has_text,
	struct taos_rect_pt *rects, int rect_n, char *text);
void taos_viewer_clear_selection(struct taos_viewer *v);
bool taos_viewer_copy_selection(struct taos_viewer *v);

/* Per-page links (takes ownership of links). */
void taos_viewer_set_page_links(struct taos_viewer *v, int page,
	struct taos_link *links, int count);
bool taos_viewer_has_page_links(const struct taos_viewer *v, int page);
const struct taos_link *taos_viewer_link_at(const struct taos_viewer *v,
	int cx, int cy, int *page_out, int *index_out);

/* Handle a canvas key code (ATOM_KEY_*). Returns true if consumed. */
bool taos_viewer_key_cp(struct taos_viewer *v, uint32_t key, unsigned mods,
	uint32_t cp);
bool taos_viewer_key(struct taos_viewer *v, uint32_t key, unsigned mods);

#endif
