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
	char *raw = poppler_page_get_text(p);
	g_object_unref(p);
	if (raw == NULL)
		return NULL;
	char *copy = strdup(raw);
	g_free(raw);
	return copy;
}

bool taos_document_can_copy(const taos_document *doc)
{
	if (doc == NULL || doc->doc == NULL)
		return false;
	PopplerPermissions perm = poppler_document_get_permissions(doc->doc);
	return (perm & POPPLER_PERMISSIONS_OK_TO_COPY) != 0;
}

bool taos_document_page_has_text(const taos_document *doc, int page)
{
	PopplerPage *p = get_page(doc, page);
	if (p == NULL)
		return false;
	PopplerRectangle *rects = NULL;
	guint n = 0;
	gboolean ok = poppler_page_get_text_layout(p, &rects, &n);
	g_free(rects);
	if (!ok || n == 0) {
		g_object_unref(p);
		return false;
	}
	char *text = poppler_page_get_text(p);
	g_object_unref(p);
	if (text == NULL)
		return false;
	bool has = false;
	for (const unsigned char *s = (const unsigned char *)text; *s != '\0';
		s++) {
		if (*s > ' ') {
			has = true;
			break;
		}
	}
	g_free(text);
	return has;
}

char *taos_document_page_label(const taos_document *doc, int page)
{
	PopplerPage *p = get_page(doc, page);
	if (p == NULL)
		return NULL;
	gchar *lbl = poppler_page_get_label(p);
	g_object_unref(p);
	if (lbl == NULL || lbl[0] == '\0') {
		g_free(lbl);
		return NULL;
	}
	char *copy = strdup(lbl);
	g_free(lbl);
	return copy;
}

bool taos_document_resolve_page(const taos_document *doc, const char *query,
	int *page_out)
{
	if (page_out != NULL)
		*page_out = -1;
	if (doc == NULL || doc->doc == NULL || query == NULL)
		return false;
	while (*query == ' ' || *query == '\t' || *query == '\n' ||
		*query == '\r')
		query++;
	size_t len = strlen(query);
	while (len > 0 && (query[len - 1] == ' ' || query[len - 1] == '\t' ||
				  query[len - 1] == '\n' ||
				  query[len - 1] == '\r'))
		len--;
	if (len == 0 || len >= 128)
		return false;
	char buf[128];
	memcpy(buf, query, len);
	buf[len] = '\0';

	PopplerPage *p = poppler_document_get_page_by_label(doc->doc, buf);
	if (p != NULL) {
		int idx = poppler_page_get_index(p);
		g_object_unref(p);
		if (idx >= 0 && idx < poppler_document_get_n_pages(doc->doc)) {
			if (page_out != NULL)
				*page_out = idx;
			return true;
		}
	}

	int n_pages = poppler_document_get_n_pages(doc->doc);
	if (n_pages <= 0)
		return false;
	char *end = NULL;
	errno = 0;
	long num = strtol(buf, &end, 10);
	if (errno == 0 && end != buf && *end == '\0' && num >= 1 &&
		num <= n_pages) {
		if (page_out != NULL)
			*page_out = (int)(num - 1);
		return true;
	}
	return false;
}

static struct taos_rect_pt rect_from_pdf(double page_h,
	const PopplerRectangle *r)
{
	struct taos_rect_pt out;
	double x1 = r->x1 <= r->x2 ? r->x1 : r->x2;
	double x2 = r->x1 <= r->x2 ? r->x2 : r->x1;
	double y1 = page_h - (r->y1 >= r->y2 ? r->y1 : r->y2);
	double y2 = page_h - (r->y1 <= r->y2 ? r->y1 : r->y2);
	out.x1 = x1;
	out.y1 = y1;
	out.x2 = x2;
	out.y2 = y2;
	return out;
}

bool taos_document_find_page(const taos_document *doc, int page,
	const char *query, struct taos_find_match **matches_out,
	int *match_count_out, struct taos_rect_pt **rects_out,
	int *rect_count_out)
{
	if (matches_out != NULL)
		*matches_out = NULL;
	if (match_count_out != NULL)
		*match_count_out = 0;
	if (rects_out != NULL)
		*rects_out = NULL;
	if (rect_count_out != NULL)
		*rect_count_out = 0;
	if (doc == NULL || doc->doc == NULL || query == NULL ||
		query[0] == '\0')
		return false;
	PopplerPage *p = get_page(doc, page);
	if (p == NULL)
		return false;
	double pw = 0, ph = 0;
	poppler_page_get_size(p, &pw, &ph);
	GList *list = poppler_page_find_text_with_options(p, query,
		POPPLER_FIND_MULTILINE);
	g_object_unref(p);
	if (list == NULL)
		return true;

	int n_rects = (int)g_list_length(list);
	struct taos_rect_pt *rects =
		calloc((size_t)n_rects, sizeof(*rects));
	struct taos_find_match *matches =
		calloc((size_t)n_rects, sizeof(*matches));
	if (rects == NULL || matches == NULL) {
		free(rects);
		free(matches);
		g_list_free_full(list, (GDestroyNotify)poppler_rectangle_free);
		return false;
	}

	int ri = 0, mi = 0;
	bool continued = false;
	for (GList *it = list; it != NULL; it = it->next) {
		const PopplerRectangle *r = it->data;
		rects[ri] = rect_from_pdf(ph, r);
		if (!continued) {
			matches[mi].page = page;
			matches[mi].first_rect = ri;
			matches[mi].rect_count = 1;
			mi++;
		} else if (mi > 0) {
			matches[mi - 1].rect_count++;
		}
		continued = poppler_rectangle_find_get_match_continued(r) !=
			FALSE;
		ri++;
	}
	g_list_free_full(list, (GDestroyNotify)poppler_rectangle_free);

	if (matches_out != NULL)
		*matches_out = matches;
	else
		free(matches);
	if (match_count_out != NULL)
		*match_count_out = mi;
	if (rects_out != NULL)
		*rects_out = rects;
	else
		free(rects);
	if (rect_count_out != NULL)
		*rect_count_out = ri;
	return true;
}

