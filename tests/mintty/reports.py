"""Tests of mintty's replies to DECRQM, DECRQSS and DSR, and of XTSAVE/XTRESTORE.

Each test sets some state with control sequences, asks mintty to report
it, and compares the reply. Where a test is expected to fail,
tests/expected-failures.txt names the bug's description in
ai-code-reviews/2026-11-05-control-sequence-bugs.md.
"""

import re

import esccmd
import escio
from esc import ESC
from escutil import AssertEQ, AssertTrue, GetCursorPosition
from esctypes import Point
from mintty import terminal


def request_dec_mode(mode):
    """Ask for the state of a DEC private mode with DECRQM.

    mode: the mode's number, as in DECSET.

    Returns the state in the reply: 0 (not recognized), 1 (set), 2 (reset),
    3 (permanently set) or 4 (permanently reset).
    """
    esccmd.DECRQM(mode, DEC=True)
    params = escio.ReadCSI("$y", "?")
    AssertEQ(len(params), 2)
    AssertEQ(params[0], mode)
    return params[1]


def request_status(setting):
    """Ask for the current value of a setting with DECRQSS.

    setting: the characters that end the control sequence which sets it,
      such as "m" for SGR or " q" for DECSCUSR.

    Returns the reply between DCS and ST, such as "1$r0;1m". A reply that
    starts with "0$r" means that mintty doesn't know the setting.
    """
    esccmd.DECRQSS(setting)
    return escio.ReadDCS()


def check_mode_follows(mode):
    """Check that DECRQM reports a mode as DECSET and DECRST set it.

    mode: the mode's number; setting and resetting it must be harmless.
    """
    esccmd.DECSET(mode)
    AssertEQ(request_dec_mode(mode), 1)
    esccmd.DECRESET(mode)
    AssertEQ(request_dec_mode(mode), 2)


class DECRQMTests(object):

    def test_DECRQM_2026_SynchronizedOutput(self):
        """Mode 2026 is reset, set while updates are held back, then reset."""
        AssertEQ(request_dec_mode(2026), 2)
        esccmd.DECSET(2026)
        AssertEQ(request_dec_mode(2026), 1)
        esccmd.DECRESET(2026)
        AssertEQ(request_dec_mode(2026), 2)

    def test_DECRQM_12_BlinkingCursorEndsWithReset(self):
        """RIS and DECSTR end the blinking cursor mode, so the configured cursor returns."""
        for reset in (esccmd.RIS, esccmd.DECSTR):
            esccmd.DECSET(12)
            AssertEQ(request_dec_mode(12), 1)
            reset()
            AssertEQ(request_dec_mode(12), 2)

    def test_DECRQM_2_DECANM_WithLineDrawingCharset(self):
        """Designating DEC line drawing into G0 doesn't mean VT52 mode."""
        escio.Write(ESC + "(0")
        AssertEQ(request_dec_mode(2), 1)

    def test_DECRQM_38_DECTEK(self):
        """DECSET 38 (Tektronix mode) is implemented, so DECRQM knows it.

        Setting it would switch to the Tektronix window, so only the reply
        to the query is checked.
        """
        AssertTrue(request_dec_mode(38) in (1, 2))

    def test_DECRQM_95_DECNCSM(self):
        """DECSET 95 (DECCOLM doesn't clear) is implemented, so DECRQM knows it."""
        check_mode_follows(95)

    def test_DECRQM_2001_ReadlineMouse1(self):
        """DECSET 2001 (Readline mouse button 1) is implemented, so DECRQM knows it."""
        check_mode_follows(2001)

    def test_DECRQM_2002_ReadlineMouse2(self):
        """DECSET 2002 (Readline mouse button 2) is implemented, so DECRQM knows it."""
        check_mode_follows(2002)

    def test_DECRQM_2003_ReadlineMouse3(self):
        """DECSET 2003 (Readline mouse button 3) is implemented, so DECRQM knows it."""
        check_mode_follows(2003)

    def test_DECRQM_7720_WideGraphics(self):
        """DECSET 7720 makes a box drawing character two columns wide, and DECRQM knows it."""
        check_mode_follows(7720)
        light_horizontal = "\u2500".encode("utf-8").decode("latin-1")
        for set_mode, columns in ((esccmd.DECSET, 2), (esccmd.DECRESET, 1)):
            set_mode(7720)
            esccmd.CUP(Point(1, 1))
            escio.Write(light_horizontal)
            AssertEQ(GetCursorPosition().x(), 1 + columns)


