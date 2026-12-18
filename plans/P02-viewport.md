# P02 — Reading and navigation

- **Status:** Complete at 0.2.0 (0.1.1 = W5 live fit-page/
  fit-width, single-page navigation and zoom; 0.1.2 = W8 continuous
  scrolling across pages; 0.1.3 = W10 byte-accounted page cache;
  0.1.4 = W11 view rotation; 0.1.5 = W12 canvas focus on open;
  0.1.6 = W13 tiling oversized pages;
  0.1.7 = W14 horizontal arrow scrolling;
  0.1.8 = W15 oversized draw placement;
  0.1.9 = W16 PH02 acceptance checks)
- **Phase:** PH02

## Goal

Make normal long-document reading responsive.

## Versions

### 0.2.0

- Maintain a document-independent viewport in logical pixels; implement continuous scrolling, current page, page jumps, fit width/page, zoom and view rotation.
- Schedule visible pages before nearby pages; keep a bounded byte-accounted cache, with keys including document revision, page, scale and rotation. Limit allocations and tile oversized pages.
- Use the tam-atom scale and frame callbacks; cancel queued obsolete jobs and discard stale completed results. Preserve an anchor while zooming or resizing.

## Decided during the phase

- 2026-12-18 (W6): interim patch versions between minors. Each
  landed PH02 milestone bumps the patch (0.1.1 for W5, then
  0.1.2, ...); PH02 acceptance bumps to 0.2.0.
- 2026-12-18 (W7): the same procedure applies in every later
  series (0.2.1, 0.2.2, ... toward 0.3.0, and so on).

- 2026-12-18 (W5): one page at a time first; continuous scrolling,
  the byte-accounted cache, view rotation and tiling follow in later
  PH02 slices. The worker reopens the document per render job
  (path, password, page, scale, generation), keeping today's
  worker-owns-the-document model; views are latest-wins with one
  queued slot and stale results are discarded. Live fit derives the
  scale from the canvas draw area (device pixels) and re-renders at
  that scale rather than scaling cached pixels.
- 2026-12-18 (W8): continuous scrolling landed as 0.1.2. Pages are
  one vertical stack at a single scale (12pt logical gap, each page
  centred horizontally); the current page is the one at the viewport
  centre, and fit modes size against a reference page (set by page
  jumps and Fit clicks) so scrolling to a differently sized page
  does not refit. Wheel/arrow scrolling crosses boundaries; page
  jumps align the page top. Zoom, fit changes and resizes preserve
  the centre stack point. The first job of an open returns
  all-page sizes (`taos_document_page_sizes`); wanted pages
  (visible, then previous, then next) run as one-generation batches
  through the worker queue, already-rendered pages filtered out.
  Interim retention is count-bounded slots (visible +/- 1, cap 8);
  pending pages draw blank grey, never stale pixels. The
  byte-accounted cache (which also removes reopen-per-job),
  rotation and tiling follow in that order.

- 2026-12-18 (W10): the byte-accounted cache landed as 0.1.3.
  The viewer keeps a dynamic cache keyed by document revision,
  page, scale and rotation, budgeted at 128 MiB of pixels
  (TAOS_CACHE_MAX_BYTES); eviction is LRU, wanted pages last, and
  one image larger than the budget is retained alone so extreme
  screenshots still work. The worker is now one persistent thread
  that owns its Poppler document between jobs (the password copy
  is dropped after the open attempt) and publishes at most one
  unconsumed result; batches carry the viewer revision as well
  as the generation, and results from either mismatch are
  discarded. Rotation and tiling follow next; the 1,000-page and
  fractional-scale acceptance checks still close PH02 at 0.2.0.

- 2026-12-18 (W11): view rotation landed as 0.1.4. Display-only,
  stepped clockwise 0/90/180/270 by `R` or the Rotate button, on
  top of each page's own `/Rotate`: Poppler already folds a page's
  rotation into its reported size and rendering, so the viewer
  stores those displayed sizes and swaps width/height at 90/270
  (effective sizes drive stack tops, fit scales, wanted pages and
  drawing). Rotating preserves the centre page and the centre's
  fraction within it; the worker job/result carry the rotation
  and stale-angle results are discarded beside stale generations
  and revisions; notification coalescing includes the rotation,
  so even a 180-degree turn at an unchanged scale re-requests.
  Cache entries at other angles are kept (rotate-back hits).
  Binding `R` was the plan's reversible default, approved without
  change. Tiling oversized pages follows next; the 1,000-page
  and fractional-scale acceptance checks still close PH02.

