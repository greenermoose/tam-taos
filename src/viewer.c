/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Viewer widgets, view state, and the page canvas draw/input
 * callbacks. Pages are one continuous vertical stack at a single
 * scale; the viewer tracks the stack scroll offset and derives the
 * current page from the viewport centre. It never renders pages
 * itself: when the wanted pages or desired scale change it invokes
 * on_view (main.c) and publishes returned images into the cache. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "viewer.h"

/* Zoom limits in device pixels per point (1.0 = 72 dpi). Whole
 * document renders refuse images over 64 megapixels; oversized
 * pages render in bounded tiles instead (0.1.6). */
#define TAOS_MIN_SCALE 0.05
#define TAOS_MAX_SCALE 16.0
#define TAOS_ZOOM_FACTOR 1.25
/* Nominal canvas for fit before the first draw records a real one. */
#define TAOS_NOMINAL_W 1000.0
#define TAOS_NOMINAL_H 680.0
/* Logical gap between stacked pages, in points (scales with zoom). */
#define TAOS_PAGE_GAP_PT 12.0
#define TAOS_PENDING_RGB ATOM_RGB(0x80, 0x80, 0x80)

static double clamp_scale(double s)
{
	if (!(s >= TAOS_MIN_SCALE))
		return TAOS_MIN_SCALE;
	return s > TAOS_MAX_SCALE ? TAOS_MAX_SCALE : s;
}

static bool scale_differs(double a, double b)
{
	if (a <= 0 || b <= 0)
		return a != b;
	double d = a > b ? a - b : b - a;
	return d > 0.001 * (a > b ? a : b);
}

static int clamp_page(const struct taos_viewer *v, int page)
{
	if (v->pages <= 0 || page < 0)
		return 0;
	return page > v->pages - 1 ? v->pages - 1 : page;
}

/* Effective (displayed) page size in points: the reported size
 * swapped at view rotations 90/270. Page sizes are stored as
 * Poppler displays them (its /Rotate folded in); view rotation
 * turns on top of that. */
static double eff_w(const struct taos_viewer *v, int page)
{
	if (v->rotation == 90 || v->rotation == 270)
		return v->page_hs[page];
	return v->page_ws[page];
}

static double eff_h(const struct taos_viewer *v, int page)
{
	if (v->rotation == 90 || v->rotation == 270)
		return v->page_ws[page];
	return v->page_hs[page];
}

static int page_dev_w(const struct taos_viewer *v, int page, double scale)
{
	return (int)ceil(eff_w(v, page) * scale);
}

static int page_dev_h(const struct taos_viewer *v, int page, double scale)
{
	return (int)ceil(eff_h(v, page) * scale);
}

/* Rebuild the stack tops from the effective heights. */
static void rebuild_tops(struct taos_viewer *v)
{
	if (v->page_top_pt == NULL)
		return;
	double top = 0;
	for (int i = 0; i < v->pages; i++) {
		v->page_top_pt[i] = top;
		top += eff_h(v, i) + TAOS_PAGE_GAP_PT;
	}
}

static int page_dev_top(const struct taos_viewer *v, int page, double scale)
{
	return (int)llround(v->page_top_pt[page] * scale);
}

static int stack_dev_h(const struct taos_viewer *v, double scale)
{
	int last = v->pages - 1;
	if (last < 0)
		return 0;
	return page_dev_top(v, last, scale) + page_dev_h(v, last, scale);
}

static void clamp_scroll(struct taos_viewer *v, double scale)
{
	if (scale > 0 && v->pages > 0) {
		int max_y = stack_dev_h(v, scale) - v->view_h;
		if (max_y < 0)
			max_y = 0;
		if (v->scroll_y > max_y)
			v->scroll_y = max_y;
	}
	if (v->scroll_y < 0)
		v->scroll_y = 0;
	if (scale > 0 && v->pages > 0 && v->view_w > 0) {
		int widest = 0;
		for (int i = 0; i < v->pages; i++) {
			int w = page_dev_w(v, i, scale);
			if (w > widest)
				widest = w;
		}
		int max_x = widest - v->view_w;
		if (max_x < 0)
			max_x = 0;
		if (v->scroll_x > max_x)
			v->scroll_x = max_x;
	}
	if (v->scroll_x < 0)
		v->scroll_x = 0;
}

static bool page_intersects(const struct taos_viewer *v, int page,
	double scale)
{
	int top = page_dev_top(v, page, scale);
	int bottom = top + page_dev_h(v, page, scale);
	if (v->view_h <= 0) {
		int centre = v->scroll_y;
		return centre >= top && centre < bottom;
	}
	return top < v->scroll_y + v->view_h && bottom > v->scroll_y;
}

/* First and last page intersecting the viewport at scale, or -1. */
static void visible_range(const struct taos_viewer *v, double scale,
	int *first, int *last)
{
	*first = *last = -1;
	if (v->pages <= 0 || !(scale > 0))
		return;
	for (int i = 0; i < v->pages; i++) {
		if (!page_intersects(v, i, scale))
			continue;
		if (*first < 0)
			*first = i;
		*last = i;
	}
}

/* The current page is the one containing the viewport centre in
 * stack coordinates; a centre in a gap belongs to the next page. */
static void update_current_page(struct taos_viewer *v, double scale)
{
	if (v->pages <= 0 || !(scale > 0))
		return;
	double centre_pt = (v->scroll_y + v->view_h / 2.0) / scale;
	for (int i = 0; i < v->pages; i++) {
		double top = v->page_top_pt[i];
		if (centre_pt < top) {
			v->page = i;
			return;
		}
		if (centre_pt < top + eff_h(v, i)) {
			v->page = i;
			return;
		}
	}
	v->page = v->pages - 1;
}

/* Pixel bytes of an image (ARGB32 words), or SIZE_MAX if the
 * product would overflow; such an entry is kept only alone. */
