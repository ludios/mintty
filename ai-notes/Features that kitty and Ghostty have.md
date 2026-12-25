# Features that kitty and Ghostty have

Survey of 2026-12-25 (kitty 0.51.1, Ghostty 1.4.0): what programs can do in these terminals, but not in mintty, with a view to replacing small web pages by terminal programs. Nothing here has been decided or started. "Missing" was found by reading `src/termout.c`, not by testing.

Specifications: https://sw.kovidgoyal.net/kitty/protocol-extensions/ and https://ghostty.org/docs/install/release-notes/1-4-0

## Worth doing, in this order

- **Program status, OSC 7501** (https://www.superlogical.com/rex/docs/build/program-status): a program reports `working`, `blocked`, `done` or `error`. kitty 0.50 shows it; Ghostty 1.4 only parses it. Small: `set_taskbar_progress` and `FlashWindowEx` exist already. `working` and `blocked` must end when the child exits or at the next prompt (OSC 133 A, which mintty ignores, too). Claude Code 2.1.355 contains a probe for it.
- **Kitty graphics, `ESC _ G`**: mintty ignores all APC strings (`IGNORE_STRING`). Compared to sixel and OSC 1337: 24-bit colour with alpha, images that stay in the terminal under an id, and moving or replacing a placement without sending the pixels again. A useful subset: formats 24, 32 and 100 (PNG), direct and file transmission, zlib, ids, placements, deletion, queries, `C=1`. Leave out animation, relative placements, shared memory and indexed colours.
	- Text over images (`z<0`) doesn't fit the present design, where a cell holds either text or a part of an image (`SIXELCH`). Also, `paint_buffer_usable` turns the back buffer off while any image exists.
	- zlib would be a new dependency; GDI+ decodes PNG already.
- **Clipboard, OSC 5522**: any MIME type in both directions, and mode 5522, in which a paste tells the program which types there are. mintty's paste only knows files (as paths), Unicode text and text, so an image can't be pasted, and a path is useless on another machine. Reading needs the user's permission.
- **Kitty keyboard protocol** (`CSI > u` etc.): key releases, and modifiers alone. mintty has modifyOtherKeys and the modes 7727 and 77000 to 77031 for the rest.

## Small

- OSC 22 only knows the names of Windows (`hand`, `sizewe`), so the CSS names that kitty uses (`pointer`, `ew-resize`) give the default pointer.
- Mode 2031 and `CSI ? 996 n`: tell programs whether the theme is dark or light. `src/winmain.c` already notices the change in Windows.
- Desktop notifications: OSC 9 with text, OSC 777, OSC 99.
- Mode 2033 (Ghostty): tell a program that the window is hidden.
- The event for the mouse leaving the window, in pixel mode (1016).

## Not now

- Text sizes, OSC 66: only kitty draws them; foot only does widths, and Ghostty drops the text. Cells several rows high would affect erasing, selection, scrolling and reflow. mintty's double-size lines (`ESC # 3`, `ESC # 4`, `ESC # 6`) do for headings.
- Drag and drop, OSC 72: only kitty has it, and had several security bugs in it (0.49.0).
- Glyph protocol (`ESC _ 25a1`): only Rio draws the glyphs. Upstream found it interesting, but too complex (mintty issue 1389).
