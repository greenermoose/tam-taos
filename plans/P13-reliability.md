# P13 — Compatibility and reliability

- **Status:** Not started (target {v})
- **Phase:** PH13

## Goal

Harden the viewer and writer on representative PDFs.

## Versions

### 0.13.0

- Expand original fixture matrix: large and mixed-page documents, rotated/cropped content, common encodings, object and xref streams, incremental revisions, malformed data, signed/encrypted viewing and unsupported edits.
- Measure startup, visible-page latency, memory and idle CPU on representative hardware. Record reproducible baseline and target limits before tuning; keep worker cancellation and memory limits enforced.
- Run sanitizer and bounded parser fuzz/regression tests, save fault injection and dependency checks. Fix confirmed regressions and document supported edit formats and limitations.

## Acceptance

- All previous phase checks pass; repeated open/close and rapid zoom have bounded memory. No unsaved data lost in save failure scenarios.
- Verify representative edits in Poppler and an independent reader, and test document permissions and malformed-input read-only fallback.

## Dependencies

Fixed set; original test fixtures and standard test tools.

## Risks

PDF diversity prevents blanket compatibility claims. Publish tested support matrix and transparent errors; avoid adding parser recovery to the writer without proof.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
