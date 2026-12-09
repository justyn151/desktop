# Restructure roadmap

Plan for reorganising this repository now that callia is the shell and livia is on its way to replacing dwl. Written 2026-12-06. Steps 1, 2, 4 and 5 done 2026-12-07, step 3 on 2026-12-09. On 2026-12-09 `legacy/` was removed from the tree altogether, with vol, and the root README rewritten; the rest of step 6 is still to do, and so is sorting the base system's recipes out of `install/recipes/` (which waits for `pkg deps`). The programs callia has replaced are removed (tagged first), the rest is grouped by what it is, and the root gets one Makefile and a README that describe the desktop as it is now rather than the dwl session it started as.

## Why

The top level is a flat list of 21 folders from every stage of the desktop's life: the dwl session's original programs (bar, run, net, blue), the apps, the shell, the new compositor, the distro's scripts and recipes. Several of those programs are no longer run by anything but a fallback: callia's `bar.lua` replaced bar in 0.3, `launcher.lua` replaced run in 0.4, the Wi-Fi and Bluetooth panels replaced net's and blue's TUIs in 0.5, and the wallpaper picker replaced wall's browser in 0.7. The README still tells you to start `dwl -s 'exec bar'`. Anyone reading the tree, including Claude, has to know the history to tell what's live.

## What's legacy

Superseded by callia; moved to `legacy/` on 2026-12-07, then removed from the tree on 2026-12-09 (see "Removed programs" below):

| Program | Replaced by | Since | Still called by |
|---|---|---|---|
| `run` | `launcher.lua` | callia 0.4 | the `\|\| exec run` fallback in `livia.conf` (`mod+d`) and dwl's `menucmd` |
| `bar` | `bar.lua` | callia 0.3 | only the README's `dwl -s 'exec bar'`; the session starts callia |
| `net` | `wifi.lua` | callia 0.5 | nothing |
| `blue` | `bluetooth.lua` | callia 0.5 | nothing; `blue.desktop` if installed |
| `vol` (2026-12-09) | callia's `audio` service and OSD; `wpctl` for the keys | callia 0.5 | livia's and dwl's volume keys, switched to `wpctl` |

