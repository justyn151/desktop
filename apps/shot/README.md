# shot

`shot` takes screenshots on dwl. Version 0.3 captures a whole output or a dragged region to a PNG file, the clipboard, or both. dwl binds Super+Shift+S to `shot -r`, which saves the region and copies it. What's left is in [docs/shot-roadmap.md](../../docs/shot-roadmap.md).

It uses `ext-image-copy-capture-v1` with `ext-output-image-capture-source-v1`, dwl IPC to find the focused monitor, and a `wlr-layer-shell` overlay with `wp-viewporter` and `cursor-shape-v1` for region selection, and `ext-data-control-v1` for the clipboard. It's built on [desk](../../desk/README.md): atomic file writes, shm buffers, config paths and the INI parser.

## Build

On Arch Linux the build needs `gcc`, `make`, `pkgconf`, `wayland`, `wayland-protocols` (1.40 or later for the ext capture protocols), `libpng` and `systemd-libs` (sd-bus, for the notification).

```sh
make
make install      # /usr/local/bin/shot; honors PREFIX, BINDIR and DESTDIR
```

## Usage

```text
shot [-r | -o OUTPUT] [-c] [-C] [FILE]
shot -l
```

| Option | Meaning |
|---|---|
| `-r`, `--region` | Drag a rectangle to capture (see below) |
| `-o`, `--output NAME` | Capture this output, by its name from `shot -l` (such as `eDP-1`) |
| `-c`, `--cursor` | Paint the cursor into the image |
| `-C`, `--clipboard` | Copy the PNG to the clipboard. Without `FILE` it only copies; with `FILE` (or `-`) it saves and copies |
| `-l`, `--list` | Print each output's name, size and description, marking the focused one, and exit |
| `-h`, `--help` | Show help |
| `-v`, `--version` | Show the version |

Without `-o`, shot captures the output dwl reports as focused. Without dwl IPC it captures the first output and says so when there are several.

`FILE` defaults to the configured directory and name, `~/Pictures/Screenshots/YYYY-MM-DD_HH-MM-SS.png` unless changed. The directory is created when missing. A configured name never replaces an existing file: a second shot in the same second becomes `…-1.png`, then `…-2.png`. An explicit `FILE` is replaced. The saved path is printed on stdout, so `xdg-open "$(shot)"` works. `-` writes the PNG to stdout instead (`shot - | wl-copy`), and shot refuses when stdout is a terminal.

The file is written to a temporary file in the same directory and renamed into place, so a failed or interrupted write never leaves a partial PNG. Permissions are `0644` minus the umask.

Images are 8-bit RGB without alpha, upright, at the output's physical resolution. Output transforms are undone.

Exit status: 0 saved, 1 failed or cancelled, 2 usage error.

## Region capture

`shot -r` captures every output first, so menus and tooltips stay as they were, then covers each output with the frozen image, dimmed. Drag with the left button to select. Release saves. The selection stays on the output where the drag started and stops at its edges. Escape, a right-click, or a click without a drag cancels with status 1 and saves nothing.

The overlay buffer is the captured frame at full resolution, mapped onto the output with `wp-viewporter`, so what you select is exactly what's saved at any scale. Selection edges round outward to whole physical pixels.

## Clipboard

`-C`, or `[save] clipboard = true`, puts the PNG on the clipboard as `image/png` only, so pasting into a terminal does nothing instead of printing binary data. It works without a focused window, so monitor captures can be copied too.

A clipboard needs a process to hand the data to whoever pastes, so shot forks a small background process that owns the selection. The command returns as soon as that process has the clipboard, so key bindings don't wait. The process detaches from the terminal, keeps only the encoded PNG, and exits when something else is copied. Copying again with shot replaces the previous one.

## Notification

Every capture is announced through the notification server ([callia](../../callia/README.md), or any other), unless `[save] notify = false`. A saved one shows "Screenshot saved" with the path and the image; a click on it opens it in [view](../view/README.md), and its buttons open it, show it in [files](../files/README.md), or delete the file and close the notification. A capture that was only copied shows "Screenshot copied" for a moment. Captures written to stdout aren't announced.

