# P11 — Replace existing text runs

- **Status:** Not started (target {v})
- **Phase:** PH11

## Goal

Edit individual existing text runs without disturbing surrounding layout.

## Versions

### 0.11.0

- Index supported text-show operators and text matrices in content streams, track font resources, encodings, glyph advances and byte ranges. Correlate Poppler text/layout with uniquely identified source runs.
- Initially support simple horizontal text with an established reverse encoding and existing glyphs. Allow replacement only if the glyphs are representable and layout can be preserved. Preserve text matrix/advances for following content and constrain replacement to its available region.
- Rewrite the selected text operation and any necessary positioning data through the native writer; handle shared content with copy-on-write. Preview, undo/redo and explain unsupported selection, font, encoding or geometry.

## Acceptance

- Replace a simple encoded run, save and reopen; extracted text changes and pixels outside the target area stay equivalent within documented rendering tolerance. Other occurrences and following runs remain unchanged.
- Cover rotated text and crop geometry where supported, equal/shorter width strings, unavailable glyphs, ambiguous mappings, complex shaping and scans. Unsupported edits leave the revision unchanged.

## Dependencies

Native C17 writer and public Poppler text geometry; no new font engine.

## Risks

PDF text is encoded drawing operations rather than paragraphs. Favor a narrow verified editing subset; defer paragraph reflow, substitution, OCR and arbitrary shaped text until defined later.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
