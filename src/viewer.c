/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Viewer widgets and the page canvas draw callback. */
#include <string.h>

#include "viewer.h"

static void draw_canvas(atom_widget *canvas, struct atom_surface *s,
	struct atom_rect area, void *data)
{
	(void)canvas;
	struct taos_viewer *v = data;
	/* Backdrop, then the page image centred in the canvas. Page
	 * pixels are opaque (white-filled by the document module), so a
	 * plain copy is correct; no blending is needed. */
	atom_draw_fill(s, area, ATOM_RGB(0x2b, 0x2b, 0x2b));
	struct taos_image *img = &v->image;
	if (img->px == NULL || img->w <= 0 || img->h <= 0)
		return;
	int ox = area.x + (area.w - img->w) / 2;
	int oy = area.y + (area.h - img->h) / 2;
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

void taos_viewer_build(struct taos_viewer *v, atom_widget *win,
	const char *initial_path, atom_cb on_open, void *data)
{
	memset(v, 0, sizeof(*v));
	atom_widget *box = atom_box_add(win, ATOM_VERTICAL);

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
	v->status = atom_label_add(box, "Open a PDF to begin.");
	v->canvas = atom_canvas_add(box, draw_canvas, v);
	atom_expand(v->canvas, 1, 1);
	/* A canvas takes the size atom_min_size gives it (tam-atom
	 * canvas measure is zero); PH02 fits it to the window. */
	atom_min_size(v->canvas, 1000, 680);
}

void taos_viewer_free(struct taos_viewer *v)
{
	if (v == NULL)
		return;
	taos_image_free(&v->image);
	memset(v, 0, sizeof(*v));
}

void taos_viewer_set_image(struct taos_viewer *v, struct taos_image *img)
{
	if (v == NULL || img == NULL)
		return;
	taos_image_free(&v->image);
	v->image = *img;
	memset(img, 0, sizeof(*img));
	if (v->canvas != NULL)
		atom_canvas_redraw(v->canvas);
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
