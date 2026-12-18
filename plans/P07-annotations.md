# P07 — Annotations and free text

- **Status:** Not started (target {v})
- **Phase:** PH07

## Goal

Create and edit durable PDF markup.

## Versions

### 0.7.0

- Show existing annotations and provide highlight, underline, strikeout, sticky notes, free-text additions and supported drawing tools. Maintain page-coordinate geometry, style, selection and annotation properties.
- Use supported Poppler annotation APIs through the P06 transaction path, keep stable selection identity and implement remove/modify/undo/redo. Refresh affected page pixels only.
- Use native tam-atom controls and overlays; clearly identify unsupported annotation types.

## Acceptance

- Create, edit and delete each supported markup, undo/redo, save and reopen in Poppler and an independent reader. Test rotated pages, zoom, multi-line highlights and Unicode notes.
- Test permissions, existing annotations and removal lifetime; unrelated annotations survive.

## Dependencies

Existing Poppler C APIs; verify installed versions of markup and free-text constructors.

## Risks

PDF annotation quadrilaterals and rendering appearances vary. Keep transforms centralized and verify interchange rather than relying on visible overlays.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
