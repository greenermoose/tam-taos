# tam-taos roadmap

A native C17 graphical PDF viewer and editor for the Tamlinux desktop.

- **Current version:** 0.2.0 (`dev`)
- **Progress:** PH01 complete at 0.1.0: the native reader foundation
  (window, Poppler/Cairo rendering, build contract) and the writer
  experiment are built, tested and accepted. PH02 in progress toward
  0.2.0: 0.1.1 landed live fitting, navigation and zoom; 0.1.2
  landed continuous scrolling across pages; 0.1.3 landed the
  byte-accounted page cache and the document-owning worker; 0.1.4
  landed display-only view rotation; 0.1.5 focuses the canvas
  when a document opens so canvas keys work at once; 0.1.6
  tiles oversized pages (1024px tiles) so they render and
  cache within bounds at any zoom; 0.1.7 makes Left/Right
  scroll horizontally inside oversized pages; 0.1.8 fixes
  oversized draw placement so both page edges are reachable;
  0.1.9 adds the PH02 acceptance checks (1,000-page mixed-size
  fixture, fractional scales, fast navigation, cache bound),
  which Fred accepted graphically ("Good enough. I accept.");
  0.2.0 is the PH02 acceptance.
- **Versioning:** A phase acceptance bumps the minor version
  (0.1.0, 0.2.0, ...). Between minors, each interim milestone
  that lands bumps the patch version by one, so every landed
  slice has a distinct version; the next minor acceptance resets
  the patch to 0. The same procedure applies in every series:
  0.1.1, 0.1.2, ... toward 0.2.0, then 0.2.1, 0.2.2, ... toward
  0.3.0, and so on for all later phases. Component versions are
  independent of Tamlinux. Add minor milestones when substantial
  work warrants them.

## Phase summary

| Phase | Versions | Goal | Plan | Status |
|---|---|---|---|---|
| PH01 | 0.1.0 | Native reader foundation | [P01-foundation.md](plans/P01-foundation.md) | Complete |
| PH02 | 0.1.1 → 0.2.0 | Reading and navigation | [P02-viewport.md](plans/P02-viewport.md) | Complete |
| PH03 | 0.3.0 | Find, selection and document navigation | [P03-discovery.md](plans/P03-discovery.md) | Planned |
| PH04 | 0.4.0 | C17 PDF object reader | [P04-object-reader.md](plans/P04-object-reader.md) | Planned |
| PH05 | 0.5.0 | Native PDF writer | [P05-writer.md](plans/P05-writer.md) | Planned |
| PH06 | 0.6.0 | Document transactions and safe saving | [P06-edit-history.md](plans/P06-edit-history.md) | Planned |
| PH07 | 0.7.0 | Annotations and free text | [P07-annotations.md](plans/P07-annotations.md) | Planned |
| PH08 | 0.8.0 | Interactive PDF forms | [P08-forms.md](plans/P08-forms.md) | Planned |
| PH09 | 0.9.0 | Page organization | [P09-page-organization.md](plans/P09-page-organization.md) | Planned |
| PH10 | 0.10.0 | Replace existing images | [P10-image-editing.md](plans/P10-image-editing.md) | Planned |
| PH11 | 0.11.0 | Replace existing text runs | [P11-text-editing.md](plans/P11-text-editing.md) | Planned |
| PH12 | 0.12.0 | Desktop integration and accessibility | [P12-desktop.md](plans/P12-desktop.md) | Planned |
| PH13 | 0.13.0 | Compatibility and reliability | [P13-reliability.md](plans/P13-reliability.md) | Planned |
| PH14 | 1.0.0 | 1.0 daily-use acceptance | [P14-daily-use.md](plans/P14-daily-use.md) | Planned |

## Decided

- 2026-12-18, Fred approved a public tam-idol 1.8.1 repository at 0.0.0.
  The application uses tam-atom, libtam, system Poppler C API, Cairo
  and GLib with a first-party C17 PDF writer. qpdf supplies ideas.
- 2026-12-18, Fred directed interim versions between minors: each
  landed milestone between 0.1.0 and 0.2.0 gets its own patch
  version (0.1.1, 0.1.2, ...); 0.2.0 remains the PH02 acceptance.
  The same bumping applies in every series (0.2.1, 0.2.2, ...
  toward 0.3.0, and so on).
- 2026-12-18, Fred agreed that 1.0 replaces individual text runs and
  images where layout can be preserved, with clear limits for unsupported
  files. Paragraph reflow, OCR, font substitution, scanned-text editing,
  cryptographic signing and secure redaction are beyond the 1.0 scope.

## Phases and milestones

### Phase PH01: Native reader foundation (0.1.0) — [P01-foundation.md](plans/P01-foundation.md)

