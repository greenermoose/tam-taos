# P02 — Reading and navigation

- **Status:** In progress (target 0.2.0; 0.1.1 = W5 live fit-page/
  fit-width, single-page navigation and zoom)
- **Phase:** PH02

## Goal

Make normal long-document reading responsive.

## Versions

### 0.2.0

- Maintain a document-independent viewport in logical pixels; implement continuous scrolling, current page, page jumps, fit width/page, zoom and view rotation.
- Schedule visible pages before nearby pages; keep a bounded byte-accounted cache, with keys including document revision, page, scale and rotation. Limit allocations and tile oversized pages.
- Use the tam-atom scale and frame callbacks; cancel queued obsolete jobs and discard stale completed results. Preserve an anchor while zooming or resizing.

## Decided during the phase

- 2026-12-18 (W6): interim patch versions between minors. Each
  landed PH02 milestone bumps the patch (0.1.1 for W5, then
  0.1.2, ...); PH02 acceptance bumps to 0.2.0.
- 2026-12-18 (W7): the same procedure applies in every later
  series (0.2.1, 0.2.2, ... toward 0.3.0, and so on).

- 2026-12-18 (W5): one page at a time first; continuous scrolling,
  the byte-accounted cache, view rotation and tiling follow in later
  PH02 slices. The worker reopens the document per render job
  (path, password, page, scale, generation), keeping today's
  worker-owns-the-document model; views are latest-wins with one
  queued slot and stale results are discarded. Live fit derives the
  scale from the canvas draw area (device pixels) and re-renders at
  that scale rather than scaling cached pixels.

## Acceptance

- Exercise a 1,000-page generated document, repeated zoom and fast navigation, mixed page sizes and 90/180/270-degree rotation. Cache and outstanding jobs stay within documented bounds.
- Verify navigation, pixel sharpness and controls across 1x and fractional scales on tam-pane; closing during rendering leaves no leaks or stale UI results.

## Dependencies

Existing dependencies; tam-atom canvas and input API.

## Risks

Large zoom and malformed geometry can exhaust memory; enforce checked sizes and bounded queues. Keep display rotation independent of persisted page rotation.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
