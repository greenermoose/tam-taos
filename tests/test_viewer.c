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
	taos_viewer_build(&v, win, NULL, NULL, NULL);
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
	taos_viewer_set_image(&v, &img);
	CHECK(img.px == NULL); /* ownership moved */
	s = atom_win_render(win);
	CHECK(s != NULL);
	CHECK(surface_has_color(s, 0xc01020u));

	/* Status text round-trips through the label. */
	taos_viewer_set_status(&v, "page 1 of 1");
	CHECK(atom_label_text_get(v.status) != NULL &&
		strcmp(atom_label_text_get(v.status), "page 1 of 1") == 0);

	taos_viewer_free(&v);
	CHECK(v.image.px == NULL);
	atom_shutdown();
	if (failures == 0)
		printf("test_viewer: ok\n");
	return failures != 0;
}
