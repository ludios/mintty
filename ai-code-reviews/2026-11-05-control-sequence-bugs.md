<!-- Model-output: Claude Opus 5.5 -->

# Bugs found around mintty's control-sequence reports

Date: 2026-11-05. These bugs turned up around three fixes: 7d918a17
(DECRQM 2026) and 352be3c7 (DECRQSS SGR colours), whose bugs ucs-detect's
published mintty 3.8.3 results exposed, and 12a87ff3 (DECRQM of the modes
in SuppressDEC), which a review of the first two asked for. Five reviewers
(claude-opus-5-5, claude-mythos-5-1, gpt-6-astra, gpt-6.1-sol, gpt-5.6-sol)
reviewed `bcc908ff..352be3c7`, that is 7d918a17 and 352be3c7, and reported
older bugs in the neighbouring code. The same reviewers then reviewed the
first version of this file (710e8b06; its commit message wrongly names the
range as `7d918a17..352be3c7`), corrected several claims, and found more
bugs. Findings 1 to 12 come from those two reviews. Findings 13 to 19
come from running esctest2 inside mintty later (see "Found by esctest2").

How this was checked:

- Every finding below was re-checked by reading the code at b0d10446.
  "Confirmed" means the code clearly does what the finding says.
  "Plausible" means the reading supports it, but it depends on timing or
  on other code, and nobody has seen it happen.
- For findings 1 to 12, nothing was run in mintty. gpt-6-astra and
  gpt-6.1-sol report that they reproduced some of them by extracting
  mintty's functions into small C programs; this file says so where it
  matters. Since then, tests/mintty has tests for findings 1, 2, 3, 5, 7
  and 8, which fail in mintty as described.
- Line numbers are those at b0d10446; the source files they refer to were
  unchanged at deb80122.

## Summary

- **The most visible bug is finding 1.** Since 17c183b7 (not released
  yet), the cursor-style report gives 7 for the blinking box cursor, and
  DECSCUSR 7 now means "restore the configured style". A program that
  saves and restores the cursor style changes it.
- **Several reports don't round-trip.** A program that saves state with a
  report and later restores it with the reported value gets a different
  state (findings 1, 2, 5, 6, 9, 10).
- **DECCARA has many bugs** (finding 3), but programs rarely use it.
- **esctest2 found more** (findings 13 to 19), once it ran in mintty
  (`tests/run-in-winvm`). The most visible are LF/NEL/RI outside the
  left/right margins (13) and the colour parsing (16, 17).

## Findings, most important first

### 1. DECRQSS for DECSCUSR (cursor style) reports values that restore a different style — medium, confirmed

`src/termout.c:4476`.

The report is `cursor_type * 2 + 1 + !(cursor_blinks & 1)`, where the
first term is 0 when `cursor_type` is -1 (the configured style).

- **Blinking box (regression from 17c183b7, 2026-08-29, not released):**
  17c183b7 moved the box cursor from DECSCUSR 7/8 to 11/12 and made 7 mean
  "restore the configured style". The report still gives 7 for the
  blinking box, so after `CSI 11 SP q`, replaying the report (`CSI 7 SP
  q`) restores the configured cursor instead. The steady box is still
  reported as 8, which the setter still maps to the steady box.
- **Configured style (older):** before any DECSCUSR, `cursor_type` and
  `cursor_blinks` are both -1, and the report gives 1 (blinking block).
  The default configuration is a line cursor (`config.c:76`, `CUR_LINE`).
  Replaying the report changes it to a blinking block. Reporting 0 would
  round-trip, because DECSCUSR 0 sets -1.
- **Blink interval (older):** mintty's DECSCUSR takes the blink interval
  of a blinking style as a second parameter (`CSI 1;100 SP q`), but the
  report leaves it out, so replaying the report sets the interval to the
  missing parameter (0). The setter stores the interval only for blinking
  styles, so only those need it in the report.

Fix: report 11 for the blinking box, 0 for -1, and the interval for
blinking styles when one was given.

### 2. DECRQM for DECANM (mode 2) depends on the character sets; XTSAVE/XTRESTORE can then switch to VT52 mode — medium, confirmed

