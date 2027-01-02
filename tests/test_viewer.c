/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Offscreen window test: continuous scrolling over a stack of mixed
 * page sizes. The canvas shows published page images in stack order,
 * pending pages draw blank (never a stale colour), the current page
 * follows the viewport centre, and the byte-accounted cache stays
 * within its budget keyed by revision, page, scale and rotation.
 * Runs without a compositor through atom_win_offscreen. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atom/atom.h>

#include "document.h"
#include "viewer.h"

struct test_hooks_state {
	char last_action[64];
	char last_copied[256];
	int copy_count;
	int link_calls;
	enum taos_link_kind last_link_kind;
	int last_link_page;
	char last_link_uri[128];
};

static void test_on_action(const char *id, void *data)
{
	struct test_hooks_state *st = data;
	snprintf(st->last_action, sizeof(st->last_action), "%s", id);
}

static void test_on_copy(const char *text, void *data)
{
	struct test_hooks_state *st = data;
	st->copy_count++;
	snprintf(st->last_copied, sizeof(st->last_copied), "%s",
		text != NULL ? text : "");
}

static void test_on_link(const struct taos_link *link, void *data)
{
	struct test_hooks_state *st = data;
	st->link_calls++;
	st->last_link_kind = link->kind;
	st->last_link_page = link->dest_page;
	snprintf(st->last_link_uri, sizeof(st->last_link_uri), "%s",
		link->uri != NULL ? link->uri : "");
}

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

/* Horizontal extent of a colour in the surface. */
static void color_bbox(const struct atom_surface *s, uint32_t rgb,
	int *x0, int *x1, int *count)
{
	*x0 = s->w;
	*x1 = -1;
	*count = 0;
	for (int y = 0; y < s->h; y++)
		for (int x = 0; x < s->w; x++) {
			uint32_t p =
				s->px[(size_t)y * (size_t)s->stride + (size_t)x];
			if ((p & 0xffffffu) != rgb)
				continue;
			(*count)++;
			if (x < *x0)
				*x0 = x;
			if (x > *x1)
				*x1 = x;
		}
}

static struct taos_image solid_image(int w, int h, uint32_t argb)
{
	struct taos_image img = { 0 };
	img.w = w;
	img.h = h;
	img.stride = w;
	img.px = malloc((size_t)w * (size_t)h * sizeof(uint32_t));
	if (img.px != NULL)
		for (int i = 0; i < w * h; i++)
			img.px[i] = argb;
	return img;
}

/* Three mixed pages: 612x792, 792x612, 306x396 points. At scale 1.0
 * with the 12pt gap the stack tops are 0, 804 and 1428 device px and
 * the full stack is 1824 px high. */
