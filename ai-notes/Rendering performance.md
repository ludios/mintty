# Rendering performance

## Measuring

- Start mintty with the environment variable `MINTTY_PERF=1`. It writes counters and times to `C:\Temp\mintty.perf.{PID}.log`: a line with `update=` for each display update, and a line with `skip=` for each update that it put off. The counters are in `src/perf.h`. The file is written in batches of 60 lines, so close mintty before you read a short recording.
- After changing a transform or a clip in the paint path, run `bash tools/paint-stress-test` in a mintty built with `make clean && make DEBUG=1` (without `make clean`, make keeps the release build's objects, which have no assertions) and started with `-o DisplayBuffering=yes`. A missing `paint_dc_busy_push` or a surplus `paint_dc_busy_pop` trips an assertion. A missing pop doesn't: it only sends the later fills of the frame through the slow `FillRect`, so the time per fill grows (`fillrect_ticks_us` / `fillrect_calls`).
- If text or lines are missing or painted over, and stay so until that part is repainted, suspect the missing `GdiFlush` before direct fills (see the comment in `win_paint_buffer_begin`, `src/wintext.c`). To check, see if it also happens with `DisplayBuffering=no`, which doesn't fill directly.

## Ideas that haven't been tried yet

The order is an estimate from July 2026 for large windows with full-screen updates, not a measurement; the most promising idea is first.

- Scroll by copying pixels inside the back buffer. The disabled `use_display_scrolling` code in `src/term.c` is not a start for this, but upstream's unsuccessful attempt at smooth scrolling of the window: `win_do_scroll` doesn't exist, isn't told the direction, and `disp_scroll` averages the regions of successive scrolls. The `scroll_*` counters show how much visible scrolling there is.
- Remember the changed rows in a bitset, and blit several spans. At present, one span from the first to the last painted row is blitted, so an update of the cursor at the top and the tmux status line at the bottom blits nearly everything.
- Pass `lpDx=NULL` to `ExtTextOutW` for plain ASCII, if the font's own advances equal those in `dxs` (they don't on double-width lines).
- Cache the output chunks of a line.
- Cache the result of shaping for non-ASCII text.
- Fill the backgrounds of adjacent chunks of the same colour at once.

## Tried and reverted

Compiling for newer CPUs instead of with `-mtune=atom` (2026-07-07, branch `prime-with-failed-cpu-arch-segfault`; explained and measured on 2026-12-26):

- `-mtune=atom` only affects how GCC chooses and orders instructions. The program runs on every x86-64 CPU, and `-O3` and LTO work with it.
- With `-march=haswell`, mintty crashes at its first paint. GCC copies structs such as `cattr` with 32-byte AVX moves, and keeps such copies on the stack. On 64-bit Windows, it can only align the stack to 16 bytes, but still uses `vmovdqa`, which needs 32 ([GCC bug 54412](https://gcc.gnu.org/bugzilla/show_bug.cgi?id=54412); seen with Cygwin's GCC 14.4.0). The crash was in `win_text`, where it copies `cattr`; 11 functions had such moves.
- The crash is silent: it happens in a window callback, so the process ends with status 0xc000041d, without a SIGSEGV or a stack dump. `strace -f -o FILE mintty.exe ...` shows the address of the exception.
- This makes a build that works (it passes `tests/`), because the assembler then turns every aligned move into an unaligned one: `make CCOPT='-march=haswell -mtune=haswell' LDOPT=-Wa,-muse-unaligned-vector-move`. The assembler's option must be given when linking, because LTO generates the code there.
- But it isn't faster. Million cycles of mintty's process per workload, minimized window, lower quartiles of 50 runs (`redraw`: 10), atom / Haswell: ASCII text 697 / 704, coloured text 443 / 445, CJK and other Unicode 397 / 400, full-screen redraws 40 / 37, sixel 98 / 98. The medians were 4 to 10% worse for Haswell, which is within the noise. `-mtune=generic`, and `-march=haswell -mtune=znver5`, weren't better either. See `Speed of pty output and sixel images.md` for where the time goes instead.