Parts of programs that stay, removed from their code rather than moved (the last version with them is tagged first, so they're one checkout away):

| Part | Replaced by | Stays |
|---|---|---|
| vol's mixer window (`vol mixer`, `vol.desktop`) | `mixer.lua` | vol's command line, which the volume keys ran (until vol went, above) |
| wall's browser (`wall --browse`) | `wallpapers.lua` | wall's renderer (callia's fallback) and its palette generation, which callia runs; that moves into callia in its 1.7.4, and then wall goes too |

Later, once livia 1.0 is the daily driver:

| Program | Replaced by | Also goes with it |
|---|---|---|
| `dwl` | `livia` | `dwl-ipc-unstable-v2` in `livia/`, callia's dwl backend in `compositor.c`, the `notify osd brightness` call in `dwl.c`, the Windows page's `dwl.conf` fields in Settings (they move to `livia.conf`), `DWL_WALL` (renamed `WALL`) |

Not legacy, though they look it: `notify` is now only a command line (the daemon is gone since callia 0.6) and livia's brightness keys still run `notify osd`; `lead` is the installed `editor`.

## The layout

```text
callia/        the shell and app runtime (C host, Lua components, Lua apps: settings, cal, todo, note)
livia/         the compositor
login/         the login screen
desk/          the shared C library
apps/          the C applications and tools
  deal/ lead/ files/ view/ page/ mark/ shot/ clip/ notify/ wall/
install/       how the desktop gets onto a system
  pkg/ recipes/
  arch/        the Arch install script and its package list (arch-install-roadmap.md)
docs/          roadmaps and notes
Makefile       builds, checks and installs everything
README.md      the desktop as it is
PLAN.md
```

- **Three at the top** (callia, livia, desk) because everything else is built on them and they're where most work happens.
- **callia's apps stay in `callia/apps/`** as Lua; cal, todo and note go there too. Their C parts are callia services or desk modules, not folders of their own.
- **`apps/` holds C programs only.** When callia 2.0 ports one (view, files, page, mark), its C UI goes and what's left (its decoder or renderer) becomes a callia module or a desk module; the folder is removed then (tagged first, like the removed programs).
- **`install/`** gathers pkg, its recipes (the projects and the libraries they need; the base system's recipes leave with lfsdev) and the Arch install script. The distro is scrapped (2026-12-06), so there's no `distro/`.

## Removed programs

`legacy/` was the plan (2026-12-07): replaced programs kept in the tree to read. It was dropped on 2026-12-09 (the user's call: superseded code doesn't stay in the repo), so a replaced program is removed outright:

- Tag its last version first (`<name>-last`), so it's one `git checkout` away; its history stays in the log either way.
- `git rm` its folder and its recipe in `install/recipes/`; nothing in the root Makefile names it.
- Uninstall its binaries, desktop entries and D-Bus files from the machine, so nothing runs a stale copy.
- The root README's History lists the tag. Its roadmap stays in `docs/` as history.

Removed so far: `run-last`, `bar-last`, `net-last`, `blue-last`, `vol-last`, and `distro-last` for lfsdev, the scrapped distro's LFS build. A program needed again comes back from its tag, with a note in PLAN saying why.

## Step 1: Cut the fallbacks

Nothing live may call a program before it moves.

- `livia.conf`'s `mod+d` and `mod+w`, and dwl's `menucmd` and `spawnwallbrowser`, lose their `|| exec run` and `|| exec wall --browse`. If callia isn't running they do nothing; the session restarts callia anyway.
- `grep` the tree, `~/.config` and the installed desktop entries for `run`, `bar`, `net`, `blue`, `vol mixer` and `wall --browse`; each hit is changed or noted.
- dwl's README stops saying `exec bar`.

Done when the session runs a day with none of them on `PATH`.

## Step 2: Move the legacy programs

- Tag the last versions (`run-last`, `bar-last`, `net-last`, `blue-last`) if they have no release tag.
- `git mv run bar net blue legacy/`, write `legacy/README.md`.
- Remove `recipes/run`, `recipes/bar`, `recipes/net`, `recipes/blue`; check `pkg` builds the rest.
- Uninstall the binaries and `blue.desktop` from `~/.local` and `/usr/local`.
- PLAN's project table: their status becomes "Legacy (replaced by callia's …)"; Phase 3's migration table (desk) drops them, since they'll never move onto desk.
- The scrapped distro (2026-12-06): `git mv lfsdev legacy/`, and the base system's recipes with it into `legacy/lfsdev/recipes/` (the toolchain, glibc, linux, linux-firmware, runit, limine, base-files and every other recipe no project or its dependencies need). What stays in `recipes/` is what `pkg deps` reaches from the projects. Tag `distro-last` first.
- One commit per program, so any can be undone alone.

## Step 3: Trim vol and wall (done 2026-12-09)

- Tag `vol-last-mixer` and `wall-last-browser`, then remove vol's mixer window and `vol.desktop`, and wall's browser, its keys and `--browse`.
- Both READMEs say what they are now (a command line; a renderer and palette generator) and where the removed parts went.
- Their sizes before and after in the commit message.

As built: vol 0.6 is the command line alone on desk's Layer 0, 131 to 44 KB stripped; `vol mixer` points at `callia msg mixer toggle`. wall lost the browser, 164 to 127 KB; `wall.conf`'s `[browser]` keeps `directories` and `recursive` for callia's picker, and wall skips it and the old `[appearance]` and `[theme]` so existing files load. livia's float rules for app IDs `vol` and `wall-browser` went too. dwl's `wall-browser` rule stays until dwl moves (step 7).

## Step 4: Group the rest

- `git mv` deal, lead, files, view, page, mark, shot, vol, notify, wall into `apps/`; recipes and pkg into `install/`.
- Fix every path that assumed the old depth: desk's `-I../desk` and object paths in each Makefile, protocol XML paths, recipe `source` paths, `pkg`'s idea of where the repo's programs are, the portal and session files `files` installs, scripts in `lfsdev/`.
- Fix every link in PLAN, README, the READMEs and `docs/` (a script lists Markdown links that no longer resolve; it runs again in step 6).
- Installed paths don't change: binaries still go to `~/.local/bin` or `/usr/local/bin`, configs stay where they are.

Done when every app builds, `make check` passes where it exists, and the installed desktop is byte-for-byte the same programs (same `--version`, same behaviour) as before the move.

## Step 5: One Makefile at the root

- `make` builds callia, livia, desk's checks and everything in `apps/`; `make check` runs every `check` target; `make install` installs everything with each program's usual prefix; `make -C apps/files` still works alone.
- `make legacy` built `legacy/` for reading old behaviour; it went with `legacy/` (2026-12-09).
- Size report: `make sizes` prints each installed binary's stripped size, for livia's budget (under 5 MB) and anything else that grows.

## Step 6: Docs

- Roadmaps whose programs are gone stay in `docs/` as history (sound's, for vol and blue); the index says so.
- `docs/README.md`: an index of every roadmap with one line each and its state.
- The root README rewritten: the desktop is livia (or dwl until 1.0) with callia as its shell; the apps; how to build and install everything; where the plans are. (Done 2026-12-09.)
- The broken-link script again, then PLAN's "Where things stand" updated.

## Step 7: dwl (after livia 1.0)

Part of livia's 1.0 switch-over (compositor roadmap, "1.0"):

- Tag `dwl-last`, `git rm dwl` and `install/recipes/dwl`; remove `dwl-ipc-unstable-v2` from `livia/` and the dwl backend from `callia/compositor.c` (the backend picker keeps only livia's); callia's 0.10 title bar keeps its fallback for other compositors.
- Settings' Windows page reads and writes `livia.conf` instead of `dwl.conf`.
- The session files and `login` start livia only.
- `DWL_WALL` renamed in wall and callia, with the old name read for one release.
- PLAN: dwl's status becomes Removed, the "dwl: compositor effects" section moves under livia's later items.

## Open questions

- **Decided 2026-12-09:** `legacy/` leaves the main branch, so the tree holds only what's live. Done the same day, with tags only (no `legacy` branch): see "Removed programs".
- Whether `notify`'s command line should become `callia msg notify …` and `notify` be removed too; it's small and scripts use it, so it stays for now.
- **Decided 2026-12-09:** wall's palette generation moves into callia, and wall goes after it, leaving callia as the only wallpaper program: [callia-roadmap.md](callia-roadmap.md), 1.7.4.
