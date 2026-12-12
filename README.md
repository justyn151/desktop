# callia-picker

The wallpaper picker from callia on its own: a full-screen overlay in five
styles, and the wallpaper itself, drawn under the windows with callia's
transitions. It needs a Wayland compositor with wlr-layer-shell, such as KDE
Plasma's. The rest of the desktop is on `main`.

```sh
callia-picker              # open it; run again, it closes
callia-picker app settings   # its settings, in a window
callia-picker app wallpaper  # draw the wallpaper (the service below runs it)
callia-picker app NAME     # run another app, ~/.config/callia-picker/apps/NAME.lua
```

The first three buttons (Ctrl+1, 2, 3) are your own wallpapers, Wallhaven and
the videos on Steam's Workshop.

A search in your own wallpapers looks for each word, in any order, in their
names and the folders they're in.

Arrows move, Enter applies, typing searches, Tab filters by colour, Ctrl+I
shows the details, Ctrl+D goes to the next display, Escape closes.

## Build and install

```sh
make
make install               # into ~/.local; PREFIX=... for elsewhere
systemctl --user enable --now callia-wallpaper.service   # draw the wallpaper, from login on
```

On Fedora (Lua 5.4 is included, as Fedora has no headers for it):

```sh
sudo dnf install gcc make pkgconf wayland-devel wayland-protocols-devel wlr-protocols-devel \
  libglvnd-devel ffmpeg-devel freetype-devel fontconfig-devel libpng-devel libjpeg-turbo-devel \
  librsvg2-devel cairo-devel libxkbcommon-devel libwebp-devel
```

(`ffmpeg-free-devel` in place of `ffmpeg-devel` without RPM Fusion.) The icons'
font, Material Symbols Rounded, is included, and `make install` installs it.

## Settings

`~/.config/callia-picker/picker.conf`. Saving it changes an open picker at once.

```ini
[wallpapers]
# accordion, slant, wall, sand or pop
style = accordion
# behind the picker: blurred (the selected wallpaper) or wallpaper (nothing: the picker alone, over the desktop and its windows)
background = blurred
# the display it opens on: focused, or one's name, such as DP-1
display = focused

[wallpaper]
# callia, plasma or skwd
backend = callia
transition = random
# seconds, or own for each transition's own
length = own
# with several displays: same, or separate (each can have its own)
displays = same
# a video stops while a maximized or fullscreen window hides it: covered or never
pause = covered
# on battery, a video's still picture instead
pause_on_battery = false

[browser]
directories = ~/Pictures/Wallpapers, ~/Pictures/More
recursive = true
# Wallpaper Engine's videos that Steam has downloaded
steam = true

[style]
# dark, light or auto (then light = 07:00 and dark = 19:00)
mode = dark
# 0 to 2
roundness = 1
opacity = 0.97
reduced_motion = false

[animation]
enabled = true
# 0.05 to 20
speed = 1

[font]
sans = Inter, Noto Sans
```

## Wallhaven and Steam

Typing searches there, and nothing typed shows what's popular. Enter downloads
the chosen one and sets it, with the picker left open. Pictures go into the
first folder of `[browser] directories`.
Both are used without an account or a key, through `curl`; searches and previews
are kept in `~/.cache/callia-picker/online`.

- Wallhaven: pictures safe for work, 1920 x 1080 or larger. The colours search too.
- Steam: Wallpaper Engine's videos, without those rated Questionable or Mature.
  Steam hands them only to an account that has Wallpaper Engine. The Steam app
  downloads them, with the account logged in there; Wallpaper Engine needn't be
  running. What it has downloaded, and what you're subscribed to, is in the
  library by itself, played from Steam's folder. Without the Steam app,
  `steamcmd` does it when that's installed, you've logged in once with
  `steamcmd +login NAME`, and `picker.conf` has the name:

  ```ini
  [online]
  steam_user = NAME
  ```

## Who draws the wallpaper

`[wallpaper] backend` is one of:

- `callia` (the default): `apps/wallpaper.lua`, under the windows and over
  Plasma's desktop. Clicks go through to Plasma, but its desktop icons and
  widgets are covered. Plasma is given the same picture
  (`plasma-apply-wallpaperimage`), so it's there when callia isn't running.
- `plasma`: Plasma itself, with a wallpaper plugin of callia's (`plasma/`, which
  `make install` puts in place). Plasma's icons, widgets and selection show over
  it, as it's part of the desktop. Pictures, videos and one for each display
  work; a change is a fade, without callia's transitions, and
  `pause_on_battery` does nothing. A display connected for the first time shows
  it from the next wallpaper set on. Videos need Qt Multimedia (on Fedora
  `qt6-qtmultimedia`).
