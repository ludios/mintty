---
name: winvm
description: Build mintty with Cygwin, then run, screenshot, and drive it on Windows 11, in the QEMU/KVM VM that the winvm tool manages. Use this when a change needs a real build (linking, -Werror), a look at how mintty renders something, or a check of its behavior (replies to escape sequences, keyboard input, menus, dialogs).
---

# Testing mintty in the Windows VM (winvm)

This Linux machine has no Cygwin. Real builds and real mintty windows
happen in a Windows 11 VM with Cygwin, which `~/code/system/winvm` manages;
its README.md documents every command. The VM runs on the machine aclank,
and the commands below work from here. The guest's Cygwin sshd runs inside
the logged-on desktop session, so a mintty started over SSH opens its
window on the screen that `winvm screenshot` captures.

## Start every Bash call with two variables

The Bash tool keeps no shell variables from one call to the next, so begin
each call that uses the commands below with:

```sh
W=~/code/system/winvm/result/bin/winvm; N=NAME
```

NAME is a short name for your work, such as your worktree's directory
name; it keeps your guest directory, files, and windows apart from those of
other sessions. If `result` is missing, build it first:
`nix build -o ~/code/system/winvm/result ~/code/system/winvm`.

## Share the VM

Other sessions may use the same VM at the same time, and they share its
desktop, keyboard focus, and mouse.

- Keep your files in `mintty-$N/` and `/tmp/$N-*` in the guest, and close
  only your own windows.
- Before you type or click, check for other sessions' windows with
  `$W ssh "pgrep -af '[m]intty'"`; if there are any, ask the user first.
- Do not run `$W stop`, `$W reset`, or `$W install --replace` unless the
  user agrees.

## Start and build

```sh
$W start    # starts the VM unless it runs already; returns once SSH works
rsync -a --delete --exclude=/.git -e "ssh -F $HOME/vm/winvm/ssh_config" "$(git rev-parse --show-toplevel)/" "winvm:mintty-$N/"
$W ssh "cd mintty-$N/src && make -j8"
```

- Run rsync inside the tree that you want to test (this checkout, or your
  worktree). `--delete` makes the guest copy exactly like it, which also
  deletes the previous build output, so every build is a full build (about
  20 seconds) and never reuses stale object files.
- Write `$HOME`, not `~`, inside `-e "..."`: rsync runs that command
  without a shell, so nothing would expand a `~`.
- Check `make`'s exit status before you run anything: after a failed build,
  `mintty-$N/bin/mintty.exe` does not exist. All files except appinfo.c
  compile with `-Werror`.
- If `$W start` says that `disk.qcow2` does not exist, the VM was never
  installed; `$W install` takes 10 to 15 minutes (run it in the
  background). The Windows evaluation ends 90 days after the install
  (`$W ssh 'cscript //nologo C:/Windows/System32/slmgr.vbs /xpr'` shows
  the date); after that, Windows shuts down every hour until
  `$W install --replace` makes a new VM, which deletes everything in it.
- The rsync leaves out `.git` for two reasons: the build does not need it,
  and in a linked worktree, `.git` is a file that names a directory on this
  machine, which git in the guest could not find. Without `.git`, the
  version stamp is the source version and the build time, if `src/mkvertag`
  is executable. Where a checkout lost that execute bit (git records 100755,
  but with `core.fileMode` false, git shows no change), the stamp is empty:
  `mintty --version` prints
  `mintty  (Cygwin-x86_64)`.

## Run and look

```sh
$W gui "mintty-$N/bin/mintty.exe" -p 0,0 -o FontHeight=14
$W screenshot "/tmp/$N-screen.png"    # then Read that file
```

- `$W gui` starts the program detached from SSH, and throws away its
  output. If no window appears, check that the program runs at all:
  `$W ssh "mintty-$N/bin/mintty.exe --version"`.
- mintty's options go before `-e PROGRAM ARGS...`, because everything after
  `-e` goes to PROGRAM. Useful options: `-p X,Y` (window position),
  `-s COLS,ROWS`, `-w max`, `-o NAME=VALUE` (any setting; see
  docs/mintty.1), `-h always` (keep the window open after PROGRAM exits),
  and `-T TITLE` (a title that the shell cannot change, unlike `-t`).
