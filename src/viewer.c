/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Viewer widgets, view state, coordinate transforms, search highlights,
 * text selection, link hit-testing, and the page canvas draw/input
 * callbacks. Pages are one continuous vertical stack at a single scale;
 * the viewer tracks the stack scroll offset and derives the current page
 * from the viewport centre. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "binds.h"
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
#define TAOS_SEL_COLOR 0x665294e2u
#define TAOS_MATCH_COLOR 0x55f0c45au
#define TAOS_CURR_MATCH_COLOR 0x88ff9f1cu
#define TAOS_CURR_MATCH_BORDER 0xddcc7000u
#define TAOS_DRAG_THRESHOLD_PX 4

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

/* Canvas-local top-left and device size of page i at scale. */
static void page_canvas_box(const struct taos_viewer *v, int page,
	double scale, int *px_out, int *py_out, int *pw_out, int *ph_out)
{
	int vw = v->view_w > 0 ? v->view_w : (int)TAOS_NOMINAL_W;
	int pw = page_dev_w(v, page, scale);
	int ph = page_dev_h(v, page, scale);
	int px;
	if (pw > vw) {
		int sx = v->scroll_x > pw - vw ? pw - vw : v->scroll_x;
		if (sx < 0)
			sx = 0;
		px = -sx;
	} else {
		px = (vw - pw) / 2;
	}
	int py = page_dev_top(v, page, scale) - v->scroll_y;
	if (px_out != NULL)
		*px_out = px;
	if (py_out != NULL)
		*py_out = py;
	if (pw_out != NULL)
		*pw_out = pw;
	if (ph_out != NULL)
		*ph_out = ph;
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
	int old = v->page;
	double centre_pt = (v->scroll_y + v->view_h / 2.0) / scale;
	for (int i = 0; i < v->pages; i++) {
		double top = v->page_top_pt[i];
		if (centre_pt < top) {
			v->page = i;
			break;
		}
		if (centre_pt < top + eff_h(v, i)) {
			v->page = i;
			break;
		}
		if (i == v->pages - 1)
			v->page = v->pages - 1;
	}
	if (v->page != old) {
		free(v->current_page_label);
		v->current_page_label = NULL;
	}
}

/* ---- Centralized coordinate transforms --------------------------- */

static void pt_to_eff(double pw, double ph, int rot, double px, double py,
	double *ex, double *ey)
{
	switch (rot) {
	case 90:
		*ex = ph - py;
		*ey = px;
		break;
	case 180:
		*ex = pw - px;
		*ey = ph - py;
		break;
	case 270:
		*ex = py;
		*ey = pw - px;
		break;
	default:
		*ex = px;
		*ey = py;
		break;
	}
}

static void eff_to_pt(double pw, double ph, int rot, double ex, double ey,
	double *px, double *py)
{
	switch (rot) {
	case 90:
		*px = ey;
		*py = ph - ex;
		break;
	case 180:
		*px = pw - ex;
		*py = ph - ey;
		break;
	case 270:
		*px = pw - ey;
		*py = ex;
		break;
	default:
		*px = ex;
		*py = ey;
		break;
	}
}

bool taos_viewer_pt_to_canvas(const struct taos_viewer *v, int page,
	double px, double py, double *cx_out, double *cy_out)
{
	if (v == NULL || page < 0 || page >= v->pages)
		return false;
	double scale = taos_viewer_desired_scale(v);
	if (!(scale > 0))
		return false;
	double ex = 0, ey = 0;
	pt_to_eff(v->page_ws[page], v->page_hs[page], v->rotation, px, py,
		&ex, &ey);
	int bx = 0, by = 0;
	page_canvas_box(v, page, scale, &bx, &by, NULL, NULL);
	if (cx_out != NULL)
		*cx_out = (double)bx + ex * scale;
	if (cy_out != NULL)
		*cy_out = (double)by + ey * scale;
	return true;
}

bool taos_viewer_rect_to_canvas(const struct taos_viewer *v, int page,
	struct taos_rect_pt rect_pt, struct atom_rect *out)
{
	if (out == NULL)
		return false;
	double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
	if (!taos_viewer_pt_to_canvas(v, page, rect_pt.x1, rect_pt.y1,
			&x1, &y1) ||
		!taos_viewer_pt_to_canvas(v, page, rect_pt.x2, rect_pt.y2,
			&x2, &y2))
		return false;
	double lo_x = x1 <= x2 ? x1 : x2;
	double hi_x = x1 <= x2 ? x2 : x1;
	double lo_y = y1 <= y2 ? y1 : y2;
	double hi_y = y1 <= y2 ? y2 : y1;
	int ix0 = (int)floor(lo_x);
	int iy0 = (int)floor(lo_y);
	int ix1 = (int)ceil(hi_x);
	int iy1 = (int)ceil(hi_y);
	if (ix1 <= ix0)
		ix1 = ix0 + 1;
	if (iy1 <= iy0)
		iy1 = iy0 + 1;
	out->x = ix0;
	out->y = iy0;
	out->w = ix1 - ix0;
	out->h = iy1 - iy0;
	return true;
}

