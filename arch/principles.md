# Design principles

At 0.0.0 these are design commitments for future code. The implementation
and architecture documents will develop together.

- All first-party application and writer code uses the shared [C17 coding
  standard](https://github.com/greenermoose/tam-idol/blob/dev/arch/c-coding-standard.md).
  Prefer small modules, explicit ownership, checked arithmetic and bounded
  memory use.
- Use tam-atom for windows, controls, text entry and a page canvas. Use
  libtam for common services. Keep PDF coordinates separate from logical
  and device pixels; account for page boxes, rotation and display scale.
- Poppler through its public C API provides the reader, rendering,
  text extraction and supported annotation and form operations. Cairo
  image surfaces feed the canvas. Keep Poppler-specific handles within
  a document module.
- A native C17 PDF object reader and writer own structural changes, page
  organization and original-content replacement. Keep them independent
  of the UI. Learn from qpdf's design; use only the fixed dependencies.
- The document controller owns a single authoritative current revision.
  Serialize all document mutations and rendering access. A worker owns
  its document handles, publishes immutable pixel results to the UI,
  and discards results for stale document generations or viewport requests.
- Model selections in page coordinates, and edits as reversible commands.
  Verify the mapping from visible selection to source objects before
  applying edits. Reject ambiguous or unsupported changes explicitly.
- Save to a temporary file beside the destination, check write and close
  failures, reopen and validate the result, synchronize and replace only
  after explicit authorization. Detect external changes. Never truncate
  the input during editing.
- Retain original document structure and unaffected content. Shared
  resources must be copied as needed for occurrence-specific edits.
  Respect document permissions and explain the effects of edits on
  signatures. Encrypted or signed inputs remain viewable when supported;
  native modification is gated on explicit support and validation.
- Treat PDFs as untrusted data. Bound parsing, recursion, decompression,
  page raster sizes and job queues; disable active content and automatic
  external actions. Prefer a read-only fallback for damaged structures.
- Measure responsiveness and memory using reproducible fixtures before
  optimizing. Native viewer use on tam-pane is part of phase acceptance.

See [dependencies.md](dependencies.md), [the roadmap](../ROADMAP.md) and
[the source synthesis](../ideas/synthesis.md).