- 2026-12-18 (W12): canvas focus on open landed as 0.1.5.
  Fred reported `R` doing nothing on 0.1.4: tam-atom focus
  moves only by keyboard and a click does not focus the
  canvas, so after opening, focus sat on the path entry or
  Open button and canvas keys were inert (the Rotate button
  worked by mouse). `taos_viewer_set_page_sizes` now focuses
  the canvas on a successful open, so arrows, zoom and `R`
  work at once; the password prompt still takes focus when a
  file is encrypted, and Shift-Tab from the path entry also
  reaches the canvas. Tiling follows next.

- 2026-12-18 (W13): tiling oversized pages landed as 0.1.6.
  Pages render and cache in 1024px displayed-space tiles
  (`taos_document_render_tile` clips and translates in the
  document layer; the viewer cache key gains the tile origin and
  the displayed page size, and eviction protects wanted tiles).
  Worker jobs carry one tile; the wanted set is visible tiles,
  then the neighbours' nearest bands, and notification
  coalescing now includes scroll and viewport size so moving
  inside a page requests its new tiles. Whole-page renders keep
  the 64 MP bound (the screenshot path depends on it); a tile is
  bounded itself. Tiled assembly is pixel-identical to the whole
  render at all rotations and fractional scales in tests. Fred
  confirmed view rotation works on 0.1.5 (no retry needed). The
  1,000-page and fractional-scale acceptance checks still close
  PH02 at 0.2.0.

- 2026-12-18 (W14): Left/Right horizontal scrolling landed as
  0.1.7. Fred reported arrow keys scrolling vertically but not
  horizontally on the oversized page: Left/Right were page
  jumps, which reset the horizontal offset, and horizontal
  scrolling existed only for sideways wheel events. Left/Right
  now scroll horizontally (48 device px, like Up/Down) while
  the current page is wider than the viewport and can still
  move that way; at the edge, or when the page fits, they keep
  their previous/next page meaning. Page Down/Page Up and
  Space are unchanged.

- 2026-12-18 (W15): oversized draw placement fixed as 0.1.8.
  Fred could scroll all the way right but not left on the
  oversized page: draw_canvas centred oversized pages and
  then subtracted scroll_x, shifting the page left by half
  the excess width so the leftmost strip was unreachable at
  scroll_x 0. Oversized pages now place by scroll_x alone,
  matching the wanted-tile maths; pages that fit are still
  centred. Fred accepted the oversized tiling trial on
  0.1.8 (2026-12-18, "Works great"); the W10 cache trial
  remains open separately.

- 2026-12-18 (W16): the PH02 acceptance checks landed as 0.1.9.
  A generated 1,000-page fixture cycling the three mixed sizes
  (`tests/fixtures/thousand.pdf`, from make-fixtures.lua) is
  exercised in test_document (size table, spot texts,
  fractional-scale and rotated render sizes, repeated zoom,
  tiled assembly pixel-identical at 1.25/90 and 0.75/270) and
  test_viewer (stack tops over 1,000 pages, end clamp, bounded
  wanted set, fractional fit-width and zoom steps, a 120-jump
  navigation churn that keeps the cache within budget, and
  quarter turns at the stack end). The headless tam-pane check
  adds a 1.5-scale screenshot, a page-1000 screenshot and the
  --exit-after window over the 1,000-page document. `make test`
  and `make sanitize` pass (LeakSanitizer stays off for the
  library font caches, as before). Nothing in the checks
  needed a code change.

- 2026-12-18 (W17): Fred accepted 0.1.9 graphically
  ("Good enough. I accept."), after asking how to jump to
  the first, middle and last pages: Home/End do the ends and
  there is no go-to-page-number control, so the middle is
  reached by scrolling; he judged that good enough. PH02 is
  complete at 0.2.0. The next phase is PH03 (P03-discovery).

## Acceptance

- Exercise a 1,000-page generated document, repeated zoom and fast navigation, mixed page sizes and 90/180/270-degree rotation. Cache and outstanding jobs stay within documented bounds.
- Verify navigation, pixel sharpness and controls across 1x and fractional scales on tam-pane; closing during rendering leaves no leaks or stale UI results.

## Dependencies

Existing dependencies; tam-atom canvas and input API.

## Risks

Large zoom and malformed geometry can exhaust memory; enforce checked sizes and bounded queues. Keep display rotation independent of persisted page rotation.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
