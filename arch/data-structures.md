# Data structures

The structures as built in PH01/PH02 (0.1.0, 0.1.2 in progress).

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
  struct and stores the image in a page slot. An image is immutable
  once published; replacing or evicting a slot frees its buffer on
  the UI thread.

## All-page sizes (`taos_document_page_sizes`, `src/document.h`)

Two caller-owned arrays (widths and heights in points, one entry
per page) so the viewer can lay out the whole stack before later
pages are rendered. Any page without a positive size fails the
whole call. The viewer copies both arrays.

## Open result and worker job (`src/main.c`)

- `struct job`: one render request — path and password copies, the
  page (0-based), the scale in device pixels per point (≤ 0 asks
  the worker for its nominal fit), a `want_sizes` flag, and a
  generation shared by every job in one wanted batch. The worker
  opens the document, renders that page, and frees the document
  before publishing; path/password ownership moves into the result.
- `struct result`: the worker's reply — open status, a short error
  message, the path, the page image, page count, the page actually
  rendered and its scale, the page size in points, the all-page
  size arrays when `want_sizes` was set, and the batch generation.
  Published through `app.pending` under `app.lock` and announced by
  one byte on a pipe watched by the atom main loop. Ownership passes
  to the UI callback, which frees the result after applying it.
- Scheduling: one job runs at a time. `schedule_batch` queues a
  wanted set (visible pages first, then previous, then next; pages
  already retained at this scale are filtered out by `request_view`)
  and replaces any queued batch when the view moves (latest wins).
  A result whose generation is no longer current is discarded
  undisplayed. Path/password are committed to `app.doc_path` /
  `app.doc_password` only on a current-generation success, and are
  cleared when a new open starts, so navigation never renders a
  superseded file.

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
- `slots[TAOS_MAX_SLOTS]`: retained page images keyed by page and
  scale. `taos_viewer_set_image` installs and then prunes to the
  visible range plus one neighbour on each side at that scale
  (interim count bound; the byte-accounted cache replaces this in
  a later PH02 slice). `notify_view` prunes to the desired scale
  before requesting, so a stale-scale image is never drawn; pages
  without a matching slot draw as blank grey rectangles.
- Notification coalescing: `notified_first`/`notified_last`/
  `notified_scale` record the visible range and scale last handed
  to `on_view`, so repeated draws at one size, and scrolls that do
  not change the visible range, do not re-request renders.
- Wanted set: `taos_viewer_wanted_pages` returns the visible pages
  in stack order, then the previous page, then the next, plus the
  desired scale.
- Layout note: the top box must expand into the window
  (`atom_expand(box, 1, 1)`), or it and the canvas inside it stay
  at natural height — a canvas's measure is zero in tam-atom, so
  without expansion the canvas collapses to its `atom_min_size`
  (now a floor of 320×200, not a fixed size).

## Rendering bounds

`taos_document_render` refuses a scale that is not positive and
finite, and any image over 64 megapixels, so a hostile page size
cannot force an unbounded allocation.
