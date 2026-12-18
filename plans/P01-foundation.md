# P01 — Native reader foundation

- **Status:** In progress (0.0.0; viewer foundation landed 2026-12-18,
  writer experiment next)
- **Phase:** PH01

## Goal

Open and render a PDF on tam-pane; prove the writer approach early.

## Versions

### 0.1.0

- Establish C17 Make targets, link tam-atom/libtam and system Poppler/GLib/Cairo, use the standard make-timer.lua and TIMING flag. Generate --version from VERSION, install/uninstall under PREFIX, and accept an optional local PDF pathname.
- Create a tam-atom window with controls for opening a local path, a page canvas and readable error state. On a worker open with Poppler, render a page to Cairo ARGB32, and publish an immutable surface to the UI. Document pixel format, stride and lifetime.
- Try a separate playpen experiment on original small PDFs: parse one text operator and one image placement, serialize a controlled modification using C17 and reopen with Poppler. Demonstrate the approach on a simple uncompressed PDF and a Flate stream through GIO. Record limitations and refine P04/P05 before building the full writer.

## Decided during the phase

- 2026-12-18: the first page is fitted into a fixed 1000x680 box and
  centred in a canvas of that size; fitting to the live window size
  and scrolling are PH02 work. A canvas takes its size from
  `atom_min_size` in tam-atom, which is why the canvas is sized
  explicitly rather than by expansion.
- 2026-12-18: `VERSION` stays 0.0.0 while PH01 is in progress and
  becomes 0.1.0 when the phase acceptance below passes in full.

## Acceptance

- Build and install into a temporary prefix, check --version, uninstall and make clean. Open valid, missing, corrupt and password-protected PDFs; handle prompt/cancel without crashing.
- Compare a known page rendering against Poppler dimensions and expected content. Exercise a real tam-pane window and offscreen canvas.
- The writer experiment produces a reopenable PDF with changed extracted text and changed image pixels, and preserves input bytes.

## Dependencies

Fixed dependencies only; C17 compiler, Make, Lua 5.5 timing helper and pkg-config for build.

## Risks

Unknown tam-atom canvas and toolkit gaps: test real installed and pinned APIs; fix common functionality in tam-atom through its own development work. Writer experiments are evidence, not a claim of general compatibility.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