- mintty reads /etc/minttyrc, `$APPDATA`/mintty/config,
  ~/.config/mintty/config, and ~/.minttyrc. A fresh guest has none of
  these, so settings that you do not give with `-o` have their defaults,
  unless some session saved a config file since. Saving in the Options
  dialog writes ~/.minttyrc, which every later mintty in the guest reads;
  to test saving, start mintty with `-c /tmp/$N-minttyrc`, so that it
  saves to that file instead.
- The screen is 3840x2160, with 175% scaling (168 dpi). Read shows you a
  scaled-down copy of it, whose coordinates are wrong for `click`. To look
  closer, or to get exact pixel coordinates for `click`, crop it (here
  600x200 pixels from the top left corner, enlarged to 1200x400):
  `nix run nixpkgs#imagemagick -- /tmp/$N-screen.png -crop 600x200+0+0 +repage -scale 200% /tmp/$N-crop.png`.
  A screen coordinate is the crop's offset plus the coordinate within the
  crop (before the enlargement).

## Drive it

```sh
$W type 'echo hello'; $W key ret       # real keyboard input, US layout
$W key ctrl-c esc shift-insert         # QEMU key codes joined by -
$W click 400 300 --button right        # screen pixel coordinates
```

A new mintty window gets the keyboard focus; if typing goes elsewhere,
click inside your window first. `type` and `key` return once QEMU has sent
the keys, but mintty may need a moment more to draw the result; if a
screenshot does not show it yet, take another.

## Check behavior without reading pixels

Write a test script into the guest, run it inside mintty, and wait for the
file that it writes. For example, mintty's reply to Primary DA:

```sh
$W ssh "cat > /tmp/$N-da.sh" <<'EOF'
stty -echo -icanon
printf '\e[c'
IFS= read -r -t 2 -d c reply
printf 'read=%s reply=%q\n' "$?" "$reply" > "$1"
EOF
$W ssh "rm -f /tmp/$N-da.txt"
$W gui "mintty-$N/bin/mintty.exe" -e bash "/tmp/$N-da.sh" "/tmp/$N-da.txt"
for i in $(seq 10); do $W ssh "cat /tmp/$N-da.txt" 2>/dev/null && break; sleep 1; done
```

This prints `read=0 reply=$'\E[?64;2;3;4;6;9;11;15;21;28;29;1;22'`
(`read -d c` drops the final `c`). A `read` status above 128 means that no
complete reply came within 2 seconds. The guest's `/tmp` is the same for
`$W ssh` and for programs inside mintty.

To check control sequences more broadly, run the test suite:
`tests/run-in-winvm` (see tests/README.md) builds the tree in the VM and
runs esctest2 and mintty's own tests in a mintty window there. With
`--keyboard`, it also runs the key-press tests, but only while no other
mintty runs in the VM.

For drawing code, `tools/paint-stress-test` exercises the paint paths in a
`make DEBUG=1` build; its header tells how.

## Clean up

```sh
$W ssh "pkill -f '[m]intty-$N/bin/mintty'"   # closes your windows
$W ssh "rm -rf mintty-$N /tmp/$N-*"         # once you are done with the work
```

The `[m]` keeps the pattern from matching the command line of the remote
shell that runs `pkill`, which would otherwise kill itself. Leave the VM
running if other sessions might use it; `$W stop` frees its 8 GB of memory.

## Notes

- `$W ssh CMD` runs CMD in a non-login bash, where `LANG` is unset; use
  `bash -lc '...'` when the locale matters (a login shell sets
  `en_US.UTF-8`).
- Cygwin has gcc-core, make, git, openssh, rsync, run, procps-ng (`pgrep`,
  `pkill`), psmisc, and python3, on top of its Base packages. A VM whose
  base image was made before winvm's guest/setup.ps1 listed python3 (winvm
  d8daff8) has no python3, also after `$W reset`; tests/run-in-winvm
  installs it when it is missing.
- The account (`at`) is an administrator, but programs run without
  elevation, as for a normal user; `powershell Start-Process -Verb RunAs
  ...` elevates without a prompt.
- `$W view` opens a VNC viewer on the same screen, for the user to watch.
- `$W reset` works only while the VM is stopped; it puts the disk back to
  the clean install: Windows and Cygwin, without any mintty copies.
