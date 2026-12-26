"""Tests of what mintty does when the program in it exits."""

from escutil import AssertEQ, AssertTrue
from mintty.terminal import log_of_hidden_mintty


class ExitTests(object):

    def test_Exit_ShowsAllOutputFirst(self):
        """mintty shows (and logs) all output of a program that has exited.

        The output is large, but fits into the pty, so that the program exits
        long before mintty has shown it.
        """
        output = b"".join(b"line %05d of the output\n" % line for line in range(12000))
        logged = log_of_hidden_mintty(output).replace(b"\r\n", b"\n")
        AssertEQ(len(logged), len(output))
        AssertTrue(logged == output)
