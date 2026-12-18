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
		CHECK(taos_document_render(doc, 0, 1.0, &img, err,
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
		taos_image_free(&img);
		CHECK(img.px == NULL);
		/* Bad scale and bad page are errors, not crashes. */
		CHECK(!taos_document_render(doc, 0, 0, &img, err, sizeof(err)));
		CHECK(!taos_document_render(doc, 9, 1.0, &img, err, sizeof(err)));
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

	/* Multi-page fixture (tests/make-fixtures.py): three pages of
	 * different sizes, one known line each; regenerate with
	 * python3 tests/make-fixtures.py if this fails on content. */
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
		CHECK(taos_document_render(doc, 1, 1.0, &img2, err,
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

	/* Long fixture (tests/make-fixtures.py): 24 same-size pages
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

	if (failures == 0)
		printf("test_document: ok\n");
	return failures != 0;
}
