/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Document access through the system Poppler C API (poppler-glib).
 * Poppler handles stay in this module; callers see only taos_image. */
#define _GNU_SOURCE 1
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cairo.h>
#include <glib.h>
#include <poppler.h>

#include "document.h"

struct taos_document {
	PopplerDocument *doc;
	char *path;
};

static void set_err(char *err, size_t errsz, const char *msg)
{
	if (err != NULL && errsz > 0)
		snprintf(err, errsz, "%s", msg != NULL ? msg : "unknown error");
}

enum taos_open_status taos_document_open(const char *path,
	const char *password, taos_document **out, char *err, size_t errsz)
{
	if (out != NULL)
		*out = NULL;
	if (path == NULL || path[0] == '\0') {
		set_err(err, errsz, "no file path given");
		return TAOS_OPEN_NO_FILE;
	}
	/* A missing path is a plainer message than Poppler's. */
	FILE *probe = fopen(path, "rb");
	if (probe == NULL) {
		set_err(err, errsz,
			errno == ENOENT ? "No such file" : strerror(errno));
		return TAOS_OPEN_NO_FILE;
	}
	fclose(probe);

	/* g_filename_to_uri needs an absolute path. */
	char *absolute = realpath(path, NULL);
	char *uri = g_filename_to_uri(absolute != NULL ? absolute : path, NULL,
		NULL);
	free(absolute);
	if (uri == NULL) {
		set_err(err, errsz, "path cannot be converted to a URI");
		return TAOS_OPEN_ERROR;
	}
	GError *gerr = NULL;
	PopplerDocument *doc = poppler_document_new_from_file(uri, password,
		&gerr);
	g_free(uri);
	if (doc == NULL) {
		enum taos_open_status st = TAOS_OPEN_ERROR;
		if (gerr != NULL && g_error_matches(gerr, POPPLER_ERROR,
				POPPLER_ERROR_ENCRYPTED))
			st = TAOS_OPEN_NEEDS_PASSWORD;
		else if (gerr != NULL && g_error_matches(gerr, POPPLER_ERROR,
				POPPLER_ERROR_DAMAGED))
			st = TAOS_OPEN_DAMAGED;
		set_err(err, errsz, gerr != NULL ? gerr->message
					 : "could not open document");
		if (gerr != NULL)
			g_error_free(gerr);
		return st;
	}
	taos_document *d = calloc(1, sizeof(*d));
	if (d == NULL) {
		g_object_unref(doc);
		set_err(err, errsz, "out of memory");
		return TAOS_OPEN_ERROR;
	}
	d->doc = doc;
	d->path = strdup(path);
	if (out != NULL)
		*out = d;
	return TAOS_OPEN_OK;
}

void taos_document_free(taos_document *doc)
{
	if (doc == NULL)
		return;
	if (doc->doc != NULL)
		g_object_unref(doc->doc);
	free(doc->path);
	free(doc);
}

const char *taos_document_path(const taos_document *doc)
{
	return doc != NULL ? doc->path : NULL;
}

int taos_document_n_pages(const taos_document *doc)
{
	if (doc == NULL || doc->doc == NULL)
		return 0;
	return poppler_document_get_n_pages(doc->doc);
}

static PopplerPage *get_page(const taos_document *doc, int page)
{
	if (doc == NULL || doc->doc == NULL || page < 0 ||
		page >= poppler_document_get_n_pages(doc->doc))
		return NULL;
	return poppler_document_get_page(doc->doc, page);
}

bool taos_document_page_size(const taos_document *doc, int page,
	double *width_pt, double *height_pt)
{
	PopplerPage *p = get_page(doc, page);
	if (p == NULL)
		return false;
	double w = 0, h = 0;
	poppler_page_get_size(p, &w, &h);
	g_object_unref(p);
	if (width_pt != NULL)
		*width_pt = w;
	if (height_pt != NULL)
		*height_pt = h;
	return w > 0 && h > 0;
}

bool taos_document_page_sizes(const taos_document *doc,
	double **widths_out, double **heights_out, int *pages_out)
{
	if (widths_out != NULL)
		*widths_out = NULL;
	if (heights_out != NULL)
		*heights_out = NULL;
	if (pages_out != NULL)
		*pages_out = 0;
	if (doc == NULL || doc->doc == NULL || widths_out == NULL ||
		heights_out == NULL || pages_out == NULL)
		return false;
	int n = poppler_document_get_n_pages(doc->doc);
	if (n <= 0)
		return false;
	double *ws = malloc((size_t)n * sizeof(double));
	double *hs = malloc((size_t)n * sizeof(double));
	if (ws == NULL || hs == NULL) {
		free(ws);
		free(hs);
		return false;
	}
	for (int i = 0; i < n; i++) {
		if (!taos_document_page_size(doc, i, &ws[i], &hs[i]) ||
			!(ws[i] > 0) || !(hs[i] > 0)) {
			free(ws);
			free(hs);
			return false;
		}
	}
	*widths_out = ws;
	*heights_out = hs;
	*pages_out = n;
	return true;
}

/* Bound a render: a page (or tile) scaled past this is refused
 * rather than allocating without limit on a hostile page size. */
#define TAOS_MAX_RENDER_PIXELS (64u * 1024u * 1024u)

/* Shared core: render the displayed-space rectangle (tx, ty, tw,
 * th), or the whole displayed page when whole is true. A whole
 * render is bounded by TAOS_MAX_RENDER_PIXELS; a tile is bounded
 * itself but the page behind it is not, which is what lets
 * oversized pages render tile by tile. Either way the tile/page
 * rectangle must lie inside the displayed page. */
