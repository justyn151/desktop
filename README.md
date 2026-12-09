# Desktop

A Wayland desktop written from scratch: the compositor **livia**, the shell
**callia** on top of it, a login screen, and the apps. It runs on Arch Linux.
The plans are in [PLAN.md](PLAN.md) and [docs/](docs/).

## The parts

| Part | What it is | Installs to |
| --- | --- | --- |
| [livia](livia/README.md) | The compositor, on wlroots: floating first, with a tiling mode | `/usr` |
| [callia](callia/README.md) | The shell: the bar, launcher, notifications, OSD, panels (Wi-Fi, Bluetooth, sound, wallpapers) and the Settings app, in Lua on a C host | `/usr` |
| [login](login/README.md) | The login screen, themed in Lua like callia | `/usr` |
| [desk](desk/README.md) | The shared C code every program compiles in (config, palette, fonts, windows, images); not installed | |
| [dwl](dwl/README.md) | The compositor livia replaces, kept until livia 1.0 | `/usr/local` |

The apps, in [apps/](apps/):

| App | What it is | Installs to |
| --- | --- | --- |
| [deal](apps/deal/README.md) | Terminal emulator | `~/.local` |
| [lead](apps/lead/README.md) | Modal text editor for the terminal, installed as `editor` | `~/.local` |
| [files](apps/files/README.md) | File manager, and the file picker through `xdg-desktop-portal` | `/usr/local` |
| [view](apps/view/README.md) | Image viewer: PNG, JPEG, GIF, WebP | `/usr/local` |
| [page](apps/page/README.md) | Document viewer: PDF, EPUB, DOCX, ODT, markdown | `/usr/local` |
| [mark](apps/mark/README.md) | Markdown in the terminal | `/usr/local` |
| [shot](apps/shot/README.md) | Screenshots of an output or a region, to a file or the clipboard | `/usr/local` |
| [clip](apps/clip/README.md) | Keeps a copy on the clipboard after the app it came from closes | `/usr/local` |
| [notify](apps/notify/README.md) | Sends notifications and level popups from scripts; callia is the server | `/usr/local` |
| [wall](apps/wall/README.md) | Makes the palette from the wallpaper, which callia runs; also a fallback wallpaper renderer | `/usr/local` |

[install/](install/) holds `pkg`, the source package manager, and its recipes.

## Build and install

```sh
make             # build everything
make check       # run every program's checks
make install     # install everything, each to its own prefix (needs root for /usr)
make sizes       # each binary's stripped size
```

`make -C apps/files` and the like build one program alone. `PREFIX=...`
overrides the prefix for everything. Each README lists what its program needs
to build.

## Running it

```sh
livia -s callia
```

starts the session from a TTY. `make install` also puts `livia.desktop` in
`/usr/share/wayland-sessions`, which login and other display managers list.
livia's keys, rules and outputs are in `~/.config/livia/livia.conf`; callia's
components are in `~/.config/callia/`, and Settings (`callia app settings`,
or "Settings" in the launcher) changes most of what's there.

## History

Programs callia replaced were removed from the tree, each tagged first:
`run-last` (the launcher), `bar-last` (the status bar), `net-last` (the Wi-Fi
TUI), `blue-last` (the Bluetooth manager), `vol-last` (the volume command
line; the keys run `wpctl` now), `vol-last-mixer` and `wall-last-browser`. The
scrapped distro's LFS build is at `distro-last`. dwl is based on upstream dwl
commit `f590014`; its licenses and attribution are in [dwl/](dwl/).
