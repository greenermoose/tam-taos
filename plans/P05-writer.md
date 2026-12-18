# P05 — Native PDF writer

- **Status:** Not started (target {v})
- **Phase:** PH05

## Goal

Serialize safely modified objects and round-trip supported PDFs.

## Versions

### 0.5.0

- Expose private C interfaces for an owned document graph, inspect/replace objects and streams, and serialize a complete revision to a supplied destination. Declare ownership, error and failure behavior; use copy-on-write before changing a shared reference.
- Traverse reachable trailer roots and indirect references; preserve unknown reachable dictionaries, resources and unmodified encoded streams. Recompute stream lengths, offsets, xref and trailer. Write ordinary indirect objects and conventional xref output for supported offset ranges; handle large ranges by a validated stream or explicit limit.
- Keep output structurally conservative. Encrypted/signed native rewriting and arbitrary repaired input are unsupported initially. Verify graph invariants and reopen with Poppler before reporting success.

## Acceptance

- Round-trip diverse original fixtures with identical page count, text and rendered pixels outside deliberate edits; confirm metadata, links and other unaffected objects survive.
- Verify structure with the native reader and independent viewer; optional manual qpdf inspection. Test output errors, limits and unknown stream preservation.

## Dependencies

Existing dependencies; qpdf source is reference only.

## Risks

Serialization can silently drop metadata or shared objects. Validate references, preserve opaque streams and gate unsupported graph variants.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
