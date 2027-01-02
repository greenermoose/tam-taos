# P03 — Find, selection and document navigation

- **Status:** In progress (`0.3.0` built for NB52; outline and thumbnail sidebars deferred to `0.3.x`)
- **Phase:** PH03

## Goal

Make the viewer useful for reading and extracting information.

## Versions

### 0.3.0 (NB52, Tamlinux 0.9 Newport Beauty)

- Centralize transforms between canonical top-down displayed PDF points (`/Rotate` and `/CropBox` folded in), view rotation (`0°`/`90°`/`180°`/`270°`), and canvas device pixels.
- Implement full-document Unicode text search (`Ctrl+F` / `/`, `n` / `N`, `Enter` / `Shift+Enter`, match highlights, cancelable worker search) and clear feedback on missing text (including scans / image-only PDFs).
- Implement pointer drag selection, `Ctrl+A` page selection, and clipboard copy (`Ctrl+C` / `Copy` button via `atom_clipboard_set`), subject to `POPPLER_PERMISSIONS_OK_TO_COPY`.
- Implement go-to-page / `/PageLabels` navigation (`j`) with `Backspace` jump-back history.
- Implement internal destination links and external `http://`/`https://`/`mailto:` links opened only after deliberate user confirmation (`atom_confirm` -> `tam-open`); disable active actions (`JavaScript`, `Launch`, remote) with clear status reasons.
- Integrate `libtam-tui` action tables (`--binds`, user key files, live reload), updated `Ctrl+G` Guide, and Preview labelling in `README` and `--version`.

### 0.3.x (post-0.9)

- Outline and thumbnail sidebars with deferred loading.

## Acceptance

- Find known Unicode text, match across pages and wrapped lines, and cancel a long search. Verify selected text and highlight positions at different zooms and rotated/cropped pages.
- Test keyboard navigation, copy hook/permission refusal, no-text/scan feedback, page-number/label jumps, internal links, external link confirmation, `--binds`, and headless `tam-pane` rendering.

## Decisions

- **2027-01-02 (Fred):** Include go-to-page and internal/external links in `0.3.0` (NB52), label `--version` as `tam-taos 0.3.0 (preview)`, and defer outline and thumbnail sidebars to `0.3.x`.

## Dependencies

Existing Poppler, tam-atom and libtam (`libtam-tui`, `libtam-actions`, `libtam-keymap`, `libtam`) APIs.

## Risks

Text extraction can differ from visual order; report no text where appropriate and avoid treating rectangles as writable object IDs.
