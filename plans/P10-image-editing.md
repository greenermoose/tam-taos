# P10 — Replace existing images

- **Status:** Not started (target {v})
- **Phase:** PH10

## Goal

Replace a selected image occurrence with its placement intact.

## Versions

### 0.10.0

- Index supported image XObject invocations in page content; identify page, token range, resource path and graphics-state transform. Match selection to the exact occurrence, accounting for crop, rotation and clipping.
- Use copy-on-write for shared images/resources and content streams, create a distinct resource for the selected invocation, preserve destination geometry. Start with supported simple RGB/gray replacement images loaded through existing facilities (PNG via Cairo); reject unsupported masks/color spaces/inline images or ambiguous nesting until validated.
- Update the edited revision via the native writer, refresh preview and include the change in undo/redo.

## Acceptance

- Replace an image in a PDF containing two uses of that image on one page and on different pages. Only the selected occurrence changes; bounds, orientation, clipping and unrelated objects are preserved.
- Verify output independently, undo/redo and refuse unsupported selections without altering source bytes.

## Dependencies

Native object reader/writer and Cairo image loading; no image library added.

## Risks

Resource identity differs from placement. Require precise mapping and isolate the changed reference; do not globally replace shared streams.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
