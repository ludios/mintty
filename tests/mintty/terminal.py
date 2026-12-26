"""Reading from the terminal for mintty's own tests, beyond esctest2's escio.

The terminal is this process's standard input, which escio.Init has put
into raw mode. log_of_hidden_mintty starts another one.
"""

import os
import re
import select
import subprocess
import sys
import tempfile
import time

import esccmd
import escio
import escutil
from esc import ESC
from esctypes import Rect

# The reply to Primary DA (CSI c).
DA_REPLY = re.compile(rb"\x1b\[\?[0-9;]*c")

# The program that this tree builds.
MINTTY = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../bin/mintty.exe")


def log_of_hidden_mintty(output):
    """Let a program write to another mintty, which has a hidden window, and exit.

    output: the bytes that the program writes.

    Returns the bytes that this mintty has logged. Raises
    subprocess.CalledProcessError if it crashed.
    """
    with tempfile.TemporaryDirectory() as directory:
        source, log = os.path.join(directory, "source"), os.path.join(directory, "log")
        with open(source, "wb") as file:
            file.write(output)
        subprocess.run([MINTTY, "--window", "hide", "--hold", "never", "--log", log,
                        "--option", "Locale=C", "--option", "Charset=UTF-8",
                        "--exec", "cat", source], check=True, timeout=30)
        with open(log, "rb") as file:
            return file.read()


def read_some(timeout):
    """Read what input is there, waiting for some if there is none yet.

    timeout: the number of seconds to wait.

    Returns the bytes read, or b"" if none came in time. Raises EOFError
    if the terminal is gone.
    """
    fd = sys.stdin.fileno()
    if not select.select([fd], [], [], max(timeout, 0))[0]:
        return b""
    data = os.read(fd, 1024)
    if not data:
        raise EOFError("the terminal is gone")
    return data


def read_until(pattern, timeout):
    """Read input until it contains a match of a pattern.

    pattern: a compiled bytes regular expression.
    timeout: the number of seconds to wait for the match.

    Returns all bytes read, including any that came after the match in the
    same read. Raises TimeoutError if no match came in time.
    """
    data = b""
    deadline = time.monotonic() + timeout
    while not pattern.search(data):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("timed out waiting for %r; got %r" % (pattern.pattern, data))
        data += read_some(remaining)
    return data


def read_until_quiet(first_timeout, quiet, limit=3.0):
    """Read input until none comes for a while.

    first_timeout: the number of seconds to wait for the first byte.
    quiet: the number of seconds without input that ends the reading.
    limit: the number of seconds after which the reading ends anyway.

    Returns all bytes read: b"" if nothing came within first_timeout.
    """
    data = b""
    deadline = time.monotonic() + limit
    chunk = read_some(first_timeout)
    while chunk and time.monotonic() < deadline:
        data += chunk
        chunk = read_some(min(quiet, deadline - time.monotonic()))
    return data + chunk


def cell_sum(point):
    """Read a cell's character code plus its attribute values, from DECRQCRA.

    point: the cell's position (1-based).

    Returns the sum as mintty computes it (see sum_rect in src/termout.c),
    before negating it for the reply.
    """
    reply = escutil.GetChecksumOfRect(Rect(point.x(), point.y(), point.x(), point.y()))
    return -reply & 0xFFFF


def sync():
    """Wait until mintty has processed everything written so far.

    Drops any input that came before the reply to Primary DA, such as a
    late reply that an earlier test no longer waited for.
    """
    esccmd.DA()
    read_until(DA_REPLY, 5)


def reset():
    """Reset the terminal, and drop input that earlier tests left.

    ESC < first leaves VT52 mode, where RIS would not work; mintty ignores
    it in ANSI mode.
    """
    escio.Write(ESC + "<")
    esccmd.RIS()
    sync()
