"""Tests of what mintty does when the program in it exits."""

import os
import subprocess
import tempfile

from escutil import AssertEQ, AssertTrue

# The program that this tree builds.
MINTTY = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../bin/mintty.exe")


class ExitTests(object):

    def test_Exit_ShowsAllOutputFirst(self):
        """mintty shows (and logs) all output of a program that has exited.

        The output is large, but fits into the pty, so that the program exits
        long before mintty has shown it.
        """
        output = b"".join(b"line %05d of the output\n" % line for line in range(12000))
        with tempfile.TemporaryDirectory() as directory:
            source, log = os.path.join(directory, "source"), os.path.join(directory, "log")
            with open(source, "wb") as file:
                file.write(output)
            subprocess.run([MINTTY, "--window", "hide", "--hold", "never", "--log", log,
                            "--exec", "cat", source], check=True, timeout=30)
            with open(log, "rb") as file:
                logged = file.read().replace(b"\r\n", b"\n")
        AssertEQ(len(logged), len(output))
        AssertTrue(logged == output)
