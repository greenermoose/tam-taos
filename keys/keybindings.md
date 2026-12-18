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
Pages form one continuous stack: scrolling crosses page boundaries
and the current page (page label) is the page at the viewport
centre. Page jumps align the target page top with the viewport top
and, in a fit mode, refit against the target page.

| Key | Action |
|---|---|
| Page Down, Right, Space | Next page (jump) |
| Page Up, Left | Previous page (jump) |
| Home / End | First / last page (jump) |
| Up / Down | Scroll the stack up/down, across pages |
| `+` / `=` or keypad `+` | Zoom in (×1.25), centre point preserved |
| `-` or keypad `-` | Zoom out (÷1.25), centre point preserved |
| `0` | Fit page (against the current page) |

Mouse wheel over the canvas scrolls the stack vertically, across
page boundaries (a horizontal-axis scroll event scrolls
horizontally into oversized pages). The Prev/Next, Fit page, Fit
width and Zoom -/+ buttons mirror these actions.
