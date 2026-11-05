#!/usr/bin/env python3
"""Run mintty's tests inside the mintty window that this program runs in.

The tests talk to mintty through this program's terminal: they write
control sequences (and, for the keyboard tests, send key presses) and read
what mintty sends back. Two suites run, one after the other:

- esctest2: tests/esctest2 is an unmodified copy of Thomas E. Dickey's
  xterm conformance tests. They run in a child process, which writes a log
  that this program reads once the child has exited.
- mintty: mintty's own tests, the classes in tests/mintty/__init__.py's
  TEST_CLASSES, which run in this process.

Each test's outcome is compared with tests/expected-failures.txt. The
results file gets one line per test (esctest2's once esctest2 has ended,
mintty's as they end), and then a last line that starts with "done:". The
exit status is 0 if every test that ran passed or failed as expected, and
1 otherwise.

Run this from a mintty that was built from this tree, for example
    mintty -e python3 tests/runner.py --results /tmp/results.txt
tests/run-in-winvm does that in the winvm Windows VM.
"""

import argparse
import os
import re
import subprocess
import sys
import termios
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
ESCTEST_DIR = os.path.join(HERE, "esctest2", "esctest")
EXPECTED_FAILURES = os.path.join(HERE, "expected-failures.txt")

# The outcome of running one test.
PASS = "pass"
FAIL = "fail"
SKIP = "skip"

# The statuses in the results file, in the order of the "done:" line.
STATUSES = ("PASS", "FAIL", "XFAIL", "XPASS", "SKIP", "STALE", "ERROR")

# Prefixes that esctest2 puts before each line of the traceback of a test
# that one of its terminal-specific decorators expected to fail.
ESCTEST_LINE_PREFIX = re.compile(r"^(KNOWN BUG|EXPECTED FAILURE \(MISSING OPTION\)): ")


