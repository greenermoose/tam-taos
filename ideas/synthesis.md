# Source review synthesis

The source evaluations establish two complementary areas of work.
Papers and Evince demonstrate a capable viewer and editing interface;
Poppler supplies the public C rendering API. qpdf demonstrates the
structural knowledge needed for a native reader/writer.

| Recommendation | Evidence | Plan |
|---|---|---|
| Native window and page canvas backed by Cairo | Papers, Evince, Poppler | P01 |
| Responsive navigation and byte-limited page cache | Papers, Evince | P02 |
| Unified page-coordinate transforms and selection | Papers, Evince, Poppler | P03 |
| Typed objects, token ranges, bounded stream decoding | qpdf | P04 |
| Serialize reachable graph; validate with Poppler | qpdf, Poppler | P05 |
| Reversible document commands and explicit save state | Papers, Evince | P06 |
| Annotation and form widgets tied to PDF geometry | Papers, Evince, Poppler | P07/P08 |
| Copy inherited and shared resources before editing | qpdf | P09/P10 |
| Font-aware replacement of identified text runs | Poppler, qpdf | P11 |
| Native integration and resilient document lifecycle | All four | P12/P13 |
| End-to-end daily-use acceptance | All four | P14 |

There are two different interpretations of text in a PDF: extracted
Unicode text and the encoded glyph operations that draw it. Match the
two only where source identity, encoding and positioning are established.
For images, distinguish the image resource from its individual placement
in a content stream. The writer experiments in P01 and P04 establish
these boundaries before advanced editing is implemented.

Poppler is the mature reader; the C17 writer keeps structural edits in
our control. The application controller coordinates both through
validated document revisions and an undo history. Save As must include
edits, and successful reopening is an acceptance requirement.

References: [Papers](papers.md), [Evince](evince.md),
[Poppler](poppler.md), [qpdf](qpdf.md).
