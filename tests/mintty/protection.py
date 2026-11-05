"""Tests of erasing around protected cells.

DEC protection (DECSCA) protects cells against the selective erasures
DECSED, DECSEL and DECSERA; ISO protection (SPA/EPA) protects them against
ED, EL and ECH. esctest2 tests the same, but its checks fail in mintty
because mintty's DECRQCRA adds 4 to a protected cell's checksum (see
sum_rect in src/termout.c). These tests take the 4 into account.

Each test writes "a" (protected) and "b" (not protected) at the start of
row 1, erases row 1, and checks which cells were erased.
"""

import esccmd
import escio
from escutil import AssertEQ
from esctypes import Point
from mintty.terminal import cell_sum

# What mintty adds to a protected cell's checksum.
PROTECTED = 0x04


def write_with_dec_protection():
    """Write a DEC-protected "a", then an unprotected "b", at row 1, column 1."""
    esccmd.CUP(Point(1, 1))
    esccmd.DECSCA(1)
    escio.Write("a")
    esccmd.DECSCA(0)
    escio.Write("b")


def write_with_iso_protection():
    """Write an ISO-protected "a", then an unprotected "b", at row 1, column 1."""
    esccmd.CUP(Point(1, 1))
    escio.Write(escio.SPA() + "a" + escio.EPA() + "b")


def first_two_cells():
    """Describe the first two cells of row 1.

    Returns a list of two strings: "erased", or the character, followed by
    " protected" if the cell's checksum includes the protection value.
    """
    cells = []
    for x in (1, 2):
        value = cell_sum(Point(x, 1))
        protected = value & PROTECTED and value - PROTECTED >= 0x20
        char = value - PROTECTED if protected else value
        cells.append("erased" if char in (0, 0x20) else chr(char) + (" protected" if protected else ""))
    return cells


class ProtectionTests(object):

    def test_DECSED_KeepsDECProtected(self):
        write_with_dec_protection()
        esccmd.DECSED(2)
        AssertEQ(first_two_cells(), ["a protected", "erased"])

    def test_DECSEL_KeepsDECProtected(self):
        write_with_dec_protection()
        esccmd.CUP(Point(1, 1))
        esccmd.DECSEL(2)
        AssertEQ(first_two_cells(), ["a protected", "erased"])

    def test_DECSERA_KeepsDECProtected(self):
        write_with_dec_protection()
        esccmd.DECSERA(1, 1, 1, 2)
        AssertEQ(first_two_cells(), ["a protected", "erased"])

    def test_ED_ErasesDECProtected(self):
        """DEC protection doesn't protect against ED."""
        write_with_dec_protection()
        esccmd.ED(2)
        AssertEQ(first_two_cells(), ["erased", "erased"])

    def test_ED_KeepsISOProtected(self):
        write_with_iso_protection()
        esccmd.ED(2)
        AssertEQ(first_two_cells(), ["a protected", "erased"])

    def test_EL_KeepsISOProtected(self):
        write_with_iso_protection()
        esccmd.CUP(Point(1, 1))
        esccmd.EL(2)
        AssertEQ(first_two_cells(), ["a protected", "erased"])

    def test_ECH_KeepsISOProtected(self):
        write_with_iso_protection()
        esccmd.CUP(Point(1, 1))
        esccmd.ECH(2)
        AssertEQ(first_two_cells(), ["a protected", "erased"])

    def test_DECRC_RestoresDECProtection(self):
        """DECSC saves whether DECSCA protects, and DECRC restores it."""
        esccmd.DECSCA(1)
        esccmd.DECSC()
        esccmd.DECSCA(0)
        esccmd.DECRC()
        esccmd.CUP(Point(1, 1))
        escio.Write("ab")
        AssertEQ(first_two_cells(), ["a protected", "b protected"])
