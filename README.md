# callia-picker

The wallpaper picker from callia on its own: a full-screen overlay in four
styles that sets wallpapers through [skwd](https://copr.fedorainfracloud.org/coprs/piixini/skwd-wall-v2/)
(`skwd-helm apply`), so skwd's transitions and colours still apply. It needs a
Wayland compositor with wlr-layer-shell, such as KDE Plasma's. The rest of the
desktop is on `main`.

```sh
callia-picker              # open it; run again, it closes
callia-picker app NAME     # run another app, ~/.config/callia-picker/apps/NAME.lua
```

Arrows move, Enter applies, typing searches, Tab filters by colour, Ctrl+I
shows the details, Escape closes.

## Build and install

```sh
make
make install               # into ~/.local; PREFIX=... for elsewhere
```

On Fedora (Lua 5.4 is included, as Fedora has no headers for it):

```sh
sudo dnf install gcc make pkgconf wayland-devel wayland-protocols-devel wlr-protocols-devel \
  libglvnd-devel ffmpeg-devel freetype-devel fontconfig-devel libpng-devel libjpeg-turbo-devel \
  librsvg2-devel cairo-devel libxkbcommon-devel libwebp-devel
```

(`ffmpeg-free-devel` in place of `ffmpeg-devel` without RPM Fusion.) The icons
need the Material Symbols Rounded font.

## Settings

`~/.config/callia-picker/picker.conf`. Saving it changes an open picker at once.

```ini
[wallpapers]
# accordion, wall, depth or sand
style = accordion

[browser]
directories = ~/Pictures/Wallpapers, ~/Pictures/More
recursive = true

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

## What's where

| Path | What it is |
| --- | --- |
| `lua/apps/picker.lua` | The picker |
| `lua/lib/ui.lua`, `style.lua` | The widgets (rows, switches, sliders, sheets, search, toasts) and their look |
| `lua/lib/conf.lua` | Reads and writes `picker.conf`, keeping its comments |
| `lua/lib/transitions.lua`, `wallshow.lua` | callia's wallpaper transitions. The picker doesn't use them; kept for previews |
| `lua/types/` | Annotations for lua-language-server |
| `src/` | The engine: Wayland, rendering, layout, animation, Lua. `src/wallpaper.c` is all that knows about skwd |
| `src/modules/` | `require "fs"`: folders and files, for choosing a folder |
| `reference/callia-settings.lua` | callia's whole Settings app, to take from. Not built and doesn't run here |
| `third_party/lua/` | Lua 5.4.8 (MIT) |

The Lua files are built into the program. The picker is written to
`~/.config/callia-picker/apps/` at the first start and updated with the program
unless you edit it; a module in `~/.config/callia-picker/lib/` is used in place
of the built-in one of that name.

## A settings app

Put a file in `lua/apps/settings.lua` that returns a `Window { ... }`, build,
and run `callia-picker app settings`. While working on it, edit
`~/.config/callia-picker/apps/settings.lua` instead: it reloads as it's saved.

```lua
local ui = require "ui"
local conf = require "conf"

return Window {
  title = "Picker settings", app_id = "callia-picker.settings", size = { 720, 460 },
  Column { self = "stretch", background = style.window, padding = 24, gap = 16, align = "stretch",
    ui.text("Picker settings", { size = 24, weight = "bold" }),
    ui.button { "Use the wall", on_click = function() conf.set(conf.path, "wallpapers", "style", "wall") end },
  },
}
```

An open picker follows what it writes. In `reference/callia-settings.lua`,
`picker_pane` (the style cards), `transition_pane`, `appearance` and
`animation_page` are the parts about the picker, and the end of the file has the
sidebar, the search and the window.
