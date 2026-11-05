"""Tests of the bytes that mintty sends for key presses.

The tests press keys with Windows' SendInput (see winkeys), which sends
them to the foreground window. Before each key press, they check that the
foreground window has this test's title, so that a key doesn't go to
another window that has the focus by then. (A window that takes the focus
between the check and the key press would still get the key.) The runner
runs these tests only with --keyboard.

The tests assume a US keyboard layout, Caps Lock off, and no key held
down, as in the winvm VM.

The expected bytes come from wiki/Keycodes.md, for mintty's default
settings. Key combinations that mintty uses as shortcuts by default (such
as Shift+Up or Ctrl+Tab) are left out, because they act on the window
instead of sending bytes. So are all Alt+function keys: with the default
AltFnShortcuts=yes, mintty sends nothing for them, not even for those
without a shortcut, such as Alt+F5.
"""

import os
import time

import esccmd
import escio
from esc import ESC
from escutil import AssertEQ
from mintty import terminal, winkeys

TITLE = "mintty-keyboard-test-%d" % os.getpid()


def press_and_read(combination):
    """Press a key combination in this window, and read what mintty sends.

    combination: as for winkeys.press.

    Returns the bytes. Raises RuntimeError, without pressing anything, if
    this window doesn't become the foreground window within 2 seconds.
    """
    deadline = time.monotonic() + 2
    title = winkeys.foreground_window_title()
    while title != TITLE:
        if time.monotonic() > deadline:
            raise RuntimeError("the foreground window is %r, not this test's %r, so no key was pressed"
                               % (title, TITLE))
        time.sleep(0.05)
        title = winkeys.foreground_window_title()
    winkeys.press(combination)
    return terminal.read_until_quiet(1.0, 0.15)


def check_keys(cases, modes=""):
    """Press key combinations, and compare what mintty sends with what it should.

    cases: a list of (combination for winkeys.press, the expected bytes).
    modes: control sequences that set the modes for these cases, such as
      DECSET 1 (application cursor keys).

    Fails once all combinations have been pressed, listing every one that
    sent something else.
    """
    escio.Write(modes)
    esccmd.ChangeWindowTitle(TITLE, bel=True)
    terminal.sync()
    wrong = []
    for combination, expected in cases:
        got = press_and_read(combination)
        if got != expected:
            wrong.append("%s: expected %r, got %r" % (combination, expected, got))
    AssertEQ(wrong, [])


class KeyboardTests(object):
    needs_keyboard = True

    def test_CursorKeys(self):
        check_keys([("up", b"\x1b[A"), ("down", b"\x1b[B"), ("right", b"\x1b[C"),
                    ("left", b"\x1b[D"), ("home", b"\x1b[H"), ("end", b"\x1b[F")])

    def test_CursorKeys_ApplicationMode(self):
        check_keys([("up", b"\x1bOA"), ("down", b"\x1bOB"), ("right", b"\x1bOC"),
                    ("left", b"\x1bOD"), ("home", b"\x1bOH"), ("end", b"\x1bOF")],
                   modes=ESC + "[?1h")

    def test_CursorKeys_Modified(self):
        check_keys([("ctrl+up", b"\x1b[1;5A"), ("alt+up", b"\x1b[1;3A"),
                    ("ctrl+shift+up", b"\x1b[1;6A"), ("ctrl+down", b"\x1b[1;5B"),
                    ("alt+right", b"\x1b[1;3C"), ("ctrl+left", b"\x1b[1;5D"),
                    ("ctrl+home", b"\x1b[1;5H"), ("ctrl+end", b"\x1b[1;5F")])

    def test_CursorKeys_ModifiedInApplicationMode(self):
        """With a modifier, application cursor key mode makes no difference."""
        check_keys([("ctrl+up", b"\x1b[1;5A"), ("alt+left", b"\x1b[1;3D")],
                   modes=ESC + "[?1h")

    def test_EditingKeys(self):
        check_keys([("insert", b"\x1b[2~"), ("delete", b"\x1b[3~"),
                    ("pageup", b"\x1b[5~"), ("pagedown", b"\x1b[6~"),
                    ("alt+insert", b"\x1b[2;3~"), ("ctrl+delete", b"\x1b[3;5~"),
                    ("ctrl+pageup", b"\x1b[5;5~"), ("ctrl+pagedown", b"\x1b[6;5~")])

    def test_EditingKeys_VT220Keyboard(self):
        """In VT220 keyboard mode (DECSET 1061), Home and End are editing keys."""
        check_keys([("home", b"\x1b[1~"), ("end", b"\x1b[4~")], modes=ESC + "[?1061h")

    def test_FunctionKeys(self):
        check_keys([("f1", b"\x1bOP"), ("f2", b"\x1bOQ"), ("f3", b"\x1bOR"), ("f4", b"\x1bOS"),
                    ("f5", b"\x1b[15~"), ("f6", b"\x1b[17~"), ("f7", b"\x1b[18~"),
                    ("f8", b"\x1b[19~"), ("f9", b"\x1b[20~"), ("f10", b"\x1b[21~"),
                    ("f11", b"\x1b[23~"), ("f12", b"\x1b[24~")])

    def test_FunctionKeys_Modified(self):
        check_keys([("shift+f1", b"\x1b[1;2P"), ("ctrl+f2", b"\x1b[1;5Q"),
                    ("shift+f5", b"\x1b[15;2~"), ("ctrl+f5", b"\x1b[15;5~"),
                    ("shift+f12", b"\x1b[24;2~"),
                    ("ctrl+shift+f12", b"\x1b[24;6~")])

    def test_SpecialKeys(self):
        check_keys([("tab", b"\t"), ("shift+tab", b"\x1b[Z"), ("space", b" "),
                    ("ctrl+space", b"\x00"), ("backspace", b"\x7f"), ("ctrl+backspace", b"\x08"),
                    ("enter", b"\r"), ("shift+enter", b"\n"), ("escape", b"\x1b")])

    def test_Backspace_DECBKM(self):
        """With DECBKM (DECSET 67), Backspace sends BS, and Ctrl+Backspace DEL."""
        check_keys([("backspace", b"\x08"), ("ctrl+backspace", b"\x7f")], modes=ESC + "[?67h")

    def test_ControlCharacters(self):
        check_keys([("ctrl+a", b"\x01"), ("ctrl+z", b"\x1a"), ("ctrl+]", b"\x1d"),
                    ("ctrl+\\", b"\x1c"), ("ctrl+/", b"\x1f")])

    def test_ControlShiftLetter_C1(self):
        """Ctrl+Shift+A sends U+0081, encoded in UTF-8."""
        check_keys([("ctrl+shift+a", b"\xc2\x81")])

    def test_AltCharacters(self):
        check_keys([("alt+a", b"\x1ba"), ("alt+shift+a", b"\x1bA"), ("alt+1", b"\x1b1")])

    def test_Keypad(self):
        check_keys([("kpdivide", b"/"), ("kpmultiply", b"*"), ("kpminus", b"-"),
                    ("kpplus", b"+"), ("kpenter", b"\r")])

    def test_Keypad_ApplicationMode(self):
        """In application keypad mode (DECKPAM), the keypad sends SS3 sequences."""
        check_keys([("kpdivide", b"\x1bOo"), ("kpmultiply", b"\x1bOj"), ("kpminus", b"\x1bOm"),
                    ("kpplus", b"\x1bOk"), ("kpenter", b"\x1bOM")],
                   modes=ESC + "=")