`src/termout.c:2797` (`get_mode`), `src/termout.c:2493` (`set_modes`),
`src/termout.c:3378`-`3389` (XTSAVE, XTRESTORE).

`get_mode` answers 2 (reset, meaning VT52 mode) whenever any of G0..G3
is not US-ASCII. That copies a side effect of DECSET 2, which designates
US-ASCII into G0..G3, but it doesn't say whether mintty is in VT52 mode.
After the very common `ESC ( 0` (DEC line drawing into G0), DECRQM `?2`
says "VT52 mode", although mintty is in ANSI mode.

XTSAVE gets the value to save from `get_mode`, and XTRESTORE calls
`set_modes(val & 1)` with the saved value. So `CSI ? 2 s` after `ESC ( 0`
saves 2, and `CSI ? 2 r` then calls `set_modes(false)`, which really
enters VT52 mode (`term.vt52_mode = 1`, autowrap off). From then on the
program's ANSI output is parsed as VT52.

Fix: answer from `term.vt52_mode`. That alone isn't enough for XTRESTORE:
the saved value would then be 1, and `set_modes(true)` for mode 2
designates US-ASCII into G0..G3, which changes the character sets that
the program had designated. XTRESTORE of mode 2 should only switch
`vt52_mode`, or XTSAVE should not save mode 2.

### 3. DECCARA/DECRARA: wrong colours, a self-cancelling underline, and unrecognised colour forms — medium-low, confirmed

`src/termout.c:3810`-`3933` (DECCARA `CSI Pt;Pl;Pb;Pr;Ps... $ r` and
DECRARA `... $ t`). Programs rarely use these.

