# Known weak spots

These are known, and not fixed because they are rare or harmless. Weak spots in upstream's newer commits are in `Taking commits from upstream.md`, older bugs in `ai-code-reviews/`.

## Rendering

- A theme file that sets `FontRender`, loaded at runtime, changes the renderer without clearing the caches of character widths.
- Changing `FontRender` in the Options counts as a font change (`win_reconfig`), so it also resets the zoom, may resize the terminal, and sends the font change report. A function that clears only the two width caches would do.
- Glyph overhang in the padding disappears with `WM_PAINT` until its row is painted again.
- `win_paint` fills the padding of the back buffer in the whole bounding box `rcPaint`, although the update region can be smaller.

## Mouse selection

- `term_mouse_move` turns `MS_OPENING` into `MS_SEL_CHAR` without looking at the mouse button, if `OpeningMod` is empty. A stale `MS_OPENING` would thus become a selection when the pointer merely passes over the window. So, the handling of a swallowed focus click has to end the state when the button is released, not at the next move.
- `term.sel_scroll` isn't reset when a selection ends (upstream).
- If selections start without a held button again: `wininput.c` asks `GetKeyState`, which follows the message queue; try `GetAsyncKeyState`.

## Possible simplifications

- `do_update` and `win_paint` in `src/wintext.c` contain the same block that paints either the Tektronix screen or the terminal; one helper could do it.
- `copyfile` in `src/winmain.c` is always called with `overwrite` = true, and its result is ignored.