char *taos_document_selected_text(const taos_document *doc, int page,
	struct taos_rect_pt selection)
{
	PopplerPage *p = get_page(doc, page);
	if (p == NULL)
		return NULL;
	PopplerRectangle r = {
		.x1 = selection.x1,
		.y1 = selection.y1,
		.x2 = selection.x2,
		.y2 = selection.y2,
	};
	char *raw = poppler_page_get_selected_text(p, POPPLER_SELECTION_GLYPH,
		&r);
	g_object_unref(p);
	if (raw == NULL)
		return NULL;
	if (raw[0] == '\0') {
		g_free(raw);
		return NULL;
	}
	char *copy = strdup(raw);
	g_free(raw);
	return copy;
}

bool taos_document_selection_rects(const taos_document *doc, int page,
	struct taos_rect_pt selection, struct taos_rect_pt **rects_out,
	int *rect_count_out)
{
	if (rects_out != NULL)
		*rects_out = NULL;
	if (rect_count_out != NULL)
		*rect_count_out = 0;
	PopplerPage *p = get_page(doc, page);
	if (p == NULL)
		return false;
	const double scale = 100.0;
	PopplerRectangle r = {
		.x1 = selection.x1,
		.y1 = selection.y1,
		.x2 = selection.x2,
		.y2 = selection.y2,
	};
	cairo_region_t *reg = poppler_page_get_selected_region(p, scale,
		POPPLER_SELECTION_GLYPH, &r);
	g_object_unref(p);
	if (reg == NULL)
		return true;
	int n = cairo_region_num_rectangles(reg);
	if (n <= 0) {
		cairo_region_destroy(reg);
		return true;
	}
	struct taos_rect_pt *rects = calloc((size_t)n, sizeof(*rects));
	if (rects == NULL) {
		cairo_region_destroy(reg);
		return false;
	}
	for (int i = 0; i < n; i++) {
		cairo_rectangle_int_t cr;
		cairo_region_get_rectangle(reg, i, &cr);
		rects[i].x1 = (double)cr.x / scale;
		rects[i].y1 = (double)cr.y / scale;
		rects[i].x2 = (double)(cr.x + cr.width) / scale;
		rects[i].y2 = (double)(cr.y + cr.height) / scale;
	}
	cairo_region_destroy(reg);
	if (rects_out != NULL)
		*rects_out = rects;
	else
		free(rects);
	if (rect_count_out != NULL)
		*rect_count_out = n;
	return true;
}

static bool uri_scheme_allowed(const char *uri)
{
	if (uri == NULL)
		return false;
	return g_ascii_strncasecmp(uri, "http://", 7) == 0 ||
		g_ascii_strncasecmp(uri, "https://", 8) == 0 ||
		g_ascii_strncasecmp(uri, "mailto:", 7) == 0;
}

static char *format_dest_note(const taos_document *doc, int dest_page)
{
	char *lbl = taos_document_page_label(doc, dest_page);
	char buf[128];
	if (lbl != NULL) {
		char num[32];
		snprintf(num, sizeof(num), "%d", dest_page + 1);
		if (strcmp(lbl, num) != 0)
			snprintf(buf, sizeof(buf), "Page %d (%s)",
				dest_page + 1, lbl);
		else
			snprintf(buf, sizeof(buf), "Page %d", dest_page + 1);
		free(lbl);
	} else {
		snprintf(buf, sizeof(buf), "Page %d", dest_page + 1);
	}
	return strdup(buf);
}

bool taos_document_page_links(const taos_document *doc, int page,
	struct taos_link **links_out, int *count_out)
{
	if (links_out != NULL)
		*links_out = NULL;
	if (count_out != NULL)
		*count_out = 0;
	if (doc == NULL || doc->doc == NULL)
		return false;
	PopplerPage *p = get_page(doc, page);
	if (p == NULL)
		return false;
	double pw = 0, ph = 0;
	poppler_page_get_size(p, &pw, &ph);
	GList *list = poppler_page_get_link_mapping(p);
	g_object_unref(p);
	if (list == NULL)
		return true;

