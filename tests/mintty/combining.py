"""Tests of combining characters."""

from escutil import AssertTrue
from mintty.terminal import log_of_hidden_mintty


class CombiningTests(object):

    def test_Combining_TooManyOnOneLine(self):
        """mintty survives a line with more combining characters than it can store.

        After writing them, widen the window, move the line into the
        scrollback, and get it back from there.
        """
        output = (b"a" + "\u0336".encode() * 40000
                  + b"\x1b[8;24;200t" + b"b" + "\u0336".encode() * 100
                  + b"\r\n" * 100 + b"\x1b[90+T" + b"the end")
        AssertTrue(log_of_hidden_mintty(output).endswith(b"the end"))