static bool render_region(const taos_document *doc, int page,
	double scale, int rotation, bool whole, int tx, int ty, int tw,
	int th, struct taos_image *img, char *err, size_t errsz)
{
	if (img != NULL)
		memset(img, 0, sizeof(*img));
	int rot = ((rotation % 360) + 360) % 360;
	if (img == NULL || !(scale > 0) || !isfinite(scale) ||
		rot % 90 != 0 ||
		(!whole && (tx < 0 || ty < 0 || tw < 1 || th < 1))) {
		set_err(err, errsz, "invalid render request");
		return false;
	}
	PopplerPage *p = get_page(doc, page);
	if (p == NULL) {
		set_err(err, errsz, "no such page");
		return false;
	}
	double pw = 0, ph = 0;
	poppler_page_get_size(p, &pw, &ph);
	if (!(pw > 0) || !(ph > 0)) {
		g_object_unref(p);
		set_err(err, errsz, "page has no size");
		return false;
	}
	/* The unturned device size, then the displayed size after
	 * the view turn: 90/270 swap width and height. */
	double udw = ceil(pw * scale), udh = ceil(ph * scale);
	bool swapped = rot == 90 || rot == 270;
	double dw = swapped ? udh : udw, dh = swapped ? udw : udh;
	if (dw < 1 || dh < 1 || dw > INT_MAX || dh > INT_MAX ||
		udw > INT_MAX || udh > INT_MAX) {
		g_object_unref(p);
		set_err(err, errsz, "page render is too large");
		return false;
	}
	int w = whole ? (int)dw : tw, h = whole ? (int)dh : th;
	int uw = (int)udw, uh = (int)udh;
	if (whole) {
		if (dw > TAOS_MAX_RENDER_PIXELS ||
			dh > TAOS_MAX_RENDER_PIXELS ||
			dw * dh > (double)TAOS_MAX_RENDER_PIXELS) {
			g_object_unref(p);
			set_err(err, errsz, "page render is too large");
			return false;
		}
	} else {
		if ((double)tw * (double)th >
				(double)TAOS_MAX_RENDER_PIXELS ||
			(long long)tx + tw > (long long)dw ||
			(long long)ty + th > (long long)dh) {
			g_object_unref(p);
			set_err(err, errsz, "tile is outside the page");
			return false;
		}
	}
	cairo_surface_t *surface =
		cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surface);
		g_object_unref(p);
		set_err(err, errsz, "could not allocate page image");
		return false;
	}
	cairo_t *cr = cairo_create(surface);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	if (!whole) {
		/* Clip to the tile surface in device space (the
		 * clip is snapshotted now, before later transforms),
		 * then shift the displayed page so the tile lands
		 * at the surface origin. */
		cairo_rectangle(cr, 0, 0, tw, th);
		cairo_clip(cr);
		cairo_translate(cr, -(double)tx, -(double)ty);
	}
	/* Turn the page clockwise by the view rotation in device
	 * space (Cairo's y grows downward, so a positive angle is
	 * clockwise), then scale points to device pixels. Poppler
	 * draws the page as displayed (its own /Rotate applied)
	 * into this transform. The turn geometry is the full
	 * displayed page (dw, dh), not the tile surface. */
	switch (rot) {
	case 90:
		cairo_translate(cr, dw, 0);
		cairo_rotate(cr, M_PI_2);
		break;
	case 180:
		cairo_translate(cr, uw, uh);
		cairo_rotate(cr, M_PI);
		break;
	case 270:
		cairo_translate(cr, 0, dh);
		cairo_rotate(cr, -M_PI_2);
		break;
	default:
		break;
	}
	cairo_scale(cr, scale, scale);
	poppler_page_render(p, cr);
	cairo_destroy(cr);
	g_object_unref(p);

	/* Copy into a tightly packed, owned buffer. The Cairo surface is
	 * only borrowed here; the copy is the published image. */
	int stride = cairo_image_surface_get_stride(surface) /
		(int)sizeof(uint32_t);
	uint32_t *px = malloc((size_t)w * (size_t)h * sizeof(uint32_t));
	if (px == NULL) {
		cairo_surface_destroy(surface);
		set_err(err, errsz, "out of memory");
		return false;
	}
	const uint8_t *data = cairo_image_surface_get_data(surface);
	for (int y = 0; y < h; y++)
		memcpy(px + (size_t)y * (size_t)w,
			data + (size_t)y * (size_t)stride * sizeof(uint32_t),
			(size_t)w * sizeof(uint32_t));
	cairo_surface_destroy(surface);
	img->px = px;
	img->w = w;
	img->h = h;
	img->stride = w;
	return true;
}

bool taos_document_render(const taos_document *doc, int page, double scale,
	int rotation, struct taos_image *img, char *err, size_t errsz)
{
	return render_region(doc, page, scale, rotation, true, 0, 0, 0, 0,
		img, err, errsz);
}

bool taos_document_render_tile(const taos_document *doc, int page,
	double scale, int rotation, int x, int y, int w, int h,
	struct taos_image *img, char *err, size_t errsz)
{
	return render_region(doc, page, scale, rotation, false, x, y, w,
		h, img, err, errsz);
}

char *taos_document_page_text(const taos_document *doc, int page)
{
	PopplerPage *p = get_page(doc, page);
	if (p == NULL)
		return NULL;
	char *text = poppler_page_get_text(p);
	g_object_unref(p);
	return text;
}

void taos_image_free(struct taos_image *img)
{
	if (img == NULL)
		return;
	free(img->px);
	memset(img, 0, sizeof(*img));
}

