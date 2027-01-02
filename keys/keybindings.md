# tam-taos keybindings

Planned bindings follow the [shared Tamlinux keybinding standard](https://github.com/greenermoose/tam-idol/blob/dev/keys/keybindings.md).
User overrides load from `~/.config/tamlinux/keys/standard.keys` and
`~/.config/tamlinux/keys/tam-taos.keys` (via `libtam-tui`) and can be
inspected with `tam-taos --binds`.

## Actual bindings (0.3.0, canvas focused)

Canvas keys apply when the canvas has keyboard focus; while a text
entry (PDF path, password, or the find / go-to bar) has focus, typing
and `Ctrl+C` / `Ctrl+A` keep their text-entry meaning.
Window-wide shortcuts (`Ctrl+F`, `Ctrl+E`, `Ctrl+G`, `Ctrl+Q`, `Ctrl+O`)
work from anywhere in the window; `Meta+G` opens the Guide everywhere
on the desktop.

Pages form one continuous stack: scrolling crosses page boundaries and
the current page (page label) is the page at the viewport centre. Page
jumps align the target page top with the viewport top and, in a fit mode,
refit against the target page.

| Key | Action | Description |
|---|---|---|
| `Ctrl+F`, `/` | `find` | Open the Find bar to search across pages |
| `n` | `find-next` | Jump to the next search match |
| `N` | `find-prev` | Jump to the previous search match |
| `j` | `goto` | Go to a 1-based page number or PDF page label |
| `Backspace` | `link-back` | Return to the page before a link or go-to jump |
| `Ctrl+C` | `copy` | Copy selected text to the clipboard (when permitted) |
| `Ctrl+A` | `select-all` | Select all text on the current page |
| `Escape` | `cancel-mode` | Clear the active selection or search highlights |
| `PageDown`, `Space` | `next-page` | Next page (jump) |
| `PageUp`, `b` | `prev-page` | Previous page (jump) |
| `Home` | `first-page` | First page (jump) |
| `End` | `last-page` | Last page (jump) |
| `Up`, `Down` | `scroll-up` / `scroll-down` | Scroll the stack up or down across pages |
| `Left`, `Right` | `scroll-left` / `scroll-right` | Scroll horizontally inside an oversized page, or jump prev/next page at the edge |
| `+`, `=` | `zoom-in` | Zoom in (×1.25), centre point preserved |
| `-` | `zoom-out` | Zoom out (÷1.25), centre point preserved |
| `0` | `fit-page` | Fit page against the current reference page |
| `R`, `r` | `rotate` | Rotate view 90 degrees clockwise (0/90/180/270, display only) |
| `Ctrl+O` | `open` | Focus the PDF path entry |
| `Ctrl+E` | `execute` | Open the Commands menu |
| `Ctrl+G`, `g` | `guidance` | Open the shared Guide |
| `Ctrl+Q`, `q` | `quit` | Quit `tam-taos` |

## Pointer controls

- **Left drag** on the canvas selects text on the clicked page and highlights it.
- **Left click** (movement `<= 4` px) on a PDF link follows internal page / named destinations or opens a confirmation dialog (`atom_confirm`) before launching external `http://`, `https://`, or `mailto:` links via `tam-open`.
- **Hover** over a link changes the pointer cursor and previews the destination in the status line.
- **Mouse wheel** scrolls vertically across page boundaries (or horizontally on horizontal-axis wheel events).
- **Navigation buttons** (`Prev`, `Page`, `Next`, `Fit page`, `Fit width`, `Zoom -`, `Zoom +`, `Rotate`, `Find`, `Copy`) mirror keyboard actions and respond to both mouse click and keyboard activation.
