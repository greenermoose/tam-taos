# Poppler

Read from [fc2bd44a8e03aa7b72f574b74d50d89f83c6fc39](https://gitlab.freedesktop.org/poppler/poppler/-/commit/fc2bd44a8e03aa7b72f574b74d50d89f83c6fc39)
(2026-12-18), with the system poppler-glib 26.11.0 headers checked.
The source tree has 862 tracked files.

## What it is

A GPL PDF rendering and document library derived from Xpdf. Its engine
is C++, with a supported C interface in glib/. It handles difficult PDF
rendering, fonts, images, text extraction and common annotation and
form operations. It is a system dependency of tam-taos under the fixed
dependency policy.

## Ideas worth taking

- **Use the public C API** (adopt, P01). The `glib/poppler-document.h`
  constructors accept files, bytes and streams, return errors and
  handle passwords. Expose those results through owned C document
  handles. Render pages through the Cairo API in `poppler-page.h`.
- **Separate extraction and rendering** (adopt, P03). Page methods
  provide text, layout rectangles, selected text, search results,
  link mappings and image mappings. Preserve view geometry and free
  returned lists according to the API. These rectangles do not prove
  a unique correspondence with a PDF content operator.
- **Support document permissions** (adopt, P01/P06).
  `poppler_document_get_permissions` exposes distinct print, modify,
  copy, note, form and assembly permissions. Check permitted actions
  and disable unsupported ones with a reason.
- **Use existing markup/form APIs where sufficient** (adopt, P07/P08).
  `poppler-annot.h`, `poppler-page.h` and `poppler-form-field.h`
  expose constructors, annotation add/remove and field setters.
  Reopen a serialized result before switching the authoritative
  document revision.
- **Test edited output independently of the writer** (adopt, P05).
  Poppler's rendering and extraction are valuable witnesses for
  native writer output. Check unaffected pages and extracted content
  as well as the intended change.

## Things to avoid

- **Private C++ interfaces** (reject). Header and class internals in
  poppler/ are implementation details, and the project documents
  unstable internal APIs. Use the public GLib interface.
- **Using save-a-copy to persist edits** (reject).
  `glib/poppler-document.cc` implements `poppler_document_save` with
  saveAs and `save_a_copy` with saveWithoutChangesAs. The latter
  discards form and annotation changes. `save_to_fd` has an explicit
  include-changes argument and takes ownership of the descriptor.
  Preserve dirty state until write and reopen succeed.
- **Using extraction as an editing model** (reject). The public C
  headers expose image/text extraction, but lack general page-tree,
  content-stream and resource replacement APIs. P04/P05 build those
  capabilities in C17, with P10/P11 checking supported occurrences.

## Where to look

- `glib/poppler-document.{h,cc}`: ownership, passwords, saving.
- `glib/poppler-page.{h,cc}`: rendering, text and geometry.
- `glib/poppler-annot.h`, `poppler-form-field.h`: editable values.
- `poppler/`, `splash/`: implementation detail for understanding
  rendering or extraction behavior.