bool taos_viewer_canvas_to_pt(const struct taos_viewer *v, int cx, int cy,
	int lock_page, int *page_out, double *px_out, double *py_out)
{
	if (v == NULL || v->pages <= 0)
		return false;
	double scale = taos_viewer_desired_scale(v);
	if (!(scale > 0))
		return false;
	int page = -1;
	int bx = 0, by = 0, bw = 0, bh = 0;
	if (lock_page >= 0 && lock_page < v->pages) {
		page = lock_page;
		page_canvas_box(v, page, scale, &bx, &by, &bw, &bh);
	} else {
		for (int i = 0; i < v->pages; i++) {
			page_canvas_box(v, i, scale, &bx, &by, &bw, &bh);
			if (cx >= bx && cx < bx + bw &&
				cy >= by && cy < by + bh) {
				page = i;
				break;
			}
		}
		if (page < 0)
			return false;
	}
	double ew = eff_w(v, page), eh = eff_h(v, page);
	double ex = (double)(cx - bx) / scale;
	double ey = (double)(cy - by) / scale;
	if (ex < 0)
		ex = 0;
	if (ex > ew)
		ex = ew;
	if (ey < 0)
		ey = 0;
	if (ey > eh)
		ey = eh;
	double pw = v->page_ws[page], ph = v->page_hs[page];
	double px = 0, py = 0;
	eff_to_pt(pw, ph, v->rotation, ex, ey, &px, &py);
	if (px < 0)
		px = 0;
	if (px > pw)
		px = pw;
	if (py < 0)
		py = 0;
	if (py > ph)
		py = ph;
	if (page_out != NULL)
		*page_out = page;
	if (px_out != NULL)
		*px_out = px;
	if (py_out != NULL)
		*py_out = py;
	return true;
}

/* ---- Page cache -------------------------------------------------- */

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

static void clear_links(struct taos_viewer *v)
{
	if (v->page_links != NULL) {
		for (int i = 0; i < v->page_links_n; i++)
			taos_links_free(v->page_links[i].items,
				v->page_links[i].count);
		free(v->page_links);
		v->page_links = NULL;
	}
	v->page_links_n = 0;
	v->hover_link_page = -1;
	v->hover_link_idx = -1;
}

static void bump_revision(struct taos_viewer *v)
{
	if (++v->revision == 0)
		v->revision = 1;
}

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
	int ty0, ty1;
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
	if (v->page_btn != NULL) {
		char buf[96];
		if (v->pages > 0) {
			char num[32];
			snprintf(num, sizeof(num), "%d", v->page + 1);
			if (v->current_page_label != NULL &&
				strcmp(v->current_page_label, num) != 0)
				snprintf(buf, sizeof(buf), "Page %d of %d (%s)",
					v->page + 1, v->pages,
					v->current_page_label);
			else
				snprintf(buf, sizeof(buf), "Page %d of %d",
					v->page + 1, v->pages);
		} else {
			snprintf(buf, sizeof(buf), "No document");
		}
		atom_button_text_set(v->page_btn, buf);
	}
	if (v->zoom_label != NULL) {
		char buf[64];
		double s = taos_viewer_desired_scale(v);
		if (s > 0 && v->rotation != 0)
			snprintf(buf, sizeof(buf), "%d%%, %d°",
				(int)(s * 100.0 + 0.5), v->rotation);
		else if (s > 0)
			snprintf(buf, sizeof(buf), "%d%%",
				(int)(s * 100.0 + 0.5));
		else
			snprintf(buf, sizeof(buf), "--%%");
		atom_label_text_set(v->zoom_label, buf);
	}
}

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
	if (v->hooks.on_links_needed != NULL && first >= 0 && last >= first) {
		bool need = false;
		for (int i = first; i <= last; i++) {
			if (!taos_viewer_has_page_links(v, i)) {
				need = true;
				break;
			}
		}
		if (need)
			v->hooks.on_links_needed(first, last, v->hooks.data);
	}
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

static void draw_page_overlays(const struct taos_viewer *v,
	struct atom_surface *s, struct atom_rect area, int page,
	struct atom_rect page_clip)
{
	if (v->search_active && v->match_n > 0 && v->match_rects != NULL) {
		for (int m = 0; m < v->match_n; m++) {
			if (v->matches[m].page != page)
				continue;
			bool current = m == v->current_match;
			atom_color fill = current ? TAOS_CURR_MATCH_COLOR
						  : TAOS_MATCH_COLOR;
			for (int k = 0; k < v->matches[m].rect_count; k++) {
				int ri = v->matches[m].first_rect + k;
				if (ri < 0 || ri >= v->match_rect_n)
					continue;
				struct atom_rect r;
				if (!taos_viewer_rect_to_canvas(v, page,
						v->match_rects[ri], &r))
					continue;
				r.x += area.x;
				r.y += area.y;
				r = atom_rect_intersect(r, page_clip);
				if (atom_rect_empty(r))
					continue;
				atom_draw_fill(s, r, fill);
				if (current)
					atom_draw_rrect_border(s, r, 0, 1,
						TAOS_CURR_MATCH_BORDER);
			}
		}
	}

