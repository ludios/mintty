"""Tests of windows with a list of tabs (setting Tabs).

Each test opens a window of its own, and presses keys and uses the mouse
there. Every tab runs a shell, whose title is the number of the tab, in the
order in which they were opened, and the shell's current directory, such as
"2 /tmp". The title of the window is that of its current tab.

The tests assume a resolution of 96 dpi, as in the winvm VM.
"""

import os
import signal
import subprocess
import tempfile
import time

from escutil import AssertEQ, AssertTrue
from mintty import winkeys
from mintty.terminal import MINTTY

ROW_HEIGHT = 23

SCRIPT = """#!/bin/sh
echo >> "$TABS_DIR/count"
n=$(wc -l < "$TABS_DIR/count")
echo $$ > "$TABS_DIR/pid$n"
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


def wait_for_window(title):
    """Return the visible top-level window with a title, once there is one, or None."""
    wait_for(True, lambda: winkeys.window_with_title(title) is not None)
    return winkeys.window_with_title(title)


def parent_process(pid):
    """Return the ID of the process that started another process."""
    with open("/proc/%d/ppid" % pid) as file:
        return int(file.read())


def stop_process(pid):
    """Stop a process, so that it doesn't respond, and wait until it has stopped."""
    os.kill(pid, signal.SIGSTOP)

    def is_stopped():
        with open("/proc/%d/stat" % pid) as file:
            return file.read().split()[2] == "T"

    wait_for(True, is_stopped)


