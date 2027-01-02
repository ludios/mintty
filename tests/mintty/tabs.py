"""Tests of windows with a list of tabs (setting Tabs).

Each test opens a window of its own, and presses keys and uses the mouse
there. Every tab runs a shell, whose title is the number of the tab, in the
order in which they were opened, and the shell's current directory, such as
"2 /tmp". The title of the window is that of its current tab.

Sizes and positions are given for a resolution of 96 dpi; see winkeys.scaled.
"""

import copy
import os
import signal
import subprocess
import sys
import tempfile
import time

from escutil import AssertEQ, AssertTrue
from mintty import winkeys
from mintty.terminal import MINTTY
from mintty.winkeys import scaled

# By the resolution, because it depends on the font that Windows uses for menus.
# The VM has 168 dpi. None if it isn't known.
ROW_HEIGHT = {96: 17, 168: 34}.get(winkeys.DPI)
CASCADE = scaled(32)  # how far a tab's new window is from the previous one
LOWER = (700, 540)  # see Window

SCRIPT = """#!/bin/sh
echo >> "$TABS_DIR/count"
n=$(wc -l < "$TABS_DIR/count")
echo $$ > "$TABS_DIR/pid$n"
PATH="$TABS_DIR:$PATH"
PS1="\\[\\033]0;$n \\w\\007\\]$ " exec sh
"""


def wait_for(what, get, timeout=15):
    """Wait until something is as expected.

    what: the expected value.
    get: a function that returns the value now.
    timeout: for how many seconds to wait at most.

    Returns the last value, which differs from the expected one if it took
    too long.
    """
    deadline = time.monotonic() + timeout
    value = get()
    while value != what and time.monotonic() < deadline:
        time.sleep(0.02)
        value = get()
    return value


def wait_for_window(title, closing=None):
    """Return the visible top-level window with a title, once there is one, or None.

    closing: a window that doesn't count, because its process was just killed.
    """
    wait_for(True, lambda: winkeys.window_with_title(title, closing) is not None)
    return winkeys.window_with_title(title, closing)


def parent_process(pid):
    """Return the ID of the process that started another process."""
    with open("/proc/%d/ppid" % pid) as file:
        return int(file.read())


def edges(rect, move=0):
    """Return a RECT as a tuple, moved to the right and down by a number of pixels."""
    return tuple(edge + move for edge in (rect.left, rect.top, rect.right, rect.bottom))


def child_process(pid):
    """Return the ID of a process that another process has started, or None."""
    for name in os.listdir("/proc"):
        try:
            if name.isdigit() and parent_process(int(name)) == pid:
                return int(name)
        except OSError:
            pass  # it has ended meanwhile
    return None


def stop_process(pid):
    """Stop a process, so that it doesn't respond, and wait until it has stopped."""
    os.kill(pid, signal.SIGSTOP)

    def is_stopped():
        with open("/proc/%d/stat" % pid) as file:
            return file.read().split()[2] == "T"

    wait_for(True, is_stopped)


# A program that offers text in the clipboard, which others only get while this
# program handles messages.
CLIPBOARD_OWNER = """
import ctypes, time
user32 = ctypes.CDLL("user32.dll")
handle = ctypes.c_void_p
user32.CreateWindowExW.restype = handle
user32.CreateWindowExW.argtypes = [ctypes.c_uint, ctypes.c_wchar_p, ctypes.c_wchar_p] + [ctypes.c_int] * 5 + [handle] * 4
user32.OpenClipboard.argtypes = [handle]
user32.SetClipboardData.argtypes = [ctypes.c_uint, handle]
user32.PeekMessageW.argtypes = [handle, handle] + [ctypes.c_uint] * 3
window = user32.CreateWindowExW(0, "STATIC", None, 0, 0, 0, 0, 0, None, None, None, None)
user32.OpenClipboard(window)
user32.EmptyClipboard()
user32.SetClipboardData(13, None)  # CF_UNICODETEXT, on request
user32.CloseClipboard()
print("ready", flush=True)
for _ in range(3000):
    user32.PeekMessageW(ctypes.create_string_buffer(64), None, 0, 0, 1)
    time.sleep(0.02)
"""