	if (v->has_selection && v->sel_page == page &&
		v->sel_rect_n > 0 && v->sel_rects != NULL) {
		for (int k = 0; k < v->sel_rect_n; k++) {
			struct atom_rect r;
			if (!taos_viewer_rect_to_canvas(v, page,
					v->sel_rects[k], &r))
				continue;
			r.x += area.x;
			r.y += area.y;
			r = atom_rect_intersect(r, page_clip);
			if (!atom_rect_empty(r))
				atom_draw_fill(s, r, TAOS_SEL_COLOR);
		}
	}
}

static void draw_canvas(atom_widget *canvas, struct atom_surface *s,
	struct atom_rect area, void *data)
{
	(void)canvas;
	struct taos_viewer *v = data;
	taos_viewer_set_view_size(v, area.w, area.h);
	atom_draw_fill(s, area, ATOM_RGB(0x2b, 0x2b, 0x2b));
	int vx0 = area.x > 0 ? area.x : 0;
	int vy0 = area.y > 0 ? area.y : 0;
	int vx1 = area.x + area.w < s->w ? area.x + area.w : s->w;
	int vy1 = area.y + area.h < s->h ? area.y + area.h : s->h;
	if (vx1 <= vx0 || vy1 <= vy0)
		return;

	if (v->pages <= 0) {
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
		int bx = 0, by = 0, pw = 0, ph = 0;
		page_canvas_box(v, i, scale, &bx, &by, &pw, &ph);
		int px = area.x + bx;
		int py = area.y + by;
		int cx0 = px > vx0 ? px : vx0;
		int cy0 = py > vy0 ? py : vy0;
		int cx1 = px + pw < vx1 ? px + pw : vx1;
		int cy1 = py + ph < vy1 ? py + ph : vy1;
		if (cx1 <= cx0 || cy1 <= cy0)
			continue;
		struct taos_slot *whole = find_slot(v, i, scale);
		struct taos_slot *t00 = find_tile_slot(v, i, scale, 0, 0);
		bool worker_tiles = t00 != NULL && t00->page_w == pw &&
			t00->page_h == ph &&
			!(whole != NULL && whole->image.w == pw &&
				whole->image.h == ph);
		if (!worker_tiles && whole != NULL) {
			const struct taos_image *img = &whole->image;
			int ix = px + (pw - img->w) / 2;
			int iy = py + (ph - img->h) / 2;
			blit_image(s, img, ix, iy, cx0, cy0, cx1, cy1);
		} else {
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
						struct atom_rect r = { tile_x0,
							tile_y0,
							tile_x1 - tile_x0,
							tile_y1 - tile_y0 };
						atom_draw_fill(s, r,
							TAOS_PENDING_RGB);
						continue;
					}
					blit_image(s, &slot->image, px + tx,
						py + ty, tile_x0, tile_y0,
						tile_x1, tile_y1);
				}
			}
		}
		struct atom_rect page_clip = { cx0, cy0, cx1 - cx0, cy1 - cy0 };
		draw_page_overlays(v, s, area, i, page_clip);
	}
}

