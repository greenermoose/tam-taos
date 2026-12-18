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

## Refined by the P01 experiment (2026-12-18)

- Verbatim copy of untouched objects with recomputed /Length,
  xref offsets, trailer /Size and startxref produced a PDF
  Poppler reopens with identical unaffected content; keep that
  as the serializer's baseline shape.
- Re-encoding a modified Flate stream through GIO (keeping the
  /FlateDecode filter) worked for both content and image
  streams; recompressing untouched streams is unnecessary and
  must stay avoided so their bytes survive unchanged.
- The experiment wrote the whole file in memory and verified by
  reopening before reporting success; P05 keeps that gate and
  adds the graph-invariant checks before serialization.
- A text replacement longer than the original (all offsets
  shift) already works under whole-file recomputation; patching
  streams in place must not creep back in.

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
