# Known weak spots

These are known, but not fixed. Weak spots in upstream's newer commits are in `Taking commits from upstream.md`. `ai-code-reviews/` lists older bugs; many of those are fixed by now, so check the code first.

## Rendering

- If a theme that sets `FontRender` is loaded or replaced at runtime (e.g. when Windows switches to dark mode), the renderer changes, but the caches of character widths aren't cleared.
- While such a theme is active, applying anything in the Options counts as a font change (`win_reconfig` compares `FontRender` with the value without the theme), so it also resets the zoom and may resize the terminal. Clearing the two width caches and calling `win_invalidate_all` would do, for both this and the previous item.
- When `WM_PAINT` fills the padding, glyph overhang and the colour of edge cells disappear from it until those cells are painted again.
- `win_paint` fills the padding of the back buffer in the whole bounding box `rcPaint`, although the update region can be smaller. The next blit of such a row then shows the filled padding.
- If Windows switches between light and dark while `ThemeDark` is set, open terminals keep their colours, and only new windows and tabs get those of the other theme (upstream: it loads the theme into `cfg`, but doesn't reset the colours, to keep those that programs have set).

- A minimized window wakes up about 60 times per second until it is restored, because `do_update` starts its timer again and again while `win_is_iconic()`. In the winvm VM on a Ryzen 9 9950X3D (2027-01-02), that took 41 to 46 million cycles per second, with and without output; an idle window that isn't minimized took none. A hidden tab shows how to avoid it: set `UPDATE_IDLE` and return, because `WM_PAINT` follows when the window is shown again.

## Images

- `term_paint` draws the cells of an image as spaces whenever they change, but `winimgs_paint` skips an image that hasn't moved. So the visual bell (`BellFlash=yes`) and (found by reading the code) DECCARA on cells of an image leave it blank until something sets `force_imgs`. If `term_paint` told `winimgs_paint` which images it has drawn over, most of the places that set `force_imgs` wouldn't be needed; measure the cost with many images on the screen.
- With "Flip screen", the text of the other screen is shown without its images, because `winimgs_paint` only knows the list of the active screen (`term.imgs.first`, not `altfirst`).
- An image that text has overwritten is only freed when the next image arrives or when all images are repainted. Until then, `paint_buffer_usable` keeps the back buffer off.
- Found by reading the code: `term_do_scroll` adds to `term.virtuallines` also when no line goes into the scrollback (e.g. CSI M, or a scroll region that starts below the top), but only corrects the positions of images on the screen. Images in the scrollback then seem to be too far up.
- Found by reading the code: `term_resize` switches to the normal screen, but uses the cursor of the alternate screen to decide which lines to drop. If the window gets shorter during a full-screen program, that can lose the lines at the bottom of the normal screen.
- Found by reading the code: a crop larger than the image (OSC 1337, e.g. `cropBottom=100000px` for 10 pixels) wraps around in `winimg_new`, because `pw` and `ph` are unsigned. That makes an image of millions of rows, and mintty is busy with it for a long time.
- Found by reading the code: in sixel display mode (`CSI ? 80 h`), `fill_image_space` starts at column 0, but `do_dcs` sets `left` to the column of the cursor; and it doesn't clear `term.curs.wrapnext` between the rows, so an image as wide as the window gets one line too low from the second row on.

## Mouse selection

- With `OpeningMod=off`, a click that can open a link doesn't capture the mouse. If the button is released outside the window, mintty doesn't notice, and when the pointer returns, `term_mouse_move` turns `MS_OPENING` into `MS_SEL_CHAR` without looking at the button: a selection starts with no button held.
- For the same reason, ending a stale selection already when a focus click is swallowed isn't enough: a move between the click and its release can start one. So `win_mouse_release` does it (`term_mouse_abandon_selecting`).
- `term.sel_scroll` isn't reset when a selection ends outside the text area (upstream). If the next drag leaves the text area at once, it doesn't scroll automatically.
- If selections start without a held button again after a focus click: `win_mouse_move` asks `GetKeyState`, which follows the message queue. Look at `MK_LBUTTON` in the `wParam` of `WM_MOUSEMOVE` instead. (`GetAsyncKeyState` ignores swapped mouse buttons.)

## Configuration

- `FontSize=0` (or `FontHeight=0`) makes mintty divide by zero at startup (`line_scale` in `win_init_fontfamily`). With `FontMenu=0`, clearing the size in the Options probably ends a running mintty in the same way (found by reading the code).
- `load_scheme(cfg.colour_scheme)` reads its argument after `copy_config` has reallocated that string (upstream; found by reading the code). If the string moves, this reads freed memory.
- If a theme is set, whatever was changed only at runtime, such as the transparency with keys, is lost when a program broadcasts `WM_SETTINGCHANGE` (e.g. after changing an environment variable), because `load_theme` starts from the saved options (upstream; found by reading the code).
- Found by reading the code: if a shortcut (.lnk) has neither an icon nor a "Start in" directory, mintty can start in C:\Windows\System32 instead of the home directory, because `get_shortcut_icon_location` returns before it looks for the directory (upstream).

## Input

- `child_write` ignores how much `write()` wrote. If a program leaves more than 128 KB of input unread (e.g. of a paste), the rest is lost. Up to 32 bytes stay in Cygwin's buffer, and since 09a35247c0ca, the program gets them only when something else wakes mintty.
- If all programs close the pty while the shell or other direct child keeps running, mintty only notices when something wakes it (since 09a35247c0ca). Then it hides the cursor.

## Input methods (IME)

- In a window with tabs, input methods don't work at all: the key that opens the IME does nothing (Google Japanese Input and Microsoft's Japanese IME, Windows 11 build 26100, 2027-01-01). Clicking into the terminal first doesn't help, and after the function `toggle-ime`, mintty shows the IME as open, but what one types still arrives as Latin letters (both only tested with Google's). The reason isn't known; perhaps it is that the terminal is a child of another process's window. To work on this, use the VM in `~/vm/winvm-ime` on xclank, which has both IMEs: run `~/vm/winvm-ime-tool/winvm start`, and for the tests set `WINVM` and `WINVM_SSH_CONFIG` to that tool and to `~/vm/winvm-ime/ssh_config`. Its screen only has 1024x768 pixels, so about 11 tests of tabs fail there.
- After Enter at a prompt, mintty takes Google Japanese Input for closed even when it is open, because `win_get_ime` needs `IME_CMODE_NATIVE` (see issue 1391 in `Taking commits from upstream.md`). So `IMECursorColour` doesn't show. Found by reading the code: `toggle-ime` also has to be pressed twice, and `CSI < s` saves the wrong state. If `win_set_ime(false)` left the flag alone, that would help there, but it needs tests with Chinese and Korean IMEs, which can't always be closed.
- Found by reading the code: the IME window and the system caret are beside the cursor on double-width lines and while the view is scrolled horizontally (`cursor_pos` in `src/wintext.c` ignores both).