static size_t image_bytes(const struct taos_image *img)
{
	if (img == NULL || img->px == NULL || img->stride <= 0 || img->h <= 0)
		return 0;
	size_t stride = (size_t)img->stride;
	size_t h = (size_t)img->h;
	if (stride > SIZE_MAX / h / sizeof(uint32_t))
		return SIZE_MAX;
	return stride * h * sizeof(uint32_t);
}

static void touch_slot(const struct taos_viewer *v, struct taos_slot *s)
{
	struct taos_viewer *m = (struct taos_viewer *)v;
	s->last_used = ++m->cache_tick;
}

/* Cache lookup by the full key: revision, page, scale, rotation,
 * tile origin. A hit counts as use for LRU eviction. */
static struct taos_slot *find_tile_slot(const struct taos_viewer *v,
	int page, double scale, int tx, int ty)
{
	for (int i = 0; i < v->cache_n; i++) {
		struct taos_slot *s = &v->cache[i];
		if (s->page == page && s->image.px != NULL &&
			s->revision == v->revision &&
			s->rotation == v->rotation &&
			s->tx == tx && s->ty == ty &&
			!scale_differs(s->scale, scale)) {
			touch_slot(v, s);
			return s;
		}
	}
	return NULL;
}

/* The whole-page entry, if any: the tile at (0, 0) holding the
 * entire displayed page (page_w/page_h are the image's own size
 * for entries published whole). A partial tile at (0, 0) of a
 * larger page does not count as the page. */
static struct taos_slot *find_slot(const struct taos_viewer *v, int page,
	double scale)
{
	struct taos_slot *s = find_tile_slot(v, page, scale, 0, 0);
	if (s == NULL)
		return NULL;
	if (s->image.w != s->page_w || s->image.h != s->page_h)
		return NULL;
	return s;
}

static void clear_cache(struct taos_viewer *v)
{
	for (int i = 0; i < v->cache_n; i++)
		taos_image_free(&v->cache[i].image);
	v->cache_n = 0;
	v->cache_bytes = 0;
}

static void bump_revision(struct taos_viewer *v)
{
	if (++v->revision == 0)
		v->revision = 1;
}

/* Horizontal page-coordinate range the viewport shows of a
 * page pw wide: the whole page when it fits, else the clamped
 * scroll window. */
static void visible_x_range(const struct taos_viewer *v, int pw,
	int *x0, int *x1)
{
	if (v->view_w <= 0 || pw <= v->view_w) {
		*x0 = 0;
		*x1 = pw;
		return;
	}
	int sx = v->scroll_x;
	if (sx < 0)
		sx = 0;
	if (sx > pw - v->view_w)
		sx = pw - v->view_w;
	*x0 = sx;
	*x1 = sx + v->view_w;
}

/* Is this tile in the wanted set at the desired scale: its page
 * is visible (tile intersects the viewport) or a neighbour (tile
 * in the band nearest the viewport). Wanted entries are evicted
 * only as a last resort. Before the first draw records a
 * viewport, page granularity alone decides. */
static bool tile_is_wanted(const struct taos_viewer *v,
	const struct taos_slot *s)
{
	if (v->pages <= 0 || s->page < 0 || s->page >= v->pages)
		return false;
	double scale = taos_viewer_desired_scale(v);
	if (!(scale > 0))
		return false;
	int first, last;
	visible_range(v, scale, &first, &last);
	if (first < 0)
		return false;
	bool visible = s->page >= first && s->page <= last;
	bool neighbour = s->page == first - 1 || s->page == last + 1;
	if (!visible && !neighbour)
		return false;
	if (v->view_w <= 0 || v->view_h <= 0)
		return true;
	int pw = page_dev_w(v, s->page, scale);
	int ph = page_dev_h(v, s->page, scale);
	int vx0, vx1;
	visible_x_range(v, pw, &vx0, &vx1);
	int tw = s->image.w > 0 ? s->image.w : TAOS_TILE_PX;
	int th = s->image.h > 0 ? s->image.h : TAOS_TILE_PX;
	if (s->tx + tw <= vx0 || s->tx >= vx1)
		return false;
	int top = page_dev_top(v, s->page, scale);
	int ty0, ty1; /* tile y-range in page coordinates */
	if (visible) {
		ty0 = v->scroll_y - top;
		ty1 = ty0 + v->view_h;
	} else if (s->page == last + 1) {
		ty0 = 0;
		ty1 = v->view_h;
	} else {
		ty0 = ph - v->view_h;
		ty1 = ph;
	}
	return s->ty + th > ty0 && s->ty < ty1;
}

static void cache_remove(struct taos_viewer *v, int idx)
{
	v->cache_bytes -= v->cache[idx].bytes;
	taos_image_free(&v->cache[idx].image);
	if (idx + 1 < v->cache_n)
		memmove(&v->cache[idx], &v->cache[idx + 1],
			(size_t)(v->cache_n - idx - 1) * sizeof(*v->cache));
	v->cache_n--;
}

/* Evict until within budget. The just-installed entry (page,
 * scale, tile) is never the victim while another entry exists,
 * so one oversized image ends up retained alone. Unwanted
 * entries go before wanted ones; within a class the LRU entry
 * goes first. */
static void enforce_budget(struct taos_viewer *v, int page, double scale,
	int tx, int ty)
{
	while (v->cache_bytes > v->cache_budget && v->cache_n > 1) {
		int victim = -1;
		unsigned long oldest = 0;
		for (int pass = 0; pass < 2 && victim < 0; pass++) {
			for (int i = 0; i < v->cache_n; i++) {
				struct taos_slot *s = &v->cache[i];
				if (s->page == page && s->tx == tx &&
					s->ty == ty &&
					!scale_differs(s->scale, scale))
					continue;
				if (pass == 0 && tile_is_wanted(v, s))
					continue;
				if (victim < 0 || s->last_used < oldest) {
					victim = i;
					oldest = s->last_used;
				}
			}
		}
		if (victim < 0)
			break;
		cache_remove(v, victim);
	}
}

