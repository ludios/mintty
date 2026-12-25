# Decisions by the user

- Work on, and commit to, `prime` in the user's checkout itself, not in a worktree in /tmp, because the user wants to see the work in the repo as it happens (2026-11-05). AGENTS.md tells how to commit there without other sessions' changes. Exceptions: rebases and upstream picks (see `Taking commits from upstream.md`).
- The tests (`tests/`, 2026-11-05) are black-box tests in a real mintty window in the winvm VM, not a headless build with stubs; they use Cygwin's Python 3, have an unmodified copy of esctest2 in the repo, and include keyboard tests. The first version leaves out checks of the rendering.
	- Other test data that was considered, for a headless test: libvterm `t/*.test`, vt100-rust's fixtures, xterm.js's `escape_sequence_files` (all MIT). `ucs-detect` tests Unicode widths; `vttest` is for the eye.
- "no GDI sync stuff or anything that makes rendering much slower" (2026-07-12). Two changes had just been undone for that reason: a `GdiFlush` before each direct fill (now there is one per buffered frame), and drawing the horizontal and vertical strokes of box characters with a pen (they are filled rectangles).
- `DisplayBuffering` stays on by default: it proved to be very good for PgDn/PgUp in `tig` in the nixpkgs repository (2026-07-07).
