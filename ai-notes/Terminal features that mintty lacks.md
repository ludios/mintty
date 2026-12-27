# Terminal features that mintty lacks

A selection from a survey on 2026-12-25 of kitty 0.51.1, Ghostty 1.4.0 and a few others, with a view to replacing small web pages by terminal programs. Nothing here has been decided or started. That mintty lacks these was concluded from reading its source, not from testing.

Specifications: https://sw.kovidgoyal.net/kitty/protocol-extensions/ unless there is another link. What Ghostty has: https://ghostty.org/docs/install/release-notes/1-4-0

## Worth doing, in this order

- **Program status, OSC 7501** (https://www.superlogical.com/rex/docs/build/program-status): a program reports `idle`, `working`, `blocked`, `done` or `error`. kitty 0.50 can show it in the tab bar, if `tab_title_template` is changed; Ghostty 1.4 only parses it. Claude Code uses it since 2.1.295 if the terminal answers its query, and then leaves its status symbol out of the title; Codex has it, too.
	- The display is easy (`taskbar_progress`, `FlashWindowEx`), but `set_taskbar_progress` also changes `term.detect_progress`, and OSC 9;4 uses the same icon.
	- The rest is most of the work: the reply to `OSC 7501 ; ?`, one record per id, `clear`, limits, and lifetimes. `working` and `blocked` end when the child exits or at the next prompt (OSC 133 A, which mintty ignores, too); `done` and `error` don't.
- **Kitty graphics, `ESC _ G`**: mintty ignores all APC strings (`IGNORE_STRING`). OSC 1337 already shows PNG with 24-bit colour and alpha. New would be images that stay in the terminal under an id, replacing or moving a placement without sending the pixels again, raw pixels, and the programs that only speak this protocol.
	- A useful subset: formats 24, 32 and 100 (PNG), direct transmission in chunks (`m`), `q`, zlib, ids, placements, deletion, queries, `C=1`. Unicode placeholders (`U=1`) are what tmux passthrough needs, and fit the cells of mintty best. Leave out animation and relative placements.
	- In kitty, an image is a layer apart from the text, so deleting or moving it shows the text below again. In mintty, a cell holds either text or a part of an image (`SIXELCH`). So real placements need such a layer, not only those with `z<0`.
	- `paint_buffer_usable` (`src/wintext.c`) turns the back buffer off while the active screen has any image, even one in the scrollback.
	- zlib would be a new dependency; GDI+ decodes PNG already.
- **Clipboard, OSC 5522**: any MIME type in both directions, and mode 5522, in which a paste tells the program which types there are, with a password for reading them. mintty's paste (`src/winclip.c`) only knows files (as paths), Unicode text and text. PNG must be converted from and to Windows' bitmap formats. `child_write` ignores how much `write` has written, so large replies could lose data.
- **Kitty keyboard protocol** (`CSI > u` etc.): key releases and repeats, modifiers alone, the text of a key, and a stack of flags with a query. mintty's modifyOtherKeys and the modes 7727 and 77000 to 77031 only tell apart most modified keys.

## Small effort

- In pixel mode (1016), `win_mouse_move` (`src/wininput.c`) only reports the mouse when it enters another cell, because it doesn't compare `pix` and `piy`. This is a bug, which limits e.g. hovering over a chart. kitty also reports when the mouse leaves the window.
- OSC 22 knows the names of Windows (`hand`, `sizewe`) and cursor files, but not the CSS names that kitty uses (`pointer`, `ew-resize`), nor its stack and queries.
- Mode 2031 and `CSI ? 996 n`: tell programs whether the theme is dark or light. The answer must come from mintty's background colour, not from the setting of Windows.
- Desktop notifications: OSC 9 with text, and OSC 777. OSC 99 is a larger protocol, which Ghostty only parses.
- Mode 2033 and `CSI ? 998 n` (Ghostty): tell a program whether the window is visible.
- Mode 2048: report a new size of the window in the output, not by a signal.
- kitty's colour protocol is OSC 21, which sets the window title in mintty (DECSWT).

## Not now

- Text sizes, OSC 66: kitty and Contour draw them; foot only does widths, and Ghostty drops the text. Cells several rows high would affect erasing, selection, scrolling and reflow. mintty's double-size lines (`ESC # 3`, `ESC # 4`, `ESC # 6`) do for headings.
- Drag and drop, OSC 72: only kitty has it (Ghostty parses it). kitty 0.49.0 fixed several security bugs in it.
- Glyph protocol (`ESC _ 25a1`): only Rio draws the glyphs. Upstream called it interesting, but very complex, and didn't decide (mintty issue 1389).
