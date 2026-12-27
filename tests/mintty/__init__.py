"""mintty's own tests, which tests/runner.py runs after esctest2's.

The tests are written in esctest2's style: classes whose methods named
test_* write control sequences with esctest2's esccmd and escio modules,
and check mintty's replies with escutil's assertions. The runner resets
the terminal with RIS before each test. Classes with needs_keyboard = True
press keys in this window, and run only with the runner's --keyboard.
"""

from mintty import combining, deccara, exiting, keyboard, protection, reports, sixel, tabs

TEST_CLASSES = [
    reports.DECRQMTests,
    reports.DECRQSSTests,
    reports.DSRTests,
    reports.XTSAVETests,
    combining.CombiningTests,
    deccara.DECCARATests,
    protection.ProtectionTests,
    sixel.SixelTests,
    exiting.ExitTests,
    keyboard.KeyboardTests,
    tabs.TabTests,
]