The buttons need a process that listens for them, so shot forks one more small background process, detached like the clipboard's. It exits when the notification closes, or after an hour. Without a notification server the call fails in that process and shot doesn't notice.

## Configuration

shot reads `~/.config/shot/shot.conf` (or `$XDG_CONFIG_HOME/shot/shot.conf`). When the file is missing, shot writes the sample [`shot.conf`](shot.conf) there and says so on stderr. Delete the file to get the defaults back. Missing keys keep their built-in values, and a bad line is reported with its line number and ignored.

| Section | Key | Default | Meaning |
|---|---|---|---|
| `[save]` | `directory` | `~/Pictures/Screenshots` | Where captures go without a `FILE`. A leading `~/` means `HOME`. |
| | `name` | `%Y-%m-%d_%H-%M-%S.png` | `strftime` format. No `/`. |
| | `clipboard` | `true` | Also copy every saved capture to the clipboard. |
| | `notify` | `true` | Announce every capture with a notification (see above). |
| | `open` | `false` | Open every saved capture in [view](../view/README.md), detached, so shot returns straight away. Not for captures written to stdout. |
| `[capture]` | `cursor` | `false` | Always paint the cursor. `-c` does it for one capture. |
| `[png]` | `compression` | `6` | zlib level 0–9. |
| `[region]` | `dim` | `0.5` | Darkening outside the selection, 0–1. |
| | `border` | `2` | Outline width in logical pixels, 0–64. 0 hides it. |
| | `color` | `accent` | `#RRGGBB`, or `accent` for the wallpaper palette's accent (white without a palette). |

## Manual verification on dwl

- [x] `shot -l` lists the output and marks the focused one
- [x] `shot` writes a 1920×1080 PNG with correct colors
- [x] Two `shot` runs in the same second give `…png` and `…-1.png`
- [x] `shot -c FILE` includes the cursor
- [x] `shot - | file -` reports a PNG
- [x] An explicit existing `FILE` is replaced
- [x] Unknown `-o` name, unwritable directory and missing display each fail with a message and status 1, and leave no temporary file
- [x] The first run writes `~/.config/shot/shot.conf`, identical to the sample; later runs read it
- [x] Bad values, malformed lines and unknown keys are reported with line numbers, and defaults stay in effect
- [x] Captures without `FILE` go to the configured directory, which is created when missing
- [x] `shot -r -o X` is a usage error
- [x] `shot -r` maps a dimmed frozen frame over the whole output, bar included
- [x] `shot -r`: dragging shows the selection undimmed with an accent outline, and release saves exactly that area
- [x] `shot -C` copies without saving; a data-control reader receives `image/png` that is a valid PNG
- [x] `shot -C FILE` and `shot -C -` save and copy identical bytes, and `$(shot -C FILE)` returns at once
- [x] The background process has its own session, no terminal, stdio on `/dev/null`, cwd `/`, and exits when a new `shot -C` takes the clipboard
- [x] `[save] clipboard = true` copies every saved capture
- [x] Paste a `shot -r -C` capture into an application that accepts images
- [x] `shot FILE` shows "Screenshot saved" with the image; Show in folder runs `files`, a click on the card runs `view`, Delete removes the file and closes the card
- [x] `shot -C` shows "Screenshot copied" without an image
- [ ] Super+Shift+S (after a dwl restart) saves a region to `~/Pictures/Screenshots` and copies it
- [ ] Copying text elsewhere makes the background process exit
- [ ] `shot -r`: Escape, right-click and a plain click each cancel with status 1 and save nothing
- [ ] `shot -r`: dragging past the output's edge stops at the edge
- [ ] `shot -r` with a menu open: the menu is in the result
- [ ] `shot -r` at output scale 1.5: the saved size matches the drag in physical pixels, with sharp edges
- [ ] `shot` without `-c` leaves the cursor out (compare with a `-c` shot)
- [ ] `shot -` on a terminal refuses with status 2
- [ ] Two monitors: `shot -o NAME` picks the right one, and the default follows focus
- [ ] Rotated output (`wlr-randr --output X --transform 90`, then `flipped-90`) gives an upright image. `wlr-randr` isn't installed yet.