static void sync_labels(struct taos_viewer *v)
{
	if (v->page_label != NULL) {
		char buf[64];
		if (v->pages > 0)
			snprintf(buf, sizeof(buf), "Page %d of %d", v->page + 1,
				v->pages);
		else
			snprintf(buf, sizeof(buf), "No document");
		atom_label_text_set(v->page_label, buf);
	}
	if (v->zoom_label != NULL) {
		char buf[64];
		double s = taos_viewer_desired_scale(v);
		if (s > 0 && v->rotation != 0)
			snprintf(buf, sizeof(buf), "%d%%, %d°",
				(int)(s * 100.0 + 0.5), v->rotation);
		else if (s > 0)
			snprintf(buf, sizeof(buf), "%d%%", (int)(s * 100.0 + 0.5));
		else
			snprintf(buf, sizeof(buf), "--%%");
		atom_label_text_set(v->zoom_label, buf);
	}
}

/* Ask main.c for renders when the visible range or scale changes.
 * Cached entries at other scales are kept (zooming back is a hit);
 * the draw path matches the desired scale exactly, so stale-scale
 * pixels can never be drawn. A desired scale of 0 (sizes unknown)
 * never notifies; set_page_sizes plus the next event does. */
static void notify_view(struct taos_viewer *v)
{
	if (v->pages <= 0)
		return;
	double s = taos_viewer_desired_scale(v);
	if (s <= 0)
		return;
	int first, last;
	visible_range(v, s, &first, &last);
	if (v->notified_valid && v->notified_first == first &&
		v->notified_last == last &&
		v->notified_rotation == v->rotation &&
		v->notified_scroll_x == v->scroll_x &&
		v->notified_scroll_y == v->scroll_y &&
		v->notified_view_w == v->view_w &&
		v->notified_view_h == v->view_h &&
		!scale_differs(s, v->notified_scale))
		return;
	v->notified_valid = true;
	v->notified_first = first;
	v->notified_last = last;
	v->notified_scale = s;
	v->notified_rotation = v->rotation;
	v->notified_scroll_x = v->scroll_x;
	v->notified_scroll_y = v->scroll_y;
	v->notified_view_w = v->view_w;
	v->notified_view_h = v->view_h;
	sync_labels(v);
	if (v->on_view != NULL)
		v->on_view(v->view_data);
}

static void redraw(struct taos_viewer *v)
{
	if (v->canvas != NULL)
		atom_canvas_redraw(v->canvas);
}

static void blit_image(struct atom_surface *s, const struct taos_image *img,
	int ix, int iy, int cx0, int cy0, int cx1, int cy1)
{
	for (int y = 0; y < img->h; y++) {
		int dy = iy + y;
		if (dy < cy0 || dy >= cy1)
			continue;
		int dx0 = ix > cx0 ? ix : cx0;
		int dend = ix + img->w < cx1 ? ix + img->w : cx1;
		int n = dend - dx0;
		if (n <= 0)
			continue;
		int x0 = dx0 - ix;
		memcpy(s->px + (size_t)dy * (size_t)s->stride + (size_t)dx0,
			img->px + (size_t)y * (size_t)img->stride + (size_t)x0,
			(size_t)n * sizeof(uint32_t));
	}
}

static void draw_canvas(atom_widget *canvas, struct atom_surface *s,
	struct atom_rect area, void *data)
{
	(void)canvas;
	struct taos_viewer *v = data;
	/* Record the live canvas size first: in a fit mode this is
	 * what makes a resize want a new scale. notify_view coalesces
	 * repeats, and a re-render at the notified scale settles it. */
	taos_viewer_set_view_size(v, area.w, area.h);
	/* Backdrop first. Page pixels are opaque (white-filled by the
	 * document module), so a plain copy is correct. */
	atom_draw_fill(s, area, ATOM_RGB(0x2b, 0x2b, 0x2b));
	/* Clip to the canvas and to the surface itself: the compositor
	 * may give a shorter or narrower configure than the canvas geom,
	 * and writing past s->h would fault. */
	int vx0 = area.x > 0 ? area.x : 0;
	int vy0 = area.y > 0 ? area.y : 0;
	int vx1 = area.x + area.w < s->w ? area.x + area.w : s->w;
	int vy1 = area.y + area.h < s->h ? area.y + area.h : s->h;
	if (vx1 <= vx0 || vy1 <= vy0)
		return;

	if (v->pages <= 0) {
		/* Pre-document fallback: any page-0 entry, centred. */
		struct taos_slot *slot = NULL;
		for (int i = 0; i < v->cache_n; i++)
			if (v->cache[i].page == 0 &&
				v->cache[i].image.px != NULL) {
				slot = &v->cache[i];
				break;
			}
		if (slot == NULL)
			return;
		const struct taos_image *img = &slot->image;
		int max_x = img->w > area.w ? img->w - area.w : 0;
		int max_y = img->h > area.h ? img->h - area.h : 0;
		if (v->scroll_x > max_x)
			v->scroll_x = max_x;
		if (v->scroll_y > max_y)
			v->scroll_y = max_y;
		if (v->scroll_x < 0)
			v->scroll_x = 0;
		if (v->scroll_y < 0)
			v->scroll_y = 0;
		int ox = img->w <= area.w ? area.x + (area.w - img->w) / 2
					  : area.x - v->scroll_x;
		int oy = img->h <= area.h ? area.y + (area.h - img->h) / 2
					  : area.y - v->scroll_y;
		blit_image(s, img, ox, oy, vx0, vy0, vx1, vy1);
		return;
	}

