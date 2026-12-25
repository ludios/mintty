# Known weak spots

These are known, but not fixed. Weak spots in upstream's newer commits are in `Taking commits from upstream.md`. `ai-code-reviews/` lists older bugs; many of those are fixed by now, so check the code first.

## Rendering

- If a theme that sets `FontRender` is loaded or replaced at runtime (e.g. when Windows switches to dark mode), the renderer changes, but the caches of character widths aren't cleared.
- While such a theme is active, applying anything in the Options counts as a font change (`win_reconfig` compares `FontRender` with the value without the theme), so it also resets the zoom and may resize the terminal. Clearing the two width caches and calling `win_invalidate_all` would do, for both this and the previous item.
- When `WM_PAINT` fills the padding, glyph overhang and the colour of edge cells disappear from it until those cells are painted again.
- `win_paint` fills the padding of the back buffer in the whole bounding box `rcPaint`, although the update region can be smaller. The next blit of such a row then shows the filled padding.

## Mouse selection

- With `OpeningMod=off`, a click that can open a link doesn't capture the mouse. If the button is released outside the window, mintty doesn't notice, and when the pointer returns, `term_mouse_move` turns `MS_OPENING` into `MS_SEL_CHAR` without looking at the button: a selection starts with no button held.
- For the same reason, ending a stale selection already when a focus click is swallowed isn't enough: a move between the click and its release can start one. So `win_mouse_release` does it (`term_mouse_abandon_selecting`).
- `term.sel_scroll` isn't reset when a selection ends outside the text area (upstream). If the next drag leaves the text area at once, it doesn't scroll automatically.
- If selections start without a held button again after a focus click: `win_mouse_move` asks `GetKeyState`, which follows the message queue. Look at `MK_LBUTTON` in the `wParam` of `WM_MOUSEMOVE` instead. (`GetAsyncKeyState` ignores swapped mouse buttons.)

## Configuration

- `load_scheme(cfg.colour_scheme)` reads its argument after `copy_config` has reallocated that string (upstream; found by reading the code). If the string moves, this reads freed memory.

## Possible simplifications

- `do_update` and `win_paint` in `src/wintext.c` contain the same block that paints either the Tektronix screen or the terminal; one helper could do it.
- `copyfile` in `src/winmain.c` is always called with `overwrite` = true. Its result is ignored, so if copying the wslbridge backend fails, mintty still passes the path of the missing or old copy.
