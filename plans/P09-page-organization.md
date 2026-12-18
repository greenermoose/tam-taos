# P09 — Page organization

- **Status:** Not started (target {v})
- **Phase:** PH09

## Goal

Manipulate pages while preserving valid document structure.

## Versions

### 0.9.0

- Use the native object graph to reorder, persist rotation, insert supported pages from another PDF, delete, extract, split and combine. Distinguish persisted rotation from view rotation.
- Update page trees, parent links, counts and inherited resources; copy foreign reachable objects with remapped references and avoid shared-resource mutation. Handle labels, outlines, links and form references for supported cases or refuse transformations that cannot preserve them.
- Provide a thumbnail organizer with selection, confirmation for deletion and undo/redo. Never produce accidental empty document output.

## Acceptance

- Exercise mixed sizes, inherited media/crop boxes and resources, shared fonts/images and cross-page links. Check new page count and order, preserved pixel content and extracted text.
- Save/reopen in independent readers. Verify undo/redo and refuse a page operation with unresolved cross-document references.

## Dependencies

Native writer from P04/P05; existing dependencies only.

## Risks

Page trees and cross-document references can be complex. Start with clearly supported graphs, validate references and refuse unsafe operations.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