	double scale = taos_viewer_desired_scale(v);
	if (scale <= 0)
		return;
	clamp_scroll(v, scale);
	int before_page = v->page;
	update_current_page(v, scale);
	if (v->page != before_page)
		sync_labels(v);

	for (int i = 0; i < v->pages; i++) {
		int pw = page_dev_w(v, i, scale);
		int ph = page_dev_h(v, i, scale);
		/* A page that fits is centred; an oversized page
		 * is placed by scroll_x alone. Centring an
		 * oversized page first would shift it left by half
		 * the excess, putting its leftmost strip off-canvas
		 * at scroll_x 0 where no scroll can reach it. */
		int px;
		if (pw > area.w) {
			int sx = v->scroll_x > pw - area.w ? pw - area.w
							  : v->scroll_x;
			if (sx < 0)
				sx = 0;
			px = area.x - sx;
		} else {
			px = area.x + (area.w - pw) / 2;
		}
		int py = area.y + page_dev_top(v, i, scale) - v->scroll_y;
		int cx0 = px > vx0 ? px : vx0;
		int cy0 = py > vy0 ? py : vy0;
		int cx1 = px + pw < vx1 ? px + pw : vx1;
		int cy1 = py + ph < vy1 ? py + ph : vy1;
		if (cx1 <= cx0 || cy1 <= cy0)
			continue;
		struct taos_slot *whole = find_slot(v, i, scale);
		struct taos_slot *t00 = find_tile_slot(v, i, scale, 0, 0);
		/* Worker tiles carry the displayed page size; a
		 * whole entry of exactly pw by ph draws as before.
		 * Anything else with a (0,0) tile from the worker
		 * draws tile by tile. A whole entry not from the
		 * worker (the screenshot path, test fixtures) keeps
		 * the centred legacy placement. */
		bool worker_tiles = t00 != NULL && t00->page_w == pw &&
			t00->page_h == ph &&
			!(whole != NULL && whole->image.w == pw &&
				whole->image.h == ph);
		if (!worker_tiles && whole != NULL) {
			const struct taos_image *img = &whole->image;
			int ix = px + (pw - img->w) / 2;
			int iy = py + (ph - img->h) / 2;
			blit_image(s, img, ix, iy, cx0, cy0, cx1, cy1);
			continue;
		}
		for (int ty = (cy0 - py) / TAOS_TILE_PX * TAOS_TILE_PX;
			ty < cy1 - py; ty += TAOS_TILE_PX) {
			int th = ph - ty < TAOS_TILE_PX ? ph - ty
							: TAOS_TILE_PX;
			int tile_y0 = py + ty > cy0 ? py + ty : cy0;
			int tile_y1 = py + ty + th < cy1
				? py + ty + th
				: cy1;
			for (int tx = (cx0 - px) / TAOS_TILE_PX *
					TAOS_TILE_PX;
				tx < cx1 - px; tx += TAOS_TILE_PX) {
				int tw = pw - tx < TAOS_TILE_PX
					? pw - tx
					: TAOS_TILE_PX;
				int tile_x0 = px + tx > cx0
					? px + tx
					: cx0;
				int tile_x1 = px + tx + tw < cx1
					? px + tx + tw
					: cx1;
				struct taos_slot *slot = find_tile_slot(
					v, i, scale, tx, ty);
				if (slot == NULL) {
					/* Pending tile: blank, never stale. */
					struct atom_rect r = { tile_x0,
						tile_y0, tile_x1 - tile_x0,
						tile_y1 - tile_y0 };
					atom_draw_fill(s, r,
						TAOS_PENDING_RGB);
					continue;
				}
				blit_image(s, &slot->image, px + tx,
					py + ty, tile_x0, tile_y0, tile_x1,
					tile_y1);
			}
		}
	}
}

static bool canvas_input(atom_widget *canvas,
	const struct atom_canvas_input *in, void *data)
{
	(void)canvas;
	struct taos_viewer *v = data;
	switch (in->type) {
	case ATOM_CANVAS_SCROLL:
		if (in->axis == ATOM_VERTICAL)
			taos_viewer_scroll_by(v, 0, (int)in->delta);
		else
			taos_viewer_scroll_by(v, (int)in->delta, 0);
		return true;
	case ATOM_CANVAS_KEY:
		return taos_viewer_key(v, in->key, in->mods);
	default:
		return false;
	}
}

/* ---- button callbacks (data is the viewer) ----------------------- */

static void prev_clicked(atom_widget *w, void *data)
{
	(void)w;
	taos_viewer_goto_page(data, ((struct taos_viewer *)data)->page - 1);
}

static void next_clicked(atom_widget *w, void *data)
{
	(void)w;
	taos_viewer_goto_page(data, ((struct taos_viewer *)data)->page + 1);
}

static void fit_page_clicked(atom_widget *w, void *data)
{
	(void)w;
	taos_viewer_set_fit_mode(data, TAOS_FIT_PAGE);
}

static void fit_width_clicked(atom_widget *w, void *data)
{
	(void)w;
	taos_viewer_set_fit_mode(data, TAOS_FIT_WIDTH);
}

static void zoom_in_clicked(atom_widget *w, void *data)
{
	(void)w;
	taos_viewer_zoom_step(data, 1);
}

static void zoom_out_clicked(atom_widget *w, void *data)
{
	(void)w;
	taos_viewer_zoom_step(data, -1);
}

static void rotate_clicked(atom_widget *w, void *data)
{
	(void)w;
	taos_viewer_rotate_step(data, 1);
}

