# Speed of pty output and sixel images

This table is from before 24e3665885636c, which made it faster still (see below). Measured on 2026-12-25 in the winvm VM (Windows 11, Cygwin 3.6.12). Milliseconds per image; repeated runs differ by up to 30–50%, so interleave the builds that you compare, and use medians. Until 2026-12-31, the VM ran on xclank (Ryzen 9 9950X3D). Now it runs on aclank (Ryzen 9 9955HX), so measure the old build again there before you compare.

| | before | with 41b631b530fd (pty) | with the new decoder too |
|---|---|---|---|
| photo of 1200x800 pixels (img2sixel, 920 KB), waiting for a reply after each | 305 | 44–56 | 38 |
| screenshot of 1200x800 pixels (1.8 MB), same | 601 | 74–76 | 58 |
| video frames of 800x480 pixels (300 KB), same | 109 | 27–30 | 25 |
| the same frames, without waiting | 89 | 10 | 11 |
| 0.9 MB of text, in total | 472 | 185–189 | 181 |

## The pty was the bottleneck, not the decoding

- Cygwin's `read()` on a pty master returns at most 256 bytes. Each one, with `select()` and a pass of the message loop, took about 80 µs: 3 to 4 MB/s. `ReadFile` on `get_osfhandle(pty_fd)` reads as much as wanted at once from the pipe behind the pty (`pty_read` in `src/child.c`, up to 64 KB). The pipe holds 128 KB, now 512 KB, so it is usually not empty after one read.
- Sleeps come next. If the pipe is full, Cygwin's writer sleeps for "1 ms"; if it is empty, `select()` sleeps for 1 to 10 ms. Both last until the next timer tick, up to 15.6 ms. See the next section.
- Echoed input comes from a separate pipe that only Cygwin's `read()` can read, and `read()` prefers it. If `read()` delivered echo, `pty_read` must not read from the output pipe: the rest of a long echo (e.g. of a pasted line) would come after that output, and escape sequences could be torn apart. `PeekNamedPipe` tells what is next in the output pipe, but often delivers only the first few bytes of what is available, so compare only those.
- `child_proc` returns to the message loop after 10 ms of processing, even if it has more output. When it processed up to 1 MB in one go, the window took 45 ms to respond while text was streaming, and 900 ms with synchronized updates, each of which (`CSI ? 2026 l`) sleeps for a timer tick. Now it is 5 to 6 ms.
- Handle the exit of the child only when the pipe is empty (`exited` in `child_proc`). Otherwise the last output is missing from the log when the window closes; `tests/mintty/exiting.py` checks that.
- `pty_read` must not call `ReadFile` while `FLUSHO` is set (`^O`, `stty flusho`): then Cygwin's own `read()` decides what is discarded, and WSL output got lost before when that went wrong (mintty issue 1332).
- Tried without a gain: painting from a bitmap instead of from memory (the same speed per paint, but 1 to 1.5 ms more for each new image).

## Working around the sleeps in Cygwin

Medians, before and after 24e3665885636c: photo with reply 51 → 28 ms, streamed photo 32–40 → 13.5, streamed video frame 10 → 4.8, a reply alone 27 → 16. Text is as fast as before.

- **Programs that write:** mintty's own process creates the pipe (`CreateNamedPipeA` in `fhandler_pty_master::setup`), so `src/ptypipe.c` replaces that function in the import table of the Cygwin DLL, and asks for 512 KB instead of 128 KB. It must happen right before `forkpty`: a child of `fork()` loads the DLL afresh. Look the DLL up by its name; the address of a function such as `cygwin_internal` leads to the import stub in `mintty.exe`.
- The size is a trade-off, because what is in the pipe is still shown after Ctrl+C. Streamed photo / text left after a flood: 1 MB 10.8 / 175 ms, 512 KB 13.4 / 82 ms, 256 KB 21–27 / 50 ms, 128 KB 40 / 34 ms. With the large pipe, a larger read buffer in mintty or waiting for more output doesn't help; both were removed.
- **mintty waiting for output** doesn't sleep for fixed times anymore since 09a35247c0ca; see the next section. One sleep is left, at the end of a synchronized update (`CSI ? 2026 l`). It must be precise (`win_sleep`), or each update takes 12 ms longer.
- **Programs that wait for keys** with `select()` or `poll()` (bash, vim) sleep in their own process, where mintty can't change anything: 9.6 ms from a key to its echo by bash, or 0.3 ms if the sleep in `select()` also ends when `input_available_event` is signalled (measured in a pty, without a window). Programs that wait in `read()` always took 0.3 ms.
- A DLL needs the execute permission: Windows doesn't load a DLL that Cygwin created with mode 0644, and the programs end with status 127, without a message.
- Test a changed DLL only in a directory of its own (`some/dir/bin`, with copies of the programs and of all their DLLs). Start it through `cmd.exe`, and set `PATH=/bin` in it: programs of one Cygwin that start programs of another one fail with status 127, without a message.
- The proper fix would be in Cygwin itself, in `thread_pty_slave` in `select.cc`, and for the writer in `process_opost_output` in `fhandler/pty.cc`. The development version still sleeps there (December 2026). Both are fixed in `~/code/windows/newlib-cygwin`, branch `prime` (2026-12-25; its README.md tells how to build and install that DLL): 20 MB through a pty at 55 to 75 MB/s instead of 4 to 5, and a key is noticed after 0.1 ms. A script that patched the machine code of the official DLL (3.6.10 to 3.6.12) was removed in favour of that DLL, because it only fixed `select()`; to see it, run `git show 1f25729be4ee:tools/patch-cygwin-dll`. The part for `select.cc` is also in `~/code/system/cygwin-select-patch`, as an email; nothing has been sent to Cygwin yet.
- To build `cygwin1.dll` (40 seconds), use a Fedora container with the packages that `.github/workflows/cygwin.yml` in Cygwin's repository installs, and `configure --target=x86_64-pc-cygwin --disable-doc --disable-dumper`. `make check_programs` in `winsup/testsuite` builds the tests, which run in a directory of their own as described above.

