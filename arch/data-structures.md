# Data structures

The structures as built in PH01 (0.1.0 in progress).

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

- `struct job`: the path and password copies handed to the worker
  thread; the worker frees them.
- `struct result`: the worker's reply — open status, a short error
  message, the path, the page image, page count and page size in
  points. Published through `app.pending` under `app.lock` and
  announced by one byte on a pipe watched by the atom main loop.
  Ownership passes to the UI callback, which frees the result after
  applying it. One job runs at a time in 0.1.0.

## Rendering bounds

`taos_document_render` refuses a scale that is not positive and
finite, and any image over 64 megapixels, so a hostile page size
cannot force an unbounded allocation.