void taos_viewer_build(struct taos_viewer *v, atom_widget *win,
	const char *initial_path, atom_cb on_open, void *data,
	taos_view_cb on_view, void *view_data)
{
	memset(v, 0, sizeof(*v));
	v->cache_budget = TAOS_CACHE_MAX_BYTES;
	v->mode = TAOS_FIT_PAGE;
	v->zoom_scale = 1.0;
	v->on_view = on_view;
	v->view_data = view_data;
	atom_widget *box = atom_box_add(win, ATOM_VERTICAL);
	/* The top box must expand into the window, or it (and the
	 * canvas inside it) stays at natural height: a canvas's
	 * measure is zero, so without this the canvas collapses to
	 * its atom_min_size and live fitting has nothing to fit to. */
	atom_expand(box, 1, 1);

	atom_widget *bar = atom_box_add(box, ATOM_HORIZONTAL);
	v->path_entry = atom_entry_add(bar);
	atom_entry_placeholder_set(v->path_entry, "PDF path");
	atom_expand(v->path_entry, 1, 0);
	if (initial_path != NULL)
		atom_entry_text_set(v->path_entry, initial_path);
	v->password_entry = atom_entry_add(bar);
	atom_entry_placeholder_set(v->password_entry, "Password (if any)");
	atom_entry_secret_set(v->password_entry, true);
	atom_widget *open = atom_button_add(bar, "Open");
	if (on_open != NULL) {
		atom_on(open, ATOM_CLICKED, on_open, data);
		atom_on(v->path_entry, ATOM_ACTIVATED, on_open, data);
		atom_on(v->password_entry, ATOM_ACTIVATED, on_open, data);
	}

	atom_widget *nav = atom_box_add(box, ATOM_HORIZONTAL);
	atom_widget *prev = atom_button_add(nav, "Prev");
	atom_on(prev, ATOM_CLICKED, prev_clicked, v);
	v->page_label = atom_label_add(nav, "No document");
	atom_widget *next = atom_button_add(nav, "Next");
	atom_on(next, ATOM_CLICKED, next_clicked, v);
	atom_widget *fit_page = atom_button_add(nav, "Fit page");
	atom_on(fit_page, ATOM_CLICKED, fit_page_clicked, v);
	atom_widget *fit_width = atom_button_add(nav, "Fit width");
	atom_on(fit_width, ATOM_CLICKED, fit_width_clicked, v);
	atom_widget *zout = atom_button_add(nav, "Zoom -");
	atom_on(zout, ATOM_CLICKED, zoom_out_clicked, v);
	v->zoom_label = atom_label_add(nav, "--%");
	atom_widget *zin = atom_button_add(nav, "Zoom +");
	atom_on(zin, ATOM_CLICKED, zoom_in_clicked, v);
	atom_widget *rotate = atom_button_add(nav, "Rotate");
	atom_on(rotate, ATOM_CLICKED, rotate_clicked, v);

	v->status = atom_label_add(box, "Open a PDF to begin.");
	v->canvas = atom_canvas_add(box, draw_canvas, v);
	atom_expand(v->canvas, 1, 1);
	/* A floor, not the size: the canvas fills the window above
	 * this minimum (see the expand note at the top box). */
	atom_min_size(v->canvas, 320, 200);
	atom_canvas_input_set(v->canvas, canvas_input, v);
	sync_labels(v);
}

void taos_viewer_free(struct taos_viewer *v)
{
	if (v == NULL)
		return;
	clear_cache(v);
	free(v->cache);
	free(v->page_ws);
	free(v->page_hs);
	free(v->page_top_pt);
	memset(v, 0, sizeof(*v));
}

static void set_tile_internal(struct taos_viewer *v, struct taos_image *img,
	int page, double scale, int tx, int ty, int page_w, int page_h)
{
	if (v == NULL || img == NULL)
		return;
	if (img->px == NULL) {
		memset(img, 0, sizeof(*img));
		return;
	}
	size_t bytes = image_bytes(img);
	struct taos_slot *slot = find_tile_slot(v, page, scale, tx, ty);
	if (slot != NULL) {
		/* Same key: replace the pixels, keep the accounting. */
		v->cache_bytes -= slot->bytes;
		taos_image_free(&slot->image);
		slot->image = *img;
		memset(img, 0, sizeof(*img));
		slot->page_w = page_w;
		slot->page_h = page_h;
		slot->bytes = bytes;
		v->cache_bytes += bytes;
	} else {
		if (v->cache_n == v->cache_cap) {
			int cap = v->cache_cap > 0 ? v->cache_cap * 2 : 8;
			struct taos_slot *items = realloc(v->cache,
				(size_t)cap * sizeof(*items));
			if (items == NULL) {
				taos_image_free(img);
				return;
			}
			v->cache = items;
			v->cache_cap = cap;
		}
		slot = &v->cache[v->cache_n++];
		memset(slot, 0, sizeof(*slot));
		slot->image = *img;
		memset(img, 0, sizeof(*img));
		slot->page = page;
		slot->scale = scale;
		slot->revision = v->revision;
		slot->rotation = v->rotation;
		slot->tx = tx;
		slot->ty = ty;
		slot->page_w = page_w;
		slot->page_h = page_h;
		slot->bytes = bytes;
		v->cache_bytes += bytes;
	}
	touch_slot(v, slot);
	if (v->cache_budget == 0)
		v->cache_budget = TAOS_CACHE_MAX_BYTES;
	enforce_budget(v, page, scale, tx, ty);
	sync_labels(v);
	redraw(v);
}

void taos_viewer_set_image(struct taos_viewer *v, struct taos_image *img,
	int page, double scale)
{
	/* A whole published image is the (0, 0) tile of a page
	 * its own size. */
	set_tile_internal(v, img, page, scale, 0, 0,
		img != NULL ? img->w : 0, img != NULL ? img->h : 0);
}

void taos_viewer_set_tile(struct taos_viewer *v, struct taos_image *img,
	int page, double scale, int tx, int ty, int page_w, int page_h)
{
	set_tile_internal(v, img, page, scale, tx, ty, page_w, page_h);
}

