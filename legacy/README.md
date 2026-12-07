# legacy

Programs callia or livia replaced. They're kept here to read, not to build:
the root Makefile skips this folder, there are no recipes for them, and
nothing here gets fixed. If one is needed again, it moves back out with a
note in PLAN saying why.

| Program | What it was | Replaced by | Moved | Last used at |
|---|---|---|---|---|
| `run/` | the launcher for the dwl session | callia's `launcher.lua` (callia 0.4) | 2026-12-07 | tag `run-last` |
| `bar/` | the status bar for the dwl session | callia's `bar.lua` (callia 0.3) | 2026-12-07 | tag `bar-last` |
| `net/` | the Wi-Fi TUI and selector | callia's `wifi.lua` (callia 0.5) | 2026-12-07 | tag `net-last` |
| `blue/` | the Bluetooth manager | callia's `bluetooth.lua` (callia 0.5) | 2026-12-07 | tag `blue-last` |
| `lfsdev/` | the scrapped distro's LFS bootstrap | the Arch install script (`install/arch/`) | 2026-12-07 | tag `distro-last` |

The base system's recipes still live in `install/recipes/`. They're due to
move to `lfsdev/recipes/` here once `pkg deps` (pkg 1.2) can tell which
recipes the projects still need.
