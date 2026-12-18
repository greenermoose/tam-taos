# tam-taos keybindings

Planned bindings follow the [shared Tamlinux keybinding standard](https://github.com/greenermoose/tam-idol/blob/dev/keys/keybindings.md).
The phase plans specify actions and the implementation will record
the actual bindings here. Prioritize keyboard access to open, find,
page navigation, zoom, selection, save, undo and redo. Focused text
fields must receive text input and standard editing commands; avoid
conflicts with compositor-owned chords.

## Actual bindings (W5, canvas focused)

Canvas keys apply when the canvas has keyboard focus; while a text
entry has focus, keys keep their text meaning (including Space).

| Key | Action |
|---|---|
| Page Down, Right, Space | Next page |
| Page Up, Left | Previous page |
| Home / End | First / last page |
| Up / Down | Scroll the page up/down |
| `+` / `=` or keypad `+` | Zoom in (×1.25) |
| `-` or keypad `-` | Zoom out (÷1.25) |
| `0` | Fit page |

Mouse wheel over the canvas scrolls the page vertically (a
horizontal-axis scroll event scrolls horizontally). The Prev/Next,
Fit page, Fit width and Zoom -/+ buttons mirror these actions.