bool taos_viewer_has_tile(const struct taos_viewer *v, int page,
	double scale, int tx, int ty)
{
	if (v == NULL)
		return false;
	return find_tile_slot(v, page, scale, tx, ty) != NULL;
}

unsigned taos_viewer_revision(const struct taos_viewer *v)
{
	return v != NULL ? v->revision : 0;
}

size_t taos_viewer_cache_bytes(const struct taos_viewer *v)
{
	return v != NULL ? v->cache_bytes : 0;
}

int taos_viewer_cache_count(const struct taos_viewer *v)
{
	return v != NULL ? v->cache_n : 0;
}

bool taos_viewer_has_page(const struct taos_viewer *v, int page,
	double scale)
{
	if (v == NULL)
		return false;
	return find_slot(v, page, scale) != NULL;
}

void taos_viewer_set_status(struct taos_viewer *v, const char *text)
{
	if (v != NULL && v->status != NULL)
		atom_label_text_set(v->status, text != NULL ? text : "");
}

void taos_viewer_set_path(struct taos_viewer *v, const char *text)
{
	if (v != NULL && v->path_entry != NULL && text != NULL)
		atom_entry_text_set(v->path_entry, text);
}

const char *taos_viewer_path(const struct taos_viewer *v)
{
	return v != NULL ? atom_entry_text_get(v->path_entry) : NULL;
}

const char *taos_viewer_password(const struct taos_viewer *v)
{
	return v != NULL ? atom_entry_text_get(v->password_entry) : NULL;
}

void taos_viewer_reset_view(struct taos_viewer *v)
{
	if (v == NULL)
		return;
	clear_cache(v);
	bump_revision(v);
	free(v->page_ws);
	free(v->page_hs);
	free(v->page_top_pt);
	v->page_ws = v->page_hs = v->page_top_pt = NULL;
	v->pages = 0;
	v->page = 0;
	v->fit_ref = 0;
	v->mode = TAOS_FIT_PAGE;
	v->scroll_x = v->scroll_y = 0;
	v->notified_valid = false;
	v->notified_first = v->notified_last = -1;
	v->notified_scale = 0;
	sync_labels(v);
}

void taos_viewer_set_page_sizes(struct taos_viewer *v, int pages,
	const double *widths_pt, const double *heights_pt)
{
	if (v == NULL)
		return;
	clear_cache(v);
	bump_revision(v);
	free(v->page_ws);
	free(v->page_hs);
	free(v->page_top_pt);
	v->page_ws = v->page_hs = v->page_top_pt = NULL;
	v->pages = 0;
	v->page = 0;
	v->fit_ref = 0;
	v->scroll_x = v->scroll_y = 0;
	v->notified_valid = false;
	v->notified_first = v->notified_last = -1;
	v->notified_scale = 0;
	if (pages > 0 && widths_pt != NULL && heights_pt != NULL) {
		bool ok = true;
		for (int i = 0; i < pages; i++)
			if (!(widths_pt[i] > 0) || !(heights_pt[i] > 0))
				ok = false;
		if (ok) {
			v->page_ws = malloc((size_t)pages * sizeof(double));
			v->page_hs = malloc((size_t)pages * sizeof(double));
			v->page_top_pt = malloc((size_t)pages * sizeof(double));
			if (v->page_ws != NULL && v->page_hs != NULL &&
				v->page_top_pt != NULL) {
				for (int i = 0; i < pages; i++) {
					v->page_ws[i] = widths_pt[i];
					v->page_hs[i] = heights_pt[i];
				}
				v->pages = pages;
				rebuild_tops(v);
			} else {
				free(v->page_ws);
				free(v->page_hs);
				free(v->page_top_pt);
				v->page_ws = v->page_hs = v->page_top_pt = NULL;
			}
		}
	}
	/* A successfully opened document takes canvas keyboard
	 * focus, so canvas keys work at once: tam-atom focus moves
	 * only by keyboard (a click does not focus the canvas),
	 * and focus would otherwise sit on the last-used entry or
	 * button, where canvas keys do nothing. */
	if (v->pages > 0 && v->canvas != NULL)
		atom_focus(v->canvas);
	sync_labels(v);
}

int taos_viewer_page(const struct taos_viewer *v)
{
	return v != NULL ? v->page : 0;
}

double taos_viewer_desired_scale(const struct taos_viewer *v)
{
	if (v == NULL)
		return 0;
	if (v->mode == TAOS_ZOOM)
		return clamp_scale(v->zoom_scale);
	if (v->pages <= 0)
		return 0;
	int ref = clamp_page(v, v->fit_ref);
	double pw = eff_w(v, ref), ph = eff_h(v, ref);
	if (!(pw > 0) || !(ph > 0))
		return 0;
	double vw = v->view_w > 0 ? (double)v->view_w : TAOS_NOMINAL_W;
	double vh = v->view_h > 0 ? (double)v->view_h : TAOS_NOMINAL_H;
	if (v->mode == TAOS_FIT_WIDTH)
		return clamp_scale(vw / pw);
	double sx = vw / pw;
	double sy = vh / ph;
	return clamp_scale(sx < sy ? sx : sy);
}

int taos_viewer_wanted_pages(const struct taos_viewer *v, int *out,
	int max, double *scale_out)
{
	double scale = taos_viewer_desired_scale(v);
	if (scale_out != NULL)
		*scale_out = scale;
	if (v == NULL || v->pages <= 0 || scale <= 0)
		return 0;
	int first, last;
	visible_range(v, scale, &first, &last);
	if (first < 0) {
		first = last = clamp_page(v, v->page);
	}
	int count = (last - first + 1) + (first > 0 ? 1 : 0) +
		(last < v->pages - 1 ? 1 : 0);
	if (out != NULL && max > 0) {
		int n = 0;
		for (int i = first; i <= last && n < max; i++)
			out[n++] = i;
		if (first > 0 && n < max)
			out[n++] = first - 1;
		if (last < v->pages - 1 && n < max)
			out[n++] = last + 1;
	}
	return count;
}

