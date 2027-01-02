# Windows with tabs

How it is built: the comments at the top of `src/frame.h`, then `src/frame.c` (the process that owns the window), `src/framelist.c` (the list), `src/frametab.c` (a tab's side). What the user wants: `Decisions by the user.md`. Tests: `tests/mintty/tabs.py`. `test_Mouse_ClickRemovesSelection` fails now and then, because its double-click doesn't select anything (3 of 24 runs on 2026-12-28); the reason isn't known. Since the VM has 168 dpi (2027-01-01), other tests that use the mouse fail now and then, too, because a click or a drag has no effect: `test_Mouse_MiddleClickCloses`, `test_MoveToOtherWindow` and `test_MoveToNewWindow_AtScreenCorner`. Each of them ran 10 times before "Become tabless" was added (5 of these 30 failed), and 9 times after that (2 of 27). On 2027-01-02, the last one failed in 4 of 20 runs, both before and after the changes to tabs that hang.

`top_wnd` is the top-level window and `wnd` the terminal's window. Code that comes from upstream says `wnd` for both, so each new use of `wnd` from there must be checked: titles, icons, taskbar, menus, moving and sizing belong to `top_wnd`.

## What Windows and Cygwin do (each found by experiment, on Windows 11)

- A child window in another process shares its input queue with the parent window. If the tab's process hangs, `SetFocus`, `SetWindowPos` and the keyboard hang in the frame's process, too. `AttachThreadInput(tab, frame, false)` separates them, and keys that were pressed before that then go to the frame. But Windows only delivers them after another event (a movement of the mouse is enough, so this is easy to miss); `tell` therefore sends the release of `VK_NONAME`, a key that doesn't exist.
- So never call a function that waits for a tab, except through `tell`, which has a time limit. Even that limit isn't reliable: after a click on another tab, when `tell` had reached the limit and separated the input queues, the next `SendMessageTimeout` to the tab that hung, with a limit of 20 ms, often never returned (seen in the stack of the frame's process, 2027-01-02; I don't know why). So `tell` doesn't send anything more to a tab that is known to hang (a tab that is only slow for 0.5 s counts, too), and the tab answers the posted `WMT_PING` when it goes on. A message that is sent wouldn't do: a tab that waits for another program (e.g. when it pastes from one that hangs) handles sent messages, but not its input. Then the frame doesn't get any input either, and its main loop runs without a pause, because `select` reports that input. What it mustn't miss is sent with `SendNotifyMessage`, or again by `tab_goes_on`. In the other direction, a tab must not send (only post) what can open a menu or a dialog in the frame.
- While `SendMessageTimeout` waits, it handles messages that other threads send, such as `WM_PARENTNOTIFY` when a tab ends. So the frame only frees a tab when it handles a posted message (`WMF_EXITED`, `WMF_LEFT`), or in `release_tab`, which also only runs while nothing waits for a tab.
- `SendNotifyMessage` to another process doesn't wait either, but keeps the order with messages that are sent later. `ShowWindowAsync` doesn't.
- Windows also separates the queues when a tab destroys a dialog that the frame owns. They must be attached again then, or the keyboard goes nowhere.
- `IsHungAppWindow` only becomes true about 5 s after a message was left unanswered. A stopped process that isn't sent anything doesn't count as hung.
- When the frame's process dies, Windows sends its child windows nothing but `WM_NCDESTROY`. A tab then opens a window of its own (`win_replace_window`). The timers of the old window and messages to it are lost, so timers and the wake-up for output use a window that is never shown (`win_helper_window`).
- A child window gets `WM_MOUSEACTIVATE` for each click, not only for the one that activates the window.
- Cygwin can't deliver a signal while the main thread waits in `GetMessage`, in a menu, or in `SendMessage` to another process. The frame's main loop uses `select` on `/dev/windows` therefore. A process that is stuck there can't be killed with `kill -9` either; PowerShell's `Stop-Process` can do it.
- Fonts added with `AddFontResourceEx(FR_PRIVATE)` and libraries loaded with `LoadLibrary` are missing after a Cygwin `fork`.
- The strings of `GetStartupInfo` (`lpTitle` is the path of the shortcut that mintty was started from) are missing after a Cygwin `fork`, too: it only copies the memory that Cygwin manages. Reading them there crashed the first tab in about half of all starts from a shortcut, whenever nothing else happened to be at that address, and then no window appeared at all.
- `CreateWindow` sends `WM_SIZE` to a child window while `wnd` is still null.
- Windows makes two windows for input methods for each thread (`IME` and `MSCTFIME UI`), but not for one that only has a child of another process's window and message-only windows. Then IMEs do nothing, although `ImmSetOpenStatus` and `ImmGetOpenStatus` still seem to work. So `win_helper_window` is an invisible popup window (2027-01-02); https://github.com/scarecrow173/ruviform/issues/1797 describes the same problem in another program.
- Whenever the terminal or a control of its search bar gets the focus, Windows makes the frame the owner of the tab's `IME` window. If the tab hangs then, the frame hangs as well as soon as it opens or closes a dialog or places a tooltip (in `SetWindowPos`); `AttachThreadInput` doesn't prevent that. So `keep_ime_window` makes the helper window the owner. That also separates the input queues, and the frame then connects them again and gives the focus to the terminal. So it can't be done when the search bar gets the focus: the terminal would get what is typed. Instead, `tell` removes the owner if the tab hangs. Before the frame opens a dialog or a tooltip, it asks the current tab whether it responds (`check_current_tab`). Without the frame as its owner, the `IME` window must be topmost, or a frame that is always on top covers the text that is being composed.
- A tab doesn't get `WM_SIZE` when its frame is restored from the taskbar, only `WM_PAINT`.
- `WM_SETTINGCHANGE` (e.g. light or dark theme), `WM_SYSCOLORCHANGE` and `WM_FONTCHANGE` only go to top-level windows. The frame passes them on (`WMT_SYSTEM`).
- `SetParent` to a window of another process also separates the input queues from the previous parent, even if `AttachThreadInput` had joined them, too. Otherwise a tab that has moved to another window could still block the keyboard of the previous one.
- `SetForegroundWindow` only works in the process whose window has the keyboard focus. That is usually the current tab, not the frame. If the frame calls it nevertheless, the other window even gets `WM_ACTIVATE` as if it were active.
- A normal process can open one that runs as administrator with `PROCESS_TERMINATE` and `SYNCHRONIZE`, but its messages don't arrive there. `OpenProcess(PROCESS_SET_INFORMATION)` fails in that case.
- After Esc in the system menu, Windows stays in menu mode and swallows the next key, until `EndMenu` is called.

## Measured (2026-12-27, in the VM)

- Going to another tab: 5 to 11 ms. Opening a tab: 123 to 140 ms. Private memory for each tab: 13 MB.
- `tab_tell_origin`, on each Enter (so that a closed tab can be reopened in its directory): 0.45 ms.
- Moving a tab to another window: about 60 ms from releasing the button until the other window shows it. To a new window: about 140 ms from choosing the menu item until that window is active.

## How the background fades when a tab moves

- `src/winfade.c` goes from one colour to the other in OKLCH, which the user suggested (2026-12-29). The user's eight dark background colours (see `Decisions by the user.md`) all have an OKLCH lightness of 0.19 to 0.21, so in this space, almost only the hue and the chroma change.
- Compared on all pairs of these colours: a straight line in OKLab changes the most evenly (measured with ΔE ITP) and is the shortest way, but goes through grey between distant hues, e.g. from 0,17,65 to 45,7,9 through 26,18,38. OKLCH goes through 38,6,43 there. Its way is 1.1 times as long on average, at most 1.6 times (7,25,8 to 28,15,48). Some colours between green and blue are slightly outside of what sRGB can show; cutting off each channel at 0 isn't visible.
- Windows needs about 250 ms to show a new window completely, so there, the fade only begins after 300 ms (`OPENING_TIME`). Otherwise, half of it can't be seen.
- A program that asks for the background colour meanwhile (OSC 11) gets the final one, because some programs ask when they get the focus or a new size, as a moved tab often does. Likewise, the parts of a sixel image that have no colour of their own get the final colour, because the image contains it from then on.
- With a background image (setting `Background`), nothing fades: each step would load the image again.

## Where a tab's new window opens

- Measured (2026-12-29, Windows 11): after Win+Left, `GetWindowPlacement` still returns the normal position from before, so `normal_rect` (`src/winplace.c`) only uses it for a maximized window, and `GetWindowRect` otherwise.
- The new window has its final size before the tab joins it, even if it will be maximized. Otherwise the terminal shrinks and grows again on the way. `WS_MAXIMIZE` can be set for this while the window is hidden, but the size to restore must then be given with `SetWindowPlacement`.
- A new window for a tab of a full-screen window is maximized, not full-screen.

## "Become tabless" and "Become tabbed"

- The user asked for both (see `Decisions by the user.md`). The terminal keeps its window (`wnd`) both ways, which goes out of the frame (`win_leave_frame`) or into one (`win_enter_frame`) with `SetParent`. So nothing that belongs to that window has to be made again: clipboard listener, drop target, input method, search bar.
- "Become tabbed" is the same as moving a tab to a new window: the terminal starts a process that opens a frame, and `fetch_tab` lets the terminal come. Only, the new frame takes the place and the colour of the window that it replaces, and is already visible behind it meanwhile. Otherwise, one sees the desktop for 250 to 450 ms (measured).
- The terminal keeps its size and its place on the screen: the width of the list is taken off the window on the left, or added there. A maximized window stays as it is, so the terminal gets wider or narrower.
- While a top-level window goes into a frame, it loses its title bar and borders before the frame gives it its size. Without the exception for `WM_SIZE` in `tab_proc`, the program in the terminal gets a `SIGWINCH`.
- A new top-level window is white at first. `win_show_drawn` hides it from the screen (`DWMWA_CLOAK`) until everything is drawn. `RedrawWindow` isn't enough for a terminal: `win_paint` leaves out the text and its background while an update is pending, so `win_update_now` must follow. Checked by reading one pixel again and again, about every 20 ms: after that, no other colour appeared there in 30 changes.
- `DwmFlush` is necessary after uncovering the frame, or the terminal is sometimes gone before the frame is on the screen (in 2 of 3 runs, for about 30 ms).
- Each tab chooses a colour from `BackgroundColours` by the usual rule: the first of those that the fewest windows have. The frame that it leaves doesn't count.

## Limits

- "Become tabless" forgets the closed tabs that could be reopened. Both ways, a full-screen window becomes a maximized one.
- A window that goes from tabless to tabbed and back is unmuted then, and has lost the horizontal scrollbar of `--horbar`.
- With `Tabs=yes` and `Window=full`, Alt+F11 can't leave full screen (2027-01-01; also before "Become tabless" was added). Found by reading the code: the first tab isn't told that the window is in full screen, because it isn't in the list yet at that moment.
- If the taskbar is at the top or on the left (not possible in Windows 11), windows that come from a maximized one can be off by its size when the user restores them: `rcNormalPosition` doesn't count the taskbar, but `free_place` compares it with positions on the screen.
- "Become tabbed" only changes the window whose menu was used. To gather several windows, drag their tabs into one.

- Found by reading the code: a new window for a tab begins with the command line of that tab. If the tab came from a window with another `--config` file, the new window gets e.g. the `BorderStyle` and `TabKeys` of that file.
- If a tab can't move to a new window, e.g. because its Options dialog has a colour chooser open, that window stays invisible for 10 s and then ends. Until then, `win_switch` and `BackgroundColours` still count it.
- A tab that has moved to another window keeps what was changed in the Options dialog of its previous window (e.g. the font), unless the new window has changed that, too. Only the look (`frame_options`) is taken from the new window in any case. The tab's Options dialog still saves to the config file that the tab was started with, which only matters if the windows were started with different `--config` files.
- If a tab has colours on its command line, moves to another window, is closed there, and is then reopened from another tab, it has its own colours again, unless that window got its colour from `BackgroundColours`. The other way round, found by reading the code: a session (`SessionCommands`) with colours on its command line doesn't get them if it is opened from a tab that has moved.
- Found by reading the code: colours other than text, background and cursor (e.g. the ANSI colours) don't change when a tab moves, unless a theme sets them. Setting them again would undo those that programs have set.
- Two windows that start at the same moment can get the same background colour from `BackgroundColours`.
- `OSC I` (icon) doesn't change the icon of a window with tabs.
- The list draws itself, and doesn't tell screen readers anything.
- The button on the taskbar shows the progress (OSC 9;4) of the current tab only.
- While the current tab hangs, no tab can be opened, because a tab opens the next one. A tab that hangs while options are changed in another tab keeps the old ones.
- `-w hide` opens a window without tabs.
- If the first tab crashes before the window is shown, the frame's process shows an error. If a later tab crashes before it joins, nothing appears, because it isn't a child process of the frame.
- Found by reading the code: only the first tab knows the shortcut (.lnk) that mintty was started from. So `LoginFromShortcut` and the shortcut's AppID have no effect in later tabs, nor in a new window that a tab was moved to, and Ctrl+N in later tabs starts mintty itself instead of the shortcut.
- Found by reading the code: the "Shortcut key" of a shortcut (`WM_SETHOTKEY`) can't minimize a window with tabs, because the frame doesn't handle it.
- A Ctrl+Alt+click in a terminal makes the window follow the pointer until the next click, if the frame's process only gets to it after the button was released (it waits up to 0.5 s for a tab that is slow). The frame could check the button, but only for this case, because `SC_MOVE` can also come from touch.
- A tab that hasn't joined the frame yet, up to about 80 ms after Ctrl+T, gets a window of its own if the frame's last tab ends meanwhile.
- After the frame's process has died, the tabs' new windows can lie exactly on top of each other.
- Output within 500 ms after a terminal got a new size, or after a program with focus events was told that its tab is hidden, doesn't count as new: the program usually only draws again what it shows. If that takes it longer, e.g. through a slow ssh connection, the tab turns red.

## Considered for later

- Program status, OSC 7501 (see `Terminal features that mintty lacks.md`): the list could then tell "waits for you" from "works". The user only wanted "new output of any sort" for now.
- What Rex, cmux, Warp, kitty (since 0.48), iTerm2 and Zellij have, and the user didn't choose for now: renaming tabs, a key for the next tab that needs attention, restoring tabs after a restart, groups, a second line with e.g. the git branch.
