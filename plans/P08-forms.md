# P08 — Interactive PDF forms

- **Status:** Not started (target {v})
- **Phase:** PH08

## Goal

Fill supported form fields and retain values after saving.

## Versions

### 0.8.0

- Discover and display AcroForm fields via Poppler mappings. Expose text, checkbox, radio and choice fields with tam-atom controls aligned to page geometry.
- Respect field read-only and permission flags; update values via public setters and the transaction path. Preserve unrelated fields and refresh appearance. Include field changes in undo/redo.
- Indicate unsupported dynamic forms, signature fields and scripts. Treat document-defined actions as data.

## Acceptance

- Use original fixtures for each supported field type, multiple widgets sharing a field, required/read-only fields and non-ASCII values. Save, reopen and compare values and visible appearances.
- Cancel, undo, redo and switch documents while an editor has focus. Unsupported forms stay intact.

## Dependencies

Fixed Poppler/GLib/Cairo and Tamlinux dependencies.

## Risks

Form appearance and shared field state can become inconsistent; verify the saved model and rendered page. Dynamic XFA and script-dependent behavior are outside initial support.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