class Window(object):
    """A mintty window with a list of tabs, for a with statement.

    config: the text of its config file; Tabs=yes is added.
    tabs: how many tabs to open, at least one.
    options: more command-line options.
    from_shortcut: whether to start mintty from a Windows shortcut (.lnk).
    position: where to open the window on the screen, as (x, y); at LOWER, it doesn't
      cover a window at the default position.
    """

    def __init__(self, tabs=1, config="", options=(), from_shortcut=False, position=(700, 50)):
        self.tabs = tabs
        self.config = config
        self.options = options
        self.from_shortcut = from_shortcut
        self.position = position

    def __enter__(self):
        if not ROW_HEIGHT:
            raise RuntimeError("the height of a tab's row isn't known for %d dpi" % winkeys.DPI)
        self.directory = tempfile.TemporaryDirectory()
        self.config_path = os.path.join(self.directory.name, "config")
        with open(self.config_path, "w") as file:
            file.write(self.config + "\nTabs=yes\n")
        script = os.path.join(self.directory.name, "tab")
        with open(script, "w") as file:
            file.write(SCRIPT)
        x, y = map(scaled, self.position)
        command = [MINTTY, "--config", self.config_path, "--position", "%d,%d" % (x, y),
                   *self.options, "--exec", "sh", script]
        if self.from_shortcut:
            shortcut = self.path("mintty.lnk")
            subprocess.run(["mkshortcut", "--name", shortcut, "--workingdir", "/tmp",
                            "--arguments", subprocess.list2cmdline(command[1:]), MINTTY],
                           check=True)
            command = ["cygstart", "--wait", shortcut]
        before = winkeys.foreground_window()
        self.process = subprocess.Popen(
            command, env=dict(os.environ, TABS_DIR=self.directory.name), cwd="/tmp")
        try:
            wait_for(True, lambda: winkeys.foreground_window() != before)
            self.expect("1 /tmp")
            self.handle = winkeys.foreground_window()
            for number in range(2, self.tabs + 1):
                self.press("ctrl+t")
                self.expect("%d /tmp" % number)
        except Exception:
            self.__exit__()
            raise
        return self

    def __exit__(self, *_):
        for number in range(1, 100):
            try:
                os.kill(self.mintty_pid(number), signal.SIGCONT)
                os.kill(self.pid(number), 9)
            except (FileNotFoundError, ValueError, ProcessLookupError):
                pass  # there is no such tab, or it has ended, or not started yet
        try:
            self.process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.process.kill()
        self.directory.cleanup()

    def path(self, name):
        """Return the path of a file in this window's directory."""
        return os.path.join(self.directory.name, name)

    def add_command(self, name, script):
        """Add a command that can be typed in the tabs, because winkeys can't type all characters."""
        with open(self.path(name), "w") as file:
            file.write("#!/bin/sh\n" + script)
        os.chmod(self.path(name), 0o755)

    def pid(self, number):
        """Return the process ID of the shell in a tab."""
        with open(self.path("pid%d" % number)) as file:
            return int(file.read())

    def mintty_pid(self, number):
        """Return the process ID of the mintty that a tab belongs to."""
        return parent_process(self.pid(number))

    def frame_pid(self):
        """Return the process ID of the mintty that owns the window."""
        for name in os.listdir("/proc"):
            try:
                with open("/proc/%s/winpid" % name) as file:
                    if int(file.read()) == winkeys.process_id(self.handle):
                        return int(name)
            except OSError:
                pass  # it isn't a process, or has ended meanwhile
        raise ProcessLookupError

    def expect(self, title):
        """Wait until the foreground window has a title. Fails if it takes too long."""
        AssertEQ(wait_for(title, winkeys.foreground_window_title), title)

    def press(self, combination):
        """Press a key combination in this window. Raises RuntimeError if another one has the focus."""
        if hasattr(self, "handle") and winkeys.foreground_window() != self.handle:
            raise RuntimeError("the foreground window is %r, so no key was pressed"
                               % winkeys.foreground_window_title())
        winkeys.press(combination)

    def order(self):
        """Return the numbers of the tabs, in the order of the list, beginning with the current one."""
        numbers = []
        start = winkeys.window_title(self.handle)
        title = start
        while len(numbers) < 100:
            numbers.append(int(title.split()[0]))
            self.press("ctrl+pagedown")
            # With only one tab, the title doesn't change.
            wait_for(True, lambda: winkeys.window_title(self.handle) != title, 1)
            title = winkeys.window_title(self.handle)
            if title == start:
                break
        return numbers

    def list_rect(self):
        """Return where the list is on the screen."""
        return winkeys.window_rect(winkeys.child_window(self.handle, "mintty-tabs"))

    def row_rect(self, row):
        """Return where a row of the list is on the screen."""
        rect = self.list_rect()
        rect.top += row * ROW_HEIGHT
        rect.bottom = rect.top + ROW_HEIGHT
        return rect

    def terminal_rect(self):
        """Return where the current tab's terminal is on the screen.

        In a window without a list, this is the whole window.
        """
        terminal = winkeys.child_window(self.handle, "mintty")  # the topmost one
        return winkeys.window_rect(terminal or self.handle)

    def terminal_colours(self):
        """Return the set of the colours in the current tab's terminal."""
        return winkeys.colours(self.terminal_rect())

    def open_options(self):
        """Open the Options dialog, with keys."""
        self.press("alt+space")
        time.sleep(0.3)
        winkeys.press("o")
        self.expect("Options")

    def apply_high_transparency(self):
        """Change an option in the Options dialog, without saving it."""
        self.open_options()
        time.sleep(0.3)  # a click while the dialog appears doesn't activate any window
        winkeys.press("alt+h")
        apply = winkeys.window_rect(winkeys.button(winkeys.foreground_window(), "Apply"))
        winkeys.click(apply.left + scaled(10), apply.top + scaled(10))
        time.sleep(0.3)
        winkeys.press("escape")
        # Until then, the dialog can still take the focus away from another window.
        AssertEQ(wait_for(self.handle, winkeys.foreground_window), self.handle)

    def read_config(self):
        """Return the text of the config file."""
        with open(self.config_path) as file:
            return file.read()

    def click_row(self, row, button="left"):
        """Click on a row of the list. See winkeys.click for the button."""
        rect = self.row_rect(row)
        winkeys.click(rect.left + scaled(50), rect.top + ROW_HEIGHT // 2, button)

    def move_to_new_window(self, row, title):
        """Move a tab to a new window with its menu.

        row: the tab's row.
        title: the title that the new window will have.

        Returns another Window for it. This one still closes all tabs at the end.
        """
        self.click_row(row, "right")
        time.sleep(0.3)
        winkeys.press("w")
        AssertEQ(wait_for(True, lambda: winkeys.foreground_window() != self.handle), True)
        self.expect(title)
        return self.with_handle(winkeys.foreground_window())

    def with_handle(self, handle):
        """Return another Window for a window that has tabs of this one."""
        new = copy.copy(self)
        new.handle = handle
        return new

    def become_tabless(self, titles):
        """Give each tab a window without a list, with the menu of the list.

        titles: the titles of the tabs, from the top, but that of the current
          one last.

        Returns another Window for each title. This one still closes all tabs at the end.
        """
        self.click_row(0, "right")
        time.sleep(0.3)
        winkeys.press("l")
        AssertEQ(wait_for(0, lambda: winkeys.user32.IsWindow(self.handle)), 0)
        self.expect(titles[-1])
        return [self.with_handle(wait_for_window(title)) for title in titles]

    def become_tabbed(self, title):
        """Give this window, which has no list, one with its menu. Returns another Window for it."""
        self.press("alt+space")
        time.sleep(0.3)
        winkeys.press("b")
        AssertEQ(wait_for(True, lambda: winkeys.foreground_window() != self.handle), True)
        self.expect(title)
        return self.with_handle(winkeys.foreground_window())

    def watch_size(self):
        """Let the current tab note each new size of the terminal from now on.

        Returns a function that returns what was noted.
        """
        sizes = self.path("sizes")
        self.add_command("watch", "trap 'stty size >> %s' WINCH\n: > %s\n"
                         "while kill -0 $PPID; do sleep 0.05; done" % (sizes, sizes))
        winkeys.type_line("watch")
        AssertEQ(wait_for(True, lambda: os.path.exists(sizes)), True)

        def noted():
            time.sleep(0.5)
            with open(sizes) as file:
                return file.read()

        return noted

    def background_colours(self, seconds=1.5):
        """Watch the terminal's background, and return the colours that it has, one after the other."""
        rect = self.terminal_rect()
        rect.left, rect.top = rect.right - scaled(60), rect.bottom - scaled(30)
        rect.right, rect.bottom = rect.left + 1, rect.top + 1
        found = []
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            colour, = winkeys.colours(rect)
            if found[-1:] != [colour]:
                found.append(colour)
            time.sleep(0.005)
        return found

    def drag_row(self, row, target, target_row, before_release=lambda: None):
        """Drag a tab to the list of a window.

        row: the tab's row in this window.
        target: the other Window, or this one.
        target_row: the tab goes above this row there.
        before_release: see winkeys.drag.
        """
        start, end = self.row_rect(row), target.row_rect(target_row)
        winkeys.drag((start.left + scaled(50), start.top + scaled(10)),
                     (end.left + scaled(60), end.top + scaled(3)),
                     before_release=before_release)

    def activate(self, title):
        """Make this the foreground window, whose title is expected to be the given one."""
        winkeys.activate(self.handle)
        self.expect(title)

    def is_unread(self, row):
        """Return whether the title in a row is red, because there is new output."""
        return any(r - max(g, b) > 100 for r, g, b in winkeys.colours(self.row_rect(row)))


class TabTests(object):
    needs_keyboard = True

    def test_NewTab_StartsInSameDirectory(self):
        with Window() as window:
            winkeys.type_line("cd /usr")
            window.expect("1 /usr")
            window.press("ctrl+t")
            window.expect("2 /usr")
            AssertEQ(winkeys.foreground_window(), window.handle)

    def test_StartFromShortcut(self):
        """A window opens each time that mintty is started from a shortcut.

        A bug that prevented this showed itself only about every second time.
        """
        for _ in range(8):
            with Window(from_shortcut=True):
                pass

    def test_NewTab_OpensBelowCurrent(self):
        with Window(2) as window:
            window.press("ctrl+pageup")
            window.expect("1 /tmp")
            window.press("ctrl+t")
            window.expect("3 /tmp")
            AssertEQ(window.order(), [3, 2, 1])

    def test_NextAndPrevious_WrapAround(self):
        with Window(3) as window:
            for key, title in [("ctrl+pagedown", "1 /tmp"), ("ctrl+pagedown", "2 /tmp"),
                               ("ctrl+pageup", "1 /tmp"), ("ctrl+pageup", "3 /tmp")]:
                window.press(key)
                window.expect(title)
            AssertEQ(window.order(), [3, 1, 2])

    def test_Move(self):
        with Window(4) as window:
            window.press("ctrl+shift+pageup")
            AssertEQ(window.order(), [4, 3, 1, 2])
            window.press("ctrl+shift+home")
            AssertEQ(window.order(), [4, 1, 2, 3])
            window.press("ctrl+shift+pageup")  # it is at the top already
            AssertEQ(window.order(), [4, 1, 2, 3])
            window.press("ctrl+shift+pagedown")
            AssertEQ(window.order(), [4, 2, 3, 1])
            window.press("ctrl+shift+end")
            AssertEQ(window.order(), [4, 1, 2, 3])
            window.press("ctrl+shift+pagedown")  # it is at the bottom already
            AssertEQ(window.order(), [4, 1, 2, 3])

    def test_Recent(self):
        """Ctrl+Tab goes to the tab used before; the switch happens when Ctrl is released."""
        with Window(4) as window:
            window.press("ctrl+pageup")
            window.expect("3 /tmp")
            window.press("ctrl+tab")
            window.expect("4 /tmp")
            window.press("ctrl+tab")
            window.expect("3 /tmp")

            winkeys.send([winkeys.key_event("ctrl", False)])
            window.press("tab")
            window.press("tab")
            time.sleep(0.2)
            AssertEQ(winkeys.foreground_window_title(), "3 /tmp")
            winkeys.send([winkeys.key_event("ctrl", True)])
            window.expect("2 /tmp")
            window.press("ctrl+shift+tab")  # the one that wasn't used for longest
            window.expect("1 /tmp")

    def test_Close_ShowsNext(self):
        with Window(4) as window:
            window.press("ctrl+tab")
            window.expect("3 /tmp")
            window.press("ctrl+pageup")
            window.expect("2 /tmp")
            window.press("ctrl+shift+w")
            window.expect("3 /tmp")
            window.press("ctrl+pagedown")
            window.expect("4 /tmp")
            window.press("ctrl+shift+w")  # there is none below it
            window.expect("3 /tmp")
            AssertEQ(window.order(), [3, 1])

    def test_Close_LastTabEndsProcess(self):
        with Window() as window:
            window.press("ctrl+shift+w")
            AssertEQ(window.process.wait(timeout=5), 0)

    def test_Close_LetsProgramFinish(self):
        """The Shift key in Ctrl+Shift+W doesn't kill the program, as it does with the close button."""
        with Window(2, "ConfirmExit=no") as window:
            started, finished = map(window.path, ("started", "finished"))
            window.add_command("run", "trap 'touch %s; exit' HUP\ntouch %s\n"
                               "while true; do sleep 0.1; done\n" % (finished, started))
            winkeys.type_line("exec run")
            AssertEQ(wait_for(True, lambda: os.path.exists(started)), True)
            keys = ("ctrl", "shift", "w")
            try:
                winkeys.send([winkeys.key_event(key, False) for key in keys])
                window.expect("1 /tmp")
            finally:
                winkeys.send([winkeys.key_event(key, True) for key in keys])
            AssertEQ(os.path.exists(finished), True)

    def test_Reopen(self):
        """Ctrl+Shift+T opens the closed tabs again, where they were."""
        with Window(3) as window:
            window.press("ctrl+pageup")
            window.expect("2 /tmp")
            winkeys.type_line("cd /usr")
            window.expect("2 /usr")
            window.press("ctrl+shift+w")
            window.expect("3 /tmp")
            window.press("ctrl+shift+w")
            window.expect("1 /tmp")
            window.press("ctrl+shift+t")
            window.expect("4 /tmp")
            window.press("ctrl+shift+t")
            window.expect("5 /usr")
            AssertEQ(window.order(), [5, 4, 1])
            window.press("ctrl+shift+t")  # there is nothing left to open again
            time.sleep(0.5)
            AssertEQ(winkeys.foreground_window_title(), "5 /usr")

    def test_NewTab_IgnoresDirectoryOption(self):
        """A new tab opens in the current directory, not in that of the command line."""
        with Window(1, options=("--dir", "/tmp")) as window:
            winkeys.type_line("cd /usr")
            window.expect("1 /usr")
            window.press("ctrl+t")
            window.expect("2 /usr")

    def test_Reopen_AfterProgramEndedAtOnce(self):
        """A tab can also be opened again if the user hasn't typed anything there."""
        with Window(2) as window:
            os.kill(window.pid(2), 9)
            window.expect("1 /tmp")
            window.press("ctrl+shift+t")
            window.expect("3 /tmp")

    def test_Reopen_AfterShellExited(self):
        with Window(2) as window:
            winkeys.type_line("cd /usr")
            window.expect("2 /usr")
            winkeys.type_line("exit")
            window.expect("1 /tmp")
            window.press("ctrl+shift+t")
            window.expect("3 /usr")

    def test_NewWindow(self):
        """Ctrl+N opens another window, which has its own tabs."""
        with Window(2) as window:
            window.press("ctrl+n")
            window.expect("3 /tmp")
            AssertTrue(winkeys.foreground_window() != window.handle)
            winkeys.press("ctrl+shift+w")
            window.expect("2 /tmp")
            AssertEQ(window.order(), [2, 1])

    def test_CtrlW_GoesToShell(self):
        """Ctrl+W deletes a word in the shell, instead of closing the tab or the window."""
        for config in ("", "CtrlShiftShortcuts=yes\nCtrlExchangeShift=yes"):
            with Window(2, config) as window:
                window.press("a")
                window.press("ctrl+w")
                winkeys.type_line("cd /usr")
                window.expect("2 /usr")
                AssertEQ(window.order(), [2, 1])

    def test_TabKeys(self):
        """TabKeys gives a key another function, or lets the program have it."""
        with Window(2, "TabKeys=CS+W:;C+B:tab-next;CS+B:close-tab") as window:
            winkeys.type_line("cat")
            window.press("ctrl+shift+w")
            window.press("ctrl+c")
            window.press("ctrl+b")
            window.expect("1 /tmp")
            window.press("ctrl+shift+b")
            window.expect("2 /tmp")

    def test_NewOutput(self):
        with Window(2) as window:
            window.press("ctrl+pageup")
            window.expect("1 /tmp")
            AssertEQ(window.is_unread(1), False)
            with open(os.path.join("/proc/%d/fd/1" % window.pid(2)), "w") as terminal:
                terminal.write("x")
            AssertEQ(wait_for(True, lambda: window.is_unread(1)), True)
            AssertEQ(window.is_unread(0), False)
            window.press("ctrl+pagedown")
            window.expect("2 /tmp")
            AssertEQ(wait_for(False, lambda: window.is_unread(1)), False)

    def test_HiddenTab_CannotChangeWindow(self):
        """A program can't minimize or resize the window while its tab is hidden."""
        with Window(2) as window:
            before = winkeys.window_rect(window.handle)
            window.add_command("change", "sleep 1; printf '\\033[8;10;30t\\033[2t'")
            winkeys.type_line("change")
            window.press("ctrl+pageup")
            window.expect("1 /tmp")
            AssertEQ(wait_for(True, lambda: window.is_unread(1)), True)
            time.sleep(0.2)
            after = winkeys.window_rect(window.handle)
            AssertEQ([after.left, after.top, after.right, after.bottom],
                     [before.left, before.top, before.right, before.bottom])

    def test_MinimizedWindow(self):
        """A minimized window doesn't use the CPU, and its scrollbar is right when it is shown again."""
        with Window() as window:
            terminal = winkeys.child_window(window.handle, "mintty")
            started, minimized, filled = map(window.path, ("started", "minimized", "filled"))
            window.add_command("fill", "touch %s\nuntil test -e %s; do sleep 0.1; done\n"
                               "seq 200; touch %s" % (started, minimized, filled))
            winkeys.type_line("fill")
            AssertEQ(wait_for(True, lambda: os.path.exists(started)), True)
            winkeys.user32.ShowWindow(window.handle, winkeys.SW_MINIMIZE)
            AssertEQ(winkeys.user32.IsIconic(window.handle), 1)
            open(minimized, "w").close()
            AssertEQ(wait_for(True, lambda: os.path.exists(filled)), True)
            time.sleep(1)
            before = winkeys.cycles_used(terminal)
            time.sleep(2)
            # With a timer that wakes it up 60 times per second, it would be over 60 million.
            AssertTrue(winkeys.cycles_used(terminal) - before < 10e6)
            # Without the focus, which would also update the scrollbar.
            winkeys.user32.ShowWindow(window.handle, winkeys.SW_SHOWNOACTIVATE)
            AssertEQ(wait_for(True, lambda: winkeys.scroll_position(terminal) > 100, 3), True)
            winkeys.activate(window.handle)

    def test_InputMethods(self):
        """Each tab has Windows' window for input methods. Without that, they don't work.

        Its owner is in the tab's process, or else the frame would wait for a tab that hangs.
        """
        with Window(2) as window:
            for title in ("1 /tmp", "2 /tmp"):
                window.press("ctrl+pageup")
                window.expect(title)
                time.sleep(0.2)  # until the terminal has the focus
                terminal = winkeys.child_window(window.handle, "mintty")
                ime_window = winkeys.imm32.ImmGetDefaultIMEWnd(terminal)
                AssertTrue(ime_window is not None)
                owner = winkeys.user32.GetWindow(ime_window, winkeys.GW_OWNER)
                AssertEQ(winkeys.process_id(owner), winkeys.process_id(terminal))

    def test_Dialog_GivesFocusBack(self):
        """The terminal has the keyboard again after a tab has closed a dialog."""
        with Window(2) as window:
            window.open_options()
            winkeys.press("escape")
            window.expect("2 /tmp")
            time.sleep(0.2)
            winkeys.type_line("cd /usr")
            window.expect("2 /usr")

    def test_SystemMenu_EscKeepsNextKey(self):
        """The first key after closing the system menu with Esc has its effect."""
        with Window() as window:
            window.press("alt+space")
            time.sleep(0.3)
            winkeys.press("escape")
            time.sleep(0.1)
            window.press("ctrl+t")
            window.expect("2 /tmp")

    def test_CrashedTab(self):
        """If the mintty of the current tab dies, the next tab is shown."""
        with Window(3) as window:
            window.press("ctrl+pageup")
            window.expect("2 /tmp")
            os.kill(window.mintty_pid(2), 9)
            window.expect("3 /tmp")
            AssertEQ(window.order(), [3, 1])

    def test_CrashedTab_BeforeWindowIsShown(self):
        """If the first tab crashes before the window appears, mintty tells that on stderr."""
        process = subprocess.Popen([MINTTY, "--option", "Tabs=yes", "--exec", "sleep", "5"],
                                   stderr=subprocess.PIPE, text=True)
        try:
            tab = None
            deadline = time.monotonic() + 5
            while tab is None and time.monotonic() < deadline:
                tab = child_process(process.pid)
            AssertTrue(tab is not None)
            os.kill(tab, signal.SIGSEGV)  # opening the window takes about 0.1 s more
            _, errors = process.communicate(timeout=5)
        finally:
            process.kill()
        AssertEQ(errors, "Mintty ended before it could show its window: Segmentation fault\n")
        AssertEQ(process.returncode, 1)

    def test_HungTab(self):
        """While the mintty of a tab doesn't respond, the rest of the window does."""
        with Window(2) as window:
            winkeys.move_pointer(10, 10)  # because the mouse would wake up the window
            stop_process(window.mintty_pid(2))

            # This only works once the window has noticed that the tab doesn't
            # respond, about 6 seconds later.
            window.press("ctrl+pageup")
            window.expect("1 /tmp")
            winkeys.type_line("cd /usr")
            window.expect("1 /usr")

            window.click_row(1)
            window.expect("2 /tmp")
            window.press("ctrl+shift+w")
            window.expect("mintty")  # asks whether to end the process
            time.sleep(0.3)
            winkeys.press("left")
            winkeys.press("enter")
            window.expect("1 /usr")
            AssertEQ(window.order(), [1])

    def check_clicks_while_hung(self, window):
        """Click on both of two tabs while the second one hangs."""
        for row, title in ((0, "1 /tmp"), (1, "2 /tmp"), (0, "1 /tmp")):
            window.click_row(row)
            window.expect(title)
            time.sleep(1.5)  # longer than the interval of the frame's TIMER_WATCH
        winkeys.type_line("cd /usr")
        window.expect("1 /usr")

    def test_HungTab_Mouse(self):
        with Window(2) as window:
            stop_process(window.mintty_pid(2))
            self.check_clicks_while_hung(window)

    def test_HungTab_SearchBar(self):
        """The window can still open a dialog if a tab hangs while its search bar has the keyboard."""
        with Window(2) as window:
            window.press("alt+f3")
            time.sleep(0.5)
            stop_process(window.mintty_pid(2))
            winkeys.post(window.handle, winkeys.WM_CLOSE)
            window.expect("mintty")  # asks whether to close both tabs
            time.sleep(0.3)
            winkeys.press("escape")
            window.expect("2 /tmp")
            self.check_clicks_while_hung(window)

    def test_SearchBar_KeepsFocus(self):
        """The search bar has the keyboard, also when another tab hangs or goes on meanwhile."""
        with Window(2) as window:
            other = winkeys.child_window(window.handle, "mintty")
            window.press("ctrl+pageup")
            window.expect("1 /tmp")
            window.press("alt+f3")
            time.sleep(0.5)

            def check():
                # If only the first key went to the search bar, the first line would fail.
                for _ in range(2):
                    winkeys.type_line("cd /usr")
                time.sleep(0.5)
                window.expect("1 /tmp")

            check()
            stop_process(window.mintty_pid(2))
            winkeys.post(other, winkeys.WM_NULL)  # Windows only notices that it hangs if it has a message
            AssertTrue(wait_for(True, lambda: winkeys.is_hung(other)))
            time.sleep(1.5)  # longer than the interval of the frame's TIMER_WATCH
            check()
            os.kill(window.mintty_pid(2), signal.SIGCONT)
            time.sleep(0.5)
            check()

    def test_HungTab_WaitsForClipboard(self):
        """Other tabs can be used while a tab waits for the program that it pastes from."""
        owner = subprocess.Popen([sys.executable, "-c", CLIPBOARD_OWNER], stdout=subprocess.PIPE)
        try:
            AssertEQ(owner.stdout.readline(), b"ready\n")
            stop_process(owner.pid)
            with Window(2) as window:
                window.press("shift+insert")
                time.sleep(7)  # until Windows considers the tab hung, and the window has noticed that
                window.click_row(0)
                window.expect("1 /tmp")
                owner.kill()
                owner.send_signal(signal.SIGCONT)  # a stopped process doesn't end otherwise
                window.click_row(1)
                window.expect("2 /tmp")
                time.sleep(0.5)  # until the tab goes on
                winkeys.type_line("cd /usr")
                window.expect("2 /usr")
        finally:
            owner.kill()
            owner.send_signal(signal.SIGCONT)
            owner.wait()

    def test_HungTab_GoesOn(self):
        """A tab that didn't respond for a while can be used again."""
        with Window(2) as window:
            stop_process(window.mintty_pid(2))
            window.press("ctrl+pageup")
            window.expect("1 /tmp")
            os.kill(window.mintty_pid(2), signal.SIGCONT)
            window.press("ctrl+pagedown")
            window.expect("2 /tmp")
            winkeys.type_line("cd /usr")
            window.expect("2 /usr")

    def test_CrashedFrame_OutputGoesOn(self):
        """After that, a tab also shows new output if the user doesn't do anything."""
        with Window(2) as window:
            window.add_command("later", "sleep 4; printf '\\033]0;late\\007'; sleep 10")
            winkeys.type_line("later")
            time.sleep(0.5)
            os.kill(window.frame_pid(), 9)
            AssertTrue(wait_for_window("late") is not None)

    def test_CrashedFrame(self):
        """If the process that owns the window dies, each tab gets a window of its own."""
        with Window(2) as window:
            os.kill(window.frame_pid(), 9)
            handles = {number: wait_for_window("%d /tmp" % number, window.handle)
                       for number in (1, 2)}
            AssertTrue(None not in handles.values())
            for number, handle in handles.items():
                winkeys.activate(handle)
                window.expect("%d /tmp" % number)
                winkeys.type_line("cd /usr")
                window.expect("%d /usr" % number)

    def test_Mouse_Select(self):
        with Window(3) as window:
            window.click_row(1)
            window.expect("2 /tmp")
            winkeys.type_line("cd /usr")  # the terminal has the keyboard
            window.expect("2 /usr")

    def test_Mouse_ClickRemovesSelection(self):
        """In a terminal, each click has its effect, not only every second one."""
        blue = (0, 0, 250)
        with Window(1, "HighlightBackgroundColour=0,0,250") as window:
            rect = window.terminal_rect()
            winkeys.double_click(rect.left + 5, rect.top + 10)  # on the prompt
            AssertEQ(wait_for(True, lambda: blue in window.terminal_colours()), True)
            time.sleep(1)  # so that the next click isn't the third of a series
            winkeys.click(rect.right - scaled(60), rect.bottom - scaled(30))
            AssertEQ(wait_for(False, lambda: blue in window.terminal_colours()), False)

    def test_Mouse_CtrlAltDragMovesWindow(self):
        with Window() as window:
            before, terminal = winkeys.window_rect(window.handle), window.terminal_rect()
            start = (terminal.left + 100, terminal.top + 100)
            winkeys.drag(start, (start[0] + 40, start[1] + 30), ("ctrl", "alt"))
            wait_for(before.left + 40, lambda: winkeys.window_rect(window.handle).left, 3)
            after, terminal_after = winkeys.window_rect(window.handle), window.terminal_rect()
            AssertEQ((after.left - before.left, after.top - before.top), (40, 30))
            AssertEQ((terminal_after.left - terminal.left, terminal_after.top - terminal.top),
                     (40, 30))

    def test_Mouse_ScrollbarScrolls(self):
        """A click on the scrollbar of the terminal scrolls, and doesn't move the window."""
        with Window() as window:
            window.add_command("fill", "seq 200")
            winkeys.type_line("fill")
            terminal = winkeys.child_window(window.handle, "mintty")
            AssertEQ(wait_for(True, lambda: winkeys.scroll_position(terminal) > 100), True)
            before, end = winkeys.window_rect(window.handle), winkeys.scroll_position(terminal)
            rect = window.terminal_rect()
            winkeys.click(rect.right - scaled(8), rect.top + scaled(8))  # the arrow at the top
            AssertEQ(wait_for(end - 1, lambda: winkeys.scroll_position(terminal)), end - 1)
            AssertEQ(winkeys.window_rect(window.handle).left, before.left)

    def test_Mouse_MiddleClickCloses(self):
        with Window(3) as window:
            window.click_row(0, "middle")
            AssertEQ(wait_for(True, lambda: window.order() == [3, 2]), True)

    def test_Mouse_DragMoves(self):
        with Window(4) as window:
            first, last = window.row_rect(0), window.row_rect(2)
            winkeys.drag((first.left + scaled(50), first.top + scaled(10)),
                         (last.left + scaled(50), last.bottom - scaled(3)))
            window.expect("1 /tmp")
            AssertEQ(window.order(), [1, 4, 2, 3])

    def test_MoveToOtherWindow(self):
        """A tab that is dragged to another window goes on there, and looks like the others there."""
        first, second = (10, 60, 10), (60, 10, 10)
        colours = "BackgroundColours=10,60,10;60,10,10"
        with Window(3, colours) as window, Window(1, colours, position=LOWER) as other:
            window.drag_row(1, other, 0)
            other.expect("2 /tmp")
            AssertEQ(winkeys.foreground_window(), other.handle)
            AssertEQ(wait_for(True, lambda: second in other.terminal_colours()), True)
            AssertEQ(first in other.terminal_colours(), False)
            winkeys.type_line("cd /usr")
            other.expect("2 /usr")
            other.press("ctrl+t")  # which has the same colour
            other.expect("4 /usr")
            AssertEQ(wait_for(True, lambda: second in other.terminal_colours()), True)
            other.press("ctrl+shift+w")
            other.expect("1 /tmp")
            AssertEQ(other.order(), [1, 2])

            AssertEQ(winkeys.window_title(window.handle), "3 /tmp")
            window.activate("3 /tmp")
            AssertEQ(window.order(), [3, 1])
            window.press("ctrl+shift+t")  # the tab wasn't closed, so nothing can be reopened
            time.sleep(0.5)
            AssertEQ(winkeys.foreground_window_title(), "3 /tmp")

            # It can also go back.
            other.activate("1 /tmp")
            other.drag_row(0, window, 2)
            window.expect("2 /usr")
            AssertEQ(wait_for(True, lambda: first in window.terminal_colours()), True)
            AssertEQ(window.order(), [2, 1, 3])

    def test_MoveToOtherWindow_Fades(self):
        """The background changes gradually, and stays colourful meanwhile."""
        first, second = (10, 60, 10), (60, 10, 10)
        colours = "BackgroundColours=10,60,10;60,10,10"
        with Window(2, colours) as window, Window(1, colours, position=LOWER) as other:
            window.activate("2 /tmp")
            window.drag_row(1, other, 1)
            found = other.background_colours()
            AssertEQ(found[-1], second)
            other.expect("2 /tmp")
            AssertTrue(len(found) > 8)
            # Halfway between these colours, a mix of red, green and blue has 25.
            AssertTrue(all(max(colour) - min(colour) > 40 for colour in found))
            # The other window isn't affected.
            window.activate("1 /tmp")
            AssertEQ(window.background_colours(0.1), [first])

    def test_MoveToNewWindow(self):
        """The menu of a tab can move it to a new window, with another colour and the same size."""
        first, second = (10, 60, 10), (60, 10, 10)
        with Window(3, "BackgroundColours=10,60,10;60,10,10") as window:
            new = window.move_to_new_window(1, "2 /tmp")
            AssertEQ(new.background_colours()[-1], second)
            old_rect, rect = winkeys.window_rect(window.handle), winkeys.window_rect(new.handle)
            AssertEQ((rect.left - old_rect.left, rect.top - old_rect.top), (CASCADE, CASCADE))
            AssertEQ((rect.right - old_rect.right, rect.bottom - old_rect.bottom), (CASCADE, CASCADE))
            winkeys.type_line("cd /usr")
            new.expect("2 /usr")
            new.press("ctrl+t")
            new.expect("4 /usr")
            AssertEQ(new.background_colours(0.1), [second])
            AssertEQ(new.order(), [4, 2])

            window.activate("3 /tmp")
            AssertEQ(window.background_colours(0.1), [first])
            AssertEQ(window.order(), [3, 1])
            new.activate("4 /usr")
            new.press("ctrl+shift+w")
            new.expect("2 /usr")
            new.press("ctrl+shift+w")
            AssertEQ(wait_for(None, lambda: winkeys.window_with_title("2 /usr")), None)
            window.activate("3 /tmp")

    def test_MoveToNewWindow_KeepsOptions(self):
        """The new window begins with what the user has changed in the old one."""
        with Window(2) as window:
            window.apply_high_transparency()
            new = window.move_to_new_window(0, "1 /tmp")
            changed = 255 - 48
            AssertEQ(wait_for(changed, lambda: winkeys.opacity(new.handle)), changed)
            new.press("ctrl+t")
            new.expect("3 /tmp")
            AssertEQ(winkeys.opacity(new.handle), changed)

    def test_MoveToNewWindow_Cascade(self):
        """Several new windows don't lie exactly on top of each other."""
        with Window(3) as window:
            start = winkeys.window_rect(window.handle)
            for number in (1, 2):
                window.activate("3 /tmp")
                new = window.move_to_new_window(0, "%d /tmp" % number)
                rect = winkeys.window_rect(new.handle)
                distance = number * CASCADE
                AssertEQ((rect.left - start.left, rect.top - start.top), (distance, distance))

    def test_MoveToNewWindow_AtScreenCorner(self):
        """There, the new windows go up and to the left, instead of all to the same place."""
        corner = ("--position", "right", "--position", "bottom")
        with Window(4, position=(0, 0), options=corner) as window:
            rects = [winkeys.window_rect(window.handle)]
            for number in (1, 2, 3):
                window.activate("4 /tmp")
                new = window.move_to_new_window(0, "%d /tmp" % number)
                rects.append(winkeys.window_rect(new.handle))
            for previous, rect in zip(rects, rects[1:]):
                AssertEQ((rect.left - previous.left, rect.top - previous.top), (-CASCADE, -CASCADE))

    def test_MoveToNewWindow_Maximized(self):
        """The new window is maximized, too, and the terminal always keeps its size."""
        with Window(2) as window:
            normal = winkeys.window_rect(window.handle)
            winkeys.user32.ShowWindow(window.handle, winkeys.SW_MAXIMIZE)
            time.sleep(0.5)
            maximized = winkeys.window_rect(window.handle)
            sizes = window.watch_size()
            new = window.move_to_new_window(1, "2 /tmp")
            AssertEQ(sizes(), "")
            AssertEQ(bool(winkeys.user32.IsZoomed(new.handle)), True)
            rect = winkeys.window_rect(new.handle)
            AssertEQ((rect.right, rect.bottom), (maximized.right, maximized.bottom))
            winkeys.user32.ShowWindow(new.handle, winkeys.SW_RESTORE)
            time.sleep(0.5)
            rect = winkeys.window_rect(new.handle)
            AssertEQ((rect.left - normal.left, rect.top - normal.top), (CASCADE, CASCADE))
            AssertEQ((rect.right - normal.right, rect.bottom - normal.bottom), (CASCADE, CASCADE))

    def test_MoveToNewWindow_OnlyTab(self):
        """That would only replace the window, so it does nothing."""
        with Window(1, "TabKeys=C+M:tab-move-window") as window:
            window.press("ctrl+m")
            time.sleep(1)
            AssertEQ(winkeys.foreground_window(), window.handle)
            AssertEQ(window.order(), [1])
            window.press("ctrl+t")
            window.expect("2 /tmp")
            window.press("ctrl+m")
            wait_for(True, lambda: winkeys.foreground_window() != window.handle)
            window.expect("2 /tmp")
            AssertTrue(winkeys.foreground_window() != window.handle)
            AssertEQ(winkeys.window_title(window.handle), "1 /tmp")

    def test_BecomeTabless(self):
        """Each tab gets a window without a list, with another colour, beside the previous one."""
        colours = [(10, 60, 10), (60, 10, 10), (10, 10, 60)]
        with Window(3, "BackgroundColours=10,60,10;60,10,10;10,10,60") as window:
            window.press("ctrl+pageup")
            window.expect("2 /tmp")
            expected = winkeys.window_rect(window.handle)
            expected.left += window.terminal_rect().left - window.list_rect().left
            titles = ["1 /tmp", "3 /tmp", "2 /tmp"]
            windows = window.become_tabless(titles)
            AssertEQ(window.process.wait(timeout=5), 0)
            for number in (2, 0, 1):  # the current tab is the active window already
                new = windows[number]
                if number < 2:
                    new.activate(titles[number])
                winkeys.type_line("cd /bin")
                new.expect(titles[number].replace("tmp", "bin"))
                AssertEQ(new.background_colours()[-1], colours[number])
                AssertEQ(edges(winkeys.window_rect(new.handle)), edges(expected, number * CASCADE))
                AssertEQ(winkeys.child_window(new.handle, "mintty-tabs"), None)
            windows[0].activate("1 /bin")
            winkeys.type_line("exit")
            AssertEQ(wait_for(0, lambda: winkeys.user32.IsWindow(windows[0].handle)), 0)

    def test_BecomeTabless_Maximized(self):
        """The new windows are maximized, too, and don't lie on top of each other when restored."""
        with Window(2) as window:
            expected = winkeys.window_rect(window.handle)
            expected.left += window.terminal_rect().left - window.list_rect().left
            winkeys.user32.ShowWindow(window.handle, winkeys.SW_MAXIMIZE)
            time.sleep(0.5)
            maximized = winkeys.window_rect(window.handle)
            windows = window.become_tabless(["1 /tmp", "2 /tmp"])
            for number, new in enumerate(windows):
                AssertEQ(bool(winkeys.user32.IsZoomed(new.handle)), True)
                AssertEQ(edges(winkeys.window_rect(new.handle)), edges(maximized))
                winkeys.user32.ShowWindow(new.handle, winkeys.SW_RESTORE)
                time.sleep(0.5)
                AssertEQ(edges(winkeys.window_rect(new.handle)), edges(expected, number * CASCADE))

    def test_BecomeTabless_Hung(self):
        """A tab that doesn't respond stays in the window, and goes on there later."""
        with Window(3) as window:
            stop_process(window.mintty_pid(2))
            window.click_row(0, "right")
            time.sleep(0.3)
            winkeys.press("l")
            others = [window.with_handle(wait_for_window(title, window.handle))
                      for title in ("1 /tmp", "3 /tmp")]
            AssertEQ(wait_for(others[1].handle, winkeys.foreground_window), others[1].handle)
            others[0].activate("1 /tmp")
            winkeys.type_line("cd /usr")
            others[0].expect("1 /usr")
            os.kill(window.mintty_pid(2), signal.SIGCONT)
            window.activate("2 /tmp")
            time.sleep(0.5)  # until the window has noticed that the tab responds again
            winkeys.type_line("cd /usr")
            window.expect("2 /usr")
            AssertEQ(window.order(), [2])

    def test_BecomeTabless_KeepsSearchBar(self):
        """The terminal keeps its size, also if the search bar covers a part of the window."""
        with Window(1) as window:
            sizes = window.watch_size()
            window.press("alt+f3")
            with_bar = sizes()
            AssertTrue(with_bar != "")
            window.become_tabless(["1 /tmp"])
            AssertEQ(sizes(), with_bar)

    def test_BecomeTabless_WithShift(self):
        """Although Shift zooms the font when a window is resized, this doesn't count here."""
        config = "KeyFunctions=S+F8:become-tabless;S+F9:become-tabbed"
        with Window(1, config) as window:
            winkeys.user32.ShowWindow(window.handle, winkeys.SW_MAXIMIZE)
            time.sleep(0.5)
            sizes = window.watch_size()
            for _ in range(2):
                for key in ("shift+f8", "shift+f9"):
                    before = winkeys.foreground_window()
                    winkeys.press(key)
                    AssertEQ(wait_for(True, lambda: winkeys.foreground_window() != before), True)
                    window.expect("1 /tmp")
                    time.sleep(0.5)
            without_list, with_list, *again = sizes().splitlines()
            AssertEQ(without_list.split()[0], with_list.split()[0])  # as many lines
            AssertEQ(again, [without_list, with_list])
            window.handle = winkeys.foreground_window()

    def test_BecomeTabbed(self):
        """A window can get a list again. Meanwhile, the terminal keeps its size, place and colour."""
        with Window(1, "BackgroundColours=10,60,10;60,10,10") as window:
            start = winkeys.window_rect(window.handle)
            sizes = window.watch_size()
            tabless, = window.become_tabless(["1 /tmp"])
            tabbed = tabless.become_tabbed("1 /tmp")
            AssertEQ(edges(winkeys.window_rect(tabbed.handle)), edges(start))
            AssertEQ(sizes(), "")
            AssertEQ(tabbed.background_colours(0.1), [(10, 60, 10)])
            tabbed.press("ctrl+c")
            tabbed.press("ctrl+t")
            tabbed.expect("2 /tmp")
            AssertEQ(tabbed.background_colours(0.1), [(10, 60, 10)])
            AssertEQ(tabbed.order(), [2, 1])
            tabbed.press("ctrl+pagedown")
            tabbed.expect("1 /tmp")
            tabbed.press("ctrl+shift+w")
            tabbed.expect("2 /tmp")
            tabbed.press("ctrl+shift+t")
            tabbed.expect("3 /tmp")

    def test_BecomeTabbed_Repeatedly(self):
        """A window that began without a list can change both ways, also with keys."""
        config = "KeyFunctions=F7:win-toggle-always-on-top;F8:become-tabless;F9:become-tabbed"
        with Window(1, config, options=("--option", "Tabs=no")) as window:
            start = winkeys.window_rect(window.handle)
            for on_top in (True, False, True):
                before = window.handle
                window.press("f9")
                winkeys.press("f9")  # which must not open another window
                AssertEQ(wait_for(True, lambda: winkeys.foreground_window() != before), True)
                window.expect("1 /tmp")
                window = window.with_handle(winkeys.foreground_window())
                AssertEQ(window.order(), [1])
                window.press("f7")
                window.press("f8")
                AssertEQ(wait_for(before, winkeys.foreground_window), before)
                window = window.with_handle(before)
                AssertEQ(edges(winkeys.window_rect(window.handle)), edges(start))
                AssertEQ(winkeys.is_on_top(window.handle), on_top)
            window.press("f9")
            AssertEQ(wait_for(True, lambda: winkeys.foreground_window() != before), True)
            window.expect("1 /tmp")
            window.handle = winkeys.foreground_window()
            os.kill(window.frame_pid(), 9)
            AssertTrue(wait_for_window("1 /tmp", window.handle) is not None)

    def test_BecomeTabbed_AtScreenCorner(self):
        """The window stays there, although the window of the desktop is at the same place."""
        with Window(1, options=("--option", "Tabs=no"), position=(0, 0)) as window:
            tabbed = window.become_tabbed("1 /tmp")
            AssertEQ(edges(winkeys.window_rect(tabbed.handle))[:2], (0, 0))

    def test_BecomeTabbed_KeepsOptions(self):
        """What the user has changed, but not saved, also counts with a list, and without one."""
        with Window(1) as window:
            changed = 255 - 48

            def expect_change(window):
                AssertEQ(wait_for(changed, lambda: winkeys.opacity(window.handle)), changed)

            window, = window.become_tabless(["1 /tmp"])
            window.apply_high_transparency()
            expect_change(window)
            window = window.become_tabbed("1 /tmp")
            expect_change(window)
            window.press("ctrl+t")
            window.expect("2 /tmp")
            expect_change(window)
            for new in window.become_tabless(["1 /tmp", "2 /tmp"]):
                expect_change(new)
            AssertTrue("Transparency" not in window.read_config())

    def test_MoveToOtherWindow_LastTab(self):
        """A window closes when its last tab moves to another one."""
        with Window() as window, Window(2, position=LOWER) as other:
            window.activate("1 /tmp")
            winkeys.type_line("cd /usr")
            window.expect("1 /usr")
            window.drag_row(0, other, 1)
            AssertEQ(window.process.wait(timeout=5), 0)
            other.expect("1 /usr")
            winkeys.type_line("cd /bin")
            other.expect("1 /bin")
            other.press("ctrl+shift+w")
            other.expect("2 /tmp")
            other.press("ctrl+shift+t")  # which only this window can know how to do
            other.expect("3 /bin")
            AssertEQ(other.order(), [3, 2, 1])

    def test_MoveToOtherWindow_Escape(self):
        """Esc cancels the dragging, also over another window."""
        with Window(2) as window, Window(2, position=LOWER) as other:
            def is_marked():
                """Return whether the other list has a line that shows where the tab would go."""
                return (120, 170, 225) in winkeys.colours(other.list_rect())

            def cancel():
                AssertEQ(wait_for(True, is_marked), True)
                winkeys.press("escape")
                AssertEQ(wait_for(False, is_marked), False)

            AssertEQ(is_marked(), False)
            window.drag_row(0, other, 1, cancel)
            window.expect("1 /tmp")
            AssertEQ(window.order(), [1, 2])
            other.activate("2 /tmp")
            AssertEQ(other.order(), [2, 1])

    def test_MoveToOtherWindow_KeepsOptions(self):
        """What the user has changed in the other window also counts for the tab that moves there."""
        # The window that the tab comes from is closed first, with that tab.
        with Window(1, position=LOWER) as other, Window(2) as window:
            other.activate("1 /tmp")
            other.apply_high_transparency()
            changed = 255 - 48
            AssertEQ(wait_for(changed, lambda: winkeys.opacity(other.handle)), changed)
            window.activate("2 /tmp")
            window.drag_row(1, other, 1)
            other.expect("2 /tmp")
            time.sleep(0.5)
            AssertEQ(winkeys.opacity(other.handle), changed)
            AssertEQ(winkeys.opacity(window.handle), 255)
            other.open_options()
            winkeys.press("enter")  # save, in the config file that this tab was started with
            other.expect("2 /tmp")
            AssertEQ(wait_for(True, lambda: "Transparency=high\n" in window.read_config()), True)

    def test_MoveToOtherWindow_Closing(self):
        """A tab stays in its window if the other one closes at the moment when it is dropped there."""
        with Window(2) as window:
            def close_other():
                # The first window only notices this after the button was released.
                stop_process(window.frame_pid())
                other.__exit__()

            other = Window(1, position=LOWER).__enter__()
            window.activate("2 /tmp")
            try:
                window.drag_row(1, other, 1, close_other)
            finally:
                os.kill(window.frame_pid(), signal.SIGCONT)
            window.activate("2 /tmp")
            winkeys.type_line("cd /usr")
            window.expect("2 /usr")
            AssertEQ(window.order(), [2, 1])

    def test_MoveToOtherWindow_Hung(self):
        """After that, neither window needs the other one, nor the tab, to respond."""
        # The window that the tab comes from is closed first, with that tab.
        with Window(1, position=LOWER) as other, Window(2) as window:
            # After a dialog, the window attaches itself to the tab's keyboard input.
            window.activate("2 /tmp")
            window.open_options()
            winkeys.press("escape")
            window.expect("2 /tmp")
            time.sleep(0.2)
            window.drag_row(1, other, 0)
            other.expect("2 /tmp")
            winkeys.move_pointer(10, 10)  # because the mouse would wake up the window

            stop_process(window.mintty_pid(2))
            window.activate("1 /tmp")
            winkeys.type_line("cd /usr")
            window.expect("1 /usr")
            os.kill(window.mintty_pid(2), signal.SIGCONT)

            stop_process(window.frame_pid())
            other.activate("2 /tmp")
            winkeys.type_line("cd /bin")
            other.expect("2 /bin")
            other.press("ctrl+t")
            other.expect("3 /bin")
            os.kill(window.frame_pid(), signal.SIGCONT)

            os.kill(window.frame_pid(), 9)  # the tab isn't one of that window anymore
            AssertTrue(wait_for_window("1 /usr", window.handle) is not None)
            AssertEQ(other.order(), [3, 1, 2])

    def test_BackgroundColours(self):
        """Each window gets another colour of the list, for all its tabs."""
        first, second = (10, 60, 10), (60, 10, 10)
        with Window(1, "BackgroundColours=10,60,10;60,10,10") as window:
            AssertEQ(wait_for(True, lambda: first in window.terminal_colours()), True)
            with Window(1, "BackgroundColours=10,60,10;60,10,10") as other:
                AssertEQ(wait_for(True, lambda: second in other.terminal_colours()), True)
                other.press("ctrl+t")
                other.expect("2 /tmp")
                AssertEQ(wait_for(True, lambda: second in other.terminal_colours()), True)

    def test_Options_ApplyToAllTabs(self):
        with Window(2, "# a comment") as window:
            window.open_options()
            winkeys.press("alt+h")  # high transparency
            winkeys.press("enter")  # save
            window.expect("2 /tmp")
            changed = 255 - 48
            AssertEQ(wait_for(changed, lambda: winkeys.opacity(window.handle)), changed)
            window.press("ctrl+pageup")
            window.expect("1 /tmp")
            time.sleep(0.3)
            AssertEQ(winkeys.opacity(window.handle), changed)
            window.press("ctrl+t")
            window.expect("3 /tmp")
            time.sleep(0.3)
            AssertEQ(winkeys.opacity(window.handle), changed)
            AssertEQ(window.read_config(), "# a comment\nTabs=yes\nTransparency=high\n")

    def test_Options_SaveInNewTab(self):
        """What was applied, but not saved, in one tab can be saved from a new one."""
        with Window(1) as window:
            window.apply_high_transparency()
            AssertTrue("Transparency" not in window.read_config())
            window.press("ctrl+t")
            window.expect("2 /tmp")
            window.open_options()
            winkeys.press("enter")  # save
            window.expect("2 /tmp")
            AssertEQ(wait_for(True, lambda: "Transparency=high\n" in window.read_config()), True)

    def test_ListWidth_IsSaved(self):
        """Dragging the line beside the list saves only the width."""
        with Window(1, "# a comment\nColumns=70\nTabsWidth=150") as window:
            rect = window.list_rect()
            AssertEQ(rect.right - rect.left, scaled(150))
            with open(window.config_path, "a") as file:
                file.write("Rows=20\nNonsense=1\n")
            winkeys.drag((rect.right, rect.top + 200), (rect.left + scaled(183), rect.top + 200))
            expected = "# a comment\nColumns=70\nTabsWidth=183\nTabs=yes\nRows=20\nNonsense=1\n"
            AssertEQ(wait_for(expected, window.read_config), expected)
            rect = window.list_rect()
            AssertEQ(rect.right - rect.left, scaled(183))
