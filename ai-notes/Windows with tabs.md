# Windows with tabs

How it is built: the comments at the top of `src/frame.h`, then `src/frame.c` (the process that owns the window), `src/framelist.c` (the list), `src/frametab.c` (a tab's side). What the user wants: `Decisions by the user.md`. Tests: `tests/mintty/tabs.py`.

`top_wnd` is the top-level window and `wnd` the terminal's window. Code that comes from upstream says `wnd` for both, so each new use of `wnd` from there must be checked: titles, icons, taskbar, menus, moving and sizing belong to `top_wnd`.

## What Windows and Cygwin do (each found by experiment, on Windows 11)

- A child window in another process shares its input queue with the parent window. If the tab's process hangs, `SetFocus`, `SetWindowPos` and the keyboard hang in the frame's process, too. `AttachThreadInput(tab, frame, false)` separates them, and even a key that was pressed before that is then delivered to the frame. `watch_tabs` does that.
- So never call a function that waits for a tab, except through `tell`, which has a time limit. In the other direction, a tab must not send (only post) what can open a menu or a dialog in the frame.
- Windows also separates the queues when a tab destroys a dialog that the frame owns. They must be attached again then, or the keyboard goes nowhere.
- `IsHungAppWindow` only becomes true about 5 s after a message was left unanswered. A stopped process that isn't sent anything doesn't count as hung.
- When the frame's process dies, Windows sends its child windows nothing but `WM_NCDESTROY`. A tab then opens a window of its own (`win_leave_frame`).
- Cygwin can't deliver a signal while the main thread waits in `GetMessage`, in a menu, or in `SendMessage` to another process. The frame's main loop uses `select` on `/dev/windows` therefore. A process that is stuck there can't be killed with `kill -9` either; PowerShell's `Stop-Process` can do it.
- Fonts added with `AddFontResourceEx(FR_PRIVATE)` and libraries loaded with `LoadLibrary` are missing after a Cygwin `fork`.
- `CreateWindow` sends `WM_SIZE` to a child window while `wnd` is still null.

## Measured (2026-12-27, in the VM)

- Going to another tab: 5 to 11 ms. Opening a tab: 123 to 140 ms. Private memory for each tab: 13 MB.
- `tab_tell_origin`, on each Enter (so that a closed tab can be reopened in its directory): 0.45 ms.

## Limits

- Two windows that start at the same moment can get the same background colour from `BackgroundColours`.
- `OSC I` (icon) doesn't change the icon of a window with tabs.
- The list draws itself, and doesn't tell screen readers anything.
- After the frame's process has died, the tabs' new windows can lie exactly on top of each other.
- If a program has asked for focus events, output within 500 ms after its tab was hidden doesn't make the tab red, because it is usually the answer to the event.

## Considered for later

- Program status, OSC 7501 (see `Terminal features that mintty lacks.md`): the list could then tell "waits for you" from "works". The user only wanted "new output of any sort" for now.
- What Rex, cmux, Warp, kitty (since 0.48), iTerm2 and Zellij have, and the user didn't choose for now: renaming tabs, a key for the next tab that needs attention, restoring tabs after a restart, groups, a second line with e.g. the git branch.
