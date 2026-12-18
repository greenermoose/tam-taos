# qpdf

Read from [004d625cca66c7686d732b153e8f116c84753b02](https://github.com/qpdf/qpdf/commit/004d625cca66c7686d732b153e8f116c84753b02)
(2026-12-13). CMake declares version 12.4.4; this is a development
revision. The tree has 2,974 tracked files including its test corpus.

## What it is

A C++ library and command-line program, with a C interface, for PDF
structural transformations. It rewrites and inspects PDFs, modifies
objects and streams, and handles page copying and linearization.
Apache-2.0 license. Its README explicitly describes rendering and text
extraction as outside its scope. It is an architectural reference for
the first-party C17 writer.

## Ideas worth taking

- **Typed object graph and stable identity** (adopt, P04).
  `manual/design.rst`, `libqpdf/QPDFObjectHandle.cc` and
  `QPDF_objects.cc` separate object identity from physical positions.
  Distinguish values, indirect object number/generation and stream
  data so edits affect only the intended object.
- **Separate lexical and structural parsing** (adopt, P04).
  `QPDFTokenizer.cc` and `QPDFParser.cc` split tokenization from
  object construction. Preserve raw data for unchanged streams and
  track byte ranges for content operators. Limit depth and sizes.
- **Cross-reference and object-stream handling** (adopt, P04/P05).
  `manual/object-streams.rst` explains compressed object indexing
  and cross-reference stream types. Resolve latest revisions and
  validate object generations and stream boundaries before writing.
  Initial output can use ordinary objects and a conventional xref
  table, with a supported xref stream when offset range requires it.
- **Serialize from the rooted object graph** (adopt, P05).
  `QPDFWriter.cc` queues the root and other trailer references,
  records offsets and writes the xref and trailer. Preserve the
  reachable unknown dictionaries and unmodified stream data.
  Defer optimization and linearization until core correctness.
- **Copy shared attributes before changing them** (adopt, P09/P10).
  `QPDFPageObjectHelper.cc` resolves inherited attributes and makes
  shallow copies where attributes are shared. `examples/pdf-invert-images.cc`
  tracks image object identity and illustrates lazy stream access.
  Use copy-on-write for resources, content and image objects so
  an occurrence-specific edit cannot affect unrelated pages.
- **Token-level content editing** (adopt, P10/P11).
  `examples/pdf-filter-tokens.cc` distinguishes meaningful tokens
  from comments and whitespace, preserving unaffected tokens.
  `pdf-parse-content.cc` shows operator parsing. Keep graphic state,
  transformations and font state alongside token ranges. The example
  string reversal is illustrative only; editing glyph runs requires
  encoding and advance-width checks.
- **Test real structural variants and explicit diagnostics** (adopt,
  P04/P13). `manual/design.rst` discusses recovery and diagnostics;
  `qtest/`, `libtests/` and `fuzz/` show the breadth of testing.
  Keep the tam-taos writer conservative on malformed input.

## Things to avoid

- **Linking or invoking qpdf** (reject). Fred chose a fixed dependency
  set and a native C17 writer. The qpdf architecture informs design;
  none of its C++ code or executable is part of tam-taos.
- **Blind string substitution** (reject). PDF strings can have
  nontrivial encodings, shaping and positioning, and also occur in
  metadata and other non-display contexts.
- **Global replacement of shared image data** (reject). qpdf's
  inversion example operates by image identity; tam-taos needs
  to identify a selected occurrence and isolate affected references.
- **Feature-complete rewriting from the beginning** (reject).
  Encryption rewriting, linearization and repair of arbitrary
  damaged object graphs are beyond the initial writer acceptance.
  Clearly disable edits on unsupported files.

## Where to look

- `manual/design.rst`, `object-streams.rst`, `qdf.rst`:
  concepts and structural output.
- `libqpdf/QPDFTokenizer.cc`, `QPDFParser.cc`,
  `QPDF_objects.cc`, `QPDFWriter.cc`: the parser and writer.
- `libqpdf/QPDF_pages.cc`, `QPDFPageObjectHelper.cc`:
  inheritance, resources and page operations.
- `examples/pdf-parse-content.cc`, `pdf-filter-tokens.cc`,
  `pdf-invert-images.cc`, `pdf-split-pages.cc`: concrete examples.
