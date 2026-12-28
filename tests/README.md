# mintty's tests

These tests run inside a real mintty window. They write control sequences
to the terminal and read mintty's replies (and, for the keyboard tests,
press keys and read the bytes that mintty sends), so they test the built
program from the outside, without any test hooks in mintty.

- `esctest2/` is an unmodified copy of [esctest2](https://github.com/ThomasDickey/esctest2),
  Thomas E. Dickey's xterm conformance tests (GPL version 2; see
  `esctest2/LICENSE`), at commit 2798f121 (2026-09-13). It reads the screen
  back one cell at a time with DECRQCRA, and uses DECRQSS, DECRQM, CPR and
  other reports.
- `mintty/` has mintty's own tests, in esctest2's style: replies to DECRQM
  and DECRQSS, XTSAVE/XTRESTORE, DECCARA/DECRARA, erasing around
  protected cells, the size of sixel images, the output of a program that
  has exited, combining characters and the limits for their number, key
  presses, and windows with tabs (`tabs.py`, which opens windows of its
  own, presses keys in them and looks at the pixels of their lists).
- `runner.py` runs both suites, and compares each test's outcome with
  `expected-failures.txt`.
- `run-in-winvm` builds this tree in the winvm Windows VM and runs
  `runner.py` there.

## Running

On this Linux machine, with the winvm VM (see `.claude/skills/winvm/SKILL.md`):

```sh
tests/run-in-winvm               # all tests except the keyboard tests; about 5 minutes
tests/run-in-winvm --keyboard    # also the keyboard tests
tests/run-in-winvm --suite mintty --include DECRQSS
```

To finish in under two minutes, run disjoint parts at the same time, each
with its own `--name`. Because no part runs all tests, none reports `STALE`.

```sh
tests/run-in-winvm --name t1 --suite esctest2 --include '^DEC[A-R]' &
tests/run-in-winvm --name t2 --suite esctest2 --include '^DEC[^A-R]' &
tests/run-in-winvm --name t3 --suite esctest2 --include '^(D(?!EC)|[A-CE-Q])' &
tests/run-in-winvm --name t4 --suite esctest2 --include '^[^A-Q]' &
tests/run-in-winvm --name t5 --suite mintty &
wait
```

The guest needs Cygwin's `python3` package, which `run-in-winvm` installs
if it is missing. `--keyboard` presses keys in the test's window. The VM's
desktop and keyboard focus are shared with other sessions, so
`run-in-winvm` leaves the keyboard tests out while any other mintty runs in
the VM, and each key press first checks that the foreground window is the
test's window.

To use a VM other than the shared one, set `WINVM` to a copy of the
`winvm` tool that runs it, and `WINVM_SSH_CONFIG` to that VM's
`ssh_config`.

On Windows, with Cygwin's `python3`, in a mintty built from this tree and
started with `-o Padding=1` (see `run-in-winvm` for the reason):

```sh
python3 tests/runner.py --results /tmp/results.txt [--keyboard]
```

Don't touch the keyboard or mouse during `--keyboard`.

## Results

The results file has one line per test: a status, the test's name, and,
for a test that failed, the first line of the error. Next to it are the
logs of both suites (`*-esctest2.log` has esctest2's tracebacks).

| Status  | Meaning                                                      |
|:--------|:-------------------------------------------------------------|
| `PASS`  | passed                                                       |
| `FAIL`  | failed, and isn't in `expected-failures.txt`                 |
| `XFAIL` | failed, as `expected-failures.txt` expects                   |
| `XPASS` | passed, although `expected-failures.txt` lists it            |
| `SKIP`  | didn't run (e.g. a keyboard test without `--keyboard`)       |
| `STALE` | `expected-failures.txt` lists a test that doesn't exist      |
| `ERROR` | the runner itself failed                                     |

The last line starts with `done:` and counts each status. The run counts
as passed if there is no `FAIL`, `XPASS`, `STALE` or `ERROR`.
`*-mintty.log` has every reply that mintty's own tests read, and the
traceback of each failure.

After fixing a bug, remove its tests from `expected-failures.txt`: they
show up as `XPASS`. A test that fails because of a bug that won't be fixed
right away goes into `expected-failures.txt`, with the reason.

## How esctest2 runs here

`runner.py` runs `esctest2/esctest/esctest.py` with
`--expected-terminal=xterm`, because mintty follows xterm in the details
that esctest2 makes depend on the terminal, such as the sign of DECRQCRA's
checksum. esctest2 marks some tests as known xterm bugs; when mintty fails
such a test, it counts as failed here, and when mintty passes it (esctest2
then says "Should have failed"), it counts as passed.

To update the copy, replace `esctest2/` with the new `esctest/`, `LICENSE`
and `README.txt`, change the commit above, and run the tests to update
`expected-failures.txt`.
