# P04 — C17 PDF object reader

- **Status:** Not started (target {v})
- **Phase:** PH04

## Goal

Resolve the original document structure for safe native editing.

## Versions

### 0.4.0

- Implement a bounded tokenizer for PDF syntax and typed object values, with explicit ownership and reference identity (number and generation). Provide lazy stream access and source ranges.
- Read the header, trailer, conventional xref, xref streams, object streams, and linked incremental revisions. Resolve newest valid entries and handle free entries, inherited page attributes and reference cycles.
- Decode supported streams with existing GLib/GIO converters (Flate, including supported predictors) and small C17 filter helpers where needed. Preserve opaque streams without decoding. Index content tokens while retaining raw unaffected data.

## Acceptance

- Original fixtures cover classic and stream xrefs, indirect Length, mixed incremental revisions, object streams, cycles, invalid offsets, truncated data and decompression limits. Compare page counts and boxes to Poppler.
- Run sanitizers on deterministic malformed input corpus. Unsupported/encrypted structures can remain readable via Poppler but the native writer reports a specific unsupported reason.

## Dependencies

C17 and already allowed GLib/GIO; no added engine.

## Risks

Untrusted offsets and recursion require checked arithmetic and resource limits. Reject ambiguous graphs; avoid attempting heuristic repair for writing.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
