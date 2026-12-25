# Speed of pty output and sixel images

Measured on 2026-12-25 in the winvm VM (Windows 11, Cygwin 3.6.12). Milliseconds per image; repeated runs differ by up to 30–50%, so interleave the builds that you compare, and use medians.

| | before | with 41b631b530fd (pty) | with the new decoder too |
|---|---|---|---|
| photo of 1200x800 pixels (img2sixel, 920 KB), waiting for a reply after each | 305 | 44–56 | 38 |
| screenshot of 1200x800 pixels (1.8 MB), same | 601 | 74–76 | 58 |
| video frames of 800x480 pixels (300 KB), same | 109 | 27–30 | 25 |
| the same frames, without waiting | 89 | 10 | 11 |
| 0.9 MB of text, in total | 472 | 185–189 | 181 |

## The pty was the bottleneck, not the decoding

- Cygwin's `read()` on a pty master returns at most 256 bytes. Each one, with `select()` and a pass of the message loop, took about 80 µs: 3 to 4 MB/s. The pipe behind the pty holds 128 KB, and `ReadFile` on `get_osfhandle(pty_fd)` empties it at once (`pty_read` in `src/child.c`).
- Sleeps come next. If the pipe is full, Cygwin's writer sleeps for "1 ms"; if it is empty, `select()` does. Both last until the next timer tick, up to 15 ms. That is why `child.c` requests 1 ms ticks (`timeBeginPeriod`) while there is a lot of output, and until 500 ms later. Since Windows 10 version 2004, this shortens only mintty's own sleeps. The writer's sleeps are avoided by not letting the pipe get full: hence the buffer of 1 MB, and the wait of 0.5 ms for more output.
- Echoed input comes from a separate pipe that only Cygwin's `read()` can read, and `read()` prefers it. If `read()` delivered echo, `pty_read` must not read from the output pipe: the rest of a long echo (e.g. of a pasted line) would come after that output, and escape sequences could be torn apart. `PeekNamedPipe` tells what is next in the output pipe, but often delivers only the first few bytes of what is available, so compare only those.
- `child_proc` returns to the message loop after 10 ms of processing, even if it has more output. When it processed up to 1 MB in one go, the window took 45 ms to respond while text was streaming, and 900 ms with synchronized updates (`CSI ? 2026 h`), each of which sleeps for a timer tick. Now it is 5 to 6 ms.
- `pty_read` must not read while `FLUSHO` is set (`^O`, `stty flusho`): then Cygwin's own `read()` decides what is discarded, and WSL output got lost before when that went wrong (mintty issue 1332).
- What is left per photo without waiting (about 26 ms): 7 ms for the pty, 5 ms decoding, 3 ms painting; the rest is mostly sleeping. Each reply to the program costs 2 to 9 ms, inside Cygwin's write to the pty.
- Tried without a gain: read buffers other than 1 MB (128 KB and 32 KB were slower), painting from a bitmap instead of from memory (the same speed per paint, but 1 to 1.5 ms more for each new image).

## How to measure

Write a program in C that writes the image, then `ESC [ c`, and waits for the reply, because `write()` returns long before mintty has processed the data. (The reply comes when the image is decoded, up to 16 ms before it is painted.) For the case without waiting, send all the images and ask once at the end. Run it in `bin/mintty.exe -e` in the VM, with a fixed window size. To check whether the window responds during a flood of output, call `SendMessageTimeoutW(hwnd, WM_NULL, ...)` in a loop, with `ctypes` in Cygwin's Python. To check changes to the decoder, compile the old and the new `src/sixel.c` on Linux with stubs of `std.h`, `config.h` and `winpriv.h`, and compare their pixels for random strings that are split into random chunks.
