# P03 — Find, selection and document navigation

- **Status:** Not started (target {v})
- **Phase:** PH03

## Goal

Make the viewer useful for reading and extracting information.

## Versions

### 0.3.0

- Centralize transforms between PDF page points, crop/rotation, logical viewport and device pixels. Build selection and link hit testing using Poppler geometry.
- Implement text search, next/previous match, selection and clipboard copy subject to permissions; support outline and thumbnails with deferred loading.
- Navigate internal links and display external destinations, opening them only through a deliberate user action. Provide accessible keyboard focus and clear feedback on missing text (including scans).

## Acceptance

- Find known Unicode text, match across pages and cancel a long search. Verify selected text and highlight positions at different zooms and rotated/cropped pages.
- Test keyboard navigation, clipboard round trip, internal links and external link confirmation. Check page-label and outline navigation.

## Dependencies

Existing Poppler, tam-atom and libtam APIs.

## Risks

Text extraction can differ from visual order; report no text where appropriate and avoid treating rectangles as writable object IDs.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