/* Emit tiles of one page whose origins fall in the page-space
 * rect [x0, x1) by [y0, y1), row-major. */
static void emit_tiles(int page, int pw,
	int ph, int x0, int x1, int y0, int y1, struct taos_tile *out,
	int max, int *count)
{
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > pw)
		x1 = pw;
	if (y1 > ph)
		y1 = ph;
	for (int ty = y0 / TAOS_TILE_PX * TAOS_TILE_PX; ty < y1;
		ty += TAOS_TILE_PX)
		for (int tx = x0 / TAOS_TILE_PX * TAOS_TILE_PX; tx < x1;
			tx += TAOS_TILE_PX) {
			if (out != NULL && *count < max) {
				out[*count].page = page;
				out[*count].tx = tx;
				out[*count].ty = ty;
			}
			(*count)++;
		}
}

int taos_viewer_wanted_tiles(const struct taos_viewer *v,
	struct taos_tile *out, int max, double *scale_out)
{
	double scale = v != NULL ? taos_viewer_desired_scale(v) : 0;
	if (scale_out != NULL)
		*scale_out = scale;
	if (v == NULL || v->pages <= 0 || scale <= 0)
		return 0;
	int vw = v->view_w > 0 ? v->view_w : (int)TAOS_NOMINAL_W;
	int vh = v->view_h > 0 ? v->view_h : (int)TAOS_NOMINAL_H;
	int first, last;
	visible_range(v, scale, &first, &last);
	if (first < 0)
		first = last = clamp_page(v, v->page);
	int count = 0;
	for (int i = first; i <= last; i++) {
		int pw = page_dev_w(v, i, scale);
		int ph = page_dev_h(v, i, scale);
		int vx0, vx1;
		if (pw > vw) {
			int sx = v->scroll_x < 0 ? 0 : v->scroll_x;
			if (sx > pw - vw)
				sx = pw - vw;
			vx0 = sx;
			vx1 = sx + vw;
		} else {
			vx0 = 0;
			vx1 = pw;
		}
		int top = page_dev_top(v, i, scale);
		int vy0 = v->scroll_y - top;
		emit_tiles(i, pw, ph, vx0, vx1, vy0, vy0 + vh, out, max,
			&count);
	}
	if (first > 0) {
		int i = first - 1;
		int pw = page_dev_w(v, i, scale);
		int ph = page_dev_h(v, i, scale);
		int vx0, vx1;
		visible_x_range(v, pw, &vx0, &vx1);
		if (v->view_w <= 0)
			vx1 = pw < vw ? pw : vw;
		emit_tiles(i, pw, ph, vx0, vx1, ph - vh, ph, out, max,
			&count);
	}
	if (last < v->pages - 1) {
		int i = last + 1;
		int pw = page_dev_w(v, i, scale);
		int ph = page_dev_h(v, i, scale);
		int vx0, vx1;
		visible_x_range(v, pw, &vx0, &vx1);
		if (v->view_w <= 0)
			vx1 = pw < vw ? pw : vw;
		emit_tiles(i, pw, ph, vx0, vx1, 0, vh, out, max, &count);
	}
	return count;
}

/* Centre stack point in points at the viewer's current scale. */
static double centre_pt(const struct taos_viewer *v, double scale)
{
	return (v->scroll_y + v->view_h / 2.0) / scale;
}

static void apply_centre_pt(struct taos_viewer *v, double centre,
	double scale)
{
	v->scroll_y = (int)llround(centre * scale - v->view_h / 2.0);
	clamp_scroll(v, scale);
	update_current_page(v, scale);
}

void taos_viewer_goto_page(struct taos_viewer *v, int page)
{
	if (v == NULL || v->pages <= 0)
		return;
	int target = clamp_page(v, page);
	v->fit_ref = target;
	double scale = taos_viewer_desired_scale(v);
	if (scale > 0 && target == v->page &&
		v->scroll_y == page_dev_top(v, target, scale)) {
		notify_view(v);
		return;
	}
	v->page = target;
	v->scroll_x = 0;
	v->scroll_y = scale > 0 ? page_dev_top(v, target, scale) : 0;
	if (scale > 0) {
		clamp_scroll(v, scale);
		update_current_page(v, scale);
	}
	notify_view(v);
	redraw(v);
}

void taos_viewer_set_fit_mode(struct taos_viewer *v, enum taos_fit_mode mode)
{
	if (v == NULL)
		return;
	if (mode == TAOS_ZOOM)
		mode = TAOS_FIT_PAGE;
	double before = taos_viewer_desired_scale(v);
	double centre = before > 0 ? centre_pt(v, before) : 0;
	v->mode = mode;
	v->fit_ref = clamp_page(v, v->page);
	double after = taos_viewer_desired_scale(v);
	if (before > 0 && after > 0 && scale_differs(before, after)) {
		double r = after / before;
		v->scroll_x = (int)(v->scroll_x * r);
		apply_centre_pt(v, centre, after);
	} else if (after > 0) {
		clamp_scroll(v, after);
		update_current_page(v, after);
	}
	notify_view(v);
	redraw(v);
}

void taos_viewer_zoom_step(struct taos_viewer *v, int steps)
{
	if (v == NULL || steps == 0)
		return;
	double base = taos_viewer_desired_scale(v);
	if (!(base > 0))
		base = v->zoom_scale > 0 ? v->zoom_scale : 1.0;
	double s = clamp_scale(base * pow(TAOS_ZOOM_FACTOR, (double)steps));
	if (v->mode == TAOS_ZOOM && !scale_differs(s, v->zoom_scale))
		return;
	double centre = centre_pt(v, base);
	v->mode = TAOS_ZOOM;
	v->zoom_scale = s;
	if (base > 0)
		v->scroll_x = (int)(v->scroll_x * (s / base));
	apply_centre_pt(v, centre, s);
	notify_view(v);
	redraw(v);
}