## CPU time of an idle window

Million cycles per second in the winvm VM (`QueryProcessCycleTime`), with wake-ups per second, on 2026-12-25:

| | before 09a35247c0ca | now |
|---|---|---|
| without focus | 23–26 (64) | 0 (0) |
| with focus, `CursorBlinks=no` | 28–31 (70) | 3 (2) for 5 s, then 0 (0) |
| with focus, blinking cursor | 43 (80) | 13 (6) |

- `select()` on a pty master polls, in a thread that Cygwin starts for each call. `src/ptypipe.c` adds `FILE_FLAG_OVERLAPPED` when Cygwin creates the pipe, so that a read of 0 bytes can stay pending (`await_pty_output`). It ends when somebody writes, and leaves the output in the pipe. Without that flag, a pending read would block every other operation on the pipe. `FSCTL_PIPE_ASSIGN_EVENT` would be simpler, but Windows 11 answers `STATUS_NOT_SUPPORTED`.
- The polling also did other things, so there are two exceptions. After the child has exited, `child_proc` still polls, because nothing signals that the last program has closed the pty. While a part of a line is typed in canonical mode, it looks at the pty 10 times per second: Cygwin holds that part back, and passes it on in `flush_to_slave` when the program has left canonical mode, but only when somebody looks at the master. To test that: `bash -c 'sleep 10; read -rsn1 -t 5 x; echo "$x" > FILE'`, and press a key at the beginning. With a shorter sleep, the caret (see below) hides a mistake.
- For a native Windows program such as `cmd.exe`, the pty stays in canonical mode, so each key counts as a part of a line there. If mintty polled with `select()` in that case, the echo of each key would take 16 ms instead of 3.
- With focus, the remaining wake-ups are from the invisible system caret for screen readers. Windows lets it blink, but stops 5 s after the last input (`SPI_GETCARETTIMEOUT`).
- A lost wake-up shows as a window that hangs until something else happens. To look for one, let a program in a window without focus send `CSI c` at random moments, and wait for each reply: none of about 8,800 got lost.
- `child_proc` also runs inside the modal loop of a scrollbar (`WM_VSCROLL`), which consumes the message about new output. So after waking up, it must read the output before it returns.
- An idle bash in the window uses 8 to 12 million cycles per second itself, because `select()` on a slave polls, too. With the DLL from `~/code/windows/newlib-cygwin` (branch `prime`), it uses 0.2, and wakes up once per second.

## Compression of the scrollback

Until 2026-12-26, `makerle` (`src/termline.c`) made the literal of every cell and compared it with the previous one, which took more than half of the samples in `mintty.exe` while text streamed. Now it compares the cells. Medians of million cycles of mintty's process, before → now, in a visible window of 120x50, with the text workloads from `Rendering performance.md` (whose table is from before this change), on a busy machine: ASCII 1973 → 1042, coloured text 1116 → 517, Unicode 1023 → 402. The time until mintty has processed the text went down by about the same factor.

- `compressline` now has about 16% of the samples in `mintty.exe`, and `makeliteral_attr` 3%. Next are `write_char` (14%), `term_do_write` (13%), `term_check_boundary` (11%) and `cs_mb1towc` (10%).
- `compressline` alone, in the test on Linux that is described below: 8 to 13 times faster for typical lines of 120 cells, but only 1.8 times if the true colours change in every cell (e.g. pictures made of half blocks), because `makeliteral_attr` adds 25 bytes one by one.
- `same_attr` must compare every field that `makeliteral_attr` stores. `termchars_equal` wouldn't do: it ignores e.g. `link` and `imgi`.
- To test changes to the compression, compile the old and the new code on Linux, from `newn_1` to the end of `decompressline`, with the types from `src/term.h`, and compare random lines with what `decompressline` makes of them, and the sizes with those of the old code. Include equal lists of combining characters: non-BMP characters have such a list, too. Include runs of 127 to 131 and 258 cells, because a header counts at most 128 literals or 129 repetitions.

## How to measure

Write a program in C that writes the image, then `ESC [ c`, and waits for the reply, because `write()` returns long before mintty has processed the data. (The reply comes when the image is decoded, up to 16 ms before it is painted.) For the case without waiting, send all the images and ask once at the end. Run it in `bin/mintty.exe -e` in the VM, with a fixed window size. To check whether the window responds during a flood of output, call `SendMessageTimeoutW(hwnd, WM_NULL, ...)` in a loop, with `ctypes` in Cygwin's Python. To check changes to the decoder, compile the old and the new `src/sixel.c` on Linux with stubs of `std.h`, `config.h` and `winpriv.h`, and compare their pixels for random strings that are split into random chunks.