class DECRQSSTests(object):

    def test_DECRQSS_SGR_AnsiColours(self):
        """The 16 ANSI colours, foreground and background, are reported with the SGR that set them."""
        for sgr in [*range(30, 38), *range(90, 98), *range(40, 48), *range(100, 108)]:
            esccmd.SGR(0, sgr)
            AssertEQ(request_status("m"), "1$r0;%dm" % sgr)

    def test_DECRQSS_SGR_PaletteColours(self):
        """Palette colours (SGR 38;5;n and 48;5;n) are reported as 38:5:n and 48:5:n."""
        for sgr, report in (("38;5;1", "38:5:1"), ("38;5;200", "38:5:200"),
                            ("48;5;2", "48:5:2"), ("48;5;255", "48:5:255")):
            esccmd.SGR("0;" + sgr)
            AssertEQ(request_status("m"), "1$r0;%sm" % report)

    def test_DECRQSS_SGR_RoundTripWithManyParameters(self):
        """Replaying a report with more than 32 parameters restores the same rendition.

        The rendition is set with several SGRs, each with fewer than 32
        parameters, so that only the replay has more.
        """
        for params in ("0;1;2;3;4:3;5;6;7;8;9;51;53;73;12",
                       "38:2::10:20:30", "48:2::40:50:60", "58:2::70:80:90"):
            esccmd.SGR(params)
        report = request_status("m")
        AssertTrue(re.fullmatch(r"1\$r(.*;58:2::70:80:90)m", report) is not None, report)
        params = report[3:-1]
        AssertTrue(len(re.split("[;:]", params)) > 32,
                   "the report has only %d parameters" % len(re.split("[;:]", params)))
        esccmd.SGR(0)
        esccmd.SGR(params)
        AssertEQ(request_status("m"), report)

    def test_DECRQSS_DECSCUSR_StandardStyles(self):
        """DECSCUSR 1 to 6 are reported as they were set."""
        for style in range(1, 7):
            esccmd.DECSCUSR(style)
            AssertEQ(request_status(" q"), "1$r%d q" % style)

    def test_DECRQSS_DECSCUSR_Configured(self):
        """Before any DECSCUSR, the report restores the configured cursor.

        The default configuration is a steady block cursor, which is
        DECSCUSR 2; DECSCUSR 0 restores the configured cursor too.
        """
        report = request_status(" q")
        AssertTrue(report in ("1$r0 q", "1$r2 q"), report)

    def test_DECRQSS_DECSCUSR_BlinkingBox(self):
        """The blinking box cursor (DECSCUSR 11) is reported as 11."""
        esccmd.DECSCUSR(11)
        AssertEQ(request_status(" q"), "1$r11 q")


class DSRTests(object):

    def test_DSR_15_PrinterIsOffByDefault(self):
        """Without the setting Printer, no program's output can start a print job."""
        esccmd.DECDSR(esccmd.DSR_PRINTER_PORT)
        AssertEQ(escio.ReadCSI("n", "?"), [11])


class XTSAVETests(object):

    def test_XTSAVE_TwoModes(self):
        """XTSAVE and XTRESTORE with two parameters save and restore both modes."""
        esccmd.DECSET(1)
        esccmd.DECRESET(2004)
        escio.WriteCSI(prefix="?", params=[1, 2004], final="s")
        esccmd.DECRESET(1)
        esccmd.DECSET(2004)
        escio.WriteCSI(prefix="?", params=[1, 2004], final="r")
        AssertEQ([request_dec_mode(1), request_dec_mode(2004)], [1, 2])

    def test_XTRESTORE_2_DECANM_WithLineDrawingCharset(self):
        """Saving and restoring mode 2 after designating line drawing changes nothing.

        mintty stays in ANSI mode, and G0 keeps DEC line drawing, so "q"
        is not stored as a plain "q".
        """
        escio.Write(ESC + "(0")
        esccmd.XTERM_SAVE(2)
        esccmd.XTERM_RESTORE(2)
        # In VT52 mode, DECRQM is not recognized, and the read times out.
        AssertEQ(request_dec_mode(2026), 2)
        esccmd.CUP(Point(1, 1))
        escio.Write("q")
        AssertTrue(terminal.cell_sum(Point(1, 1)) != ord("q"), "G0 is no longer line drawing")