| Version | Milestone | Status |
|---|---|---|
| 0.1.0 | Open and render a PDF on tam-pane; prove the writer approach early. | Complete |

### Phase PH02: Reading and navigation (0.2.0) — [P02-viewport.md](plans/P02-viewport.md)

| Version | Milestone | Status |
|---|---|---|
| 0.1.1 | Live fit-page/fit-width, page navigation and zoom (W5). | Built |
| 0.1.2 | Continuous scrolling across pages in one stack (W8). | Built |
| 0.1.3 | Bounded byte-accounted page cache; worker owns its document (W10). | Built |
| 0.1.4 | Display-only view rotation 0/90/180/270 (W11). | Built |
| 0.1.5 | Canvas takes keyboard focus on open (W12). | Built |
| 0.1.6 | Oversized pages render and cache in tiles (W13). | Built |
| 0.1.7 | Left/Right scroll horizontally in oversized pages (W14). | Built |
| 0.1.8 | Oversized pages place by scroll offset; both edges reachable (W15). | Built |
| 0.1.9 | PH02 acceptance checks: 1,000-page mixed-size document, fractional scales, fast navigation, bounded cache (W16). | Built |
| 0.2.0 | Make normal long-document reading responsive. | Complete (Fred accepted 0.1.9, W17) |

### Phase PH03: Find, selection and document navigation (0.3.0) — [P03-discovery.md](plans/P03-discovery.md)

| Version | Milestone | Status |
|---|---|---|
| 0.3.0 | Make the viewer useful for reading and extracting information. | Planned |

### Phase PH04: C17 PDF object reader (0.4.0) — [P04-object-reader.md](plans/P04-object-reader.md)

| Version | Milestone | Status |
|---|---|---|
| 0.4.0 | Resolve the original document structure for safe native editing. | Planned |

### Phase PH05: Native PDF writer (0.5.0) — [P05-writer.md](plans/P05-writer.md)

| Version | Milestone | Status |
|---|---|---|
| 0.5.0 | Serialize safely modified objects and round-trip supported PDFs. | Planned |

### Phase PH06: Document transactions and safe saving (0.6.0) — [P06-edit-history.md](plans/P06-edit-history.md)

| Version | Milestone | Status |
|---|---|---|
| 0.6.0 | Provide reversible edits with reliable file persistence. | Planned |

### Phase PH07: Annotations and free text (0.7.0) — [P07-annotations.md](plans/P07-annotations.md)

| Version | Milestone | Status |
|---|---|---|
| 0.7.0 | Create and edit durable PDF markup. | Planned |

### Phase PH08: Interactive PDF forms (0.8.0) — [P08-forms.md](plans/P08-forms.md)

| Version | Milestone | Status |
|---|---|---|
| 0.8.0 | Fill supported form fields and retain values after saving. | Planned |

### Phase PH09: Page organization (0.9.0) — [P09-page-organization.md](plans/P09-page-organization.md)

| Version | Milestone | Status |
|---|---|---|
| 0.9.0 | Manipulate pages while preserving valid document structure. | Planned |

### Phase PH10: Replace existing images (0.10.0) — [P10-image-editing.md](plans/P10-image-editing.md)

| Version | Milestone | Status |
|---|---|---|
| 0.10.0 | Replace a selected image occurrence with its placement intact. | Planned |

### Phase PH11: Replace existing text runs (0.11.0) — [P11-text-editing.md](plans/P11-text-editing.md)

| Version | Milestone | Status |
|---|---|---|
| 0.11.0 | Edit individual existing text runs without disturbing surrounding layout. | Planned |

### Phase PH12: Desktop integration and accessibility (0.12.0) — [P12-desktop.md](plans/P12-desktop.md)

| Version | Milestone | Status |
|---|---|---|
| 0.12.0 | Make the app natural to use in a Tamlinux graphical session. | Planned |

### Phase PH13: Compatibility and reliability (0.13.0) — [P13-reliability.md](plans/P13-reliability.md)

| Version | Milestone | Status |
|---|---|---|
| 0.13.0 | Harden the viewer and writer on representative PDFs. | Planned |

### Phase PH14: 1.0 daily-use acceptance (1.0.0) — [P14-daily-use.md](plans/P14-daily-use.md)

| Version | Milestone | Status |
|---|---|---|
| 1.0.0 | Deliver the agreed reader and editor for normal Tamlinux use. | Planned |

## How a milestone is done

Run the phase acceptance checks, record the tested revisions and evidence,
and have Fred try the graphical build. Update VERSION, the phase plan,
the roadmap status and work records together. Tamlinux Test, Run and
Release remain separately authorized stages.
