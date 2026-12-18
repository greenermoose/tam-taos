# tam-taos keybindings

Planned bindings follow the [shared Tamlinux keybinding standard](https://github.com/greenermoose/tam-idol/blob/dev/keys/keybindings.md).
The phase plans specify actions and the implementation will record
the actual bindings here. Prioritize keyboard access to open, find,
page navigation, zoom, selection, save, undo and redo. Focused text
fields must receive text input and standard editing commands; avoid
conflicts with compositor-owned chords.

## Actual bindings (W8, canvas focused)

Canvas keys apply when the canvas has keyboard focus; while a text
entry has focus, keys keep their text meaning (including Space).
The canvas takes focus automatically when a document opens, so
canvas keys work at once after Open. Tam-atom focus moves only by
keyboard (Tab / Shift-Tab; Shift-Tab from the path entry reaches
the canvas) - clicking the canvas does not focus it.
Pages form one continuous stack: scrolling crosses page boundaries
and the current page (page label) is the page at the viewport
centre. Page jumps align the target page top with the viewport top
and, in a fit mode, refit against the target page.

| Key | Action |
|---|---|
| Page Down, Space | Next page (jump) |
| Page Up | Previous page (jump) |
| Home / End | First / last page (jump) |
| Up / Down | Scroll the stack up/down, across pages |
| Left / Right | Scroll horizontally inside a page wider than the viewport; at the horizontal edge (or when the page fits) previous/next page (jump) |
| `+` / `=` or keypad `+` | Zoom in (×1.25), centre point preserved |
| `-` or keypad `-` | Zoom out (÷1.25), centre point preserved |
| `0` | Fit page (against the current page) |
| `R` | Rotate view 90 degrees clockwise (0/90/180/270, display only) |

Mouse wheel over the canvas scrolls the stack vertically, across
page boundaries (a horizontal-axis scroll event scrolls
horizontally into oversized pages). The Prev/Next, Fit page, Fit
width, Zoom -/+ and Rotate buttons mirror these actions. The
zoom percentage shows the view rotation (for example `125%, 90°`)
whenever it is not 0.
