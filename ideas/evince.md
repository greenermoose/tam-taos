# Evince

Read from upstream [48.6](https://gitlab.gnome.org/GNOME/evince/-/tags/48.6)
at `600f30b3cc4d38f56a153e5bff2e08775d166d15` (2026-12-15 release).
Cross-checked the current development revision `94e1f723c3dcab6041497faefa35c98d47f2da6a`
and the Evince 45.0 snapshot `80b393cac6468561664810d5e4a0f1897507062b`
retained in Papers' history.

## What it is

The established GNOME document viewer, written primarily in C with
GObject and GTK 3 at 48.6. GPLv2 according to README. The 48.6 tree has
790 tracked files including translations and several document backends.
It supports PDF through Poppler, and other formats via separate backends.

## Ideas worth taking

- **Viewer/document separation** (adopt, P01/P02).
  `libdocument/ev-document.c` defines document-level operations while
  `libview/ev-document-model.c` stores the display model. The PDF backend
  loads with Poppler, maps errors and renders via Cairo. A small C
  boundary will let tam-taos evolve its writer separately.
- **Bounded nearby-page cache** (adopt, P02).
  `libview/ev-pixbuf-cache.c` calculates rendered bytes of the visible
  range, then budgets preloaded pages before and after it (at most
  three on either side). Visible jobs receive urgent priority. Keep a
  byte-limited cache and deprioritize invalidated jobs.
- **Responsive document operations** (adopt, P02/P03).
  `libview/ev-job-scheduler.c` and `ev-jobs.c` separate rendering and
  other document jobs from interactive events. Keep one owner of each
  document handle and provide cancellation and generation checks.
- **Document navigation as an independent model** (adopt, P03).
  `shell/ev-sidebar-links.c`, `ev-sidebar-thumbnails.c` and
  `libview/ev-view.c` connect outline, page position and selection.
  Use the same page identity in outline and viewport.
- **Distinguish view rotation from persisted page changes** (adopt,
  P02/P09). The render context rotates Cairo output without rewriting
  PDF page dictionaries. Expose a separate persisted rotation action.
- **Warn before losing edits** (adopt, P06). In `shell/ev-window.c`,
  `ev_window_check_document_modified` checks annotations and forms
  before reload or close. The backend's save calls
  `poppler_document_save` and clears modified flags on success.
  Apply this policy to all tam-taos editing commands.
- **Map annotation and form coordinates carefully** (adopt, P07/P08).
  `backend/pdf/ev-poppler.c` implements text-field updates, highlights
  and annotation addition/removal using public Poppler APIs. Test
  lifecycle and coordinate behavior independently of toolkit controls.

## Things to avoid

- **Multi-format backend infrastructure** (reject). Focus on PDF and
  plain C modules. No GTK, extra document format or GNOME service
  dependency is needed.
- **Relying on a save call for arbitrary content editing** (reject).
  The PDF backend handles forms and annotations, but the public Poppler
  API does not provide arbitrary page-stream and resource replacement.
- **Recovering malformed documents for editing without validation**
  (reject). Viewer tolerance is useful. Writing requires a resolved and
  checked object graph.

## Where to look

- `backend/pdf/ev-poppler.c`: load, render, save, selection, forms and
  annotations.
- `libview/ev-document-model.c`, `ev-pixbuf-cache.c`,
  `ev-page-cache.c`, `ev-job-scheduler.c`, `ev-jobs.c`: view and jobs.
- `shell/ev-window.c` and `ev-sidebar*.c`: save, navigation, UI state.
- [48.6 release notes](https://download.gnome.org/sources/evince/48/evince-48.6.news)
  include PDF annotation lifetime and outline handling fixes worth
  covering with tam-taos regression tests.
