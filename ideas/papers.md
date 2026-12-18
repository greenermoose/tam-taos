# Papers

Read from the C and Rust source at
[21bc97ae55c795306ea0ae0c647e54d8d0855933](https://gitlab.gnome.org/GNOME/papers/-/commit/21bc97ae55c795306ea0ae0c647e54d8d0855933)
(2026-12-17).

## What it is

GNOME's document viewer, descended from Evince. It uses C/GObject
libraries and a Rust shell on GTK 4 and libadwaita, with Poppler for PDF.
The README describes GPLv2 licensing; the checkout contains 757 tracked
files, including localization, tests and non-PDF backends.

## Ideas worth taking

- **Document state separate from view** (adopt, P02). The
  `libview/context/pps-document-model.c` model and the view layer keep
  page position, scale and rotation distinct from document data.
  Keep a single viewport model shared by navigation controls.
- **Visible pages before prefetch** (adopt, P02).
  `libview/pps-pixbuf-cache.c` changes job priority as the viewport moves
  and estimates cache cost by page size; `pps-job-scheduler.c` sorts
  pending jobs. Use immutable pixel results tagged with the current
  document and request revisions and apply a byte budget.
- **Coordinate conversions at one boundary** (adopt, P03).
  `libdocument/backend/pdf/pps-poppler.c` converts rectangles between PDF
  and view coordinate conventions. Use paired transforms with explicit
  page boxes and rotation, and test the round trip.
- **Focused reading controls** (adopt, P03). The shell separates
  navigation, search, outline, annotations and thumbnail panels in
  `shell/src/page_selector.rs`, `find_sidebar.rs` and
  `sidebar_thumbnails.rs`. Keep the page central, with switchable
  keyboard-accessible side panels.
- **Annotation overlays and editable forms** (adopt, P07/P08).
  `libview/pps-annotation-layer.c`, `pps-annotation-overlay.c` and
  `pps-form-overlay.c` associate document geometry with interactive
  controls. Reuse that separation in the tam-atom canvas.
- **Shared undo context** (adopt, P06).
  `libview/context/pps-undo-context.c` holds undo/redo queues; handler
  actions carry their own reversal data and reset on document change.
  Extend this concept across structural, text and image edits.
- **Explicit unsaved state** (adopt, P06).
  `shell/src/document_view.rs` and `window.rs` distinguish modified
  forms and annotations and ask before reload or close; the PDF backend
  clears modified flags after a successful Poppler save. Retain dirty
  state through a failed write or cancelled dialog.

## Things to avoid

- **GNOME-specific stack and format plug-ins** (reject). GTK, libadwaita,
  Rust bindings and non-PDF backends are unnecessary for the fixed
  tam-taos scope. Use native controls and a small PDF-specific interface.
- **Assuming rendered selection identifies a writable text object**
  (reject). Poppler mappings support viewing and annotations. Native
  content replacement needs additional source-object identity and
  encoding checks.
- **Unlimited page-sized allocations** (reject). Even visible pages
  can exhaust memory at high zoom. Apply per-surface and total budgets;
  tile huge pages if needed.

## Where to look

- `libdocument/backend/pdf/pps-poppler.c`: loading, rendering, links,
  forms, markup and writing via public Poppler calls.
- `libview/pps-view.c`, `pps-page-cache.c`, `pps-pixbuf-cache.c` and
  `context/pps-search-context.c`: layout and asynchronous content.
- `libview/context/pps-annotations-context.c` and
  `pps-undo-context.c`: annotation commands and reversal.
- `shell/src/document_view.rs`, `window.rs` and `sidebar*.rs`:
  interaction and document lifecycle.
