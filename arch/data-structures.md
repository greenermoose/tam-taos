# Data structures

The structures as built in PH01/PH02 (0.1.0, 0.1.3 in progress).

## Page image (`struct taos_image`, `src/document.h`)

A rendered page, published from the worker thread to the UI thread.

- `px`: owned pixel buffer, `w * h` words.
- `w`, `h`: image size in device pixels.
- `stride`: row length in pixels; always equal to `w` (tightly
  packed copy, see below).
- Pixel format: `0xAARRGGBB` words with premultiplied alpha, exactly
  Cairo `CAIRO_FORMAT_ARGB32` as stored on a little-endian machine.
  This is the same word layout `tam-atom` surfaces use
  (`atom_surface.px`), so the canvas draw callback can copy rows
  directly. Page images are filled opaque white before rendering, so
  in practice the alpha byte is `0xff` everywhere.
- Lifetime: the buffer is copied out of the Cairo surface in
  `taos_document_render` and owned by the image; the Cairo surface
  is destroyed before the function returns. The caller frees the
  image with `taos_image_free`, or transfers ownership to the
  viewer with `taos_viewer_set_image`, which zeroes the caller's
  struct and stores the image in the page cache. An image is
  immutable once published; replacing or evicting a cache entry
  frees its buffer on the UI thread.

## All-page sizes (`taos_document_page_sizes`, `src/document.h`)

Two caller-owned arrays (widths and heights in points, one entry
per page) so the viewer can lay out the whole stack before later
pages are rendered. Any page without a positive size fails the
whole call. The viewer copies both arrays.

## Open result and worker job (`src/main.c`)

- `struct job`: one request — for an open, path and password
  copies; for a render, neither. Plus the page (0-based), the
  scale in device pixels per point (≤ 0 asks the worker for its
  nominal fit), a `want_sizes` flag, a generation shared by every
  job in one wanted batch, and the viewer revision at queue time.
  The single persistent worker thread owns its Poppler document
  between jobs: an open job closes the old document, opens the
  new one, and drops the password copy; render jobs run against
  the open document with no reopen.
- `struct result`: the worker's reply — open status, a short error
  message, the path (open jobs only), the page image, page count,
  the page actually rendered and its scale, the page size in
  points, the all-page size arrays when `want_sizes` was set, and
  the batch generation and revision. Published through
  `app.pending` under `app.lock`, announced by one byte on a pipe
  watched by the atom main loop; the worker waits for the UI to
  consume a result before publishing the next, so `app.pending`
  is never overwritten. Ownership passes to the UI callback,
  which frees the result after applying it (the viewer takes the
  image; an open result's path becomes `app.doc_path`).
- Scheduling: one job runs at a time on the worker. `schedule_batch`
  queues a wanted set (visible pages first, then previous, then
  next; pages already cached at this scale are filtered out by
  `request_view`) and replaces any queued batch when the view
  moves (latest wins). A result whose generation or revision is
  no longer current is discarded undisplayed. Starting a new
  open resets the viewer (bumping its revision) and clears
  `app.doc_path`, so navigation never renders a superseded file
  into the new view.

## View state (`struct taos_viewer`, `src/viewer.h`)

- `page_ws`/`page_hs`/`page_top_pt`: per-page sizes in points and
  each page's top in stack coordinates (points, including a 12pt
  gap after every page except as accumulated). Owned arrays, freed
  on reset/free/replacement.
- `page`: the page at the viewport centre, derived from the stack
  offset after every scroll, jump, zoom, fit or resize. A centre in
  a gap belongs to the next page.
- `fit_ref`: the page fit modes size against. Page jumps and Fit
  clicks set it; scrolling does not, so crossing to a differently
  sized page keeps the stack scale instead of refitting.
