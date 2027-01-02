A personal fork of [mintty](https://github.com/mintty/mintty), the terminal of [Cygwin](https://cygwin.com/) and [MSYS2](https://www.msys2.org/).

![A window with a list of five tabs; the title of the tab with unseen output is red](README.tabs.png)

The changes were written by LLMs: mostly Claude (Opus 5.5 and 5.6, Fable 5 and 5.2), but also ChatGPT 5.5 Thinking and Pro, and GPT Sol.

I run this all the time and it seems to be fine, but: use at your own risk.

Tabs, if `~/.minttyrc` has `Tabs=yes`:

- Each window has a vertical list of tabs, which shows how long ago a program last wrote something in each tab.
- The title of a tab turns red when a program writes something in it while another tab is shown. Tabs can be muted.
- The keys are like those of a browser, except that Ctrl+W goes to the program in the tab:
    - Ctrl+T opens a tab with the same command in the same directory, Ctrl+Shift+W closes a tab, and Ctrl+Shift+T reopens it.
    - Ctrl+PgUp and Ctrl+PgDn go through the list, and Ctrl+Tab goes to the tab that you used last.
    - `TabKeys` changes the keys. For example, `TabKeys=C+W:close-tab` lets Ctrl+W close a tab, too, and `TabKeys=C+N:` leaves Ctrl+N to the program in the tab.
- Tabs can be dragged to another place in the list, or to another window, to whose background colour they fade. The menu of a tab can move it to a new window. A middle-click closes a tab.
- "Become tabless" in the menu of the list gives each tab a window without a list. "Become tabbed" in the menu of such a window (Alt+Space) gives it a list again.
- Each tab is a process of its own, so if one hangs or crashes, you can still use the others.
- Upstream's tabs, which are windows on top of each other, are removed, along with their settings (`TabBar`, `SessionGeomSync` etc.) and the options `--tabbar` and `--newtabs`. Remove these two from your shortcuts, or mintty won't start.

Speed:

- Drawing is much faster, especially in large windows. Solid areas and box-drawing characters are written straight to memory, and the widths of characters are cached.
- Each update appears on the screen all at once, so you don't see half-drawn text while it scrolls. (This doesn't work while there are images in the terminal or its scrollback.)
    - This needs more memory: about 32 MB for each tab in a window that fills a 4K screen. `DisplayBuffering=no` saves that memory, but also makes drawing slower.
- ASCII text is drawn without support for ligatures, which makes drawing faster still. `Ligatures=1` turns ligatures on.
- Output is read in large pieces instead of 256 bytes at a time, programs rarely have to wait while they write it, and Sixel images are decoded about three times faster. In a VM, text was processed about 2.5 times faster, and a photo of 1200x800 pixels took about 30 ms instead of 300 ms.
- An idle terminal doesn't use any CPU time, unless its cursor blinks. (The list of tabs still wakes up to update its times.) Upstream looks for new output 64 times per second.
- Programs such as bash and vim notice each key about 10 ms late, because of Cygwin itself. [My fork of Cygwin](https://github.com/ludios/newlib-cygwin/tree/prime) fixes that, and also makes output through a pty faster. You have to build its DLL yourself, and it only works for Cygwin, not for MSYS2.

Other changes:

- `BackgroundColours` is a list of colours, of which each new window takes one, so that you can tell windows apart.
    - e.g. for IBM Carbon colors: `BackgroundColours=22,22,22;7,25,8;8,26,28;6,23,39;0,17,65;28,15,48;42,10,24;45,7,9`
- Saving in the Options dialog only writes the options that you changed. Upstream writes all of them, which undoes what you or another window changed in `~/.minttyrc` since mintty was started.
- Printing is off by default, because otherwise any program's output, even a file shown with `cat`, can print on your default printer. `Printer=*` turns it on.
- Programs that ask whether the terminal supports synchronized output (mode 2026) now get the answer that it does.
- The cursor is a block that doesn't blink (upstream: `CursorType=line`, `CursorBlinks=yes`).
- The gap between the text and the border of the window is 8 pixels, but not more than the width of a character (upstream: `Padding=1`).
- While a program writes a lot of output, updates of the screen aren't skipped (upstream: `DisplaySpeedup=6`).
- The hidden Bloom effect is removed.

Bug fixes:

- No more hangs, crashes or memory corruption
    - after a program wrote thousands of combining characters on one line.
    - when the window was resized after a program had scrolled lines back from the scrollback (`CSI + T`).
    - when a program moved an image partly beyond the left edge.
    - when the end of a print job arrived in two pieces.
- A window that stays open after its program has ended (`Hold=always`) no longer uses a whole CPU core.
- Images no longer disappear after a full-screen program ends, or after they were scrolled out of view many times, and they stay in their place when the window is resized.
- Showing many images at the same place, e.g. a video, no longer fills the memory.
- Sixel colours that are specified as HLS are right; red and blue were swapped.
- Moving the mouse over the window no longer selects text after a click that only activated the window.
- Fonts in the `fonts` subdirectory of the config directory are always found.
- The window title comes back after you hover over a link.

The [manual](docs/mintty.1) describes the new settings; to read it, run `man -l docs/mintty.1`. The top of the [changelog](wiki/Changelog.md) has more details about many of the changes. For everything else, see upstream's [homepage](https://mintty.github.io/) and [wiki](https://github.com/mintty/mintty/wiki). I don't publish releases anymore, and the last one, of 2026-07-12, doesn't have the tabs or most of the bug fixes. So build mintty yourself; see [INSTALL](INSTALL).