int taos_viewer_rotation(const struct taos_viewer *v)
{
	return v != NULL ? v->rotation : 0;
}

static int norm_rotation(int degrees)
{
	int r = ((degrees % 360) + 360) % 360;
	return (r / 90) * 90;
}

void taos_viewer_set_rotation(struct taos_viewer *v, int degrees)
{
	if (v == NULL)
		return;
	int rot = norm_rotation(degrees);
	if (rot == v->rotation)
		return;
	/* Preserve the centre page and the centre's fraction
	 * within its effective height, as zoom/fit preserve the
	 * centre stack point. */
	double before = taos_viewer_desired_scale(v);
	int page = clamp_page(v, v->page);
	double frac = 0;
	bool have_centre = false;
	if (before > 0 && v->pages > 0) {
		double eh = eff_h(v, page);
		if (eh > 0) {
			double off =
				centre_pt(v, before) - v->page_top_pt[page];
			frac = off / eh;
			if (frac < 0)
				frac = 0;
			if (frac > 1)
				frac = 1;
			have_centre = true;
		}
	}
	v->rotation = rot;
	rebuild_tops(v);
	double after = taos_viewer_desired_scale(v);
	if (have_centre && after > 0) {
		if (before > 0)
			v->scroll_x =
				(int)(v->scroll_x * (after / before));
		double centre =
			v->page_top_pt[page] + frac * eff_h(v, page);
		apply_centre_pt(v, centre, after);
	} else if (after > 0 && v->pages > 0) {
		clamp_scroll(v, after);
		update_current_page(v, after);
	}
	sync_labels(v);
	notify_view(v);
	redraw(v);
}

void taos_viewer_rotate_step(struct taos_viewer *v, int steps)
{
	if (v != NULL && steps != 0)
		taos_viewer_set_rotation(v, v->rotation + steps * 90);
}

void taos_viewer_scroll_by(struct taos_viewer *v, int dx, int dy)
{
	if (v == NULL)
		return;
	v->scroll_x += dx;
	v->scroll_y += dy;
	double scale = taos_viewer_desired_scale(v);
	if (scale > 0 && v->pages > 0) {
		clamp_scroll(v, scale);
		update_current_page(v, scale);
	} else {
		if (v->scroll_x < 0)
			v->scroll_x = 0;
		if (v->scroll_y < 0)
			v->scroll_y = 0;
	}
	sync_labels(v);
	notify_view(v);
	redraw(v);
}

void taos_viewer_set_view_size(struct taos_viewer *v, int w, int h)
{
	if (v == NULL)
		return;
	if (w == v->view_w && h == v->view_h) {
		sync_labels(v);
		return;
	}
	double before = taos_viewer_desired_scale(v);
	double centre = before > 0 ? centre_pt(v, before) : 0;
	v->view_w = w;
	v->view_h = h;
	double after = taos_viewer_desired_scale(v);
	if (before > 0 && after > 0 && scale_differs(before, after)) {
		apply_centre_pt(v, centre, after);
	} else if (after > 0 && v->pages > 0) {
		clamp_scroll(v, after);
		update_current_page(v, after);
	}
	sync_labels(v);
	notify_view(v);
}

bool taos_viewer_key(struct taos_viewer *v, uint32_t key, unsigned mods)
{
	(void)mods;
	if (v == NULL)
		return false;
	switch (key) {
	case ATOM_KEY_PAGEDOWN:
	case ATOM_KEY_SPACE:
		taos_viewer_goto_page(v, v->page + 1);
		return true;
	case ATOM_KEY_PAGEUP:
		taos_viewer_goto_page(v, v->page - 1);
		return true;
	case ATOM_KEY_RIGHT:
	case ATOM_KEY_LEFT: {
		/* Horizontal scroll while the current page is
		 * wider than the viewport and can still move that
		 * way; at the edge (or when the page fits) Left and
		 * Right keep their previous/next page meaning. */
		int dx = key == ATOM_KEY_RIGHT ? 48 : -48;
		double scale = taos_viewer_desired_scale(v);
		if (scale > 0 && v->pages > 0 && v->view_w > 0) {
			int page = clamp_page(v, v->page);
			int max_x = page_dev_w(v, page, scale) - v->view_w;
			if (max_x > 0) {
				int want = v->scroll_x + dx;
				if (want < 0)
					want = 0;
				if (want > max_x)
					want = max_x;
				if (want != v->scroll_x) {
					taos_viewer_scroll_by(v,
						want - v->scroll_x, 0);
					return true;
				}
			}
		}
		taos_viewer_goto_page(v,
			v->page + (key == ATOM_KEY_RIGHT ? 1 : -1));
		return true;
	}
	case ATOM_KEY_HOME:
		taos_viewer_goto_page(v, 0);
		return true;
	case ATOM_KEY_END:
		taos_viewer_goto_page(v, v->pages - 1);
		return true;
	case ATOM_KEY_EQUAL:
	case ATOM_KEY_KPPLUS:
		taos_viewer_zoom_step(v, 1);
		return true;
	case ATOM_KEY_MINUS:
	case ATOM_KEY_KPMINUS:
		taos_viewer_zoom_step(v, -1);
		return true;
	case ATOM_KEY_0:
		taos_viewer_set_fit_mode(v, TAOS_FIT_PAGE);
		return true;
	case ATOM_KEY_R:
		taos_viewer_rotate_step(v, 1);
		return true;
	case ATOM_KEY_DOWN:
		taos_viewer_scroll_by(v, 0, 48);
		return true;
	case ATOM_KEY_UP:
		taos_viewer_scroll_by(v, 0, -48);
		return true;
	default:
		return false;
	}
}
