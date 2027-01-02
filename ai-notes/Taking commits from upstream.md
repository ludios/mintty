# Taking commits from upstream

`prime` is this fork's branch. Upstream is https://github.com/mintty/mintty, the remote `origin` in the user's checkout (check `git remote -v`). On 2026-12-25, prime was rebased onto upstream e04e534b910d (3.8.4 plus one commit), so all upstream commits up to there are in prime, and `git log origin/master..prime` lists the fork's own commits.

Later that day, the history of prime was cleaned up without changing the tree: the 154 commits e04e534b910d..5110f512973a became the 70 commits e04e534b910d..41b631b530fd. Fix-ups were folded into the commits that they fix, commits that were reverted later are gone, and messages were rewritten (without the pasted prompts and reviews; wrong claims were corrected).

Keep these two branches (and push them to `gh`, the fork's remote, if prime gets force-pushed), because `ai-code-reviews/`, `~/.ai-code-reviews/` and old sessions cite commit IDs that only they have:

- `prime-before-rebase-2026-12-25`: prime before the rebase.
- `prime-before-cleanup-2026-12-25`: prime after the rebase, before the cleanup. It has the full old messages.

To find what became of a commit on `prime-before-cleanup-2026-12-25`, run:

	git range-diff -s e04e534b910d..prime-before-cleanup-2026-12-25 e04e534b910d..41b631b530fd

`=` and `!` pair an old commit with its new one, whose subject may differ. `<` marks an old commit without a counterpart: it was folded into another commit (use `git blame` or `git log -S` on a line that it added), or dropped along with the commit that reverted it, e.g. e96d06f5c159. For a commit on `prime-before-rebase-2026-12-25`, first search for its subject line in `git log prime-before-cleanup-2026-12-25`.

Few cited IDs are on neither branch, e.g. def45a470ff2, an earlier version of 9f8c7087a395.

## Procedure

- If upstream has a few new commits: `git fetch origin`, then pick them with `git cherry-pick -x`, oldest first, on a new branch in a separate worktree, so that other sessions' work in the main checkout is undisturbed. Afterwards, in the main checkout on prime: `git merge --ff-only BRANCH`.
- If the user asks for a rebase: do it in a worktree too, on a copy of prime. Merge the new upstream commits into the old prime in a second worktree, and compare the two trees at the end: each difference must be intended. Move prime only while all other sessions are idle.
- `git rerere` is on in the user's checkout, and applies old conflict resolutions silently. Look at each one again, because it could be from a time when prime's side was right.
- A commit can merge without a conflict and still be wrong. In the December 2026 rebase, upstream had moved `free(text)` in `win_text` (prime doesn't allocate that text, so it would have freed the caller's buffer), and had added a use of `cfg.bloom`, which prime has removed.
- Before moving prime: build it in the winvm VM (see `.claude/skills/winvm/SKILL.md`), and run `tests/run-in-winvm`.
- Read each upstream commit as critically as our own code, and get the batch reviewed (`review-commits`). Prime has fixes on top of these upstream commits: 7f6959e66d9b (a program's output could make the image painter write out of bounds), 11dd283dd77f, fef40b19e2ee (it replaced the emoji data of Unicode 18.0 with older data), d794720b4b34 (it let any program's output start a print job on the default printer), 114e746136ad (with a closed pty, it took unrelated processes for the terminal's own).

## Not in upstream's master yet (checked 2027-01-01, at e04e534b910d)

- Pull request 1390, `WSLENV`: prime has it (1c035b07a763), and also avoids adding the names twice (d5ac02ab3499).
- Pull request 1390, freeze on Ctrl+C during long output of `wsl.exe`: not taken; whether prime freezes wasn't tested. The patch merges, but its early `return` in `child_write` skips prime's `sent_partial_line`.
- Issue 1391 (IME window at a wrong place): fixed in prime (ef75540c4624, 1e742b9ff74e). The cause is that `win_set_ime(false)`, called on Enter (`KeyAlphaMode`), clears `IME_CMODE_NATIVE`, and Google Japanese Input doesn't set it again when it is opened. Microsoft's IME does, so the bug doesn't show there. With `KeyAlphaMode=no` it doesn't appear.
- Issue 1392 (mintty inside SuperPuTTY doesn't follow the size of its tab): upstream is still looking for a way to recognize that case.

## Where conflicts come from

- `src/wintext.c`, self-drawn symbols: prime draws with cached pens and brushes (`selfdraw_get_pen`, `selfdraw_get_brush`), has `mosaic`/`rect12` instead of upstream's per-range tables, puts tables in `{ }` blocks instead of under `#if CYGWIN_VERSION_API_MINOR >= 74`, and doesn't allocate a dummy `text` buffer for self-drawn runs. Write new upstream helpers in prime's style.
- `boxline` in `src/wintext.c`: upstream 3.8.4 also fills rectangles now (c367dc6f1503), but leaves out the corners of ┏ ┘ ╬ and the like; prime extends the strokes to fill them. To check it, compare screenshots of U+2500..U+257F with those of upstream 6696ab14fdb9, which still drew these lines with a pen: at font heights 9, 14 and 24, all pixels were equal.
- `wiki/Changelog.md`: prime's entries are in the section on top, above upstream's newest release.
- Error handling in `child.c`, `config.c`, `printers.c`, `textprint.c`, `winimg.c`, `winmain.c`: upstream fixed most of what prime had fixed, in its own way (114e746136ad); prefer upstream's side, and keep only what it lacks.
- Bloom: prime removed it; skip upstream changes to it.

## Taken as upstream wrote it, with known weak spots

The reviews of 776c009d47f7..9fdd52679619 (in `~/.ai-code-reviews/*/776c009d47f7*..9fdd52679619*`) found these in upstream's code; none is fixed in prime, because they are upstream's design to change:

- `IMEFocusFix` (68d122debd05): a token bit stays armed until its notification comes, so a later manual IME switch can be undone; "Microsoft-IME" is matched by a localized display name; `1 << wp` and `1 << mode` shift by unchecked values; with the default empty setting, focus-in doesn't restore the conversion mode any more.
- `KeyAlphaMode` (b9a919006144): the IME isn't reset at prompts of shells that turn on application cursor keys or keypad mode (zsh with `smkx`).
- OSC 12 and OSC 112 with `IMECursorColour` set (11dd283dd77f): they go to the colour of the IME state at that moment, so a set and its reset can hit different colours.
- DECSET 7720 (6e2c1bd70c96): characters that the font draws (`BoxDrawing` off) get two cells but a one-cell glyph; DEC Special Graphics line characters stay narrow; non-BMP symbols are widened only if self-drawn.
- `copy_rect` (7f6959e66d9b): DECCRA moves an image instead of copying it, and an image that only partly overlaps the rectangle moves as a whole.
