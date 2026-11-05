"""Tests of DECCARA and DECRARA, which change attributes in a rectangle.

The tests read a cell's attributes back from DECRQCRA's checksum, to which
mintty adds a value for each attribute that VT420 terminals include (see
sum_rect in src/termout.c). Colours are not part of the checksum, so these
tests can't check colours. Where a test is expected to fail,
tests/expected-failures.txt names the bug's description in
ai-code-reviews/2026-11-05-control-sequence-bugs.md.
"""

import esccmd
import escio
from esc import ESC
from escutil import AssertEQ
from esctypes import Point
from mintty.terminal import cell_sum

# What mintty adds to a cell's checksum for each attribute.
UNDERLINE = 0x10
REVERSE = 0x20
BLINK = 0x40
BOLD = 0x80


def write_cell(sgr=0):
    """Write "a" into the top left cell.

    sgr: the SGR attribute that "a" gets, 0 for none.
    """
    esccmd.CUP(Point(1, 1))
    esccmd.SGR(sgr)
    escio.Write("a")
    esccmd.SGR(0)


def change_attributes(final, params):
    """Change or reverse the attributes of the top left cell.

    final: "r" for DECCARA (change), "t" for DECRARA (reverse).
    params: the attribute parameters after the rectangle, such as "1;4".
    """
    escio.Write(ESC + "[1;1;1;1;" + params + "$" + final)


class DECCARATests(object):

    def test_DECCARA_Bold(self):
        """DECCARA 1 makes the cell bold."""
        write_cell()
        change_attributes("r", "1")
        AssertEQ(cell_sum(Point(1, 1)), ord("a") + BOLD)

    def test_DECCARA_Underline(self):
        """DECCARA 4 underlines the cell."""
        write_cell()
        change_attributes("r", "4")
        AssertEQ(cell_sum(Point(1, 1)), ord("a") + UNDERLINE)

    def test_DECCARA_BoldUnderlineReverseBlink(self):
        """DECCARA 1;4;5;7 sets all four attributes."""
        write_cell()
        change_attributes("r", "1;4;5;7")
        AssertEQ(cell_sum(Point(1, 1)), ord("a") + BOLD + UNDERLINE + BLINK + REVERSE)

    def test_DECCARA_PaletteColourWithSemicolons(self):
        """DECCARA 38;5;1 sets a colour only, not blink (5) or bold (1)."""
        write_cell()
        change_attributes("r", "38;5;1")
        AssertEQ(cell_sum(Point(1, 1)), ord("a"))

    def test_DECRARA_Underline(self):
        """DECRARA 4 reverses underlining, so it underlines a cell without it."""
        write_cell()
        change_attributes("t", "4")
        AssertEQ(cell_sum(Point(1, 1)), ord("a") + UNDERLINE)

    def test_DECRARA_Bold(self):
        """DECRARA 1 reverses boldness, so it makes a cell without it bold."""
        write_cell()
        change_attributes("t", "1")
        AssertEQ(cell_sum(Point(1, 1)), ord("a") + BOLD)

    def test_DECRARA_BoldOff(self):
        """DECRARA 1 reverses boldness, so it makes a bold cell not bold."""
        write_cell(1)
        change_attributes("t", "1")
        AssertEQ(cell_sum(Point(1, 1)), ord("a"))
