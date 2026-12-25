# Speed of pty output and sixel images

This table is from before 24e3665885636c, which made it faster still (see below). Measured on 2026-12-25 in the winvm VM (Windows 11, Cygwin 3.6.12). Milliseconds per image; repeated runs differ by up to 30–50%, so interleave the builds that you compare, and use medians.

| | before | with 41b631b530fd (pty) | with the new decoder too |
|---|---|---|---|
| photo of 1200x800 pixels (img2sixel, 920 KB), waiting for a reply after each | 305 | 44–56 | 38 |
| screenshot of 1200x800 pixels (1.8 MB), same | 601 | 74–76 | 58 |
| video frames of 800x480 pixels (300 KB), same | 109 | 27–30 | 25 |
| the same frames, without waiting | 89 | 10 | 11 |
| 0.9 MB of text, in total | 472 | 185–189 | 181 |

## The pty was the bottleneck, not the decoding

- Cygwin's `read()` on a pty master returns at most 256 bytes. Each one, with `select()` and a pass of the message loop, took about 80 µs: 3 to 4 MB/s. The pipe behind the pty holds 128 KB (now 512 KB), and `ReadFile` on `get_osfhandle(pty_fd)` empties it at once (`pty_read` in `src/child.c`).
- Sleeps come next. If the pipe is full, Cygwin's writer sleeps for "1 ms"; if it is empty, `select()` sleeps for 1 to 10 ms. Both last until the next timer tick, up to 15.6 ms. See the next section.
- Echoed input comes from a separate pipe that only Cygwin's `read()` can read, and `read()` prefers it. If `read()` delivered echo, `pty_read` must not read from the output pipe: the rest of a long echo (e.g. of a pasted line) would come after that output, and escape sequences could be torn apart. `PeekNamedPipe` tells what is next in the output pipe, but often delivers only the first few bytes of what is available, so compare only those.
- `child_proc` returns to the message loop after 10 ms of processing, even if it has more output. When it processed up to 1 MB in one go, the window took 45 ms to respond while text was streaming, and 900 ms with synchronized updates (`CSI ? 2026 h`), each of which sleeps for a timer tick. Now it is 5 to 6 ms.
- `pty_read` must not read while `FLUSHO` is set (`^O`, `stty flusho`): then Cygwin's own `read()` decides what is discarded, and WSL output got lost before when that went wrong (mintty issue 1332).
- Tried without a gain: painting from a bitmap instead of from memory (the same speed per paint, but 1 to 1.5 ms more for each new image).

## Working around the sleeps in Cygwin

Medians, before and after 24e3665885636c: photo with reply 51 → 28 ms, streamed photo 32–40 → 13.5, streamed video frame 10 → 4.8, a reply alone 27 → 16. Text is as fast as before.

- **Programs that write:** mintty's own process creates the pipe (`CreateNamedPipeA` in `fhandler_pty_master::setup`), so `src/ptypipe.c` replaces that function in the import table of the Cygwin DLL, and asks for 512 KB instead of 128 KB. It must happen right before `forkpty`: a child of `fork()` loads the DLL afresh. Look the DLL up by its name; the address of a function such as `cygwin_internal` leads to the import stub in `mintty.exe`.
- The size is a trade-off, because what is in the pipe is still shown after Ctrl+C. Streamed photo / text left after a flood: 1 MB 10.8 / 175 ms, 512 KB 13.4 / 82 ms, 256 KB 21–27 / 50 ms, 128 KB 40 / 34 ms. With the large pipe, a larger read buffer in mintty or waiting for more output doesn't help; both were removed.
- **mintty waiting for output:** `sleep_precisely` in `src/child.c` requests timer ticks of 1 ms (`timeBeginPeriod`) for 500 ms after input, and while there is more output than one pass can process. Since Windows 10 version 2004, this affects only mintty's own sleeps. Tried and rejected: high-resolution timers for all of Cygwin's sleeps (by replacing `NtCreateTimer`), because an idle window then used three times the CPU time.
- **Programs that wait for keys** with `select()` or `poll()` (bash, vim) sleep in their own process, where mintty can't change anything. `tools/patch-cygwin-dll` patches the DLL on disk: key to echo by bash 9.6 → 0.3 ms (measured in a pty, without a window). Programs that wait in `read()` always took 0.3 ms.
- Test a patched DLL only in a directory of its own (`some/dir/bin`, with copies of the programs and of all their DLLs). Start it through `cmd.exe`, and set `PATH=/bin` in it: programs of one Cygwin that start programs of another one fail with status 127, without a message.
- The proper fix would be in Cygwin itself, in `thread_pty_slave` in `select.cc`, and for the writer in `process_opost_output` in `fhandler/pty.cc`. The development version still sleeps there (December 2026). Nothing was reported to the Cygwin project yet.

## How to measure

Write a program in C that writes the image, then `ESC [ c`, and waits for the reply, because `write()` returns long before mintty has processed the data. (The reply comes when the image is decoded, up to 16 ms before it is painted.) For the case without waiting, send all the images and ask once at the end. Run it in `bin/mintty.exe -e` in the VM, with a fixed window size. To check whether the window responds during a flood of output, call `SendMessageTimeoutW(hwnd, WM_NULL, ...)` in a loop, with `ctypes` in Cygwin's Python. To check changes to the decoder, compile the old and the new `src/sixel.c` on Linux with stubs of `std.h`, `config.h` and `winpriv.h`, and compare their pixels for random strings that are split into random chunks.
