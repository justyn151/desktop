# livia

The compositor that will replace dwl: floating first, with a tiling mode,
on wlroots and its scene graph. callia is its shell; livia draws only what
belongs to windows. The plan, 0.1 to 1.0, is in
[docs/compositor-roadmap.md](../docs/compositor-roadmap.md).

This is 0.1, the skeleton: outputs, xdg-shell windows and their popups,
keyboards and pointers, one seat, the clipboard and the primary selection.
Every window floats, opening centred on the output under the pointer. A
click focuses and raises a window (the click goes to it too). Keys come from
`livia.conf`, read again whenever it's saved. dwl stays the daily driver;
until 0.5 livia runs nested, as a window inside dwl.

## Build

```sh
make
make install PREFIX=~/.local
```

Needs wlroots 0.20, wayland-server, xkbcommon and wayland-protocols, plus
desk's Layer 0 (`../desk`, built in). `make check` also needs
wayland-client and wlr-protocols.

## Run

Inside dwl, from a terminal:

```sh
livia -s deal
```

wlroots opens a window in dwl with livia's desktop in it, and `-s` starts a
command there (ended when livia quits). Clients started inside it, and the
keys' `spawn`, get livia's `WAYLAND_DISPLAY`. From a TTY it runs as the
session itself, but that waits for 0.5's layer shell, lock and the rest.

```
livia [-c CONFIG] [-s COMMAND] [-d]
  -c, --config FILE   read the keys from FILE
  -s, --startup CMD   run CMD through sh once livia is up
  -d, --debug         wlroots' debug log, with livia's map and unmap lines
```

## Keys

`~/.config/livia/livia.conf` is written with the defaults
([livia.conf](livia.conf)) on first start. Saving it applies it; a line
with a mistake is reported with its number and left out, the rest applies.

```ini
[keys]
mod+return = spawn deal
mod+q = close
mod+shift+q = quit
```

A key is modifiers then one xkb key name, case ignored. `mod` is Super, or
Alt while livia is nested, since dwl takes Super keys first; `mod = super`
in `[keys]` chooses. The actions are `spawn COMMAND` (through `sh -c`),
`close` and `quit`. A binding's key and its release don't reach the window.
Ctrl+Alt+F1 to F12 change VT on a real session.

| Keys (defaults) | Action |
|---|---|
| mod + Return, `e` | deal, files |
| mod + `d`, `w` | callia's launcher and wallpaper picker (run and wall's browser without callia) |
| mod + Shift + `s` | shot |
| mod + `q` | Close the focused window |
| mod + Shift + `q` | Quit |
| Volume keys | vol |

## Files

| File | What |
|---|---|
| `livia.c` | Startup, outputs, spawning, signals, shutdown |
| `window.c` | xdg-shell windows and popups: placement, focus, stacking |
| `input.c` | Keyboards (a group, and virtual ones), pointers, the seat, bindings |
| `config.c` | `livia.conf`: the defaults, parsing, the reload |
| `test/` | `probe`, a test client, and `check.sh` |

`make lines` counts what the 5,000-line budget counts: 1,213 lines at 0.1.

## Checks

`make check` builds livia with ASan and UBSan and runs
[test/check.sh](test/check.sh): livia on wlroots' headless backend with
pixman, in a runtime and config directory of its own, driven by `probe`'s
virtual keyboard and pointer, with `probe` windows printing what they get.
It checks the defaults written on first start, SIGTERM and quitting exit 0,
a new window focused and activated, a click focusing and raising, typing
reaching the focused window, mod+q closing it and its key not reaching it,
focus going back to the window before, a saved config applying (with a bad
line reported by number), spawn, and no sanitizer reports, leaks included.

On the GPU renderer, `LSAN_OPTIONS=suppressions=test/lsan.supp` hides
Mesa's libdbus leaks, which aren't livia's.

0.1, automated (2026-12-06): `make check` passes, 20 of 20. deal, files,
view and Helium (`--ozone-platform=wayland`) open and map in a headless
livia on the GPU renderer, with no sanitizer reports of livia's own.

0.1, by hand, nested in dwl:

- [ ] `livia -s deal` opens a window in dwl; deal, files and Helium open in it
- [ ] Clicking a window focuses and raises it; typing goes to it
- [ ] Alt+Q closes the focused window, Alt+Shift+Q quits
- [ ] Changing a key in `livia.conf` and saving takes effect without a restart