- `mode`: `TAOS_FIT_PAGE`, `TAOS_FIT_WIDTH` or `TAOS_ZOOM` (with
  `zoom_scale`). The desired scale is derived from the last canvas
  draw area (`view_w`/`view_h`, device pixels) and the reference
  page size in points; zoom steps multiply by 1.25 and clamp to
  0.05–16 device pixels per point.
- `scroll_x`/`scroll_y`: device-pixel offsets. `scroll_y` is the
  stack offset of the viewport top; `scroll_x` shifts oversized
  pages (pages that fit are centred and ignore it). Both clamp to
  the stack/viewport at the current scale. Page jumps reset both
  (top of the target page, x = 0); zoom, fit and resize changes
  preserve the centre stack point (and rescale x by the ratio).
- `cache` (dynamic array of `struct taos_slot`, with `cache_n`,
  `cache_bytes` and `cache_budget`): retained tile images keyed by
  document revision, page, scale, rotation and tile origin
  (`tx`/`ty` in the displayed page), each carrying the displayed
  page size it came from. Each entry
  accounts `stride × height × 4`
  bytes (overflow-checked); the budget is `TAOS_CACHE_MAX_BYTES`
  (128 MiB). `taos_viewer_set_tile` installs (a whole published
  image is the (0,0) tile of a page its own size), then evicts
  least-recently-used entries — wanted tiles (visible tiles plus
  the neighbours' nearest bands) last — until the budget holds; one
  image larger than the budget is retained alone. The revision
  bumps on every reset/`set_page_sizes`, which also empties the
  cache. Draw and `has_tile` lookups touch the LRU clock and
  match the desired scale exactly, so a stale-scale or
  stale-revision image is never drawn; tiles without a matching
  entry draw as blank grey rectangles.
- Notification coalescing: `notified_first`/`notified_last`/
  `notified_scale`/`notified_rotation` record the visible range,
  scale and view rotation last handed to `on_view`, and
  `notified_scroll_x`/`notified_scroll_y`/`notified_view_w`/
  `notified_view_h` record the scroll and viewport size, so
  repeated draws at one size do not re-request renders, but
  moving inside a page (which changes the wanted tiles) always
  does; a rotation always does, even
  at 180 degrees where sizes and scale are unchanged.
- View rotation (`rotation`, degrees clockwise): display-only and
  persistent across documents. Page sizes are stored as Poppler
  displays them (a page's own `/Rotate` folded in); the effective
  size swaps width/height at 90/270 (`eff_w`/`eff_h`), and stack
  tops, fit scales, wanted pages and drawing all use the
  effective size. `taos_viewer_set_rotation` normalises to
  0/90/180/270 and preserves the centre page plus the centre's
  fraction within its effective height. Worker jobs/results carry
  the rotation; mismatches are discarded with stale generations
  and revisions.
- Wanted set: `taos_viewer_wanted_pages` returns the visible pages
  in stack order, then the previous page, then the next, plus the
  desired scale. `taos_viewer_wanted_tiles` is the tile-granular
  form the worker uses: visible tiles row-major, then the
  previous page's bottom viewport-height band, then the next
  page's top band, each clipped to the viewport's horizontal
  page-coordinate range. Tiles are 1024 device pixels square
  (`TAOS_TILE_PX`), clipped at page edges, in post-rotation
  displayed space.
- Layout note: the top box must expand into the window
  (`atom_expand(box, 1, 1)`), or it and the canvas inside it stay
  at natural height — a canvas's measure is zero in tam-atom, so
  without expansion the canvas collapses to its `atom_min_size`
  (now a floor of 320×200, not a fixed size).

## Rendering bounds

`taos_document_render` refuses a scale that is not positive and
finite, and any image over 64 megapixels, so a hostile page size
cannot force an unbounded allocation. `taos_document_render_tile`
renders one 1024px tile instead: the tile itself is bounded the
same way, but the page behind it is not, so oversized pages
render tile by tile; the clip is taken in device space before
the rotation and scale transforms compose under it, and the
turn geometry is the full displayed page.