static const double PAGE_WS[3] = { 612, 792, 306 };
static const double PAGE_HS[3] = { 792, 612, 396 };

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

	/* No document and no image yet: backdrop only, no red. */
	const struct atom_surface *s = atom_win_render(win);
	CHECK(s != NULL);
	CHECK(!surface_has_color(s, 0xc01020u));

	/* Install the 3-page document and a 612x792 canvas: fit-page
	 * scale for page 1 is exactly 1.0. Pin zoom at 1.0 for the
	 * first render so the real offscreen canvas size recording
	 * cannot change the scale under the published image. */
	v.mode = TAOS_ZOOM;
	v.zoom_scale = 1.0;
	taos_viewer_set_page_sizes(&v, 3, PAGE_WS, PAGE_HS);
	/* Opening a document puts keyboard focus on the canvas, so
	 * canvas keys (arrows, zoom, R) work without tabbing to it:
	 * tam-atom focus moves only by keyboard, and a click does
	 * not focus the canvas. */
	CHECK(atom_focused(v.canvas));
	int before = view_requests;
	taos_viewer_set_view_size(&v, 612, 792);
	double ds = taos_viewer_desired_scale(&v);
	CHECK(ds > 0.99 && ds < 1.01);
	CHECK(view_requests > before);
	before = view_requests;
	taos_viewer_set_view_size(&v, 612, 792);
	CHECK(view_requests == before); /* same size: coalesced */

	/* Publish a small red image for page 1 at scale 1.0; centred
	 * in its page rectangle it must appear in the render. */
	struct taos_image red = solid_image(120, 200, 0xffc01020u);
	CHECK(red.px != NULL);
	taos_viewer_set_image(&v, &red, 0, 1.0);
	CHECK(red.px == NULL); /* ownership moved */
	CHECK(taos_viewer_has_page(&v, 0, 1.0));
	CHECK(!taos_viewer_has_page(&v, 1, 1.0));
	s = atom_win_render(win);
	CHECK(s != NULL);
	CHECK(surface_has_color(s, 0xc01020u));
	/* A real draw records the offscreen canvas size; restore the
	 * known 612x792 viewport for the exact checks below. */
	taos_viewer_set_view_size(&v, 612, 792);
	taos_viewer_set_fit_mode(&v, TAOS_FIT_WIDTH);
	ds = taos_viewer_desired_scale(&v);
	CHECK(ds > 0.99 && ds < 1.01); /* fit-width of page 1 */

	/* Status text round-trips through the status bar. */
	taos_viewer_set_status(&v, "page 1 of 3");
	CHECK(atom_status_left_get(v.status) != NULL &&
		strcmp(atom_status_left_get(v.status), "page 1 of 3") == 0);

	/* Wanted set at the top: visible page 1 plus neighbour page 2,
	 * visible first. */
	int wanted[8];
	double wscale = 0;
	int nw = taos_viewer_wanted_pages(&v, wanted, 8, &wscale);
	CHECK(nw == 2 && wanted[0] == 0 && wanted[1] == 1);
	CHECK(wscale > 0.99 && wscale < 1.01);
	CHECK(taos_viewer_wanted_pages(&v, NULL, 0, NULL) == 2);

	/* Retention: the byte cache keeps page 3 even outside
	 * visible +/- 1; eviction is by bytes, not by distance. */
	struct taos_image blue = solid_image(50, 50, 0xff2040c0u);
	CHECK(blue.px != NULL);
	taos_viewer_set_image(&v, &blue, 2, 1.0);
	CHECK(taos_viewer_has_page(&v, 2, 1.0));
	CHECK(taos_viewer_has_page(&v, 0, 1.0)); /* page 1 kept */

	/* Navigation still jumps by page and clamps. */
	taos_viewer_goto_page(&v, 1);
	CHECK(taos_viewer_page(&v) == 1);
	/* Fit-width refits against page 2 (612/792): its stack top
	 * (804pt) would land at 621 device px, clamped to
	 * stack_h - view_h = 1409 - 792 = 617 at that scale. */
	CHECK(v.scroll_y == 617);
	taos_viewer_goto_page(&v, 99); /* clamped to the last page */
	CHECK(taos_viewer_page(&v) == 2);
	CHECK(taos_viewer_key(&v, ATOM_KEY_PAGEUP, 0));
	CHECK(taos_viewer_page(&v) == 1);
	/* Zoom from fit-width of page 2: fit scale 612/792, x1.25. */
	CHECK(taos_viewer_key(&v, ATOM_KEY_EQUAL, 0));
	CHECK(v.mode == TAOS_ZOOM);
	ds = taos_viewer_desired_scale(&v);
	CHECK(ds > 0.96 && ds < 0.97);
	CHECK(taos_viewer_key(&v, ATOM_KEY_0, 0)); /* fit page again */
	CHECK(v.mode == TAOS_FIT_PAGE);
	CHECK(!taos_viewer_key(&v, ATOM_KEY_F5, 0));

	/* Back to fit-width at the top for exact stack arithmetic. */
	taos_viewer_goto_page(&v, 0);
	taos_viewer_set_fit_mode(&v, TAOS_FIT_WIDTH);
	ds = taos_viewer_desired_scale(&v);
	CHECK(ds > 0.99 && ds < 1.01);
	CHECK(v.scroll_y == 0 && taos_viewer_page(&v) == 0);

	/* Continuous scroll: viewport centre 800+396=1196 pt lies in
	 * page 2 (804..1416), so the current page follows the scroll
	 * across the boundary with no page-turn action. */
	taos_viewer_scroll_by(&v, 0, 800);
	CHECK(taos_viewer_page(&v) == 1);
	/* Wanted at scroll 800: visible pages 2 and 3 first, then the
	 * previous neighbour page 1. */
	nw = taos_viewer_wanted_pages(&v, wanted, 8, &wscale);
	CHECK(nw == 3 && wanted[0] == 1 && wanted[1] == 2 &&
		wanted[2] == 0);

	/* Scrolling past the end clamps to stack_h - view_h
	 * (1824 - 792) and the centre lands on page 3. */
	taos_viewer_scroll_by(&v, 0, 100000);
	CHECK(v.scroll_y == 1032);
	CHECK(taos_viewer_page(&v) == 2);
	taos_viewer_scroll_by(&v, 0, -100000);
	CHECK(v.scroll_y == 0);
	CHECK(taos_viewer_page(&v) == 0);

	/* Zoom preserves the centre content point: at scroll 0 the
	 * centre is 396pt; zooming x1.25 moves the top to
	 * 396*1.25 - 396 = 99 device px. */
	taos_viewer_zoom_step(&v, 1);
	CHECK(v.mode == TAOS_ZOOM);
	CHECK(v.scroll_y >= 97 && v.scroll_y <= 101);
	CHECK(taos_viewer_page(&v) == 0);
	taos_viewer_zoom_step(&v, -1);

	/* Horizontal scroll clamps to the widest page (792pt) minus
	 * the viewport width (792 - 612 = 180 at scale 1.0). A later
	 * real draw may resize the viewport and rescale the fit, so
	 * after rendering only the invariant is checked. */
	taos_viewer_set_fit_mode(&v, TAOS_FIT_WIDTH);
	taos_viewer_scroll_by(&v, 100000, 0);
	CHECK(v.scroll_x == 180);
	CHECK(atom_win_render(win) != NULL);
	{
		double rs = taos_viewer_desired_scale(&v);
		int expect_x = (int)(792.0 * rs + 0.999) - v.view_w;
		if (expect_x < 0)
			expect_x = 0;
		CHECK(v.scroll_x >= 0 && v.scroll_x <= expect_x);
	}
	/* Changing page resets both scroll offsets. */
	taos_viewer_goto_page(&v, 0);
	CHECK(v.scroll_x == 0);

	/* Pending pages draw blank, never stale: with only page 1
	 * (red) published, scroll page 2 to the top and render; its
	 * blank rectangle (0x808080) is present, page 1's red is off
	 * the top, and no stale colour appears. */
	taos_viewer_set_view_size(&v, 612, 792);
	taos_viewer_goto_page(&v, 0);
	taos_viewer_set_fit_mode(&v, TAOS_FIT_WIDTH);
	struct taos_image red2 = solid_image(120, 80, 0xffc01020u);
	CHECK(red2.px != NULL);
	taos_viewer_set_image(&v, &red2, 0, 1.0);
	taos_viewer_scroll_by(&v, 0, 804); /* page 2 at the top */
	s = atom_win_render(win);
	CHECK(s != NULL);
	CHECK(surface_has_color(s, 0x808080u)); /* pending page 2 */
	CHECK(!surface_has_color(s, 0xc01020u)); /* page 1 off the top */
	/* Blue (page 3) is a valid cached image now, drawn only at
	 * its own rectangle; retention is not staleness. */

	/* Byte-accounted cache: 100x100 images are 40,000 bytes, so a
	 * 90,000-byte budget holds two. Zoom is pinned at 1.0 and the
	 * wanted set at the top is pages 1-2. */
	taos_viewer_set_page_sizes(&v, 3, PAGE_WS, PAGE_HS);
	v.mode = TAOS_ZOOM;
	v.zoom_scale = 1.0;
	taos_viewer_set_view_size(&v, 612, 792);
	taos_viewer_goto_page(&v, 0);
	CHECK(taos_viewer_cache_bytes(&v) == 0);
	v.cache_budget = 90000;
	struct taos_image ca = solid_image(100, 100, 0xff111111u);
	struct taos_image cb = solid_image(100, 100, 0xff222222u);
	struct taos_image cc = solid_image(100, 100, 0xff333333u);
	CHECK(ca.px != NULL && cb.px != NULL && cc.px != NULL);
	taos_viewer_set_image(&v, &ca, 0, 1.0);
	taos_viewer_set_image(&v, &cb, 1, 1.0);
	CHECK(taos_viewer_cache_bytes(&v) == 80000);
	/* Publishing page 3 exceeds the budget: every candidate is
	 * wanted or just installed, so the LRU entry (page 1) goes. */
	taos_viewer_set_image(&v, &cc, 2, 1.0);
	CHECK(taos_viewer_cache_bytes(&v) == 80000);
	CHECK(!taos_viewer_has_page(&v, 0, 1.0));
	CHECK(taos_viewer_has_page(&v, 1, 1.0));
	CHECK(taos_viewer_has_page(&v, 2, 1.0));
	CHECK(!taos_viewer_has_page(&v, 2, 2.0)); /* scale is in the key */
	/* Touch page 2, then publish page 1 again: page 3 is outside
	 * the wanted set, so it is evicted before wanted page 2. */
	CHECK(taos_viewer_has_page(&v, 1, 1.0));
	struct taos_image cd = solid_image(100, 100, 0xff444444u);
	CHECK(cd.px != NULL);
	taos_viewer_set_image(&v, &cd, 0, 1.0);
	CHECK(taos_viewer_has_page(&v, 0, 1.0));
	CHECK(taos_viewer_has_page(&v, 1, 1.0));
	CHECK(!taos_viewer_has_page(&v, 2, 1.0));
	/* Rotation is in the key: at 90 degrees nothing matches. */
	v.rotation = 90;
	CHECK(!taos_viewer_has_page(&v, 0, 1.0));
	v.rotation = 0;
	CHECK(taos_viewer_has_page(&v, 0, 1.0));
	/* One image larger than the whole budget is kept alone (the
	 * screenshot path depends on it) and evicts everything else. */
	struct taos_image big = solid_image(200, 200, 0xff555555u);
	CHECK(big.px != NULL);
	taos_viewer_set_image(&v, &big, 1, 1.0);
	CHECK(taos_viewer_cache_bytes(&v) == 160000);
	CHECK(taos_viewer_has_page(&v, 1, 1.0));
	CHECK(!taos_viewer_has_page(&v, 0, 1.0));
	/* A new document revision empties the cache. */
	unsigned rev = taos_viewer_revision(&v);
	taos_viewer_set_page_sizes(&v, 3, PAGE_WS, PAGE_HS);
	CHECK(taos_viewer_revision(&v) == rev + 1u);
	CHECK(taos_viewer_cache_bytes(&v) == 0);
	CHECK(!taos_viewer_has_page(&v, 1, 1.0));

	/* View rotation (0.1.4): effective page sizes swap at
	 * 90/270, stack tops rebuild, fit follows the effective
	 * reference page, the centre page/offset is preserved, the
	 * view re-requests even when scale and range are unchanged
	 * (180), and the cache misses at the new angle but hits
	 * again on rotate-back. Zoom pinned at 1.0, canvas 612x792. */
	taos_viewer_set_page_sizes(&v, 3, PAGE_WS, PAGE_HS);
	v.mode = TAOS_ZOOM;
	v.zoom_scale = 1.0;
	taos_viewer_set_view_size(&v, 612, 792);
	taos_viewer_goto_page(&v, 0);
	CHECK(taos_viewer_rotation(&v) == 0);
	struct taos_image ra = solid_image(100, 100, 0xffaa0000u);
	CHECK(ra.px != NULL);
	taos_viewer_set_image(&v, &ra, 0, 1.0);
	CHECK(taos_viewer_has_page(&v, 0, 1.0));
	/* Centre in page 2 at rotation 0: scroll 800 puts the
	 * viewport centre at 1196pt, page 2 spans 804..1416pt. */
	taos_viewer_scroll_by(&v, 0, 800);
	CHECK(taos_viewer_page(&v) == 1);
	before = view_requests;
	taos_viewer_rotate_step(&v, 1);
	CHECK(taos_viewer_rotation(&v) == 90);
	CHECK(view_requests > before);
	/* Effective heights at 90 are the widths: tops 0, 612+12,
	 * 624+792+12. The centre fraction within page 2 carries
	 * over: centre = 624 + (392/612)*792 = 1131pt, so at scale
	 * 1.0 scroll_y = 1131 - 396 = 735. */
	CHECK(v.page_top_pt[1] == 624 && v.page_top_pt[2] == 1428);
	CHECK(taos_viewer_page(&v) == 1);
	CHECK(v.scroll_y >= 733 && v.scroll_y <= 737);
	CHECK(!taos_viewer_has_page(&v, 0, 1.0)); /* cache miss at 90 */
	struct taos_image rb = solid_image(100, 100, 0xff00aa00u);
	CHECK(rb.px != NULL);
	taos_viewer_set_image(&v, &rb, 0, 1.0);
	CHECK(taos_viewer_has_page(&v, 0, 1.0));
	/* Fit at 90 sizes against the effective page: page 2 is
	 * effectively 612x792, so fit-width is 612/612 = 1.0 (it
	 * was 612/792 = 0.773 at rotation 0). */
	taos_viewer_goto_page(&v, 1);
	taos_viewer_set_fit_mode(&v, TAOS_FIT_WIDTH);
	ds = taos_viewer_desired_scale(&v);
	CHECK(ds > 0.99 && ds < 1.01);
	/* Rotate back: the rotation-0 cache entry hits again and
	 * the centre fraction within page 2 is restored. */
	v.mode = TAOS_ZOOM;
	v.zoom_scale = 1.0;
	taos_viewer_rotate_step(&v, -1);
	CHECK(taos_viewer_rotation(&v) == 0);
	CHECK(v.page_top_pt[1] == 804 && v.page_top_pt[2] == 1428);
	CHECK(taos_viewer_has_page(&v, 0, 1.0));
	/* R steps clockwise through the key path. */
	CHECK(taos_viewer_key(&v, ATOM_KEY_R, 0));
	CHECK(taos_viewer_rotation(&v) == 90);
	CHECK(taos_viewer_key(&v, ATOM_KEY_R, 0));
	CHECK(taos_viewer_rotation(&v) == 180);
	/* 180 has the same effective sizes, range and zoom scale
	 * as 0, but the view must still re-request renders. */
	taos_viewer_goto_page(&v, 0);
	before = view_requests;
	taos_viewer_set_rotation(&v, 0);
	CHECK(view_requests > before);
	/* Normalisation: any multiple of 90 lands in 0/90/180/270. */
	taos_viewer_set_rotation(&v, 450);
	CHECK(taos_viewer_rotation(&v) == 90);
	taos_viewer_set_rotation(&v, -90);
	CHECK(taos_viewer_rotation(&v) == 270);
	taos_viewer_set_rotation(&v, 360);
	CHECK(taos_viewer_rotation(&v) == 0);

	/* Tiling oversized pages (0.1.6): at zoom 4.0 page 1 is
	 * 2448x3168 device px, several 1024px tiles. Wanted tiles
	 * are the visible ones first (row-major), then the next
	 * page's band nearest the viewport. */
	taos_viewer_set_page_sizes(&v, 3, PAGE_WS, PAGE_HS);
	v.mode = TAOS_ZOOM;
	v.zoom_scale = 4.0;
	taos_viewer_set_view_size(&v, 2048, 1536);
	taos_viewer_goto_page(&v, 0);
	struct taos_tile wt[16];
	double tscale = 0;
	int nwt = taos_viewer_wanted_tiles(&v, wt, 16, &tscale);
	/* Visible page 1: tx 0,1024 x ty 0,1024 = 4. Next page
	 * (3168x2448 at scale 4) top band one viewport high:
	 * tx 0,1024 x ty 0,1024 = 4. */
	CHECK(nwt == 8);
	CHECK(taos_viewer_wanted_tiles(&v, NULL, 0, NULL) == 8);
	CHECK(tscale > 3.99 && tscale < 4.01);
	CHECK(wt[0].page == 0 && wt[0].tx == 0 && wt[0].ty == 0);
	CHECK(wt[1].page == 0 && wt[1].tx == 1024 && wt[1].ty == 0);
	CHECK(wt[2].page == 0 && wt[2].tx == 0 && wt[2].ty == 1024);
	CHECK(wt[3].page == 0 && wt[3].tx == 1024 && wt[3].ty == 1024);
	CHECK(wt[4].page == 1 && wt[4].tx == 0 && wt[4].ty == 0);
	CHECK(!taos_viewer_has_tile(&v, 0, 4.0, 0, 0));
	/* Publishing one tile does not make the page "had": a
	 * tile is not the whole page. */
	struct taos_image t0 = solid_image(1024, 1024, 0xff00aa00u);
	CHECK(t0.px != NULL);
	taos_viewer_set_tile(&v, &t0, 0, 4.0, 0, 0, 2448, 3168);
	CHECK(t0.px == NULL);
	CHECK(taos_viewer_has_tile(&v, 0, 4.0, 0, 0));
	CHECK(!taos_viewer_has_tile(&v, 0, 4.0, 1024, 0));
	CHECK(!taos_viewer_has_page(&v, 0, 4.0));
	/* A published tile draws. */
	taos_viewer_set_view_size(&v, 612, 792);
	taos_viewer_goto_page(&v, 0);
	s = atom_win_render(win);
	CHECK(s != NULL);
	CHECK(surface_has_color(s, 0x00aa00u));
	/* Tile-granular budget: two tiles of one page coexist
	 * (tx is in the key), an unwanted tile evicts before a
	 * wanted one, and republishing a tile replaces in place. */
	taos_viewer_set_page_sizes(&v, 3, PAGE_WS, PAGE_HS);
	v.mode = TAOS_ZOOM;
	v.zoom_scale = 4.0;
	taos_viewer_set_view_size(&v, 2048, 1536);
	taos_viewer_goto_page(&v, 0);
	CHECK(taos_viewer_cache_bytes(&v) == 0);
	v.cache_budget = 90000;
	struct taos_image ta = solid_image(100, 100, 0xff111111u);
	struct taos_image tb = solid_image(100, 100, 0xff222222u);
	struct taos_image tc = solid_image(100, 100, 0xff333333u);
	CHECK(ta.px != NULL && tb.px != NULL && tc.px != NULL);
	taos_viewer_set_tile(&v, &ta, 2, 4.0, 0, 0, 1224, 1584);
	taos_viewer_set_tile(&v, &tb, 0, 4.0, 0, 0, 2448, 3168);
	CHECK(taos_viewer_cache_bytes(&v) == 80000);
	/* Same page, next tile over: both tiles of page 1 held. */
	taos_viewer_set_tile(&v, &tc, 0, 4.0, 1024, 0, 2448, 3168);
	CHECK(taos_viewer_cache_bytes(&v) == 80000); /* page 3 tile out */
	CHECK(taos_viewer_has_tile(&v, 0, 4.0, 0, 0));
	CHECK(taos_viewer_has_tile(&v, 0, 4.0, 1024, 0));
	CHECK(!taos_viewer_has_tile(&v, 2, 4.0, 0, 0));
	/* A revision bump empties tiles like whole pages. */
	taos_viewer_set_page_sizes(&v, 3, PAGE_WS, PAGE_HS);
	CHECK(taos_viewer_cache_bytes(&v) == 0);
	CHECK(!taos_viewer_has_tile(&v, 0, 4.0, 0, 0));

	/* Left/Right scroll horizontally inside a page wider
	 * than the viewport (0.1.7); at the horizontal edges, and
	 * when the current page fits the viewport width, they
	 * keep their page-jump meaning. */
	{
		static const double BIG_W[1] = { 4000 };
		static const double BIG_H[1] = { 5000 };
		taos_viewer_set_page_sizes(&v, 1, BIG_W, BIG_H);
		v.mode = TAOS_ZOOM;
		v.zoom_scale = 1.0;
		taos_viewer_set_view_size(&v, 612, 792);
		taos_viewer_goto_page(&v, 0);
		CHECK(v.scroll_x == 0);
		CHECK(taos_viewer_key(&v, ATOM_KEY_RIGHT, 0));
		CHECK(v.scroll_x == 48 && taos_viewer_page(&v) == 0);
		CHECK(taos_viewer_key(&v, ATOM_KEY_RIGHT, 0));
		CHECK(v.scroll_x == 96);
		CHECK(taos_viewer_key(&v, ATOM_KEY_LEFT, 0));
		CHECK(v.scroll_x == 48);
		CHECK(taos_viewer_key(&v, ATOM_KEY_LEFT, 0));
		CHECK(v.scroll_x == 0);
		/* At the left edge on a one-page document nothing
		 * moves, and Right at the right edge stays put. */
		CHECK(taos_viewer_key(&v, ATOM_KEY_LEFT, 0));
		CHECK(v.scroll_x == 0 && taos_viewer_page(&v) == 0);
		taos_viewer_scroll_by(&v, 100000, 0);
		CHECK(v.scroll_x == 4000 - 612);
		CHECK(taos_viewer_key(&v, ATOM_KEY_RIGHT, 0));
		CHECK(v.scroll_x == 4000 - 612 && taos_viewer_page(&v) == 0);
	}
	/* When the current page fits the viewport width, Right
	 * still jumps to the next page. */
	taos_viewer_set_page_sizes(&v, 3, PAGE_WS, PAGE_HS);
	v.mode = TAOS_ZOOM;
	v.zoom_scale = 1.0;
	taos_viewer_set_view_size(&v, 612, 792);
	taos_viewer_goto_page(&v, 0);
	CHECK(taos_viewer_key(&v, ATOM_KEY_RIGHT, 0));
	CHECK(taos_viewer_page(&v) == 1);
	CHECK(taos_viewer_key(&v, ATOM_KEY_LEFT, 0));
	CHECK(taos_viewer_page(&v) == 0);

	/* Oversized draw placement (0.1.8): at scroll_x 0 the
	 * leftmost tile fills the whole canvas width, and at the
	 * right edge the last tile (400px wide) is fully visible
	 * against the right edge. Before the fix the oversized
	 * page was centred first, so its leftmost strip sat
	 * off-canvas at scroll_x 0 (unreachable) and the right
	 * tile was pushed out at the right edge. Page 1 at zoom
	 * 4 is 2448x3168; tiles are 1024px. */
	taos_viewer_set_page_sizes(&v, 3, PAGE_WS, PAGE_HS);
	v.cache_budget = TAOS_CACHE_MAX_BYTES; /* earlier sections shrank it */
	v.mode = TAOS_ZOOM;
	v.zoom_scale = 4.0;
	taos_viewer_set_view_size(&v, 612, 792);
	taos_viewer_goto_page(&v, 0);
	CHECK(v.scroll_x == 0);
	struct taos_image left_tile = solid_image(1024, 1024, 0xffc01020u);
	CHECK(left_tile.px != NULL);
	taos_viewer_set_tile(&v, &left_tile, 0, 4.0, 0, 0, 2448, 3168);
	s = atom_win_render(win);
	CHECK(s != NULL);
	int rx0, rx1, rn;
	color_bbox(s, 0xc01020u, &rx0, &rx1, &rn);
	CHECK(rn > 0);
	CHECK(rx1 - rx0 + 1 >= v.view_w - 2);
	struct taos_image right_tile =
		solid_image(400, 1024, 0xff00aa00u);
	CHECK(right_tile.px != NULL);
	taos_viewer_set_tile(&v, &right_tile, 0, 4.0, 2048, 0, 2448, 3168);
	taos_viewer_scroll_by(&v, 100000, 0);
	s = atom_win_render(win);
	CHECK(s != NULL);
	int gx0, gx1, gn;
	color_bbox(s, 0x00aa00u, &gx0, &gx1, &gn);
	CHECK(gn > 0);
	CHECK(gx1 - gx0 + 1 >= 398);
	/* And back: the left tile fills the width again. */
	taos_viewer_scroll_by(&v, -100000, 0);
	CHECK(v.scroll_x == 0);
	s = atom_win_render(win);
	CHECK(s != NULL);
	color_bbox(s, 0xc01020u, &rx0, &rx1, &rn);
	CHECK(rn > 0);
	CHECK(rx1 - rx0 + 1 >= v.view_w - 2);

	/* PH02 acceptance (0.1.9): a 1,000-page mixed-size stack.
	 * The page count and sizes mirror tests/fixtures/thousand.pdf
	 * (the document side is pinned in test_document.c); here the
	 * stack tops, end clamp, wanted-set bound, fractional-scale
	 * fit/zoom and cache bound under fast navigation are pinned. */
	{
		enum { NP = 1000 };
		double *aws = malloc((size_t)NP * sizeof(double));
		double *ahs = malloc((size_t)NP * sizeof(double));
		CHECK(aws != NULL && ahs != NULL);
		if (aws != NULL && ahs != NULL) {
			for (int i = 0; i < NP; i++) {
				aws[i] = PAGE_WS[i % 3];
				ahs[i] = PAGE_HS[i % 3];
			}
			/* Expected stack top of page 500: sum of
			 * the effective heights and 12pt gaps of
			 * the 500 pages before it. */
			double top500 = 0;
			for (int i = 0; i < 500; i++)
				top500 += PAGE_HS[i % 3] + 12.0;
			taos_viewer_set_page_sizes(&v, NP, aws, ahs);
			v.cache_budget = TAOS_CACHE_MAX_BYTES;
			v.mode = TAOS_ZOOM;
			v.zoom_scale = 1.25; /* fractional device scale */
			taos_viewer_set_view_size(&v, 612, 792);
			CHECK(taos_viewer_desired_scale(&v) > 1.249 &&
				taos_viewer_desired_scale(&v) < 1.251);
			/* Jump to the last page: its top aligns
			 * with the viewport top. The last page is
			 * 990 device px tall at 1.25, 198px more
			 * than the 792px viewport, so scrolling to
			 * the end clamps 198px past the top; a
			 * second huge scroll stays there and the
			 * centre page is the last page. */
			taos_viewer_goto_page(&v, 999);
			CHECK(taos_viewer_page(&v) == 999);
			CHECK(v.page_top_pt[500] == top500);
			int end_y = v.scroll_y;
			taos_viewer_scroll_by(&v, 0, 1000000);
			CHECK(v.scroll_y == end_y + 198);
			taos_viewer_scroll_by(&v, 0, 1000000);
			CHECK(v.scroll_y == end_y + 198);
			CHECK(taos_viewer_page(&v) == 999);
			/* The wanted set at the end is bounded:
			 * the visible last page plus at most the
			 * previous neighbour, at the fractional
			 * scale. Tiles likewise stay in the last
			 * two pages. */
			int aw_pages[8];
			double aw_scale = 0;
			int awn = taos_viewer_wanted_pages(&v, aw_pages,
				8, &aw_scale);
			CHECK(awn >= 1 && awn <= 2);
			CHECK(aw_pages[0] == 999);
			CHECK(aw_scale > 1.249 && aw_scale < 1.251);
			struct taos_tile atiles[64];
			double at_scale = 0;
			int atn = taos_viewer_wanted_tiles(&v, atiles,
				64, &at_scale);
			CHECK(atn >= 1 && atn <= 64);
			bool at_in_range = true;
			for (int i = 0; i < atn && i < 64; i++)
				if (atiles[i].page < 998 ||
					atiles[i].page > 999)
					at_in_range = false;
			CHECK(at_in_range);
			/* Middle of the stack by fast jump. */
			taos_viewer_goto_page(&v, 500);
			CHECK(taos_viewer_page(&v) == 500);
			CHECK(v.page_top_pt[500] == top500);
			/* Fractional fit-width: a 765px viewport
			 * over the 612pt reference page 502
			 * (index 501) fits at exactly 1.25. */
			taos_viewer_goto_page(&v, 501);
			taos_viewer_set_view_size(&v, 765, 792);
			taos_viewer_set_fit_mode(&v, TAOS_FIT_WIDTH);
			ds = taos_viewer_desired_scale(&v);
			CHECK(ds > 1.249 && ds < 1.251);
			/* One zoom step from the fractional fit:
			 * 1.25 x 1.25. */
			taos_viewer_zoom_step(&v, 1);
			ds = taos_viewer_desired_scale(&v);
			CHECK(ds > 1.56 && ds < 1.57);
			taos_viewer_zoom_step(&v, -1);

			/* Fast navigation churn: jump around the
			 * stack and publish a 100x100 image (40,000
			 * bytes) at the current page and scale on
			 * every stop, under a 90,000-byte budget.
			 * The cache must stay within budget after
			 * every publish, however fast the jumps. */
			v.mode = TAOS_ZOOM;
			v.zoom_scale = 1.25;
			taos_viewer_set_view_size(&v, 612, 792);
			v.cache_budget = 90000;
			bool churn_bounded = true;
			for (int iter = 0; iter < 120; iter++) {
				int target = (iter * 37 + 11) % NP;
				taos_viewer_goto_page(&v, target);
				struct taos_image churn =
					solid_image(100, 100, 0xff101010u);
				if (churn.px == NULL) {
					churn_bounded = false;
					break;
				}
				taos_viewer_set_image(&v, &churn,
					target, 1.25);
				if (taos_viewer_cache_bytes(&v) > 90000)
					churn_bounded = false;
			}
			CHECK(churn_bounded);
			/* Quarter turns at the stack end keep the
			 * centre page last at every rotation. */
			v.cache_budget = TAOS_CACHE_MAX_BYTES;
			taos_viewer_goto_page(&v, 999);
			for (int step = 0; step < 4; step++) {
				taos_viewer_rotate_step(&v, 1);
				CHECK(taos_viewer_page(&v) == 999);
			}
			CHECK(taos_viewer_rotation(&v) == 0);
			taos_viewer_set_rotation(&v, 0);
		}
		free(aws);
		free(ahs);
	}

	/* 0.3.0 (NB52): coordinate round-trips, search highlights,
	 * selection + copy permissions, jump-back history, link
	 * hit-testing and action dispatch. */
	{
		struct test_hooks_state hs = { 0 };
		const struct taos_viewer_hooks hooks = {
			.on_action = test_on_action,
			.on_copy = test_on_copy,
			.on_link = test_on_link,
			.data = &hs,
		};
		taos_viewer_set_hooks(&v, &hooks);
		taos_viewer_set_page_sizes(&v, 3, PAGE_WS, PAGE_HS);
		v.cache_budget = TAOS_CACHE_MAX_BYTES;
		v.mode = TAOS_ZOOM;
		v.zoom_scale = 1.25;
		taos_viewer_set_view_size(&v, 800, 600);
		taos_viewer_goto_page(&v, 0);

		/* Coordinate round-trip at 0/90/180/270 rotations. */
		int rots[4] = { 0, 90, 180, 270 };
		for (int ri = 0; ri < 4; ri++) {
			taos_viewer_set_rotation(&v, rots[ri]);
			double cx = 0, cy = 0;
			CHECK(taos_viewer_pt_to_canvas(&v, 0, 120.0, 240.0,
				    &cx, &cy));
			int out_p = -1;
			double px = 0, py = 0;
			CHECK(taos_viewer_canvas_to_pt(&v, (int)llround(cx),
				    (int)llround(cy), 0, &out_p, &px, &py));
			CHECK(out_p == 0 && fabs(px - 120.0) < 2.0 &&
				fabs(py - 240.0) < 2.0);
		}
		taos_viewer_set_rotation(&v, 0);

		/* Search matches, stepping, wrap-around and highlight draw. */
		struct taos_image white = solid_image(765, 990, 0xffffffffu);
		CHECK(white.px != NULL);
		taos_viewer_set_image(&v, &white, 0, 1.25);
		struct taos_find_match *ms = calloc(2, sizeof(*ms));
		struct taos_rect_pt *rs = calloc(2, sizeof(*rs));
		CHECK(ms != NULL && rs != NULL);
		ms[0] = (struct taos_find_match){
			.page = 0, .first_rect = 0, .rect_count = 1
		};
		ms[1] = (struct taos_find_match){
			.page = 2, .first_rect = 1, .rect_count = 1
		};
		rs[0] = (struct taos_rect_pt){ 80, 80, 180, 110 };
		rs[1] = (struct taos_rect_pt){ 40, 40, 140, 70 };
		taos_viewer_set_search_results(&v, "tam", true, ms, 2, rs, 2);
		CHECK(v.current_match == 0 && taos_viewer_page(&v) == 0);
		s = atom_win_render(win);
		CHECK(s != NULL);
		/* Current match amber blend over white (0xffffff) tints red/green
		 * higher than blue. */
		bool tinted = false;
		for (int y = 0; y < s->h && !tinted; y++)
			for (int x = 0; x < s->w; x++) {
				uint32_t p = s->px[(size_t)y *
					(size_t)s->stride + (size_t)x];
				unsigned rch = (p >> 16) & 0xffu;
				unsigned bch = p & 0xffu;
				if (rch > 0xe0 && bch < 0xb0 &&
					(p & 0xffffffu) != 0xffffffu) {
					tinted = true;
					break;
				}
			}
		CHECK(tinted);

		CHECK(taos_viewer_key(&v, ATOM_KEY_N, 0)); /* 'n' -> match 2 */
		CHECK(v.current_match == 1 && taos_viewer_page(&v) == 2);
		CHECK(taos_viewer_key(&v, ATOM_KEY_N, 0)); /* wraps to match 1 */
		CHECK(v.current_match == 0 && taos_viewer_page(&v) == 0);
		CHECK(taos_viewer_key(&v, ATOM_KEY_N, ATOM_MOD_SHIFT)); /* 'N' */
		CHECK(v.current_match == 1 && taos_viewer_page(&v) == 2);

		/* No-text feedback. */
		taos_viewer_set_search_results(&v, "missing", false, NULL, 0,
			NULL, 0);
		CHECK(atom_status_left_get(v.status) != NULL &&
			strstr(atom_status_left_get(v.status),
				"No selectable text") != NULL);

		/* Selection, copy permissions and Escape clear. */
		taos_viewer_goto_page(&v, 0);
		struct taos_rect_pt *sr = calloc(1, sizeof(*sr));
		char *stxt = strdup("selected fixture text");
		sr[0] = (struct taos_rect_pt){ 80, 140, 240, 170 };
		taos_viewer_set_selection(&v, 0, sr[0], true, sr, 1, stxt);
		taos_viewer_set_permissions(&v, false);
		CHECK(!taos_viewer_key(&v, ATOM_KEY_C, ATOM_MOD_CTRL) ||
			hs.copy_count == 0);
		CHECK(hs.copy_count == 0);
		CHECK(atom_status_left_get(v.status) != NULL &&
			strstr(atom_status_left_get(v.status),
				"not permitted") != NULL);
		taos_viewer_set_permissions(&v, true);
		CHECK(taos_viewer_key(&v, ATOM_KEY_C, ATOM_MOD_CTRL));
		CHECK(hs.copy_count == 1 &&
			strcmp(hs.last_copied, "selected fixture text") == 0);
		/* Selection blue tint appears on offscreen render. */
		s = atom_win_render(win);
		CHECK(s != NULL);
		bool blue_sel = false;
		for (int y = 0; y < s->h && !blue_sel; y++)
			for (int x = 0; x < s->w; x++) {
				uint32_t p = s->px[(size_t)y *
					(size_t)s->stride + (size_t)x];
				unsigned rch = (p >> 16) & 0xffu;
				unsigned bch = p & 0xffu;
				if (bch > 0xd0 && rch < 0xd0) {
					blue_sel = true;
					break;
				}
			}
		CHECK(blue_sel);
		CHECK(taos_viewer_key(&v, ATOM_KEY_ESC, 0));
		CHECK(!v.has_selection);

		/* Go-to-page jump history and Backspace return. */
		taos_viewer_goto_page(&v, 0);
		taos_viewer_goto_page_recorded(&v, 2, -1.0);
		CHECK(taos_viewer_page(&v) == 2);
		CHECK(taos_viewer_key(&v, ATOM_KEY_BACKSPACE, 0));
		CHECK(taos_viewer_page(&v) == 0);

		/* Link hit-testing under 0 and 90 degree rotation. */
		struct taos_link *pl = calloc(1, sizeof(*pl));
		pl[0] = (struct taos_link){
			.rect = { 100, 100, 220, 130 },
			.kind = TAOS_LINK_URI,
			.dest_page = -1,
			.dest_y_pt = -1.0,
			.uri = strdup("https://example.org/"),
			.note = strdup("External link: https://example.org/"),
		};
		taos_viewer_set_page_links(&v, 0, pl, 1);
		taos_viewer_set_rotation(&v, 90);
		double lcx = 0, lcy = 0;
		CHECK(taos_viewer_pt_to_canvas(&v, 0, 150.0, 115.0,
			    &lcx, &lcy));
		const struct taos_link *hit = taos_viewer_link_at(&v,
			(int)llround(lcx), (int)llround(lcy), NULL, NULL);
		CHECK(hit != NULL && hit->kind == TAOS_LINK_URI);

		/* Key action forwarding for find / goto / select-all. */
		CHECK(taos_viewer_key(&v, ATOM_KEY_SLASH, 0));
		CHECK(strcmp(hs.last_action, "find") == 0);
		CHECK(taos_viewer_key(&v, ATOM_KEY_J, 0));
		CHECK(strcmp(hs.last_action, "goto") == 0);
		CHECK(taos_viewer_key(&v, ATOM_KEY_A, ATOM_MOD_CTRL));
		CHECK(strcmp(hs.last_action, "select-all") == 0);
		taos_viewer_set_hooks(&v, NULL);
	}

	taos_viewer_free(&v);
	atom_shutdown();
	if (failures == 0)
		printf("test_viewer: ok\n");
	return failures != 0;
}
