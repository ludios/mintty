"""Tests of sixel images (DECSIXEL): how many cells an image covers.

The tests can't see an image's pixels. They read where the cursor ends up:
in mode 8452, that is right of the image, in the image's last line.
"""

import esccmd
import escio
from esc import ESC
from escutil import AssertEQ, GetCharSizePixels, GetCursorPosition
from esctypes import Point

# DECSET mode: an image leaves the cursor to the right of it.
SIXEL_SCROLLS_RIGHT = 8452

DCS = ESC + "P"
ST = ESC + "\\"


def cells_covered(data):
    """Show an image at the top left of the screen.

    data: the image's sixel data, as a list of strings; each is written
        separately, so that the terminal may receive them separately.

    Returns the image's (width, height) in character cells. An image that
    is higher than the screen scrolls, so only its width is right then.
    """
    esccmd.DECSET(SIXEL_SCROLLS_RIGHT)
    esccmd.CUP(Point(1, 1))
    for part in [DCS + "q"] + data + [ST]:
        escio.Write(part)
    cursor = GetCursorPosition()
    return cursor.x() - 1, cursor.y()


class SixelTests(object):

    def test_Sixel_SizeFromRasterAttributes(self):
        """An image has its declared size, even if less of it is painted."""
        cell = GetCharSizePixels()
        raster = '"1;1;%d;%d' % (5 * cell.width() - 1, 3 * cell.height())
        AssertEQ(cells_covered([raster, "#1~"]), (5, 3))

    def test_Sixel_SizeFromPaintedPixels(self):
        """Without raster attributes, the painted pixels count, but not "?"."""
        cell = GetCharSizePixels()
        bands = 2 * cell.height() // 6 + 1  # reach into the third line of cells
        data = ["-" * (bands - 1), "!%d~" % (3 * cell.width() + 1), "!%d?" % (5 * cell.width())]
        rows = (bands * 6 - 1) // cell.height() + 1
        AssertEQ(cells_covered(data), (4, rows))

    def test_Sixel_RasterAttributesOnly(self):
        """The size counts even if the data ends right after its last digit."""
        cell = GetCharSizePixels()
        AssertEQ(cells_covered(['"1;1;%d;%d' % (4 * cell.width(), 2 * cell.height())]), (4, 2))

    def test_Sixel_PaintBeyondRasterAttributes(self):
        """Painting beyond the declared size makes the image larger."""
        cell = GetCharSizePixels()
        AssertEQ(cells_covered(['"1;1;1;1', "!%d~" % (7 * cell.width())]), (7, 1))

    def test_Sixel_HighImageGetsWider(self):
        """An image with thousands of lines is not cut off on the right."""
        cell = GetCharSizePixels()
        width, _ = cells_covered(['"1;1;1;2100'] + 9 * ["!%d~" % cell.width()])
        AssertEQ(width, 9)

    def test_Sixel_SplitAnywhere(self):
        """Numbers and control sequences can be split between two writes."""
        cell = GetCharSizePixels()
        data = '#1;2;0;100;0!%d~$#1!%d~' % (2 * cell.width(), 6 * cell.width())
        AssertEQ(cells_covered(list(data)), (6, 1))

    def test_Sixel_AbortedImageIsDropped(self):
        """An image that another escape sequence or CAN interrupts isn't shown."""
        esccmd.DECSET(SIXEL_SCROLLS_RIGHT)
        for abort in (ESC + "[m", "\x18"):
            esccmd.CUP(Point(1, 1))
            escio.Write(DCS + "q!100~" + abort)
            AssertEQ(GetCursorPosition(), Point(1, 1))
        # and the next image doesn't contain anything of it
        AssertEQ(cells_covered(["~"]), (1, 1))
