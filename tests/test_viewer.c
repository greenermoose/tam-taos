/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Offscreen window test: the viewer canvas shows the published page
 * image (a solid red block here) and the status line can be set.
 * Runs without a compositor through atom_win_offscreen. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atom/atom.h>

#include "document.h"
#include "viewer.h"

static int failures;

#define CHECK(cond)                                                        \
	do {                                                               \
		if (!(cond)) {                                             \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__,      \
				__LINE__, #cond);                          \
			failures++;                                        \
		}                                                          \
	} while (0)

static void count_view_request(void *data)
{
	(*(int *)data)++;
}

static bool surface_has_color(const struct atom_surface *s, uint32_t rgb)
{
	for (int y = 0; y < s->h; y++)
		for (int x = 0; x < s->w; x++) {
			uint32_t p =
				s->px[(size_t)y * (size_t)s->stride + (size_t)x];
			if ((p & 0xffffffu) == rgb)
				return true;
		}
	return false;
}

int main(void)
{
	if (atom_init() != 0) {
		fprintf(stderr, "FAIL: atom_init\n");
		return 1;
	}
	atom_widget *win = atom_win_offscreen(640, 480, 120);
	CHECK(win != NULL);
	struct taos_viewer v;
	int view_requests = 0;
	taos_viewer_build(&v, win, NULL, NULL, NULL, count_view_request,
		&view_requests);
	CHECK(v.canvas != NULL && v.status != NULL);

	/* No image yet: the canvas backdrop is drawn, no red. */
	const struct atom_surface *s = atom_win_render(win);
	CHECK(s != NULL);
	CHECK(!surface_has_color(s, 0xc01020u));

	/* Publish a 120x80 red image; it must appear in the render. */
	struct taos_image img = { 0 };
	img.w = 120;
	img.h = 80;
	img.stride = 120;
	img.px = malloc((size_t)img.w * (size_t)img.h * sizeof(uint32_t));
	CHECK(img.px != NULL);
	for (int i = 0; i < img.w * img.h; i++)
		img.px[i] = 0xffc01020u;
	taos_viewer_set_image(&v, &img, 0, 1.0);
	CHECK(img.px == NULL); /* ownership moved */
	s = atom_win_render(win);
	CHECK(s != NULL);
	CHECK(surface_has_color(s, 0xc01020u));

	/* Status text round-trips through the label. */
	taos_viewer_set_status(&v, "page 1 of 1");
	CHECK(atom_label_text_get(v.status) != NULL &&
		strcmp(atom_label_text_get(v.status), "page 1 of 1") == 0);

	/* View state: fit scale follows the canvas size, navigation
	 * and zoom notify exactly when the desired view changes.
	 * Counts are compared as increments because a real draw may
	 * also record a canvas size and notify. */
	taos_viewer_set_document(&v, 3);
	taos_viewer_set_page_size(&v, 612, 792);
	int before = view_requests;
	taos_viewer_set_view_size(&v, 612, 792);
	double ds = taos_viewer_desired_scale(&v);
	CHECK(ds > 0.99 && ds < 1.01);
	CHECK(view_requests > before);
	before = view_requests;
	taos_viewer_set_view_size(&v, 612, 792);
	CHECK(view_requests == before); /* same size: coalesced */
	taos_viewer_set_view_size(&v, 306, 396);
	ds = taos_viewer_desired_scale(&v);
	CHECK(ds > 0.49 && ds < 0.51); /* fit-page at half size */
	CHECK(view_requests > before);

	taos_viewer_goto_page(&v, 1);
	CHECK(taos_viewer_page(&v) == 1);
	taos_viewer_goto_page(&v, 99); /* clamped to the last page */
	CHECK(taos_viewer_page(&v) == 2);
	CHECK(taos_viewer_key(&v, ATOM_KEY_PAGEUP, 0));
	CHECK(taos_viewer_page(&v) == 1);
	CHECK(taos_viewer_key(&v, ATOM_KEY_EQUAL, 0)); /* zoom in */
	CHECK(v.mode == TAOS_ZOOM);
	ds = taos_viewer_desired_scale(&v);
	CHECK(ds > 0.62 && ds < 0.63); /* 0.5 fit x 1.25 */
	CHECK(taos_viewer_key(&v, ATOM_KEY_0, 0)); /* fit page again */
	CHECK(v.mode == TAOS_FIT_PAGE);
	CHECK(!taos_viewer_key(&v, ATOM_KEY_F5, 0));

	/* Scrolling clamps at draw time to the image bounds. */
	struct taos_image big = { 0 };
	big.w = 800;
	big.h = 600;
	big.stride = 800;
	big.px = malloc((size_t)big.w * (size_t)big.h * sizeof(uint32_t));
	CHECK(big.px != NULL);
	for (int i = 0; i < big.w * big.h; i++)
		big.px[i] = 0xff20c010u;
	taos_viewer_set_image(&v, &big, taos_viewer_page(&v), 0.5);
	CHECK(big.px == NULL);
	taos_viewer_scroll_by(&v, 100000, 100000);
	CHECK(atom_win_render(win) != NULL);
	CHECK(v.view_w > 0 && v.scroll_x == 800 - v.view_w);
	CHECK(v.view_h > 0 && v.scroll_y == 600 - v.view_h);
	CHECK(surface_has_color(atom_win_render(win), 0x20c010u));

	/* Changing page resets the scroll offsets. */
	taos_viewer_goto_page(&v, 0);
	CHECK(v.scroll_x == 0 && v.scroll_y == 0);

	taos_viewer_free(&v);
	CHECK(v.image.px == NULL);
	atom_shutdown();
	if (failures == 0)
		printf("test_viewer: ok\n");
	return failures != 0;
}