static void dispatch_action(struct taos_viewer *v, const char *id)
{
	if (v == NULL || id == NULL)
		return;
	if (strcmp(id, "next-page") == 0) {
		taos_viewer_goto_page(v, v->page + 1);
	} else if (strcmp(id, "prev-page") == 0) {
		taos_viewer_goto_page(v, v->page - 1);
	} else if (strcmp(id, "first-page") == 0) {
		taos_viewer_goto_page(v, 0);
	} else if (strcmp(id, "last-page") == 0) {
		taos_viewer_goto_page(v, v->pages - 1);
	} else if (strcmp(id, "scroll-down") == 0) {
		taos_viewer_scroll_by(v, 0, 48);
	} else if (strcmp(id, "scroll-up") == 0) {
		taos_viewer_scroll_by(v, 0, -48);
	} else if (strcmp(id, "scroll-left") == 0 ||
		strcmp(id, "scroll-right") == 0) {
		int dx = strcmp(id, "scroll-right") == 0 ? 48 : -48;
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
					return;
				}
			}
		}
		taos_viewer_goto_page(v,
			v->page + (strcmp(id, "scroll-right") == 0 ? 1 : -1));
	} else if (strcmp(id, "zoom-in") == 0) {
		taos_viewer_zoom_step(v, 1);
	} else if (strcmp(id, "zoom-out") == 0) {
		taos_viewer_zoom_step(v, -1);
	} else if (strcmp(id, "fit-page") == 0) {
		taos_viewer_set_fit_mode(v, TAOS_FIT_PAGE);
	} else if (strcmp(id, "fit-width") == 0) {
		taos_viewer_set_fit_mode(v, TAOS_FIT_WIDTH);
	} else if (strcmp(id, "rotate") == 0) {
		taos_viewer_rotate_step(v, 1);
	} else if (strcmp(id, "find-next") == 0) {
		(void)taos_viewer_step_match(v, 1);
	} else if (strcmp(id, "find-prev") == 0) {
		(void)taos_viewer_step_match(v, -1);
	} else if (strcmp(id, "copy") == 0) {
		(void)taos_viewer_copy_selection(v);
	} else if (strcmp(id, "link-back") == 0) {
		(void)taos_viewer_jump_back(v);
	} else if (strcmp(id, "cancel-mode") == 0) {
		if (v->has_selection) {
			taos_viewer_clear_selection(v);
			taos_viewer_set_status(v, "Selection cleared.");
		} else if (v->search_active) {
			taos_viewer_clear_search(v);
			taos_viewer_set_status(v, "Search cleared.");
		}
	} else if (v->hooks.on_action != NULL) {
		v->hooks.on_action(id, v->hooks.data);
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
		return taos_viewer_key_cp(v, in->key, in->mods, in->cp);
	case ATOM_CANVAS_PRESS:
		if (in->button == ATOM_POINTER_LEFT) {
			v->pointer_down = true;
			v->pointer_dragged = false;
			v->press_x = in->x;
			v->press_y = in->y;
			taos_viewer_clear_selection(v);
			int page = -1;
			double px = 0, py = 0;
			if (taos_viewer_canvas_to_pt(v, in->x, in->y, -1,
					&page, &px, &py)) {
				v->sel_page = page;
				v->sel_anchor = (struct taos_rect_pt){
					px, py, px, py
				};
			} else {
				v->sel_page = -1;
			}
			return true;
		}
		return false;
	case ATOM_CANVAS_MOTION:
		if (v->pointer_down) {
			int dx = in->x - v->press_x;
			int dy = in->y - v->press_y;
			if (dx < 0)
				dx = -dx;
			if (dy < 0)
				dy = -dy;
			if (!v->pointer_dragged &&
				(dx > TAOS_DRAG_THRESHOLD_PX ||
					dy > TAOS_DRAG_THRESHOLD_PX))
				v->pointer_dragged = true;
			if (v->pointer_dragged && v->sel_page >= 0) {
				double px = 0, py = 0;
				if (taos_viewer_canvas_to_pt(v, in->x, in->y,
						v->sel_page, NULL, &px, &py)) {
					v->sel_anchor.x2 = px;
					v->sel_anchor.y2 = py;
					if (v->hooks.on_select != NULL)
						v->hooks.on_select(v->sel_page,
							v->sel_anchor,
							v->hooks.data);
				}
			}
			return true;
		} else {
			int lp = -1, li = -1;
			const struct taos_link *lk = taos_viewer_link_at(v,
				in->x, in->y, &lp, &li);
			atom_canvas_cursor_set(v->canvas,
				lk != NULL ? ATOM_CANVAS_CURSOR_POINTER
					   : ATOM_CANVAS_CURSOR_DEFAULT);
			if (lp != v->hover_link_page ||
				li != v->hover_link_idx) {
				v->hover_link_page = lp;
				v->hover_link_idx = li;
				if (lk != NULL && lk->note != NULL)
					taos_viewer_set_status(v, lk->note);
			}
			return false;
		}
	case ATOM_CANVAS_LEAVE:
		if (!v->pointer_down) {
			v->hover_link_page = -1;
			v->hover_link_idx = -1;
			atom_canvas_cursor_set(v->canvas,
				ATOM_CANVAS_CURSOR_DEFAULT);
		}
		return false;
	case ATOM_CANVAS_RELEASE:
		if (in->button == ATOM_POINTER_LEFT && v->pointer_down) {
			bool dragged = v->pointer_dragged;
			v->pointer_down = false;
			v->pointer_dragged = false;
			if (!dragged) {
				const struct taos_link *lk =
					taos_viewer_link_at(v, in->x, in->y,
						NULL, NULL);
				if (lk != NULL) {
					if (v->hooks.on_link != NULL)
						v->hooks.on_link(lk,
							v->hooks.data);
					else if (lk->kind == TAOS_LINK_GOTO_PAGE)
						taos_viewer_goto_page_recorded(
							v, lk->dest_page,
							lk->dest_y_pt);
				}
			} else if (v->sel_page >= 0 &&
				v->hooks.on_select != NULL) {
				double px = 0, py = 0;
				if (taos_viewer_canvas_to_pt(v, in->x, in->y,
						v->sel_page, NULL, &px, &py)) {
					v->sel_anchor.x2 = px;
					v->sel_anchor.y2 = py;
					v->hooks.on_select(v->sel_page,
						v->sel_anchor, v->hooks.data);
				}
			}
			return true;
		}
		return false;
	default:
		return false;
	}
}

/* ---- button & find bar callbacks --------------------------------- */

static void prev_clicked(atom_widget *w, void *data)
{
	(void)w;
	taos_viewer_goto_page(data, ((struct taos_viewer *)data)->page - 1);
}

