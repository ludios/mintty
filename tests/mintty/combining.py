"""Tests of combining characters, and of the limits for their number.

mintty stores the second half (low surrogate) of a non-BMP character, such
as an emoji, in the same way. See add_cc in src/termline.c.
"""

import escio
from escutil import AssertEQ, AssertTrue
from esctypes import Point
from mintty.terminal import cell_sum, log_of_hidden_mintty

# How many combining characters (UTF-16 units) mintty adds to a cell.
MAXIMUM = 64
STROKE = "\u0336"
ZWJ = "\u200d"
# Go to the first column, erase the line, and write an emoji.
REDRAW = "\r\x1b[K\U0001F680"


def write(text):
    """Write a string to the terminal as UTF-8 (escio.Write only takes Latin-1)."""
    escio.Write(text.encode().decode("latin-1"))


def units_sum(text):
    """Add up the UTF-16 units of a string, as cell_sum does for a cell."""
    data = text.encode("utf-16-le")
    return sum(data[0::2]) + 256 * sum(data[1::2]) & 0xFFFF


class CombiningTests(object):

    def test_Combining_CellIgnoresTooMany(self):
        write("a" + STROKE * (MAXIMUM + 36) + "b" + STROKE)
        AssertEQ(cell_sum(Point(1, 1)), units_sum("a" + STROKE * MAXIMUM))
        AssertEQ(cell_sum(Point(2, 1)), units_sum("b" + STROKE))

    def test_Combining_LastOneIsWhole(self):
        """The limit doesn't cut a non-BMP combining character in half."""
        text = "a" + STROKE * (MAXIMUM - 1) + "\U0001D167"
        write(text)
        AssertEQ(cell_sum(Point(1, 1)), units_sum(text))

    def test_Combining_TextAfterLastZWJ(self):
        """In emoji width mode, a full cell that ends with a ZWJ doesn't swallow the text after it."""
        write("\x1b[?2027h")
        try:
            write("a" + STROKE * (MAXIMUM - 1) + ZWJ + "hello")
            AssertEQ(cell_sum(Point(2, 1)), ord("e"))
        finally:
            write("\x1b[?2027l")

    def test_Combining_ErasedOnesDontCount(self):
        """Erasing cells frees the space of their combining characters.

        A line has space for less than 14000 ordinary ones, and for 20000
        second halves of emojis.
        """
        for text, count in ("e" + STROKE, 14500), ("\U0001F680", 20500):
            write("\r\x1b[K" + text)
            AssertEQ(cell_sum(Point(1, 1)), units_sum(text))
            write(("\r\x1b[K" + text) * count)
            AssertEQ(cell_sum(Point(1, 1)), units_sum(text))

    def test_Combining_OverwrittenOnesDontCount(self):
        """The same for other ways to erase or overwrite cells."""
        text = "e" + STROKE
        # ECH; DCH and ICH, both of all columns; DECALN; a wide character that doesn't fit
        for row, erase in enumerate(["\x1b[X", "\x1b[999P", "\x1b[999@", "\x1b#8", "\x1b[?7l\x1b[999G\u4e2d\x1b[?7h"], 1):
            column = 80 if "\u4e2d" in erase else 1
            start = "\x1b[%d;%dH" % (row, column)
            write((start + erase + start + text) * 14500)
            AssertEQ(cell_sum(Point(column, row)), units_sum(text))

    def test_Combining_CopyWithinRow(self):
        text = "e" + STROKE * 16
        write(text)
        for column in (5, 1):
            write("\x1b[1;1;1;1;1;1;%d;1$v" % column)  # DECCRA
        AssertEQ(cell_sum(Point(1, 1)), units_sum(text))
        AssertEQ(cell_sum(Point(5, 1)), units_sum(text))

    def test_Combining_HugeNumbersDontCrash(self):
        """More on a line than its offsets can count, in one cell and by redrawing; then resize, add more, and scroll."""
        output = ("a" + STROKE * 40000 + "\r\n" + REDRAW * 40000
                  + "\x1b[8;24;200t" + "b" + STROKE * 100 + "\r\n" * 30 + "\x1b[20+T" + "the end")
        AssertTrue(log_of_hidden_mintty(output.encode()).endswith(b"the end"))
