/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Viewer widgets, view state, and the page canvas draw/input
 * callbacks. The viewer never renders pages itself: it tracks the
 * desired page/scale/scroll and asks main.c (through on_view) for a
 * worker render whenever that desire changes. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "viewer.h"

/* Zoom limits in device pixels per point (1.0 = 72 dpi). Document
 * rendering additionally refuses images over 64 megapixels. */
#define TAOS_MIN_SCALE 0.05
#define TAOS_MAX_SCALE 16.0
#define TAOS_ZOOM_FACTOR 1.25
/* Nominal canvas for fit before the first draw records a real one. */
#define TAOS_NOMINAL_W 1000.0
#define TAOS_NOMINAL_H 680.0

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

double taos_viewer_desired_scale(const struct taos_viewer *v)
{
	if (v == NULL)
		return 0;
	if (v->mode == TAOS_ZOOM)
		return clamp_scale(v->zoom_scale);
	if (!(v->page_w_pt > 0) || !(v->page_h_pt > 0))
		return 0;
	double vw = v->view_w > 0 ? (double)v->view_w : TAOS_NOMINAL_W;
	double vh = v->view_h > 0 ? (double)v->view_h : TAOS_NOMINAL_H;
	if (v->mode == TAOS_FIT_WIDTH)
		return clamp_scale(vw / v->page_w_pt);
	double sx = vw / v->page_w_pt;
	double sy = vh / v->page_h_pt;
	return clamp_scale(sx < sy ? sx : sy);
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
		if (s > 0)
			snprintf(buf, sizeof(buf), "%d%%", (int)(s * 100.0 + 0.5));
		else
			snprintf(buf, sizeof(buf), "--%%");
		atom_label_text_set(v->zoom_label, buf);
	}
}

/* Ask main.c for a render, unless this exact view was already
 * requested. A desired scale of 0 (page size unknown) never
 * notifies; the open result re-requests once sizes are known. */
static void notify_view(struct taos_viewer *v)
{
	if (v->on_view == NULL || v->pages <= 0)
		return;
	double s = taos_viewer_desired_scale(v);
	if (s <= 0)
		return;
	if (v->notified_page == v->page && !scale_differs(s, v->notified_scale))
		return;
	v->notified_page = v->page;
	v->notified_scale = s;
	sync_labels(v);
	v->on_view(v->view_data);
}