class Window(object):
    """A mintty window with a list of tabs, for a with statement.

    config: the text of its config file; Tabs=yes is added.
    tabs: how many tabs to open, at least one.
    """

    def __init__(self, tabs=1, config=""):
        self.tabs = tabs
        self.config = config

    def __enter__(self):
        self.directory = tempfile.TemporaryDirectory()
        self.config_path = os.path.join(self.directory.name, "config")
        with open(self.config_path, "w") as file:
            file.write(self.config + "\nTabs=yes\n")
        script = os.path.join(self.directory.name, "tab")
        with open(script, "w") as file:
            file.write(SCRIPT)
        before = winkeys.foreground_window()
        self.process = subprocess.Popen(
            [MINTTY, "--config", self.config_path, "--position", "700,50", "--exec", "sh", script],
            env=dict(os.environ, TABS_DIR=self.directory.name), cwd="/tmp")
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

    def pid(self, number):
        """Return the process ID of the shell in a tab."""
        with open(self.path("pid%d" % number)) as file:
            return int(file.read())

    def mintty_pid(self, number):
        """Return the process ID of the mintty that a tab belongs to."""
        return parent_process(self.pid(number))

    def frame_pid(self):
        """Return the process ID of the mintty that owns the window."""
        return parent_process(self.mintty_pid(1))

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
        while True:
            numbers.append(int(title.split()[0]))
            self.press("ctrl+pagedown")
            # With only one tab, the title doesn't change.
            wait_for(True, lambda: winkeys.window_title(self.handle) != title, 1)
            title = winkeys.window_title(self.handle)
            if title == start:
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

    def terminal_colours(self):
        """Return the set of the colours in the current tab's terminal."""
        terminal = winkeys.child_window(self.handle, "mintty")  # the topmost one
        return winkeys.colours(winkeys.window_rect(terminal))

    def open_options(self):
        """Open the Options dialog, with keys."""
        self.press("alt+space")
        time.sleep(0.3)
        winkeys.press("o")
        self.expect("Options")

    def click_row(self, row, middle=False):
        """Click on a row of the list."""
        rect = self.row_rect(row)
        winkeys.click(rect.left + 50, rect.top + ROW_HEIGHT // 2, middle)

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
            window.press("ctrl+w")
            window.expect("3 /tmp")
            window.press("ctrl+pagedown")
            window.expect("4 /tmp")
            window.press("ctrl+shift+w")  # there is none below it
            window.expect("3 /tmp")
            AssertEQ(window.order(), [3, 1])

    def test_Close_LastTabEndsProcess(self):
        with Window() as window:
            window.press("ctrl+w")
            AssertEQ(window.process.wait(timeout=5), 0)

    def test_Reopen(self):
        """Ctrl+Shift+T opens the closed tabs again, where they were."""
        with Window(3) as window:
            window.press("ctrl+pageup")
            window.expect("2 /tmp")
            winkeys.type_line("cd /usr")
            window.expect("2 /usr")
            window.press("ctrl+w")
            window.expect("3 /tmp")
            window.press("ctrl+w")
            window.expect("1 /tmp")
            window.press("ctrl+shift+t")
            window.expect("4 /tmp")
            window.press("ctrl+shift+t")
            window.expect("5 /usr")
            AssertEQ(window.order(), [5, 4, 1])
            window.press("ctrl+shift+t")  # there is nothing left to open again
            time.sleep(0.5)
            AssertEQ(winkeys.foreground_window_title(), "5 /usr")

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
            winkeys.press("ctrl+w")
            window.expect("2 /tmp")
            AssertEQ(window.order(), [2, 1])

    def test_TabKeys(self):
        """TabKeys gives a key another function, or lets the program have it."""
        with Window(2, "TabKeys=C+W:;C+B:tab-next;CS+B:close-tab") as window:
            winkeys.type_line("cat")
            window.press("ctrl+w")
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

    def test_Dialog_GivesFocusBack(self):
        """The terminal has the keyboard again after a tab has closed a dialog."""
        with Window(2) as window:
            window.open_options()
            winkeys.press("escape")
            window.expect("2 /tmp")
            time.sleep(0.2)
            winkeys.type_line("cd /usr")
            window.expect("2 /usr")

    def test_CrashedTab(self):
        """If the mintty of the current tab dies, the next tab is shown."""
        with Window(3) as window:
            window.press("ctrl+pageup")
            window.expect("2 /tmp")
            os.kill(window.mintty_pid(2), 9)
            window.expect("3 /tmp")
            AssertEQ(window.order(), [3, 1])

    def test_HungTab(self):
        """While the mintty of a tab doesn't respond, the rest of the window does."""
        with Window(2) as window:
            stop_process(window.mintty_pid(2))

            # This only works once the window has noticed that the tab doesn't
            # respond, about 6 seconds later.
            window.press("ctrl+pageup")
            window.expect("1 /tmp")
            winkeys.type_line("cd /usr")
            window.expect("1 /usr")

            window.click_row(1)
            window.expect("2 /tmp")
            window.press("ctrl+w")
            window.expect("mintty")  # asks whether to end the process
            time.sleep(0.3)
            winkeys.press("left")
            winkeys.press("enter")
            window.expect("1 /usr")
            AssertEQ(window.order(), [1])

    def test_CrashedFrame(self):
        """If the process that owns the window dies, each tab gets a window of its own."""
        with Window(2) as window:
            os.kill(window.frame_pid(), 9)
            handles = {number: wait_for_window("%d /tmp" % number) for number in (1, 2)}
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

    def test_Mouse_MiddleClickCloses(self):
        with Window(3) as window:
            window.click_row(0, middle=True)
            AssertEQ(wait_for(True, lambda: window.order() == [3, 2]), True)

    def test_Mouse_DragMoves(self):
        with Window(4) as window:
            first, last = window.row_rect(0), window.row_rect(2)
            winkeys.drag((first.left + 50, first.top + 10), (last.left + 50, last.bottom - 3))
            window.expect("1 /tmp")
            AssertEQ(window.order(), [1, 4, 2, 3])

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
            with open(window.config_path) as file:
                AssertEQ(file.read(), "# a comment\nTabs=yes\nTransparency=high\n")

    def test_ListWidth_IsSaved(self):
        """Dragging the line beside the list saves only the width."""
        with Window(1, "# a comment\nColumns=70\nTabsWidth=150") as window:
            rect = window.list_rect()
            AssertEQ(rect.right - rect.left, 150)
            with open(window.config_path, "a") as file:
                file.write("Rows=20\nNonsense=1\n")
            winkeys.drag((rect.right, rect.top + 200), (rect.right + 33, rect.top + 200))
            expected = "# a comment\nColumns=70\nTabsWidth=183\nTabs=yes\nRows=20\nNonsense=1\n"
            AssertEQ(wait_for(expected, lambda: open(window.config_path).read()), expected)
            rect = window.list_rect()
            AssertEQ(rect.right - rect.left, 183)