	int n_pages = poppler_document_get_n_pages(doc->doc);
	int n = (int)g_list_length(list);
	struct taos_link *links = calloc((size_t)n, sizeof(*links));
	if (links == NULL) {
		poppler_page_free_link_mapping(list);
		return false;
	}
	int i = 0;
	for (GList *it = list; it != NULL; it = it->next, i++) {
		const PopplerLinkMapping *m = it->data;
		links[i].rect = rect_from_pdf(ph, &m->area);
		links[i].dest_page = -1;
		links[i].dest_y_pt = -1.0;
		const PopplerAction *a = m->action;
		if (a == NULL || a->type == POPPLER_ACTION_NONE) {
			links[i].kind = TAOS_LINK_UNSUPPORTED;
			links[i].note = strdup("Empty link action");
			continue;
		}
		switch (a->type) {
		case POPPLER_ACTION_GOTO_DEST: {
			const PopplerDest *d = a->goto_dest.dest;
			PopplerDest *resolved = NULL;
			if (d != NULL && d->type == POPPLER_DEST_NAMED &&
				d->named_dest != NULL) {
				resolved = poppler_document_find_dest(doc->doc,
					d->named_dest);
				d = resolved;
			}
			int target = d != NULL ? d->page_num - 1 : -1;
			if (target >= 0 && target < n_pages) {
				links[i].kind = TAOS_LINK_GOTO_PAGE;
				links[i].dest_page = target;
				if (d->change_top) {
					double dh = 0;
					if (taos_document_page_size(doc, target,
							NULL, &dh) &&
						dh > 0) {
						double y = dh - d->top;
						if (y < 0)
							y = 0;
						if (y > dh)
							y = dh;
						links[i].dest_y_pt = y;
					}
				}
				links[i].note = format_dest_note(doc, target);
			} else {
				links[i].kind = TAOS_LINK_UNSUPPORTED;
				links[i].note = strdup(
					"Link destination not found");
			}
			if (resolved != NULL)
				poppler_dest_free(resolved);
			break;
		}
		case POPPLER_ACTION_NAMED: {
			const char *nm = a->named.named_dest;
			int target = -1;
			if (nm != NULL) {
				if (strcmp(nm, "FirstPage") == 0)
					target = 0;
				else if (strcmp(nm, "LastPage") == 0)
					target = n_pages - 1;
				else if (strcmp(nm, "PrevPage") == 0)
					target = page > 0 ? page - 1 : 0;
				else if (strcmp(nm, "NextPage") == 0)
					target = page + 1 < n_pages
						? page + 1
						: page;
			}
			if (target >= 0 && target < n_pages) {
				links[i].kind = TAOS_LINK_GOTO_PAGE;
				links[i].dest_page = target;
				links[i].note = format_dest_note(doc, target);
			} else {
				links[i].kind = TAOS_LINK_UNSUPPORTED;
				links[i].note = strdup(
					"Unsupported named link action");
			}
			break;
		}
		case POPPLER_ACTION_URI: {
			const char *uri = a->uri.uri;
			if (uri_scheme_allowed(uri)) {
				links[i].kind = TAOS_LINK_URI;
				links[i].uri = strdup(uri);
				size_t len = strlen(uri) + 20;
				links[i].note = malloc(len);
				if (links[i].note != NULL)
					snprintf(links[i].note, len,
						"External link: %s", uri);
			} else {
				links[i].kind = TAOS_LINK_UNSUPPORTED;
				links[i].note = strdup(
					"Blocked unsafe link scheme");
			}
			break;
		}
		case POPPLER_ACTION_JAVASCRIPT:
			links[i].kind = TAOS_LINK_UNSUPPORTED;
			links[i].note = strdup(
				"JavaScript actions are disabled");
			break;
		case POPPLER_ACTION_GOTO_REMOTE:
			links[i].kind = TAOS_LINK_UNSUPPORTED;
			links[i].note = strdup(
				"Links to other files are not opened automatically");
			break;
		case POPPLER_ACTION_LAUNCH:
			links[i].kind = TAOS_LINK_UNSUPPORTED;
			links[i].note = strdup("Launch actions are disabled");
			break;
		default:
			links[i].kind = TAOS_LINK_UNSUPPORTED;
			links[i].note = strdup("Unsupported link action");
			break;
		}
	}
	poppler_page_free_link_mapping(list);
	if (links_out != NULL)
		*links_out = links;
	else
		taos_links_free(links, n);
	if (count_out != NULL)
		*count_out = n;
	return true;
}

void taos_links_free(struct taos_link *links, int count)
{
	if (links == NULL)
		return;
	for (int i = 0; i < count; i++) {
		free(links[i].uri);
		free(links[i].note);
	}
	free(links);
}

void taos_image_free(struct taos_image *img)
{
	if (img == NULL)
		return;
	free(img->px);
	memset(img, 0, sizeof(*img));
}