- `skwd`: [skwd](https://copr.fedorainfracloud.org/coprs/piixini/skwd-wall-v2/)
  draws it, with its own transitions and colours (`skwd-helm apply`).

`transition` is `random`, a family (`subject`, `depth`, `simple` or `sand`:
another of it each time) or one by name, such as `pencil`, `ink` or `vortex`; they're
listed in `lua/lib/transitions.lua`. The subject's start from the wallpaper's
subject and the depth ones go by how near each part of it is, once subject
detection is installed; without it, from the middle and from the top down.

### Several displays

They all show the same wallpaper until `[wallpaper] displays` is `separate`, or
"Its own" in Settings, under Displays. Then the picker has a button for the
display it's choosing for, the one it's on at first; Ctrl+D goes to the next, and
to all of them. One set on all replaces each one's own. A display without its
own shows the last one set on all. Settings shows them as they stand: click one
to choose for it.

The choices are kept by the connector's name (`DP-1`), through unplugging too.
This needs the `callia` or `plasma` backend: skwd is told of every display at
once. With `callia`, Plasma is only given what's set on all of them.

### Videos

A video (mp4, webm, mkv, mov, m4v, avi or gif) plays muted, over and over. The
graphics card decodes it when it can, through VA-API; otherwise the processor
does, which costs far more (a 1080p one at 60 fps takes about 4% of a core the
first way and 40% the second). What it decodes goes to the compositor as it is,
without being drawn here first, where the compositor takes NV12 video (KWin
does); 10-bit videos are drawn. It stops while a maximized or fullscreen window
hides it. Plasma tells that only to programs whose `.desktop` file asks, so it
takes `make install`.

In the picker a video has a play mark, and plays while the pointer is on it: at
most 30 frames a second, one at a time. On Steam's page everything is a video;
what plays there is the moving preview, which not all have.

### Subject detection

Off until it's downloaded: the button in Settings, under Wallpaper, or
`callia-picker detect install` (about 155 MB, into
`~/.local/share/callia-picker/detect`; `detect remove` deletes it). It's for
64-bit Intel and AMD processors and needs `curl`, `tar` and `sha256sum`. Two
models look at each wallpaper once, on this computer, in a low-priority process
of their own:

- [BiRefNet lite](https://huggingface.co/onnx-community/BiRefNet_lite-ONNX)
  (MIT) cuts out the subject: about 10 seconds and 4.4 GB of memory each. It
  waits until 5 GB is free, and is left out on a computer with under 7 GB.
- [Depth Anything V2 small](https://huggingface.co/onnx-community/depth-anything-v2-small)
  (Apache 2.0) says how near everything is: about a second.

[ONNX Runtime](https://onnxruntime.ai) (MIT) runs them. Each file is of a fixed
version and checked against its SHA-256. The results are kept beside the
thumbnails, in `~/.cache/callia-picker/wallpapers`.

## What's where

| Path | What it is |
| --- | --- |
| `lua/apps/picker.lua` | The picker |
| `lua/apps/settings.lua` | The settings window |
| `lua/apps/wallpaper.lua` | The wallpaper |
| `lua/lib/ui.lua`, `style.lua` | The widgets (rows, switches, sliders, sheets, search, toasts) and their look |
| `lua/lib/conf.lua` | Reads and writes `picker.conf`, keeping its comments |
| `lua/lib/transitions.lua`, `wallshow.lua` | The transitions, and playing them |
| `lua/lib/online.lua`, `json.lua` | Searching Wallhaven and Steam's Workshop, and downloading |
| `lua/types/` | Annotations for lua-language-server |
| `src/` | The engine: Wayland, rendering, layout, animation, Lua. `src/wallpaper.c` knows which wallpaper it is and who draws it |
| `src/modules/` | `require "fs"`: folders and files, for choosing a folder |
| `reference/callia-settings.lua` | callia's whole Settings app, to take from. Not built and doesn't run here |
| `src/detect.c` | Subject detection: its download, the models and the background process |
| `src/video.c`, `src/direct.c`, `src/windows.c` | Playing videos, handing them to the compositor, and whether a window hides them |
| `plasma/` | The wallpaper plugin for Plasma, in QML |
| `third_party/plasma-wayland-protocols/` | Plasma's protocol for that (LGPL 2.1 or later) |
| `third_party/lua/` | Lua 5.4.8 (MIT) |
| `third_party/material-symbols/` | The icons' font, Material Symbols Rounded (Apache 2.0) |
| `third_party/onnxruntime/` | ONNX Runtime's C header (MIT); the runtime itself is downloaded |

The Lua files are built into the program. The picker is written to
`~/.config/callia-picker/apps/` at the first start and updated with the program
unless you edit it; a module in `~/.config/callia-picker/lib/` is used in place
of the built-in one of that name.

## The settings app

`callia-picker app settings`, or the gear in the picker, opens
`lua/apps/settings.lua`: the picker's style, the wallpaper's transition (with a
preview) and who draws it, the displays, the folders, the look and the motion. It writes
`picker.conf`, keeping its comments; Reset takes a page's keys out again. To
change it, edit `~/.config/callia-picker/apps/settings.lua`: it reloads as it's
saved.

A `Window` with `decorations = false` gets no title bar from the compositor:
`ui.frame` draws its background and rounded corners, `ui.title_bar` the bar
(drag to move, double click to maximize, right click for the window menu), and
its edges resize it. A control writes `picker.conf` with
`conf.set(conf.path, "wallpapers", "style", "wall")`.

An open picker follows what it writes. In `reference/callia-settings.lua`,
`picker_pane` (the style cards), `transition_pane`, `appearance` and
`animation_page` are the parts about the picker, and the end of the file has the
sidebar, the search and the window.
