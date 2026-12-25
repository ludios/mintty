# Rendering performance

## Measuring

- Start mintty with the environment variable `MINTTY_PERF=1`, and create `C:\Temp` first. It appends one line of counters and times per display update to `C:\Temp\mintty.perf.{PID}.log`. The counters are in `src/perf.h`.
- After changing a transform or a clip in the paint path, run `tools/paint-stress-test` in a mintty built with `make DEBUG=1`: an unbalanced pair trips an assertion.
- If text ever flickers or is painted over (most likely over RDP, or with an unusual display driver), suspect the missing `GdiFlush` before direct fills (see `win_fill_rect` in `src/wintext.c`).

## Ideas that nobody has tried yet

The most promising one is first; the order is an estimate from July 2026, not a measurement.

- Scroll by copying pixels inside the back buffer. `src/term.c` has a disabled start of this (`use_display_scrolling`), but the function `win_do_scroll` that it calls doesn't exist. The `scroll_*` counters show how often it would help.
- Remember the changed rows in a bitset, and blit several spans. At present, one span from the first to the last changed row is blitted, so an update of the cursor at the top and the tmux status line at the bottom blits nearly everything.
- Pass `lpDx=NULL` to `ExtTextOutW` for plain ASCII, if the font's advance equals the cell width.
- Cache the output chunks of a line.
- Cache the result of shaping for non-ASCII text.
- Fill the backgrounds of several chunks at once, or draw them with `PolyTextOutW`.

## Tried without success

- `-march=haswell` and `-mtune=znver5` (2026-07-07): reverted; the branch `prime-with-failed-cpu-arch-segfault` has them.