def read_expected_failures(path):
    """Read the list of tests that are expected to fail.

    path: a file with one test per line: the test's full name (such as
      "esctest2/DECRQMTests.test_DECRQM"), whitespace, and the reason.
      Empty lines and lines that start with "#" are ignored.

    Returns a dict from full test name to reason.
    """
    expected = {}
    with open(path, encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            fields = line.split(None, 1)
            if len(fields) < 2:
                raise ValueError("%s:%d: no reason after the test name" % (path, number))
            name, reason = fields
            if name in expected:
                raise ValueError("%s:%d: %s is listed twice" % (path, number, name))
            expected[name] = reason
    return expected


def single_line(text):
    """Make some text fit on one line of the results file.

    text: e.g. an exception's message, which may span lines or contain
      control characters from the terminal.

    Returns the first line, with control characters escaped, cut at 300
    characters.
    """
    first = text.split("\n", 1)[0]
    escaped = "".join(c if c.isprintable() else repr(c)[1:-1] for c in first)
    return escaped[:300]


def exception_line(lines):
    """Find the exception message of the last traceback in some log lines.

    lines: lines of a log, without their line ends.

    Returns the first line of the message (such as "esctypes.TestFailure:
    Test failed: ..."), or None if the lines contain no traceback.
    """
    start = None
    for i, line in enumerate(lines):
        if line.startswith("Traceback (most recent call last):"):
            start = i
    if start is None:
        return None
    for line in lines[start + 1:]:
        if line and not line[0].isspace():
            return line
    return None


def parse_esctest_log(text):
    """Find each test's outcome in esctest2's log.

    text: the log that esctest.py wrote with --logfile, at the default
      verbosity.

    Returns a list of (test name, outcome, detail), in the order in which
    the tests ran. A test that esctest2's decorators expect xterm to fail
    counts as passed when it passes here, and as skipped when esctest2
    doesn't even try it.
    """
    results = []
    for block in re.split(r"^Run test: ", text, flags=re.M)[1:]:
        name, _, body = block.partition("\n")
        lines = [ESCTEST_LINE_PREFIX.sub("", line) for line in body.split("\n")]
        message = exception_line(lines)
        outcome, detail = FAIL, "no outcome in esctest2's log"
        for line in lines:
            if line == "Passed.":
                outcome, detail = PASS, ""
                break
            if line.startswith("Skipped because") or (
                    line.startswith("Fails as expected: ") and line.endswith("(not trying)")):
                outcome, detail = SKIP, line
                break
            if line.startswith("*** TEST ") or line.startswith("Fails as expected: "):
                outcome, detail = FAIL, message or line
                if message and message.startswith("esctypes.InternalError: Should have failed"):
                    outcome, detail = PASS, "passes, although esctest2 expects xterm to fail it"
                break
        results.append((name, outcome, detail))
    return results


def esctest_run_problem(text):
    """Check whether esctest2 ran to its end.

    text: esctest2's log.

    Returns None if it did, else what went wrong. esctest2 catches an
    exception that stops its run, logs it, and still exits with 0.
    """
    lines = text.split("\n")
    if "Failed with traceback:" in lines:
        start = lines.index("Failed with traceback:")
        return "esctest2 stopped: %s" % exception_line(lines[start:])
    if not any(re.match(r"\*\*\* \d+ tests? passed", line) for line in lines):
        return "esctest2's log has no summary, so esctest2 stopped before its end"
    return None


def run_esctest2(include, log_path):
    """Run esctest2's tests in a child process on this terminal.

    include: a regular expression; only the tests whose name
      ("Class.method") contains a match run.
    log_path: the file where esctest2 writes its log.

    Returns a list of (full test name, outcome, detail).
    """
    command = [
        sys.executable, os.path.join(ESCTEST_DIR, "esctest.py"),
        "--expected-terminal=xterm",
        "--options", "xtermWinopsEnabled",
        "--logfile=" + log_path,
        "--no-print-logs",
        "--timeout=1",
        "--include=" + include,
    ]
    status = subprocess.run(command, check=False).returncode
    with open(log_path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    results = [("esctest2/" + name, outcome, detail)
               for name, outcome, detail in parse_esctest_log(text)]
    problem = esctest_run_problem(text)
    if status != 0:
        problem = "esctest.py exited with status %d" % status
    if problem:
        results.append(("esctest2/(run)", FAIL, problem))
    return results


def run_one(modules, name, method):
    """Reset the terminal, and run one test.

    modules: a dict of the modules that run_mintty_tests imported, by name.
    name: the test's name, for the log.
    method: the bound test method.

    Returns (outcome, detail).
    """
    esclog, escutil, esctypes = modules["esclog"], modules["escutil"], modules["esctypes"]
    esclog.LogInfo("Run test: " + name)
    try:
        modules["terminal"].reset()
        escutil.gHaveAsserted = False
        method()
        escutil.AssertAssertionAsserted()
    except esctypes.InsufficientVTLevel as e:
        return SKIP, str(e)
    except Exception as e:
        esclog.LogError(traceback.format_exc())
        return FAIL, traceback.format_exception_only(type(e), e)[0].strip()
    return PASS, ""


def run_mintty_tests(include, keyboard, log_path):
    """Run mintty's own tests in this process.

    include: a regular expression; only the tests whose name
      ("Class.method") contains a match run.
    keyboard: whether the tests that send key presses may run.
    log_path: the file where the tests' reads and failures get logged.

    Yields (full test name, outcome, detail) as each test ends.
    """
    sys.path.insert(0, ESCTEST_DIR)
    import esc
    import escargs
    # esccmd and escutil import each other; that works only if esccmd is first.
    import esccmd  # noqa: F401
    import escio
    import esclog
    import esctypes
    import escutil
    import mintty
    from mintty import terminal

    # Verbosity 3 logs every reply that escio reads.
    escargs.args = escargs.parser.parse_args(
        ["--logfile=" + log_path, "--timeout=1", "--expected-terminal=xterm", "--v=3"])
    esc.vtLevel = escargs.args.max_vt_level
    escio.Init()
    modules = {"esclog": esclog, "escutil": escutil, "esctypes": esctypes, "terminal": terminal}

    for test_class in mintty.TEST_CLASSES:
        instance = test_class()
        for method_name in sorted(n for n in dir(test_class) if n.startswith("test_")):
            name = test_class.__name__ + "." + method_name
            if not re.search(include, name):
                continue
            if getattr(test_class, "needs_keyboard", False) and not keyboard:
                yield "mintty/" + name, SKIP, "keyboard tests are off (--keyboard)"
                continue
            outcome, detail = run_one(modules, name, getattr(instance, method_name))
            yield "mintty/" + name, outcome, detail


def compare(name, outcome, expected):
    """Compare a test's outcome with the expected failures.

    name: the test's full name.
    outcome: PASS, FAIL or SKIP.
    expected: the dict from read_expected_failures.

    Returns the status: "PASS", "FAIL" (failed, but not expected to),
    "XFAIL" (failed as expected), "XPASS" (passed, but expected to fail)
    or "SKIP".
    """
    if outcome == SKIP:
        return "SKIP"
    if name in expected:
        return "XFAIL" if outcome == FAIL else "XPASS"
    return "FAIL" if outcome == FAIL else "PASS"


def write_line(out, counts, status, name, detail):
    """Write one line of the results file, and count its status.

    out: the results file.
    counts: a dict from status to how many lines have it so far.
    status: one of STATUSES.
    name: the test's full name.
    detail: why the test failed or was skipped, or "".
    """
    counts[status] = counts.get(status, 0) + 1
    if status in ("FAIL", "XFAIL") and not detail:
        detail = "(no message)"
    out.write("%-5s %s%s\n" % (status, name, "  " + single_line(detail) if detail else ""))
    out.flush()


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0], allow_abbrev=False)
    parser.add_argument("--results", required=True,
                        help="file to write the results to; the logs go next to it")
    parser.add_argument("--include", default=".*",
                        help="regular expression for the names (Class.method) of tests to run")
    parser.add_argument("--suite", choices=("all", "esctest2", "mintty"), default="all",
                        help="which suite to run (default: both)")
    parser.add_argument("--keyboard", action="store_true",
                        help="run the tests that send key presses to this window")
    args = parser.parse_args()

    stem = os.path.splitext(args.results)[0]
    counts = {}
    with open(args.results, "w", encoding="utf-8") as out:
        saved_mode = None
        try:
            expected = read_expected_failures(EXPECTED_FAILURES)
            saved_mode = termios.tcgetattr(sys.stdin.fileno())
            ran = set()
            suites = []
            if args.suite in ("all", "esctest2"):
                suites.append(run_esctest2(args.include, stem + "-esctest2.log"))
            if args.suite in ("all", "mintty"):
                suites.append(run_mintty_tests(args.include, args.keyboard, stem + "-mintty.log"))
            for results in suites:
                for name, outcome, detail in results:
                    ran.add(name)
                    write_line(out, counts, compare(name, outcome, expected), name, detail)
            if args.include == ".*" and args.suite == "all":
                for name in sorted(set(expected) - ran):
                    write_line(out, counts, "STALE", name, "listed in expected-failures.txt, but no such test ran")
        except Exception:
            counts["ERROR"] = counts.get("ERROR", 0) + 1
            for line in traceback.format_exc().rstrip().split("\n"):
                out.write("ERROR %s\n" % line)
        finally:
            if saved_mode is not None:
                termios.tcsetattr(sys.stdin.fileno(), termios.TCSADRAIN, saved_mode)
            sys.stdout.write("\x1bc")
            sys.stdout.flush()

        summary = ", ".join("%d %s" % (counts[s], s) for s in STATUSES if s in counts)
        out.write("done: %s\n" % summary)
    print(summary)
    return 1 if any(counts.get(s) for s in ("FAIL", "XPASS", "STALE", "ERROR")) else 0


if __name__ == "__main__":
    sys.exit(main())
