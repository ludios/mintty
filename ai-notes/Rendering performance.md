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

## Key echo with DisplaySpeedup=0

`DisplaySpeedup=0`, the default since 2026-12-28, also turns off `win_update_now` after a pressed key (`child_proc`, `src/child.c`), so the echo waits for a 16 ms timer. Measured from `SendInput` until the pixels in the window changed, with `cat` in the winvm VM, 3 runs of 60 keys each: median 16.3 to 16.5 ms, upper quartile about 32 ms; with `DisplaySpeedup=6`, median 1.7 to 1.8 ms. Removing the condition `if (cfg.display_speedup)` there should give the fast echo without skipping updates; suggested to the user on 2026-12-28, not tried yet.

## Tried and reverted

Compiling for newer CPUs instead of with `-mtune=atom` (2026-07-07, commit 433effac2830 has all the flags; the tip of its branch `prime-with-failed-cpu-arch-segfault` reverts them). Explained and measured on 2026-12-26:

- `-mtune=atom` only affects how GCC chooses and arranges instructions. It doesn't restrict which CPUs can run the program, and `-O3` and LTO work with it.
- With `-march=haswell`, mintty crashes at its first paint. GCC copies structs such as `cattr` with 32-byte AVX moves, and keeps such copies on the stack. GCC 14.4.0 (Cygwin's) only aligns their place on the stack to 16 bytes on 64-bit Windows, but still writes to it with `vmovdqa`, which needs an address aligned to 32 ([GCC bug 54412](https://gcc.gnu.org/bugzilla/show_bug.cgi?id=54412)). The crash was in `win_text`, where it copies a `cattr`; 11 functions had such moves to the stack.
- [A fix](https://github.com/gcc-mirror/gcc/commit/8aaa5f6e62075c8bd3cfe7ec2d4f3543b3e6eccd) is in GCC's development version since September 2026; not tried with mintty.
- The crash is silent: it happens in a window callback, so the process ends with status 0xc000041d, without a SIGSEGV or a stack dump. `strace -o FILE bin/mintty.exe -o Daemonize=no` shows the address of the exception. Don't add `-f`: in Cygwin's strace, it turns the tracing of child processes off.
- With older versions of GCC, an option of the assembler avoids the crash, because it turns the aligned moves into unaligned ones. In `src/`: `F='-march=haswell -mtune=haswell -Wa,-muse-unaligned-vector-move'; make clean; make CCOPT="$F" LDOPT="$F"`. Run `make clean` again before the next normal build, because make doesn't notice changed flags. The program only runs on CPUs with AVX2.
- Such a build passed the tests, except for the keyboard tests, which didn't run. `tests/run-in-winvm` always tests a normal build, so start the Haswell build with `-e python3 tests/runner.py --results FILE`.
- There was no measurable gain in mintty's processing of output. Million cycles of mintty's process (`QueryProcessCycleTime`), in the winvm VM on a Ryzen 9 9950X3D, atom / Haswell, 50 interleaved runs each (redraws: 10), window minimized, before the compression of the scrollback got faster (fd598095c8f1):

| | lower quartile | median |
|---|---|---|
| 40,000 lines of ASCII text | 697 / 704 | 734 / 760 |
| 20,000 lines with many colour changes | 443 / 445 | 456 / 483 |
| 20,000 lines of CJK and other Unicode text | 397 / 400 | 411 / 440 |
| 20 full-screen redraws | 40 / 37 | 44 / 47 |
| 6 sixel images of 600x480 pixels | 98 / 98 | 107 / 118 |

- Upper quartiles were 4 to 31% above the medians, so differences of a few percent can't be told apart. `-mtune=generic`, and `-march=haswell -mtune=znver5`, weren't better in a shorter run.
- Painting isn't compared well: a minimized window doesn't paint, and with a visible window (20 runs, redraws 4), the results varied too much to tell. `Speed of pty output and sixel images.md` tells where the time for text goes instead.