- **ANSI colours stored as palette colours:** for 30..37 and 40..47,
  DECCARA stores palette indexes 0..7 (`term.csi_argv[i] - 30`,
  `src/termout.c:3876`), not `ANSI0 + n` / `BG_ANSI0 + n` as SGR does
  (`src/termout.c:2310`, `:2375`). The 90..97/100..107 cases right below
  do use `ANSI0`/`BG_ANSI0`. Effects: bold-as-colour brightens only the
  ANSI and default colours, never palette colours
  (`src/wintext.c:3622`), so `CSI 1;1;5;10;1;31 $ r` renders dull red
  where `CSI 1;31 m` renders bright red; and `CSI 1;1;5;10;41 $ r` uses
  palette colour 1 instead of the separately configurable ANSI background
  colour (#1151).
- **A second colour overwrites the first:** every colour case assigns
  `ac = ...` instead of combining. In `CSI 1;1;1;1;91;104 $ r` the
  background replaces the foreground in `ac`; both colour fields are
  cleared (`a2`), so the foreground becomes palette colour 0. gpt-6-astra
  reproduced fg 0 and bg 284 instead of fg 265 and bg 284.
- **Underline cancels itself:** `4` adds `ATTR_UNDER` to `a1` (set) and
  `UNDER_MASK`, which includes `ATTR_UNDER`, to `a2` (clear). The step
  "withdraw cancelled changes" (`a1 &= ~a2`) then removes `ATTR_UNDER`
  from `a1`, so DECCARA `4` removes underlining instead of setting it,
  and DECRARA `4` (which uses only `a1`) does nothing.
- **Semicolon colour forms are not recognised:** only `38:5:n` and
  `48:5:n` (`38 | SUB_PARS`) are handled. In `38;5;n`, the 38 matches no
  case, the 5 sets blink, and n is applied as an attribute of its own
  (e.g. `38;5;1` sets blink and bold).
- **`0` drops earlier colour masks:** `when 0: a2 = ...` replaces `a2`
  instead of adding to it, so in `...;31;0 $ r` the colour field is no
  longer cleared, but `ac` still holds the colour, which then gets ORed
  into the old colour index.
- **Shadow:** DECCARA takes `1:1` for shadow, while SGR uses `1:2`.

Fix: use `ANSI0`/`BG_ANSI0`, keep separate fg and bg values, exclude the
bits being set from the "withdraw cancelled changes" step, handle the
semicolon forms as SGR does, `|=` for `0`, and `1:2` for shadow.

### 4. A synchronized-output suspension is shortened by the updates skipped just before it — low, plausible

`src/wintext.c:2095`-`2119` (`do_update`).

`do_update` counts skipped updates in a row in `update_skipped`, for any
reason: DisplaySpeedup during fast output, an iconic window, or a
suspension. It increments the counter first, and skips while
`update_skipped * update_timer < term.suspend_update`, i.e. while the
counter is at most 9 for the 150 ms of DECSET 2026 (16 ms timer). The
counter is not reset when a suspension begins. So a suspension that
begins after k skipped updates lasts about (9 - k) × 16 ms instead of
about 144 ms:

- DisplaySpeedup skips while `update_skipped < cfg.display_speedup`, so
  k is at most 5 with the default DisplaySpeedup=6 (suspension ≥ 64 ms),
  and at most 8 with DisplaySpeedup=9 (suspension 16 ms). Fast output is
  when DisplaySpeedup skips and when programs use synchronized output.
- An iconic window keeps skipping without limit, so a suspension that
  begins right after the window is restored can end at the next update.
- A second DECSET 2026 near the end of a suspension doesn't extend it.

Related: while the window is iconic and progress detection is off,
`do_update` returns before it clears `suspend_update`
(`src/wintext.c:2099`), so the suspension doesn't expire, and since
7d918a17 DECRQM `?2026` keeps answering 1 until the window is restored.

Fix: store a deadline (a monotonic time) when a suspension begins, and
compare against it; to keep DECRQM right, `get_mode` would also have to
check the deadline, not only `do_update`.

### 5. CSI sequences with more than 32 parameters corrupt the 32nd; long DECRQSS SGR reports hit this — medium-low, confirmed

`src/termout.c:5979`-`6000` (the CSI parameter parser), `term.h:605`
(`uint csi_argv[32]`).

Once `csi_argc` is 32, `;` and `:` no longer advance, and the digits of
all later parameters go into `csi_argv[31]`. After a `;` they are
appended to its value until it overflows; after a `:`, which sets
`SUB_PARS` (bit 31) on it, the next digit overflows at once. On overflow
the value becomes `INT_MAX`. Colon sub-parameters count, so true-colour
foreground, background and underline colour (`38:2::r:g:b` etc.) take 18
of the 32 entries. The DECRQSS SGR report writes every attribute, and
with enough attributes it has more than 32 entries, so replaying it
corrupts the last colour. gpt-6.1-sol reproduced an underline colour of
RGB(11,22,33) coming back as (0,11,255).

352be3c7 changed the report's length both ways: the 16 ANSI colours went
from 3 entries (`38:5:256+k`) to 1, and palette colours 0..15 from 1 entry
to 3. The problem predates it.

The report also writes `;51;52` for `ATTR_FRAMED` (`src/termout.c:4416`),
which wastes one entry; `51` alone sets the same bit.

Fix: make `csi_argv` large enough for the longest report (dropping the
parameters after the 32nd would avoid the corruption, but the report
would still not round-trip), and write `;51` once.

### 6. SGR 0 ends an OSC 8 hyperlink — low, confirmed behaviour; whether it is a bug is uncertain

`src/termout.c:2224`.

SGR 0 copies `CATTR_DEFAULT`, whose `.link` is -1 (`term.c:37`). So in
`ESC]8;;URL ESC\ ESC[1m bold ESC[0m plain ESC]8;; ESC\` the word "plain"
is not part of the link. Since every DECRQSS SGR report starts with `0`,
replaying a report also ends the link. The OSC 8 spec
(gist.github.com/egmontkob/eb114294efbcd5adb1944c9f3cb5feda) calls the
hyperlink "yet another attribute that character cells have" but doesn't
say whether SGR 0 resets it. What other terminals do was not checked.

### 7. XTSAVE/XTRESTORE handle only the first parameter, and keep a stack — low, confirmed

`src/termout.c:3378`, `:3384`, `push_mode` at `:2974`, `pop_mode` at `:2986`.

- `CSI ? 1049;2026 s` saves only 1049; `CSI ? 1049;2026 r` restores only
  1049 (XTRESTORE also sets `csi_argc = 1`).
- Each XTSAVE pushes a new entry, and each XTRESTORE pops the newest
  entry for that mode. If the mode changes between two XTSAVEs, two
  XTRESTOREs give two different values. xterm (as gpt-6-astra describes
  it) keeps one saved value per mode, so both restores would give the
  last saved value. Repeated XTSAVE without XTRESTORE grows the stack
  without bound. The stack is shared with the IME state of
  TTIMESV/TTIMERS (mode -1).
- When `pop_mode` removes the last entry, it calls
  `renewn(mode_stack, mode_stack_len)` with a length of 0 (`:2994`).
  With an allocator for which `realloc(p, 0)` frees `p` and returns NULL
  (glibc, or dmalloc, which the Makefile supports), `mode_stack` keeps
  the freed pointer, and the next XTSAVE reallocates freed memory.
  gpt-6-astra reproduced the double free with AddressSanitizer in
  extracted code. Whether Cygwin's allocator returns NULL here was not
  checked.

### 8. DECRQM doesn't know modes 38, 95 and 2001..2003 — low, confirmed

`get_mode` (`src/termout.c:2785`) has no case for 38 (DECTEK), 95
(DECNCSM) or 2001..2003 (Readline mouse modes), although `set_modes`
implements them. DECRQM answers 0 ("not recognized"), and XTSAVE skips
them. This is the same kind of bug as the one 7d918a17 fixed for 2026.

### 9. DECRQSS for DECSSDT leaves out the status line height — low, confirmed

`src/termout.c:4488`.

DECSSDT takes a second parameter, the number of lines of a host-writable
status area (`term_set_status_type(arg0, arg1)`, `src/termout.c:4068`).
The report gives only the type. After `CSI 2;3 $ ~`, replaying the
report (`CSI 2 $ ~`) shrinks the status area to one line, which also
changes the height of the main screen.

### 10. DECRQSS SGR and the OEM character set (SGR 11) — low, confirmed

`src/termout.c:4424`.

- `term.curs.oem_acs` is 0 or 1. When it is 1, the report gives `;11`
  and leaves out the font family, because the two are in an if/else.
  With no alternative font 1 configured, `SGR 11;12` sets both, and the
  report is `0;11`, so replaying it drops font 12.
- SGR 0 doesn't reset `oem_acs` (only SGR 10 does). A report taken in the
  default state is just `0`, so replaying it after SGR 11 leaves the OEM
  character set on.

### 11. HTML export never uses the `bg-colorN` class for SGR 40..47/100..107 — low (cosmetic), confirmed

`src/termclip.c:951`.

`bga = bgi & 0xFF` maps `BG_ANSI0 + k` (272 + k) to 16 + k, so the test
`bga < 16` at `:1095` always fails for the ANSI backgrounds, and they are
exported as literal colour styles instead of the class. The colour is
still right. Line 1095 compares with `win_get_colour(ANSI0 + bga)`, the
foreground ANSI colour, which matches how the `bg-colorN` classes are
defined: they use the foreground ANSI colours too. So even with the index
fixed, the classes can't express the separate ANSI background colours
that #1151 introduced.

### 12. `SUB_PARS` shifts a signed 1 into the sign bit — low, confirmed

`src/termout.c:31`: `#define SUB_PARS (1 << (sizeof(*term.csi_argv) * 8 - 1))`.

`1 << 31` on a 32-bit `int` is undefined behaviour in C99. gpt-6-astra
reports that GCC 16.2 with `-fsanitize=undefined` then rejects every
`case ... | SUB_PARS:` label ("case label does not reduce to an integer
constant"), so an UBSan build of `termout.c` fails. Fix: `1u <<`.

## Found by esctest2

These come from the first run of esctest2 inside mintty (at deb80122;
`tests/run-in-winvm`), whose 163 failures a triage agent sorted out
against mintty's code. Each finding below was re-checked by reading the
code. What xterm does is taken from esctest2's expectations and the
triage, not from xterm's source. The tests are in
`tests/expected-failures.txt`, which gives the triage's reason for each
of the 163.

### 13. LF, VT, FF, IND and NEL do nothing outside the left/right margins, and RI scrolls there — medium-low, confirmed

`src/termout.c:865` (`write_linefeed`), `:2076` (NEL), `:2081` (RI).

- **LF, VT, FF, IND, NEL** (since 37a656f9, 2019-06-13, "confining LF,
  IND, VT, NEL, FF within margins"): with left/right margins set (DECLRMM,
  DECSLRM) and the cursor left or right of them, `write_linefeed` returns
  without moving the cursor, and NEL does nothing. esctest2 expects them
  to move the cursor down a line without scrolling the region (and NEL to
  do a carriage return as well): with the scrolling region at rows 2..5,
  margins at columns 2..5, and the cursor in column 6 of row 4, LF should
  move it to row 5; mintty leaves it in row 4.
- **RI** has never checked the left/right margins: at the top margin it
  scrolls the region even when the cursor is outside them. esctest2
  expects neither a scroll nor a move there: with the cursor in column 6
  of row 2 (the top margin), RI should leave the cursor and the screen
  as they are.

Tests: `*_MovesDoesNotScrollOutsideLeftRight` of LF, VT, FF, NEL and RI.

### 14. DECSTR doesn't move the saved cursor positions to the home position — medium-low, confirmed

`src/term.c:299`-`300`.

DECSTR calls `term_cursor_reset` on `term.saved_cursors[0]` and `[1]`,
which resets their attributes and character sets but not their positions.
VT510's DECSTR table says "Save cursor state (DECSC): Home position".
After DECSC at (5,6), DECSTR and DECRC, esctest2 expects (1,1), and mintty
gives (5,6). Tests: `DECSTRTests.test_DECSTR_DECSC`, and
`test_SaveRestoreCursor_Reset` in `DECRCTests`, `SCORCTests` and
`DECSETTiteInhibitTests`.

### 15. DECCRA's omitted destination defaults to the bottom right corner — medium-low, confirmed

`src/termout.c:3788`.

DECCRA takes its destination's top and left from `term.csi_argv[5] ?:
urows` and `term.csi_argv[6] ?: ucols`, but VT510 says they default to 1.
So a DECCRA with the destination left out copies to the last row and
column instead of the top left corner. Test:
`DECCRATests.test_DECCRA_defaultValuesInDest`.

### 16. Colour specifications: 9-digit `#`, short `rgb:` forms and colour names are misparsed — medium-low, confirmed

`src/config.c:1031` (`parse_colour`), used by OSC 4, 5, 10..19 and the
configuration.

- `sscanf(s, "#%4x%4x%4x")` also matches 9 hex digits: `#f00f00f00`
  (3 digits per component) gives r=0xf00f, g=0x00f0, b=0, so after `>> 8`
  a red instead of gray f0/f0/f0. The 3-digit `#RGB` form is not
  supported at all. Tests: `test_*_Hash9` of `ChangeColorTests`,
  `ChangeDynamicColorTests` and `ChangeSpecialColorTests`.
- `rgb:%2x/%2x/%2x` takes 1-digit components without scaling them, so
  `rgb:f/f/f` gives 0x0f0f0f instead of white; `rgb:fff/fff/fff` falls
  through to the 4-digit form and gives 0x0f0f0f too. X11 scales 1 to 4
  digits per component.
- Colour names match by prefix (`strncasecmp(s, name, strlen(name))`),
  and `rgb.t` lists shorter names first, so `red4` gives red (255,0,0)
  instead of (139,0,0), `gray50` gives gray (190), and `blue4` gives blue.

### 17. Colour OSCs with several items, and OSC 104/105 without an index — medium-low, confirmed

`src/termout.c:4548` (`do_colour_osc`).

- Each item does `int osc = i`, but from the second item on, `i` holds the
  previous item's colour index (after OSC 5's mapping to special colours)
  instead of 4 or 5. So a second or later item is treated as an OSC 5
  item (a special colour) exactly when that index is 5, 105 or 205
  (`osc % 100 == 5`), and as an OSC 4 item (a palette colour) otherwise:
  `OSC 5;0;X;1;Y` sets palette colour 1, and in `OSC 4;5;?;6;?` the
  second item is treated as an OSC 5 item.
- OSC 104 or 105 with several indexes (`104;1;2`) returns before resetting
  anything (`reset ? len != 0 : ...`), although wiki/Changelog.md says
  multiple controls in OSC 104 and 105 are supported (#1038).
- OSC 104 or 105 without an index fails the `sscanf` and then uses the
  uninitialized `index`, which is undefined behaviour: depending on the
  stack, it resets some colour or nothing. xterm resets all colours.
  Test: `ResetColorTests.test_ResetColor_All`.

### 18. CSI 4 t ignores a size of 0 or an omitted size — low, confirmed

`src/winmain.c:2520` (`win_set_pixels_zoom`).

`if (!height || !width) return;`, a guard for calls before the window has
a size (#649), also discards `CSI 4;0;600 t` and `CSI 4;;600 t`. xterm
keeps the current size for an omitted value and uses the screen's size
for 0. Tests: the four `test_XtermWinops_ResizePixels_{Omitted,Zero}*`.

### 19. Smaller differences that esctest2 shows — low, confirmed

- **CUB with reverse wraparound** (DECSET 45) wraps back at most one line
  (`src/termout.c:3284`): it moves to column 1, does one backspace, then
  moves left within that line only. Several BS go further back. Tests:
  `CUBTests.test_CUB_AfterNoWrappedInlines`, `..._AfterOneWrappedInline`.
- **BS in column 1, left of the left margin,** doesn't reverse-wrap
  (`src/termout.c:792`). Test:
  `BSTests.test_BS_ReversewrapFromLeftEdgeToRightMargin`.
- **DECSERA keeps cells protected by SPA** (ISO protection), because
  `ATTR_PROTECTED` marks both SPA and DECSCA protection, and `fill_rect`
  (`src/termout.c:457`) doesn't check `iso_guarded_area`; esctest2 expects
  DECSERA to honour only DECSCA. Test:
  `DECSERATests.test_DECSERA_doesNotRespectISOProtect`.
- **DECXCPR leaves out the page, and DSR 26 the keyboard type**
  (`src/termout.c:3686`, `:3692`), which VT420, the level that DA1 claims,
  sends. Tests: `DECDSRTests.test_DECDSR_DECXCPR`,
  `..._DSRKeyboard`.

## Notes (not bugs)

- **DECRQCRA is always on** (`src/termout.c:3935`). WezTerm, Windows
  Terminal, VTE and Ghostty turn it off by default, because any program
  that can write to the terminal can use it to read the screen back, one
  cell at a time.
- **esctest2's protection tests:** 24 tests of DECSED, DECSEL, DECSERA,
  ED, EL, ECH and others with protected cells fail although mintty keeps
  the protected cells: mintty's DECRQCRA checksum adds 4 for a protected
  cell (`src/termout.c:690`), and esctest2, which passes these tests with
  xterm, compares with the plain character. Whether DEC terminals add 4
  was not checked. tests/mintty/protection.py tests the same erasures with
  the 4 taken into account.
- **Dead code with the old colour assumption:** the `#ifdef
  support_vt525_color_checksum` part of the DECRQCRA checksum
  (`src/termout.c:692`) still treats only colours 0..15 as the ANSI
  colours. It is compiled out.
- **Considered in the reviews and left alone:**
  - Since 7d918a17, XTRESTORE of mode 2026 does what DECSET/DECRST 2026
    do (a new 150 ms suspension, or an immediate update). That is what
    XTRESTORE is for.
  - After `DCS = 1;1 s`, DECRQM `?2026` can answer 1 for a short time
    although no update is skipped because of it.
  - The new branches in the DECRQSS SGR report have no braces, although
    `AGENTS.md` asks for them, because the rest of that if/else chain has
    none.