static void page_clicked(atom_widget *w, void *data)
{
	(void)w;
	dispatch_action(data, "goto");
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

static void find_clicked(atom_widget *w, void *data)
{
	(void)w;
	dispatch_action(data, "find");
}

static void copy_clicked(atom_widget *w, void *data)
{
	(void)w;
	dispatch_action(data, "copy");
}

static void proxy_find_changed(atom_widget *bar, const char *text, void *data)
{
	struct taos_viewer *v = data;
	if (v->find_model.changed != NULL)
		v->find_model.changed(bar, text, v->find_model.data);
}

static void proxy_find_done(atom_widget *bar, const char *text, void *data)
{
	struct taos_viewer *v = data;
	if (v->find_model.done != NULL)
		v->find_model.done(bar, text, v->find_model.data);
}

static void proxy_find_step(atom_widget *bar, bool back, void *data)
{
	struct taos_viewer *v = data;
	if (v->find_model.step != NULL)
		v->find_model.step(bar, back, v->find_model.data);
}

void taos_viewer_build(struct taos_viewer *v, atom_widget *win,
	const char *initial_path, atom_cb on_open, void *data,
	taos_view_cb on_view, void *view_data)
{
	memset(v, 0, sizeof(*v));
	v->cache_budget = TAOS_CACHE_MAX_BYTES;
	v->mode = TAOS_FIT_PAGE;
	v->zoom_scale = 1.0;
	v->current_match = -1;
	v->sel_page = -1;
	v->hover_link_page = -1;
	v->hover_link_idx = -1;
	v->on_view = on_view;
	v->view_data = view_data;
	v->actions = taos_binds_new(false, NULL, 0);
	v->owns_actions = v->actions != NULL;
	snprintf(v->hints, sizeof(v->hints),
		"Ctrl+F Find  j Page  Ctrl+C Copy  Ctrl+E Commands  g Guide");

	atom_widget *box = atom_box_add(win, ATOM_VERTICAL);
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
	v->page_btn = atom_button_add(nav, "No document");
	atom_style(v->page_btn, "flat");
	atom_tooltip_set(v->page_btn, "Go to page (j)");
	atom_on(v->page_btn, ATOM_CLICKED, page_clicked, v);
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
	atom_widget *find_btn = atom_button_add(nav, "Find");
	atom_tooltip_set(find_btn, "Find text (Ctrl+F)");
	atom_on(find_btn, ATOM_CLICKED, find_clicked, v);
	atom_widget *copy_btn = atom_button_add(nav, "Copy");
	atom_tooltip_set(copy_btn, "Copy selection (Ctrl+C)");
	atom_on(copy_btn, ATOM_CLICKED, copy_clicked, v);

	v->status = atom_status_add(box);
	atom_status_set(v->status, "Open a PDF to begin.", v->hints);

	const struct atom_find_bar_model proxy = {
		.changed = proxy_find_changed,
		.done = proxy_find_done,
		.step = proxy_find_step,
		.data = v,
	};
	v->find_bar = atom_find_bar_add(box, &proxy);

	v->canvas = atom_canvas_add(box, draw_canvas, v);
	atom_expand(v->canvas, 1, 1);
	atom_min_size(v->canvas, 320, 200);
	atom_canvas_input_set(v->canvas, canvas_input, v);
	atom_canvas_cursor_set(v->canvas, ATOM_CANVAS_CURSOR_DEFAULT);
	sync_labels(v);
}

void taos_viewer_set_actions(struct taos_viewer *v,
	tam_tui_actions_t *actions)
{
	if (v == NULL)
		return;
	if (v->owns_actions && v->actions != NULL)
		tam_tui_actions_free(v->actions);
	v->actions = actions;
	v->owns_actions = false;
	memset(&v->press, 0, sizeof(v->press));
}

void taos_viewer_set_find_bar(struct taos_viewer *v,
	const struct atom_find_bar_model *model)
{
	if (v == NULL)
		return;
	if (model != NULL)
		v->find_model = *model;
	else
		memset(&v->find_model, 0, sizeof(v->find_model));
}

void taos_viewer_set_hooks(struct taos_viewer *v,
	const struct taos_viewer_hooks *hooks)
{
	if (v == NULL)
		return;
	if (hooks != NULL)
		v->hooks = *hooks;
	else
		memset(&v->hooks, 0, sizeof(v->hooks));
}

void taos_viewer_set_hints(struct taos_viewer *v, const char *hints)
{
	if (v == NULL)
		return;
	snprintf(v->hints, sizeof(v->hints), "%s",
		hints != NULL ? hints : "");
	if (v->status != NULL) {
		const char *left = atom_status_left_get(v->status);
		atom_status_set(v->status, left != NULL ? left : "", v->hints);
	}
}

void taos_viewer_free(struct taos_viewer *v)
{
	if (v == NULL)
		return;
	clear_cache(v);
	clear_links(v);
	taos_viewer_clear_search(v);
	taos_viewer_clear_selection(v);
	free(v->cache);
	free(v->page_ws);
	free(v->page_hs);
	free(v->page_top_pt);
	free(v->current_page_label);
	if (v->owns_actions && v->actions != NULL)
		tam_tui_actions_free(v->actions);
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
		atom_status_set(v->status, text != NULL ? text : "", v->hints);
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
	clear_links(v);
	taos_viewer_clear_search(v);
	taos_viewer_clear_selection(v);
	bump_revision(v);
	free(v->page_ws);
	free(v->page_hs);
	free(v->page_top_pt);
	free(v->current_page_label);
	v->page_ws = v->page_hs = v->page_top_pt = NULL;
	v->current_page_label = NULL;
	v->pages = 0;
	v->page = 0;
	v->fit_ref = 0;
	v->jump_hist_n = 0;
	v->copy_allowed = false;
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
	clear_links(v);
	taos_viewer_clear_search(v);
	taos_viewer_clear_selection(v);
	bump_revision(v);
	free(v->page_ws);
	free(v->page_hs);
	free(v->page_top_pt);
	free(v->current_page_label);
	v->page_ws = v->page_hs = v->page_top_pt = NULL;
	v->current_page_label = NULL;
	v->pages = 0;
	v->page = 0;
	v->fit_ref = 0;
	v->jump_hist_n = 0;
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
			v->page_links = calloc((size_t)pages,
				sizeof(*v->page_links));
			if (v->page_ws != NULL && v->page_hs != NULL &&
				v->page_top_pt != NULL &&
				v->page_links != NULL) {
				for (int i = 0; i < pages; i++) {
					v->page_ws[i] = widths_pt[i];
					v->page_hs[i] = heights_pt[i];
				}
				v->pages = pages;
				v->page_links_n = pages;
				rebuild_tops(v);
			} else {
				free(v->page_ws);
				free(v->page_hs);
				free(v->page_top_pt);
				free(v->page_links);
				v->page_ws = v->page_hs = v->page_top_pt = NULL;
				v->page_links = NULL;
			}
		}
	}
	if (v->pages > 0 && v->canvas != NULL)
		atom_focus(v->canvas);
	sync_labels(v);
}