static void redraw(struct taos_viewer *v)
{
	if (v->canvas != NULL)
		atom_canvas_redraw(v->canvas);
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
	/* Backdrop, then the page image. Page pixels are opaque
	 * (white-filled by the document module), so a plain copy is
	 * correct; no blending is needed. */
	atom_draw_fill(s, area, ATOM_RGB(0x2b, 0x2b, 0x2b));
	struct taos_image *img = &v->image;
	if (img->px == NULL || img->w <= 0 || img->h <= 0)
		return;
	/* Centre when the image fits; otherwise show the scrolled
	 * window into it, clamped so no backdrop shows past an edge. */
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
	/* Clip to the canvas and to the surface itself: the compositor
	 * may give a shorter or narrower configure than the canvas geom
	 * (a 704-high window for a 680-high canvas at y=80), and writing
	 * past s->h would fault. */
	int vx0 = area.x > 0 ? area.x : 0;
	int vy0 = area.y > 0 ? area.y : 0;
	int vx1 = area.x + area.w < s->w ? area.x + area.w : s->w;
	int vy1 = area.y + area.h < s->h ? area.y + area.h : s->h;
	for (int y = 0; y < img->h; y++) {
		int dy = oy + y;
		if (dy < vy0 || dy >= vy1)
			continue;
		int dx0 = ox > vx0 ? ox : vx0;
		int dend = ox + img->w < vx1 ? ox + img->w : vx1;
		int n = dend - dx0;
		if (n <= 0)
			continue;
		int x0 = dx0 - ox;
		memcpy(s->px + (size_t)dy * (size_t)s->stride + (size_t)dx0,
			img->px + (size_t)y * (size_t)img->stride + (size_t)x0,
			(size_t)n * sizeof(uint32_t));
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

void taos_viewer_build(struct taos_viewer *v, atom_widget *win,
	const char *initial_path, atom_cb on_open, void *data,
	taos_view_cb on_view, void *view_data)
{
	memset(v, 0, sizeof(*v));
	v->mode = TAOS_FIT_PAGE;
	v->zoom_scale = 1.0;
	v->rendered_page = -1;
	v->notified_page = -1;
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
	taos_image_free(&v->image);
	memset(v, 0, sizeof(*v));
}

void taos_viewer_set_image(struct taos_viewer *v, struct taos_image *img,
	int page, double scale)
{
	if (v == NULL || img == NULL)
		return;
	taos_image_free(&v->image);
	v->image = *img;
	memset(img, 0, sizeof(*img));
	v->page = page;
	v->rendered_page = page;
	v->rendered_scale = scale;
	sync_labels(v);
	redraw(v);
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
	v->pages = 0;
	v->page = 0;
	v->page_w_pt = v->page_h_pt = 0;
	v->mode = TAOS_FIT_PAGE;
	v->scroll_x = v->scroll_y = 0;
	v->rendered_page = -1;
	v->rendered_scale = 0;
	v->notified_page = -1;
	v->notified_scale = 0;
	sync_labels(v);
}

void taos_viewer_set_document(struct taos_viewer *v, int pages)
{
	if (v == NULL)
		return;
	v->pages = pages > 0 ? pages : 0;
	if (v->pages == 0)
		v->page = 0;
	else if (v->page > v->pages - 1)
		v->page = v->pages - 1;
	if (v->page < 0)
		v->page = 0;
	sync_labels(v);
}

void taos_viewer_set_page_size(struct taos_viewer *v, double w_pt, double h_pt)
{
	if (v == NULL)
		return;
	v->page_w_pt = w_pt;
	v->page_h_pt = h_pt;
	sync_labels(v);
}

int taos_viewer_page(const struct taos_viewer *v)
{
	return v != NULL ? v->page : 0;
}

void taos_viewer_goto_page(struct taos_viewer *v, int page)
{
	if (v == NULL || v->pages <= 0)
		return;
	if (page < 0)
		page = 0;
	if (page > v->pages - 1)
		page = v->pages - 1;
	if (page == v->page && v->rendered_page == page)
		return;
	v->page = page;
	v->scroll_x = v->scroll_y = 0;
	notify_view(v);
	redraw(v);
}

void taos_viewer_set_fit_mode(struct taos_viewer *v, enum taos_fit_mode mode)
{
	if (v == NULL)
		return;
	if (mode == TAOS_ZOOM)
		mode = TAOS_FIT_PAGE;
	if (v->mode == mode && v->rendered_page == v->page)
		return;
	double before = taos_viewer_desired_scale(v);
	v->mode = mode;
	double after = taos_viewer_desired_scale(v);
	/* Keep the same content point roughly under the scroll
	 * origin when the scale changes. */
	if (before > 0 && after > 0 && scale_differs(before, after)) {
		double r = after / before;
		v->scroll_x = (int)(v->scroll_x * r);
		v->scroll_y = (int)(v->scroll_y * r);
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
	double s = base * pow(TAOS_ZOOM_FACTOR, (double)steps);
	s = clamp_scale(s);
	if (v->mode == TAOS_ZOOM && !scale_differs(s, v->zoom_scale))
		return;
	double r = s / base;
	v->mode = TAOS_ZOOM;
	v->zoom_scale = s;
	v->scroll_x = (int)(v->scroll_x * r);
	v->scroll_y = (int)(v->scroll_y * r);
	notify_view(v);
	redraw(v);
}

void taos_viewer_scroll_by(struct taos_viewer *v, int dx, int dy)
{
	if (v == NULL)
		return;
	v->scroll_x += dx;
	v->scroll_y += dy;
	if (v->scroll_x < 0)
		v->scroll_x = 0;
	if (v->scroll_y < 0)
		v->scroll_y = 0;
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
	v->view_w = w;
	v->view_h = h;
	sync_labels(v);
	if (v->mode != TAOS_ZOOM)
		notify_view(v);
}

bool taos_viewer_key(struct taos_viewer *v, uint32_t key, unsigned mods)
{
	(void)mods;
	if (v == NULL)
		return false;
	switch (key) {
	case ATOM_KEY_PAGEDOWN:
	case ATOM_KEY_RIGHT:
	case ATOM_KEY_SPACE:
		taos_viewer_goto_page(v, v->page + 1);
		return true;
	case ATOM_KEY_PAGEUP:
	case ATOM_KEY_LEFT:
		taos_viewer_goto_page(v, v->page - 1);
		return true;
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

