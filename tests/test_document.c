/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Document module tests. Fixtures: fixtures/plain.pdf is an original
 * minimal PDF written for these tests (one 612x792 page, the text
 * "tam-taos fixture" and a blue rectangle); fixtures/password.pdf is
 * the same page encrypted with Ghostscript (user password
 * "taos-test", owner password "taos-owner"). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "document.h"

static int failures;

#define CHECK(cond)                                                        \
	do {                                                               \
		if (!(cond)) {                                             \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,      \
				__LINE__, #cond);                          \
			failures++;                                        \
		}                                                          \
	} while (0)

static char *read_all(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *buf = malloc((size_t)n + 1);
	if (buf == NULL || fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	buf[n] = '\0';
	*len = (size_t)n;
	return buf;
}

/* Bounding box of blue pixels (b high, r and g low), for pinning
 * where an asymmetric mark lands after a render rotation. */
static void blue_bbox(const struct taos_image *img, int *x0, int *y0,
	int *x1, int *y1, int *n)
{
	*x0 = img->w;
	*y0 = img->h;
	*x1 = *y1 = -1;
	*n = 0;
	for (int y = 0; y < img->h; y++)
		for (int x = 0; x < img->w; x++) {
			uint32_t p =
				img->px[(size_t)y * (size_t)img->stride + (size_t)x];
			if ((p & 0xffu) > 0xc0 &&
				((p >> 8) & 0xffu) < 0x40 &&
				((p >> 16) & 0xffu) < 0x40) {
				(*n)++;
				if (x < *x0)
					*x0 = x;
				if (x > *x1)
					*x1 = x;
				if (y < *y0)
					*y0 = y;
				if (y > *y1)
					*y1 = y;
			}
		}
}

/* Tiled assembly must be pixel-identical to the whole-page
 * render at the same scale and rotation, tile grid step odd
 * sizes included so seams land mid-primitive. Returns the
 * number of tiles used, or -1 on any failure (CHECKs inside). */
static int check_tiles_match_whole(taos_document *doc, int page,
	double scale, int rotation, int step_x, int step_y)
{
	char err[256];
	struct taos_image whole = { 0 };
	CHECK(taos_document_render(doc, page, scale, rotation, &whole,
		    err, sizeof(err)));
	if (whole.px == NULL)
		return -1;
	int tiles = 0;
	long bad_rows = 0, bad_pixels = 0;
	for (int ty = 0; ty < whole.h; ty += step_y) {
		int th = whole.h - ty < step_y ? whole.h - ty : step_y;
		for (int tx = 0; tx < whole.w; tx += step_x) {
			int tw = whole.w - tx < step_x
				? whole.w - tx
				: step_x;
			struct taos_image tile = { 0 };
			CHECK(taos_document_render_tile(doc, page, scale,
				    rotation, tx, ty, tw, th, &tile, err,
				    sizeof(err)));
			CHECK(tile.w == tw && tile.h == th &&
				tile.px != NULL);
			if (tile.px != NULL) {
				for (int y = 0; y < th; y++) {
					const uint32_t *trow = tile.px +
						(size_t)y * (size_t)tile.stride;
					const uint32_t *wrow = whole.px +
						(size_t)(ty + y) *
						(size_t)whole.stride +
						(size_t)tx;
					if (memcmp(trow, wrow,
						    (size_t)tw *
						    sizeof(uint32_t)) != 0) {
						bad_rows++;
						for (int x = 0; x < tw; x++)
							if (trow[x] != wrow[x])
								bad_pixels++;
					}
				}
			}
			taos_image_free(&tile);
			tiles++;
		}
	}
	if (bad_rows > 0)
		fprintf(stderr,
			"tiles mismatch: page %d scale %.2f rot %d: "
			"%ld bad rows, %ld bad pixels\n",
			page, scale, rotation, bad_rows, bad_pixels);
	CHECK(bad_rows == 0);
	taos_image_free(&whole);
	return tiles;
}

int main(void)
{
	char err[256];
	taos_document *doc = NULL;

	/* Missing file: reported, no document, no crash. */
	CHECK(taos_document_open("tests/fixtures/no-such.pdf", NULL, &doc, err,
		    sizeof(err)) == TAOS_OPEN_NO_FILE);
	CHECK(doc == NULL);

	/* Empty and NULL paths. */
	CHECK(taos_document_open("", NULL, &doc, err, sizeof(err)) ==
		TAOS_OPEN_NO_FILE);
	CHECK(taos_document_open(NULL, NULL, &doc, err, sizeof(err)) ==
		TAOS_OPEN_NO_FILE);

	/* Corrupt: a text file with a .pdf name. */
	char tmpl[] = "/tmp/taos-corrupt-XXXXXX";
	int fd = mkstemp(tmpl);
	CHECK(fd >= 0);
	if (fd >= 0) {
		FILE *f = fdopen(fd, "w");
		fputs("this is not a PDF at all\n", f);
		fclose(f);
		CHECK(taos_document_open(tmpl, NULL, &doc, err,
			    sizeof(err)) != TAOS_OPEN_OK);
		CHECK(doc == NULL);
		remove(tmpl);
	}

	/* The plain fixture. */
	size_t plain_len = 0;
	char *plain_before = read_all("tests/fixtures/plain.pdf", &plain_len);
	CHECK(plain_before != NULL);
	CHECK(taos_document_open("tests/fixtures/plain.pdf", NULL, &doc, err,
		    sizeof(err)) == TAOS_OPEN_OK);
	CHECK(doc != NULL);
	if (doc != NULL) {
		CHECK(taos_document_n_pages(doc) == 1);
		double w = 0, h = 0;
		CHECK(taos_document_page_size(doc, 0, &w, &h));
		CHECK(w == 612 && h == 792);
		CHECK(!taos_document_page_size(doc, 5, &w, &h));
		char *text = taos_document_page_text(doc, 0);
		CHECK(text != NULL && strstr(text, "tam-taos fixture") != NULL);
		free(text);

		/* Render at 1x: 612x792, white corners, blue rectangle
		 * somewhere below the text near the left edge. */
		struct taos_image img = { 0 };
		CHECK(taos_document_render(doc, 0, 1.0, 0, &img, err,
			    sizeof(err)));
		CHECK(img.w == 612 && img.h == 792 && img.stride == 612 &&
			img.px != NULL);
		if (img.px != NULL) {
			uint32_t corner = img.px[0];
			CHECK((corner & 0xffffffu) == 0xffffffu);
			int blues = 0;
			for (int i = 0; i < img.w * img.h; i++) {
				uint32_t p = img.px[i];
				if ((p & 0xffu) > 0xc0 &&
					((p >> 8) & 0xffu) < 0x40 &&
					((p >> 16) & 0xffu) < 0x40)
					blues++;
			}
			CHECK(blues > 1000); /* the 200x40 rectangle */
		}
		/* Rotation 90 (clockwise) swaps the dimensions and
		 * moves the blue rectangle by the same quarter turn:
		 * (x, y) in the 612x792 image lands at (791-y, x) in
		 * the 792x612 image (within rasterisation slop). */
		int bx0, by0, bx1, by1, bn;
		blue_bbox(&img, &bx0, &by0, &bx1, &by1, &bn);
		CHECK(bn > 1000);
		struct taos_image img90 = { 0 };
		CHECK(taos_document_render(doc, 0, 1.0, 90, &img90, err,
			    sizeof(err)));
		CHECK(img90.w == 792 && img90.h == 612 && img90.px != NULL);
		if (img90.px != NULL) {
			int rx0, ry0, rx1, ry1, rn;
			blue_bbox(&img90, &rx0, &ry0, &rx1, &ry1, &rn);
			CHECK(rn > 1000);
			CHECK(abs(rx0 - (791 - by1)) <= 2 &&
				abs(rx1 - (791 - by0)) <= 2 &&
				abs(ry0 - bx0) <= 2 && abs(ry1 - bx1) <= 2);
		}
		taos_image_free(&img90);
		/* 180 keeps the dimensions, 270 swaps them; angles
		 * outside 0/90/180/270 (after normalisation) fail. */
		struct taos_image img180 = { 0 };
		CHECK(taos_document_render(doc, 0, 1.0, 180, &img180, err,
			    sizeof(err)));
		CHECK(img180.w == 612 && img180.h == 792);
		taos_image_free(&img180);
		struct taos_image img270 = { 0 };
		CHECK(taos_document_render(doc, 0, 1.0, -90, &img270, err,
			    sizeof(err)));
		CHECK(img270.w == 792 && img270.h == 612);
		taos_image_free(&img270);
		struct taos_image imgbad = { 0 };
		CHECK(!taos_document_render(doc, 0, 1.0, 45, &imgbad, err,
			    sizeof(err)));
		CHECK(imgbad.px == NULL);
		taos_image_free(&img);
		CHECK(img.px == NULL);
		/* Bad scale and bad page are errors, not crashes. */
		CHECK(!taos_document_render(doc, 0, 0, 0, &img, err,
			    sizeof(err)));
		CHECK(!taos_document_render(doc, 9, 1.0, 0, &img, err,
			    sizeof(err)));
		taos_document_free(doc);
		doc = NULL;
	}

	/* Input bytes unchanged by opening and rendering. */
	size_t plain_len2 = 0;
	char *plain_after = read_all("tests/fixtures/plain.pdf", &plain_len2);
	CHECK(plain_after != NULL && plain_len2 == plain_len &&
		plain_before != NULL &&
		memcmp(plain_before, plain_after, plain_len) == 0);
	free(plain_before);
	free(plain_after);

	/* Multi-page fixture (tests/make-fixtures.lua): three pages of
	 * different sizes, one known line each; regenerate with
	 * lua tests/make-fixtures.lua if this fails on content. */
	CHECK(taos_document_open("tests/fixtures/multi.pdf", NULL, &doc, err,
		    sizeof(err)) == TAOS_OPEN_OK);
	CHECK(doc != NULL);
	if (doc != NULL) {
		double w = 0, h = 0;
		CHECK(taos_document_n_pages(doc) == 3);
		CHECK(taos_document_page_size(doc, 0, &w, &h) && w == 612 &&
			h == 792);
		CHECK(taos_document_page_size(doc, 1, &w, &h) && w == 792 &&
			h == 612);
		CHECK(taos_document_page_size(doc, 2, &w, &h) && w == 306 &&
			h == 396);
		CHECK(!taos_document_page_size(doc, 3, &w, &h));
		char *t2 = taos_document_page_text(doc, 1);
		CHECK(t2 != NULL && strstr(t2, "tam-taos page two") != NULL);
		free(t2);
		struct taos_image img2 = { 0 };
		CHECK(taos_document_render(doc, 1, 1.0, 0, &img2, err,
			    sizeof(err)));
		CHECK(img2.w == 792 && img2.h == 612 && img2.px != NULL);
		taos_image_free(&img2);

		/* Bulk page sizes for the viewer's stack layout: same
		 * values as the single-page calls, caller-owned. */
		double *ws = NULL, *hs = NULL;
		int npages = 0;
		CHECK(taos_document_page_sizes(doc, &ws, &hs, &npages));
		CHECK(npages == 3 && ws != NULL && hs != NULL);
		if (ws != NULL && hs != NULL && npages == 3) {
			CHECK(ws[0] == 612 && hs[0] == 792);
			CHECK(ws[1] == 792 && hs[1] == 612);
			CHECK(ws[2] == 306 && hs[2] == 396);
		}
		free(ws);
		free(hs);
		taos_document_free(doc);
		doc = NULL;
	}

	/* Long fixture (tests/make-fixtures.lua): 24 same-size pages
	 * for continuous scrolling across many boundaries. */
	CHECK(taos_document_open("tests/fixtures/long.pdf", NULL, &doc, err,
		    sizeof(err)) == TAOS_OPEN_OK);
	CHECK(doc != NULL);
	if (doc != NULL) {
		double *ws = NULL, *hs = NULL;
		int npages = 0;
		CHECK(taos_document_n_pages(doc) == 24);
		CHECK(taos_document_page_sizes(doc, &ws, &hs, &npages));
		CHECK(npages == 24 && ws != NULL && hs != NULL);
		if (ws != NULL && hs != NULL && npages == 24) {
			bool all_same = true;
			for (int i = 0; i < npages; i++)
				if (ws[i] != 612 || hs[i] != 792)
					all_same = false;
			CHECK(all_same);
		}
		free(ws);
		free(hs);
		char *t24 = taos_document_page_text(doc, 23);
		CHECK(t24 != NULL &&
			strstr(t24, "tam-taos long page 24") != NULL);
		free(t24);
		taos_document_free(doc);
		doc = NULL;
	}

	/* Rotated fixture (tests/make-fixtures.lua): mediabox
	 * 612x792 with /Rotate 90. Poppler folds the page rotation
	 * into both the reported size and the rendered image, so
	 * at view rotation 0 the page is already 792x612 landscape
	 * with the corner square at displayed ~(72..108, 72..108)
	 * (top-left at scale 1.0) - derived from the square's page
	 * position (72, 72) under a 90-degree clockwise turn. */
	CHECK(taos_document_open("tests/fixtures/rotated.pdf", NULL, &doc,
		    err, sizeof(err)) == TAOS_OPEN_OK);
	CHECK(doc != NULL);
	if (doc != NULL) {
		double w = 0, h = 0;
		CHECK(taos_document_page_size(doc, 0, &w, &h));
		CHECK(w == 792 && h == 612);
		struct taos_image rimg = { 0 };
		CHECK(taos_document_render(doc, 0, 1.0, 0, &rimg, err,
			    sizeof(err)));
		CHECK(rimg.w == 792 && rimg.h == 612 && rimg.px != NULL);
		if (rimg.px != NULL) {
			int square = 0, stray = 0, strip = 0;
			for (int y = 0; y < rimg.h; y++)
				for (int x = 0; x < rimg.w; x++) {
					uint32_t p = rimg.px[(size_t)y *
						(size_t)rimg.stride + (size_t)x];
					bool dark = (p & 0xffu) < 80 &&
						((p >> 8) & 0xffu) < 80 &&
						((p >> 16) & 0xffu) < 80;
					if (!dark)
						continue;
					if (x >= 60 && x < 120 && y >= 60 &&
						y < 120)
						square++;
					else if (x < 120 && y >= 480)
						stray++;
					if (x >= 700)
						strip++;
				}
			CHECK(square > 1000);
			CHECK(stray == 0);
			CHECK(strip > 200); /* text runs down the right side */
		}
		taos_image_free(&rimg);
		/* View rotation 90 turns the whole displayed page
		 * again: the square lands top-right of the portrait
		 * 612x792 image, at ~(503..539, 72..108). */
		CHECK(taos_document_render(doc, 0, 1.0, 90, &rimg, err,
			    sizeof(err)));
		CHECK(rimg.w == 612 && rimg.h == 792 && rimg.px != NULL);
		if (rimg.px != NULL) {
			int square = 0, stray = 0;
			for (int y = 0; y < rimg.h; y++)
				for (int x = 0; x < rimg.w; x++) {
					uint32_t p = rimg.px[(size_t)y *
						(size_t)rimg.stride + (size_t)x];
					bool dark = (p & 0xffu) < 80 &&
						((p >> 8) & 0xffu) < 80 &&
						((p >> 16) & 0xffu) < 80;
					if (!dark)
						continue;
					if (x >= 490 && x < 560 && y >= 60 &&
						y < 120)
						square++;
					else if (x < 120 && y < 120)
						stray++;
				}
			CHECK(square > 1000);
			CHECK(stray == 0);
		}
		taos_image_free(&rimg);
		taos_document_free(doc);
		doc = NULL;
	}

	/* Tiled rendering (0.1.6): assembly over an odd-step grid
	 * is pixel-identical to the whole render at every view
	 * rotation and at a fractional scale. The plain page at
	 * scale 3 is 1836x2376 - several tiles either way. */
	CHECK(taos_document_open("tests/fixtures/plain.pdf", NULL, &doc,
		    err, sizeof(err)) == TAOS_OPEN_OK);
	CHECK(doc != NULL);
	if (doc != NULL) {
		CHECK(check_tiles_match_whole(doc, 0, 3.0, 0, 317, 211) > 20);
		CHECK(check_tiles_match_whole(doc, 0, 3.0, 90, 317, 211) > 20);
		CHECK(check_tiles_match_whole(doc, 0, 3.0, 180, 317, 211) > 20);
		CHECK(check_tiles_match_whole(doc, 0, 3.0, 270, 317, 211) > 20);
		CHECK(check_tiles_match_whole(doc, 0, 1.5, 90, 317, 211) > 4);
		/* Out-of-range and empty tiles are errors, not crashes. */
		struct taos_image bad = { 0 };
		CHECK(!taos_document_render_tile(doc, 0, 1.0, 0, 600, 0,
			    100, 10, &bad, err, sizeof(err)));
		CHECK(bad.px == NULL);
		CHECK(!taos_document_render_tile(doc, 0, 1.0, 0, 0, 0, 0,
			    10, &bad, err, sizeof(err)));
		CHECK(!taos_document_render_tile(doc, 0, 1.0, 45, 0, 0,
			    10, 10, &bad, err, sizeof(err)));
		CHECK(!taos_document_render_tile(doc, 9, 1.0, 0, 0, 0,
			    10, 10, &bad, err, sizeof(err)));
		/* At scale 16 the plain page is 9792x12672 (124 MP):
		 * the whole render refuses it, a tile still works. */
		struct taos_image huge = { 0 };
		CHECK(!taos_document_render(doc, 0, 16.0, 0, &huge, err,
			    sizeof(err)));
		CHECK(huge.px == NULL);
		CHECK(taos_document_render_tile(doc, 0, 16.0, 0, 5000, 5000,
			    1024, 1024, &huge, err, sizeof(err)));
		CHECK(huge.w == 1024 && huge.h == 1024 && huge.px != NULL);
		taos_image_free(&huge);
		taos_document_free(doc);
		doc = NULL;
	}

	/* Oversized fixture: 4000x5000pt; even at scale 1.0 the
	 * page is 20 MP and takes several 1024px tiles. */
	CHECK(taos_document_open("tests/fixtures/oversized.pdf", NULL,
		    &doc, err, sizeof(err)) == TAOS_OPEN_OK);
	CHECK(doc != NULL);
	if (doc != NULL) {
		double w = 0, h = 0;
		CHECK(taos_document_page_size(doc, 0, &w, &h));
		CHECK(w == 4000 && h == 5000);
		CHECK(check_tiles_match_whole(doc, 0, 1.0, 0, 1024, 1024) ==
			20); /* ceil(4000/1024) x ceil(5000/1024) = 4x5 */
		taos_document_free(doc);
		doc = NULL;
	}

	/* PH02 acceptance (0.1.9): the generated 1,000-page fixture
	 * cycles the three multi.pdf sizes. The size table, spot
	 * texts, fractional-scale dimensions (ceil of points x scale,
	 * swapped at 90/270) and tile/whole agreement at fractional
	 * scales and rotations are pinned here; the viewer stack over
	 * the same page count is pinned in test_viewer.c. */
	CHECK(taos_document_open("tests/fixtures/thousand.pdf", NULL, &doc,
		    err, sizeof(err)) == TAOS_OPEN_OK);
	CHECK(doc != NULL);
	if (doc != NULL) {
		static const double TW[3] = { 612, 792, 306 };
		static const double TH[3] = { 792, 612, 396 };
		CHECK(taos_document_n_pages(doc) == 1000);
		double *ws = NULL, *hs = NULL;
		int npages = 0;
		CHECK(taos_document_page_sizes(doc, &ws, &hs, &npages));
		CHECK(npages == 1000 && ws != NULL && hs != NULL);
		if (ws != NULL && hs != NULL && npages == 1000) {
			bool pattern = true;
			for (int i = 0; i < npages; i++)
				if (ws[i] != TW[i % 3] || hs[i] != TH[i % 3])
					pattern = false;
			CHECK(pattern);
		}
		free(ws);
		free(hs);
		char *t0 = taos_document_page_text(doc, 0);
		CHECK(t0 != NULL &&
			strstr(t0, "tam-taos thousand page 1") != NULL);
		free(t0);
		char *t500 = taos_document_page_text(doc, 499);
		CHECK(t500 != NULL &&
			strstr(t500, "tam-taos thousand page 500") != NULL);
		free(t500);
		char *t1000 = taos_document_page_text(doc, 999);
		CHECK(t1000 != NULL &&
			strstr(t1000, "tam-taos thousand page 1000") != NULL);
		free(t1000);
		/* Page 1000 is 612x792 (999 % 3 == 0): at 1.25 it is
		 * 765x990, turned 90 it is 990x765. Page 999 is
		 * 306x396 (998 % 3 == 2): at 0.75 turned 270 the
		 * unturned 230x297 ceils swap to 297x230. */
		struct taos_image fimg = { 0 };
		CHECK(taos_document_render(doc, 999, 1.25, 0, &fimg, err,
			    sizeof(err)));
		CHECK(fimg.w == 765 && fimg.h == 990 && fimg.px != NULL);
		taos_image_free(&fimg);
		CHECK(taos_document_render(doc, 999, 1.25, 90, &fimg, err,
			    sizeof(err)));
		CHECK(fimg.w == 990 && fimg.h == 765 && fimg.px != NULL);
		taos_image_free(&fimg);
		CHECK(taos_document_render(doc, 998, 0.75, 270, &fimg,
			    err, sizeof(err)));
		CHECK(fimg.w == 297 && fimg.h == 230 && fimg.px != NULL);
		taos_image_free(&fimg);
		/* Repeated zoom over fractional scales: every render
		 * lands on the ceiled size with a white corner. */
		static const double zoom_scales[] = { 0.5, 0.75, 1.0,
			1.25, 1.5, 2.0 };
		for (size_t zi = 0; zi < sizeof(zoom_scales) /
			sizeof(zoom_scales[0]); zi++) {
			double s = zoom_scales[zi];
			/* 612*s and 792*s are integral at every
			 * scale listed, so ceil changes nothing. */
			int ew = (int)(612.0 * s);
			int eh = (int)(792.0 * s);
			CHECK(taos_document_render(doc, 501, s, 0,
				    &fimg, err, sizeof(err)));
			CHECK(fimg.w == ew && fimg.h == eh &&
				fimg.px != NULL &&
				(fimg.px[0] & 0xffffffu) == 0xffffffu);
			taos_image_free(&fimg);
		}
		/* Pixel sharpness at fractional scales: tiled
		 * assembly stays pixel-identical to the whole
		 * render at 1.25 turned 90 and at 0.75 turned 270
		 * (page 998 in 1-based terms is index 997, the
		 * 792x612 landscape page of the cycle). */
		CHECK(check_tiles_match_whole(doc, 999, 1.25, 90, 317,
			    211) > 4);
		CHECK(check_tiles_match_whole(doc, 997, 0.75, 270, 317,
			    211) > 4);
		taos_document_free(doc);
		doc = NULL;
	}

	/* Password fixture: no password and wrong password both ask;
	 * the right one opens. */
	CHECK(taos_document_open("tests/fixtures/password.pdf", NULL, &doc,
		    err, sizeof(err)) == TAOS_OPEN_NEEDS_PASSWORD);
	CHECK(doc == NULL);
	CHECK(taos_document_open("tests/fixtures/password.pdf", "wrong", &doc,
		    err, sizeof(err)) == TAOS_OPEN_NEEDS_PASSWORD);
	CHECK(doc == NULL);
	CHECK(taos_document_open("tests/fixtures/password.pdf", "taos-test",
		    &doc, err, sizeof(err)) == TAOS_OPEN_OK);
	CHECK(doc != NULL);
	taos_document_free(doc);
	doc = NULL;

	/* 0.3.0 (NB52): search, selection, copy permission, no-text,
	 * cropped/rotated geometry, page labels and links. */
	CHECK(taos_document_open("tests/fixtures/plain.pdf", NULL, &doc, err,
		    sizeof(err)) == TAOS_OPEN_OK);
	if (doc != NULL) {
		CHECK(taos_document_can_copy(doc));
		CHECK(taos_document_page_has_text(doc, 0));
		struct taos_find_match *m = NULL;
		struct taos_rect_pt *r = NULL;
		int mn = 0, rn = 0;
		CHECK(taos_document_find_page(doc, 0, "fixture", &m, &mn,
			    &r, &rn));
		CHECK(mn == 1 && rn >= 1 && m != NULL && r != NULL);
		if (mn >= 1 && r != NULL) {
			CHECK(r[0].x1 >= 0 && r[0].x2 <= 612);
			CHECK(r[0].y1 >= 0 && r[0].y1 < r[0].y2 &&
				r[0].y2 < 400);
		}
		free(m);
		free(r);

		struct taos_rect_pt all = { 0, 0, 612, 792 };
		char *sel = taos_document_selected_text(doc, 0, all);
		CHECK(sel != NULL && strstr(sel, "tam-taos fixture") != NULL);
		free(sel);
		struct taos_rect_pt *sr = NULL;
		int srn = 0;
		CHECK(taos_document_selection_rects(doc, 0, all, &sr, &srn));
		CHECK(srn >= 1 && sr != NULL);
		if (srn >= 1 && sr != NULL)
			CHECK(sr[0].y1 >= 0 && sr[0].y2 <= 792);
		free(sr);
		taos_document_free(doc);
		doc = NULL;
	}

	/* Unicode, case-insensitive, multi-line and cross-page search. */
	CHECK(taos_document_open("tests/fixtures/unicode.pdf", NULL, &doc, err,
		    sizeof(err)) == TAOS_OPEN_OK);
	if (doc != NULL) {
		struct taos_find_match *m = NULL;
		struct taos_rect_pt *r = NULL;
		int mn = 0, rn = 0;
		CHECK(taos_document_find_page(doc, 0, "caf\xc3\xa9", &m, &mn,
			    &r, &rn));
		CHECK(mn == 1);
		free(m);
		free(r);
		CHECK(taos_document_find_page(doc, 0, "CAF\xc3\x89", &m, &mn,
			    &r, &rn));
		CHECK(mn == 1);
		free(m);
		free(r);
		CHECK(taos_document_find_page(doc, 0, "na\xc3\xafve", &m, &mn,
			    &r, &rn));
		CHECK(mn == 1);
		free(m);
		free(r);
		CHECK(taos_document_find_page(doc, 0, "wrapped search phrase",
			    &m, &mn, &r, &rn));
		CHECK(mn == 1 && rn >= 2 && m != NULL && m[0].rect_count >= 2);
		free(m);
		free(r);
		CHECK(taos_document_find_page(doc, 1, "caf\xc3\xa9", &m, &mn,
			    &r, &rn));
		CHECK(mn == 1);
		free(m);
		free(r);
		taos_document_free(doc);
		doc = NULL;
	}

	/* No-text / image-only fixture. */
	CHECK(taos_document_open("tests/fixtures/notext.pdf", NULL, &doc, err,
		    sizeof(err)) == TAOS_OPEN_OK);
	if (doc != NULL) {
		CHECK(!taos_document_page_has_text(doc, 0));
		struct taos_find_match *m = NULL;
		struct taos_rect_pt *r = NULL;
		int mn = -1, rn = -1;
		CHECK(taos_document_find_page(doc, 0, "tam", &m, &mn, &r,
			    &rn));
		CHECK(mn == 0 && rn == 0 && m == NULL && r == NULL);
		CHECK(taos_document_selected_text(doc, 0,
			    (struct taos_rect_pt){ 0, 0, 612, 792 }) == NULL);
		taos_document_free(doc);
		doc = NULL;
	}

	/* Cropped and rotated fixture: CropBox [36 72 576 720] + /Rotate 90
	 * displays as 648x540 points. */
	CHECK(taos_document_open("tests/fixtures/cropped.pdf", NULL, &doc, err,
		    sizeof(err)) == TAOS_OPEN_OK);
	if (doc != NULL) {
		double cw = 0, ch = 0;
		CHECK(taos_document_page_size(doc, 0, &cw, &ch));
		CHECK(cw == 648 && ch == 540);
		struct taos_find_match *m = NULL;
		struct taos_rect_pt *r = NULL;
		int mn = 0, rn = 0;
		CHECK(taos_document_find_page(doc, 0, "cropped", &m, &mn,
			    &r, &rn));
		CHECK(mn == 1 && r != NULL);
		if (mn >= 1 && r != NULL)
			CHECK(r[0].x1 >= 0 && r[0].x2 <= cw &&
				r[0].y1 >= 0 && r[0].y2 <= ch);
		free(m);
		free(r);
		char *csel = taos_document_selected_text(doc, 0,
			(struct taos_rect_pt){ 0, 0, cw, ch });
		CHECK(csel != NULL && strstr(csel, "tam-taos cropped") != NULL);
		free(csel);
		taos_document_free(doc);
		doc = NULL;
	}

	/* Page labels and links fixture. */
	CHECK(taos_document_open("tests/fixtures/links.pdf", NULL, &doc, err,
		    sizeof(err)) == TAOS_OPEN_OK);
	if (doc != NULL) {
		char *l0 = taos_document_page_label(doc, 0);
		char *l1 = taos_document_page_label(doc, 1);
		char *l2 = taos_document_page_label(doc, 2);
		CHECK(l0 != NULL && strcmp(l0, "i") == 0);
		CHECK(l1 != NULL && strcmp(l1, "A-1") == 0);
		CHECK(l2 != NULL && strcmp(l2, "A-2") == 0);
		free(l0);
		free(l1);
		free(l2);

		int resolved = -1;
		CHECK(taos_document_resolve_page(doc, "i", &resolved) &&
			resolved == 0);
		CHECK(taos_document_resolve_page(doc, "A-1", &resolved) &&
			resolved == 1);
		CHECK(taos_document_resolve_page(doc, "A-2", &resolved) &&
			resolved == 2);
		CHECK(taos_document_resolve_page(doc, "2", &resolved) &&
			resolved == 1);
		CHECK(!taos_document_resolve_page(doc, "0", &resolved));
		CHECK(!taos_document_resolve_page(doc, "99", &resolved));
		CHECK(!taos_document_resolve_page(doc, "missing", &resolved));

		struct taos_link *links = NULL;
		int nlinks = 0;
		CHECK(taos_document_page_links(doc, 0, &links, &nlinks));
		CHECK(nlinks == 4 && links != NULL);
		if (nlinks == 4 && links != NULL) {
			bool seen_goto = false, seen_named = false;
			bool seen_uri = false, seen_js = false;
			for (int li = 0; li < nlinks; li++) {
				if (links[li].kind == TAOS_LINK_GOTO_PAGE &&
					links[li].dest_page == 1) {
					seen_goto = true;
					CHECK(links[li].rect.y1 >= 70 &&
						links[li].rect.y1 <= 75 &&
						links[li].rect.y2 >= 95 &&
						links[li].rect.y2 <= 100);
				} else if (links[li].kind ==
						TAOS_LINK_GOTO_PAGE &&
					links[li].dest_page == 2) {
					seen_named = true;
				} else if (links[li].kind == TAOS_LINK_URI &&
					links[li].uri != NULL &&
					strcmp(links[li].uri,
						"https://example.org/taos") ==
						0) {
					seen_uri = true;
				} else if (links[li].kind ==
						TAOS_LINK_UNSUPPORTED &&
					links[li].note != NULL) {
					seen_js = true;
				}
			}
			CHECK(seen_goto);
			CHECK(seen_named);
			CHECK(seen_uri);
			CHECK(seen_js);
		}
		taos_links_free(links, nlinks);
		taos_document_free(doc);
		doc = NULL;
	}

	if (failures == 0)
		printf("test_document: ok\n");
	return failures != 0;
}