void taos_viewer_set_permissions(struct taos_viewer *v, bool copy_allowed)
{
	if (v != NULL)
		v->copy_allowed = copy_allowed;
}

void taos_viewer_set_page_label(struct taos_viewer *v, int page,
	const char *label)
{
	if (v == NULL || page != v->page)
		return;
	free(v->current_page_label);
	v->current_page_label =
		(label != NULL && label[0] != '\0') ? strdup(label) : NULL;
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
	if (first < 0)
		first = last = clamp_page(v, v->page);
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
	if (target != v->page) {
		free(v->current_page_label);
		v->current_page_label = NULL;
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

static void push_jump_hist(struct taos_viewer *v)
{
	if (v->jump_hist_n >= TAOS_JUMP_HIST_MAX) {
		memmove(&v->jump_hist[0], &v->jump_hist[1],
			(TAOS_JUMP_HIST_MAX - 1) * sizeof(v->jump_hist[0]));
		v->jump_hist_n = TAOS_JUMP_HIST_MAX - 1;
	}
	v->jump_hist[v->jump_hist_n++] = (struct taos_jump_pos){
		.page = v->page,
		.scroll_x = v->scroll_x,
		.scroll_y = v->scroll_y,
	};
}

void taos_viewer_goto_page_recorded(struct taos_viewer *v, int page,
	double dest_y_pt)
{
	if (v == NULL || v->pages <= 0)
		return;
	push_jump_hist(v);
	taos_viewer_goto_page(v, page);
	if (dest_y_pt >= 0) {
		struct taos_rect_pt r = { 0, dest_y_pt, 1, dest_y_pt + 12 };
		taos_viewer_scroll_to_rect(v, clamp_page(v, page), r);
	}
}

bool taos_viewer_jump_back(struct taos_viewer *v)
{
	if (v == NULL || v->pages <= 0 || v->jump_hist_n <= 0) {
		taos_viewer_set_status(v, "No previous link or page jump.");
		return false;
	}
	struct taos_jump_pos prev = v->jump_hist[--v->jump_hist_n];
	int target = clamp_page(v, prev.page);
	v->fit_ref = target;
	v->page = target;
	v->scroll_x = prev.scroll_x;
	v->scroll_y = prev.scroll_y;
	double scale = taos_viewer_desired_scale(v);
	if (scale > 0) {
		clamp_scroll(v, scale);
		update_current_page(v, scale);
	}
	char msg[64];
	snprintf(msg, sizeof(msg), "Returned to page %d.", v->page + 1);
	taos_viewer_set_status(v, msg);
	notify_view(v);
	redraw(v);
	return true;
}

void taos_viewer_scroll_to_rect(struct taos_viewer *v, int page,
	struct taos_rect_pt rect_pt)
{
	if (v == NULL || page < 0 || page >= v->pages)
		return;
	v->fit_ref = page;
	double scale = taos_viewer_desired_scale(v);
	if (!(scale > 0))
		return;
	double ex1 = 0, ey1 = 0, ex2 = 0, ey2 = 0;
	pt_to_eff(v->page_ws[page], v->page_hs[page], v->rotation,
		rect_pt.x1, rect_pt.y1, &ex1, &ey1);
	pt_to_eff(v->page_ws[page], v->page_hs[page], v->rotation,
		rect_pt.x2, rect_pt.y2, &ex2, &ey2);
	double lo_x = (ex1 <= ex2 ? ex1 : ex2) * scale;
	double hi_x = (ex1 <= ex2 ? ex2 : ex1) * scale;
	double lo_y = page_dev_top(v, page, scale) +
		(ey1 <= ey2 ? ey1 : ey2) * scale;
	double hi_y = page_dev_top(v, page, scale) +
		(ey1 <= ey2 ? ey2 : ey1) * scale;

	int vh = v->view_h > 0 ? v->view_h : (int)TAOS_NOMINAL_H;
	int vw = v->view_w > 0 ? v->view_w : (int)TAOS_NOMINAL_W;
	int margin = 24;
	if (lo_y < v->scroll_y + margin || hi_y > v->scroll_y + vh - margin) {
		double mid = (lo_y + hi_y) * 0.5;
		v->scroll_y = (int)llround(mid - vh / 3.0);
	}
	int pw = page_dev_w(v, page, scale);
	if (pw > vw) {
		if (lo_x < v->scroll_x + margin ||
			hi_x > v->scroll_x + vw - margin) {
			double midx = (lo_x + hi_x) * 0.5;
			v->scroll_x = (int)llround(midx - vw * 0.5);
		}
	} else {
		v->scroll_x = 0;
	}
	clamp_scroll(v, scale);
	update_current_page(v, scale);
	sync_labels(v);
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

/* ---- Search, selection and link management ----------------------- */

static void update_find_note(struct taos_viewer *v, const char *note)
{
	if (v->find_bar != NULL && atom_find_bar_is_open(v->find_bar))
		atom_find_bar_note_set(v->find_bar, note);
}

void taos_viewer_set_search_results(struct taos_viewer *v, const char *query,
	bool doc_has_text, struct taos_find_match *matches, int match_n,
	struct taos_rect_pt *rects, int rect_n)
{
	if (v == NULL) {
		free(matches);
		free(rects);
		return;
	}
	taos_viewer_clear_search(v);
	v->search_active = true;
	v->doc_has_text = doc_has_text;
	v->search_query = query != NULL ? strdup(query) : NULL;
	v->matches = matches;
	v->match_n = match_n;
	v->match_rects = rects;
	v->match_rect_n = rect_n;
	if (match_n > 0) {
		int pick = 0;
		for (int i = 0; i < match_n; i++) {
			if (matches[i].page >= v->page) {
				pick = i;
				break;
			}
		}
		v->current_match = pick;
		int ri = matches[pick].first_rect;
		if (ri >= 0 && ri < rect_n)
			taos_viewer_scroll_to_rect(v, matches[pick].page,
				rects[ri]);
		char note[64];
		snprintf(note, sizeof(note), "%d of %d", pick + 1, match_n);
		update_find_note(v, note);
		char msg[160];
		snprintf(msg, sizeof(msg), "Match %d of %d on page %d.",
			pick + 1, match_n, matches[pick].page + 1);
		taos_viewer_set_status(v, msg);
	} else {
		v->current_match = -1;
		if (!doc_has_text) {
			update_find_note(v, "No text in PDF");
			taos_viewer_set_status(v,
				"No selectable text found in this PDF (it may be scanned images).");
		} else {
			update_find_note(v, "No matches");
			taos_viewer_set_status(v, "No matches found.");
		}
		redraw(v);
	}
}

bool taos_viewer_step_match(struct taos_viewer *v, int dir)
{
	if (v == NULL || !v->search_active || v->match_n <= 0) {
		if (v != NULL && v->search_active && !v->doc_has_text)
			taos_viewer_set_status(v,
				"No selectable text found in this PDF.");
		else if (v != NULL)
			taos_viewer_set_status(v, "No active search matches.");
		return false;
	}
	int n = v->match_n;
	int next = v->current_match;
	bool wrapped = false;
	if (dir >= 0) {
		next = (next + 1) % n;
		wrapped = next == 0 && n > 1 && v->current_match >= 0;
	} else {
		next = (next <= 0) ? n - 1 : next - 1;
		wrapped = next == n - 1 && n > 1 && v->current_match == 0;
	}
	v->current_match = next;
	int ri = v->matches[next].first_rect;
	if (ri >= 0 && ri < v->match_rect_n)
		taos_viewer_scroll_to_rect(v, v->matches[next].page,
			v->match_rects[ri]);
	char note[64];
	snprintf(note, sizeof(note), "%d of %d", next + 1, n);
	update_find_note(v, note);
	char msg[160];
	snprintf(msg, sizeof(msg),
		wrapped ? "Wrapped to match %d of %d on page %d."
			: "Match %d of %d on page %d.",
		next + 1, n, v->matches[next].page + 1);
	taos_viewer_set_status(v, msg);
	return true;
}

void taos_viewer_clear_search(struct taos_viewer *v)
{
	if (v == NULL)
		return;
	free(v->search_query);
	free(v->matches);
	free(v->match_rects);
	v->search_query = NULL;
	v->matches = NULL;
	v->match_rects = NULL;
	v->match_n = 0;
	v->match_rect_n = 0;
	v->current_match = -1;
	v->search_active = false;
	update_find_note(v, "");
	redraw(v);
}

void taos_viewer_set_selection(struct taos_viewer *v, int page,
	struct taos_rect_pt anchor, bool page_has_text,
	struct taos_rect_pt *rects, int rect_n, char *text)
{
	if (v == NULL) {
		free(rects);
		free(text);
		return;
	}
	free(v->sel_rects);
	free(v->sel_text);
	v->sel_rects = rects;
	v->sel_rect_n = rect_n;
	v->sel_text = text;
	v->sel_page = page;
	v->sel_anchor = anchor;
	v->sel_page_has_text = page_has_text;
	v->has_selection = (text != NULL && text[0] != '\0') || rect_n > 0;
	if (!page_has_text && v->pointer_dragged == false &&
		rects == NULL && text == NULL) {
		taos_viewer_set_status(v,
			"This page has no selectable text.");
	}
	redraw(v);
}

void taos_viewer_clear_selection(struct taos_viewer *v)
{
	if (v == NULL)
		return;
	free(v->sel_rects);
	free(v->sel_text);
	v->sel_rects = NULL;
	v->sel_rect_n = 0;
	v->sel_text = NULL;
	v->has_selection = false;
	redraw(v);
}

bool taos_viewer_copy_selection(struct taos_viewer *v)
{
	if (v == NULL || v->pages <= 0) {
		taos_viewer_set_status(v, "Open a PDF first.");
		return false;
	}
	if (!v->copy_allowed) {
		taos_viewer_set_status(v,
			"Copying is not permitted by this PDF.");
		return false;
	}
	if (!v->has_selection || v->sel_text == NULL ||
		v->sel_text[0] == '\0') {
		taos_viewer_set_status(v,
			"Select text to copy (drag across text or press Ctrl+A).");
		return false;
	}
	if (v->hooks.on_copy != NULL) {
		v->hooks.on_copy(v->sel_text, v->hooks.data);
	} else if (v->canvas != NULL) {
		if (atom_clipboard_set(v->canvas, v->sel_text) != 0) {
			taos_viewer_set_status(v,
				"Could not write to clipboard.");
			return false;
		}
	}
	size_t len = strlen(v->sel_text);
	char msg[96];
	snprintf(msg, sizeof(msg), "Copied %zu byte%s to clipboard.", len,
		len == 1 ? "" : "s");
	taos_viewer_set_status(v, msg);
	return true;
}

void taos_viewer_set_page_links(struct taos_viewer *v, int page,
	struct taos_link *links, int count)
{
	if (v == NULL || v->page_links == NULL || page < 0 ||
		page >= v->page_links_n) {
		taos_links_free(links, count);
		return;
	}
	taos_links_free(v->page_links[page].items, v->page_links[page].count);
	v->page_links[page].items = links;
	v->page_links[page].count = count;
	v->page_links[page].loaded = true;
}

bool taos_viewer_has_page_links(const struct taos_viewer *v, int page)
{
	if (v == NULL || v->page_links == NULL || page < 0 ||
		page >= v->page_links_n)
		return false;
	return v->page_links[page].loaded;
}

const struct taos_link *taos_viewer_link_at(const struct taos_viewer *v,
	int cx, int cy, int *page_out, int *index_out)
{
	if (page_out != NULL)
		*page_out = -1;
	if (index_out != NULL)
		*index_out = -1;
	if (v == NULL || v->page_links == NULL)
		return NULL;
	int page = -1;
	double px = 0, py = 0;
	if (!taos_viewer_canvas_to_pt(v, cx, cy, -1, &page, &px, &py))
		return NULL;
	if (page < 0 || page >= v->page_links_n || !v->page_links[page].loaded)
		return NULL;
	const struct taos_page_links *pl = &v->page_links[page];
	for (int i = 0; i < pl->count; i++) {
		const struct taos_rect_pt *r = &pl->items[i].rect;
		if (px >= r->x1 && px <= r->x2 && py >= r->y1 && py <= r->y2) {
			if (page_out != NULL)
				*page_out = page;
			if (index_out != NULL)
				*index_out = i;
			return &pl->items[i];
		}
	}
	return NULL;
}

bool taos_viewer_key_cp(struct taos_viewer *v, uint32_t key, unsigned mods,
	uint32_t cp)
{
	if (v == NULL)
		return false;
	tam_key_event_t ev;
	if (!taos_key_from_atom(key, mods, cp, &ev))
		return false;
	if (v->actions != NULL) {
		bool second = tam_tui_press_waiting(&v->press);
		const char *id = tam_tui_actions_press(v->actions,
			TAOS_TUI_VIEW, &v->press, &ev);
		if (id == NULL && (second || tam_tui_press_waiting(&v->press)))
			return true;
		if (id != NULL) {
			dispatch_action(v, id);
			return true;
		}
	}
	return false;
}

bool taos_viewer_key(struct taos_viewer *v, uint32_t key, unsigned mods)
{
	return taos_viewer_key_cp(v, key, mods, 0);
}
