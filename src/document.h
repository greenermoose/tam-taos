/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Document access: the only module that talks to Poppler.
 *
 * A document is opened by local path, optionally with a password.
 * Rendering publishes an immutable pixel image: the caller owns the
 * pixel buffer and must free it with taos_image_free. Pixels are
 * 0xAARRGGBB words (see arch/data-structures.md), stride in pixels. */
#ifndef TAOS_DOCUMENT_H
#define TAOS_DOCUMENT_H

#include <stdbool.h>
#include <stdint.h>

typedef struct taos_document taos_document;

struct taos_image {
	uint32_t *px; /* 0xAARRGGBB, premultiplied alpha (Cairo ARGB32) */
	int w, h;
	int stride; /* pixels */
};

enum taos_open_status {
	TAOS_OPEN_OK = 0,
	TAOS_OPEN_NEEDS_PASSWORD, /* encrypted; retry with a password */
	TAOS_OPEN_NO_FILE,        /* missing or unreadable */
	TAOS_OPEN_DAMAGED,        /* not a PDF Poppler can read */
	TAOS_OPEN_ERROR
};

/* Open the PDF at path. password may be NULL. On TAOS_OPEN_OK *out is
 * set and the caller frees it with taos_document_free. On other
 * results *out is NULL and, when err is non-NULL, err holds a short
 * human-readable message (truncated to errsz). */
enum taos_open_status taos_document_open(const char *path,
	const char *password, taos_document **out, char *err, size_t errsz);

void taos_document_free(taos_document *doc);
const char *taos_document_path(const taos_document *doc);
int taos_document_n_pages(const taos_document *doc);

/* Page size in PDF points (1/72 inch) as Poppler displays the
 * page: a page's own /Rotate is already folded in (a portrait
 * mediabox rotated 90 degrees reports landscape). View rotation
 * is the viewer's business, applied on top of this size at render
 * time. Returns false for an out-of-range page. */
bool taos_document_page_size(const taos_document *doc, int page,
	double *width_pt, double *height_pt);

/* Sizes of every page, in points, for the viewer's stack layout.
 * On success the width and height outputs are arrays of *pages_out
 * doubles owned by the caller (free with free()). Returns false,
 * with both outputs NULL, when any page has no positive size. */
bool taos_document_page_sizes(const taos_document *doc,
	double **widths_out, double **heights_out, int *pages_out);

/* Render a page scaled by scale (1.0 = point size in pixels, so 2.0
 * is 144 dpi) and turned clockwise by rotation degrees. Rotation
 * is normalised to 0/90/180/270 (45 is an error); at 90/270 the
 * image dimensions swap. The image is filled white first, then
 * the page is drawn over it. Returns false on error, with err
 * set as above. */
bool taos_document_render(const taos_document *doc, int page, double scale,
	int rotation, struct taos_image *img, char *err, size_t errsz);

/* Render one tile of a page: the w by h device-pixel rectangle at
 * (x, y) in the displayed (post-rotation) page image at scale and
 * rotation, exactly as taos_document_render would produce those
 * pixels. The tile must lie wholly inside the displayed page and
 * is itself bounded like a whole render; the page as a whole has
 * no pixel cap here, so oversized pages render tile by tile.
 * Returns false on error, with err set as above. */
bool taos_document_render_tile(const taos_document *doc, int page,
	double scale, int rotation, int x, int y, int w, int h,
	struct taos_image *img, char *err, size_t errsz);

/* Extracted page text (owned by the caller), or NULL. */
char *taos_document_page_text(const taos_document *doc, int page);

void taos_image_free(struct taos_image *img);

#endif
