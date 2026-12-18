# Data structures

The structures as built in PH01/PH02 (0.1.0, 0.2.0 in progress).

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
  image with `taos_image_free`, or transfers ownership to the viewer
  with `taos_viewer_set_image`, which zeroes the caller's struct.
  An image is immutable once published; replacing it frees the old
  buffer on the UI thread.

## Open result and worker job (`src/main.c`)

- `struct job`: one render request — path and password copies, the
  page (0-based), the scale in device pixels per point (≤ 0 asks
  the worker for its nominal fit), and a generation number. The
  worker opens the document, renders that page, and frees the
  document before publishing; path/password ownership moves into
  the result.
- `struct result`: the worker's reply — open status, a short error
  message, the path, the page image, page count, the page actually
  rendered and its scale, the page size in points, and the job's
  generation. Published through `app.pending` under `app.lock` and
  announced by one byte on a pipe watched by the atom main loop.
  Ownership passes to the UI callback, which frees the result after
  applying it. One job runs at a time; a view change while busy
  replaces the single `app.queued` job (latest wins), and a result
  whose generation is no longer current is discarded undisplayed.
  Path/password are committed to `app.doc_path`/`app.doc_password`
  only on a current-generation success, and are cleared when a new
  open starts, so navigation never renders a superseded file.

## View state (`struct taos_viewer`, `src/viewer.h`)

- `page`, `pages`: current page (0-based) and document length.
- `mode`: `TAOS_FIT_PAGE`, `TAOS_FIT_WIDTH` or `TAOS_ZOOM` (with
  `zoom_scale`). The desired scale is derived from the last canvas
  draw area (`view_w`/`view_h`, device pixels) and the current
  page size in points; zoom steps multiply by 1.25 and clamp to
  0.05–16 device pixels per point.
- `scroll_x`/`scroll_y`: device-pixel offsets into the image when
  it is larger than the canvas, clamped at draw time. Page changes
  reset them; zoom/fit changes rescale them by the scale ratio.
- `rendered_page`/`rendered_scale`: what the current image is.
- Notification coalescing: `notified_page`/`notified_scale` record
  the last view handed to the `on_view` callback, so repeated
  draws at one size do not re-request a render.
- Layout note: the top box must expand into the window
  (`atom_expand(box, 1, 1)`), or it and the canvas inside it stay
  at natural height — a canvas's measure is zero in tam-atom, so
  without expansion the canvas collapses to its `atom_min_size`
  (now a floor of 320×200, not a fixed size).

## Rendering bounds

`taos_document_render` refuses a scale that is not positive and
finite, and any image over 64 megapixels, so a hostile page size
cannot force an unbounded allocation.