## Lines of text

- Found by reading the code: `term_reflow` sets `LATTR_WRAPPED` on the lines that it makes, but not `wrappos`, and `newline` doesn't initialize that either. `src/termclip.c` uses it to decide how many spaces to strip when copying.
- Found by reading the code: for each directional mark (e.g. U+200E) that is stored as a combining character, and for each joined ALEF, `term_bidi_line` makes `term.wcFrom` and `term.wcTo` one entry longer, and they never get shorter. So memory grows with every repaint of such a line that isn't in the bidi cache. Growing them only when `ib` reaches `wcFromTo_size` would do.
- Found by reading the code: when DECCRA copies a rectangle that cuts a wide character in half, or that ends with one, to another column, `copy_rect` blanks column `x` of the destination line instead of `x + x2 - x0`. Changing only the column isn't enough: `charwidth(UCSWIDE)` is 0, so the right half of a complete wide character at the right edge would be blanked, too.
- Found by reading the code: `write_char` can separate the two halves (surrogates) of a non-BMP character. With autowrap off, if an emoji doesn't fit in the last column, its second half goes into the cell before that. With overstrike (SGR 8:7), the second half goes into the next cell.

## Possible simplifications

- Three places in `src/termout.c` (ReGIS, sixel, OSC 1337) append a new image to `term.imgs` with the same code; one helper could do it.
- `do_update` and `win_paint` in `src/wintext.c` contain the same block that paints either the Tektronix screen or the terminal; one helper could do it.
- `child_proc` looks 10 times per second whether the child has exited if the pty is gone (`timeout_p`). `SIGCHLD` tells that now, so the timeout isn't needed anymore.
- `copyfile` in `src/winmain.c` is always called with `overwrite` = true. Its result is ignored, so if copying the wslbridge backend fails, mintty still passes the path of the missing or old copy.
