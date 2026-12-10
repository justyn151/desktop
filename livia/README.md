# livia

The compositor that will replace dwl: floating first, with a tiling mode,
on wlroots and its scene graph. callia is its shell; livia draws only what
belongs to windows. The plan, 0.1 to 1.0, is in
[docs/compositor-roadmap.md](../docs/compositor-roadmap.md).

This is 0.9, the config: rules by app ID and title (floating, size,
position, monitor, tag, always on top, sticky, no title bar), `[input]`
for touchpads, mice and the keyboard's layout and repeat, `[monitor]` for
each output's mode, scale, position, transform and whether it's on, and
the title bars' height. All of it applies on save, and a line with a
mistake keeps what it set before.

Alt + Tab came early: livia lets callia capture each window
(ext-image-copy-capture of a toplevel) and names windows by their
ext-foreign-toplevel-list identifier in `livia-mode-v1` version 3, most
recently focused first, so callia's switcher shows live thumbnails in the
order they were used.

`livia-mode-v1` version 6 says which workspace each window is on and
whether it floats (`place`), and moves one (`set_workspace`):
ext-workspace says which workspace is shown and which is urgent, but not
what's on each, so with this callia's workspaces need no dwl IPC.

For callia's dock (1.7.1), `livia-mode-v1` version 5 says whether windows
cover a layer surface: a client asks for one of its own surfaces
(`get_cover`) and hears `covered 1` or `0` as windows come over it or
leave, without being told where any window is. A window counts when it's
shown (mapped, not minimized, on the workspace in view), by its frame where
it's going. Exclusive zones are laid out bars first: a surface along the
whole top or bottom before one along a side, so a dock on the left starts
below the bar whichever started first.

For login, livia has a greeter mode: `livia --greeter CMD` runs CMD alone,
as greetd's greeter (login's wrapper runs `callia greeter` in it). It reads
no `livia.conf` and writes nothing into the greeter user's home, so it has
no bindings but VT switching. It has no XWayland and no title bars, and it
exits when CMD does, with CMD's status. In greeter mode, and only there,
`livia-mode-v1` version 4 lets the login screen set the keyboard: the
layouts, which one is in use, and Num Lock. See
[login/](../login/README.md).

0.7 brought tiling. mod + space switches the whole desktop between
floating and tiling as Hyprland's dwindle: a new window splits the focused
one's space in half along its longer side (mod + right drag moves a split,
mod + o turns it), gaps between, focus following the pointer, borders in wall's
palette and no title bars. Dialogs, windows of one size and the apps a
`[rule]` names (view, page, the file picker) float over the tiles; mod + middle click floats or tiles one.
Switching back puts every window where it was. callia can follow and switch
the mode through `livia-mode-v1` (`compositor.mode()`).

0.8 brought the taskbar's compositor side: the window list through foreign toplevel
management (focus, minimize, restore, maximize, fullscreen and close from a
taskbar) and ext-foreign-toplevel-list; attention instead of stolen focus
(xdg-activation without a token from the user's input, or X11 from the
background, marks a window urgent, sent through `livia-mode-v1` version 2
and the workspaces); and Super tapped alone opening callia's launcher.

0.6 brought XWayland and games. X11 apps open as livia's windows,
placed, focused, snapped and maximized like any other, with livia's title
bar when they leave it to the window manager; their menus and tooltips go
where X puts them. XWayland starts only when the first X11 app connects.
Games get the pointer locked or confined, the mouse's motion as it is, and
tearing when fullscreen and asking for it; a fullscreen window nothing
covers goes straight to the screen.

0.5 brought the desktop's protocols: livia runs as the session from a
TTY, with callia as its shell. callia's bar, wallpaper, launcher, cards and
panels go in the layer shell's four layers, the bar's room kept clear of
maximized and snapped windows, and the panels that want the keyboard get it.
callia's workspace pill follows the tags, through ext-workspace and
`livia-mode-v1` version 6 (dwl's IPC until 2026-12-10). lock
locks it: every output covered, and a crashed locker leaves it covered
until another unlocks. shot and grim capture it; clip and callia keep the
clipboard; a playing video keeps the screen awake; `wlr-randr` changes
modes and scales; and the rest a desktop expects (gamma, output power,
cursor shapes, activation, fractional scale, presentation time).

0.4 brought title bars. An app that asks for one through xdg-decoration
gets livia's: its title, then minimize, maximize and close, in wall's
palette (read again when the wallpaper changes), the focused window's
tinted with the accent. Drag it to move the window (and snap it), double
click it to maximize; the edges around it resize. deal, files, view and
page ask for one; GTK apps, Helium and others that draw their own don't
get a second.

0.3 brought snapping. A window dragged to the left or right edge of the
screen snaps to that half, to a corner a quarter, to the top edge it
maximizes; the place is shaded while the button's held. Dragged off again it
has its size back. mod + arrows do the same from the keyboard: left and
right halves, up maximizes, down puts it back. A moved window stops for a
few pixels at the screen's edges and at the windows beside it.

0.2 made it floating. Every window floats: it opens where that app was
last, or centred on the output under the pointer, and a dialog over its
parent. A click focuses and raises a window (the click goes to it too).
mod + left drag moves a window and mod + right drag resizes it from the
nearest corner, down to its minimum; an app's own title bar does the same.
Windows maximize and go fullscreen and come back to their box; dragging a
maximized one puts it back under the pointer. A fullscreen window is over
the bar and the other windows until another on its output is focused
(Alt+Tab out of a game), and over them again when it's focused. An X11 game
going windowed gets the size it asked for. One that goes fullscreen the old
way, taking off its decorations and covering a whole output without asking
(ETS2), is fullscreen all the same, over the bar, until it asks for a
window's size or its decorations back. X hears when a window is minimized
and restored (WM_STATE), which Wine's games wait for after minimizing
themselves on losing focus. While an X11 window is resized by the user, it
gets the next size once it has drawn the last (or a quarter second on), so
a game doesn't rebuild its swapchain on every motion. Nine tags work like virtual
desktops, one view for the whole desktop. A window can be kept always on
top, or sticky (on every tag). Focus and swap go by direction. Keys come
from `livia.conf`, read again whenever it's saved.

0.1 was the skeleton: outputs, xdg-shell windows and their popups,
keyboards and pointers, one seat, the clipboard and the primary selection.
Until 0.5 livia ran only nested, as a window inside dwl.

## Build

```sh
make
sudo make install   # into /usr; PREFIX=... for elsewhere
```

Needs wlroots 0.20, wayland-server, xkbcommon, libdrm, freetype2,
fontconfig, xcb, xcb-icccm and wayland-protocols, plus desk's Layer 0 and fonts (`../desk`,
built in). `make check` also needs
wayland-client, wlr-protocols and xcb; its X11 checks need Xwayland, and
are skipped without it.

## Run

From a TTY, as the session, with callia as its shell:

```sh
livia -s callia
```

`make install` also puts `livia.desktop` in `wayland-sessions`, so a display
manager offers it, running the same. Put callia, deal, run and the rest on
the session's `PATH` first, as for dwl.

As the session, livia sets `XDG_CURRENT_DESKTOP=livia` (unless a display
manager did) and hands `WAYLAND_DISPLAY`, `DISPLAY` and it to D-Bus and
systemd activation, as dwl does, so xdg-desktop-portal (screen sharing, the
file dialog) opens on livia's screen. Portals still running from an earlier
session are stopped then, to start again on demand here: one left from a
session that ended speaks to a display that's gone, and screen sharing
disappears from OBS. `make -C ../files portal` installs
`livia-portals.conf` beside dwl's.

Run one desktop at a time. Both share the user's D-Bus session, so with
dwl still running on another TTY its callia keeps the notifications (the
other callia waits its turn), its xdg-desktop-portal shares dwl's screen,
and an app that allows one copy, Steam or Helium, opens in dwl.

Inside dwl, from a terminal, livia runs nested instead:

```sh
livia -s deal
```

wlroots opens a window in dwl with livia's desktop in it. `-s` starts a
command once livia is up, and ends it when livia quits. Clients started
inside, and the keys' `spawn`, get livia's `WAYLAND_DISPLAY`. callia's
socket is named after `WAYLAND_DISPLAY`, so mod + D asks the right callia,
or falls back to `run` when only dwl's runs one.

```
livia [-c CONFIG] [-s COMMAND] [-d]
  -c, --config FILE   read the keys from FILE
  -s, --startup CMD   run CMD through sh once livia is up
  -d, --debug         wlroots' debug log, with livia's map and unmap lines
```

## Keys

`~/.config/livia/livia.conf` is written with the defaults
([livia.conf](livia.conf)) on first start. Saving it applies it; a line
with a mistake is reported with its number and keeps what it set before
(a misspelt key name or action, the binding it had), the rest applies.

```ini
[keys]
mod+return = spawn deal
mod+q = close
mod+shift+q = quit
```

A key is modifiers then one xkb key name, case ignored. `mod` is Super, or
Alt while livia is nested (inside another compositor, which takes Super keys
first); `mod = super` in `[keys]` chooses. A binding's key and its release
don't reach the window. Ctrl+Alt+F1 to F12 change VT on a real session.

| Action | What it does |
|---|---|
| `spawn COMMAND` | Runs COMMAND through `sh -c` |
| `close`, `quit` | Closes the focused window; quits livia |
| `overview` | Every window in view on the output under the pointer, zoomed out into a grid over the dimmed desktop and live (Super + Tab); a click, or the arrows and Return, brings one forward; Escape or the binding again leaves |
| `view N`, `tag N` | Shows tag N (1 to 9); sends the focused window there |
| `minimize`, `restore` | Hides the focused window; brings back the one minimized last |
| `snap DIR` | `left` or `right`: that half of the screen; `up` maximizes, `down` puts it back |
| `focus DIR`, `swap DIR` | The nearest window `left`, `right`, `up` or `down`: focus it, or trade places and sizes with it |
| `fullscreen`, `maximize` | On or off for the focused window |
| `always-on-top`, `sticky` | On or off: above the other windows; shown on every tag |
| `brightness STEP` | The backlight up or down by STEP percent (`+5`, `-5`) through logind, shown by callia's OSD |

| Keys (defaults) | Action |
|---|---|
| mod + Return, `e` | deal, files |
| mod + `d`, `w` | callia's launcher and wallpaper picker (run and wall's browser without callia) |
| mod + Shift + `s` | shot |
| mod + `q`, mod + Shift + `q` | Close the window; quit |
| mod + `h` `j` `k` `l` | Focus left, down, up, right |
| mod + Shift + `h` `j` `k` `l` | Swap that way |
| mod + arrows | Snap left, right; maximize; put back |
| mod + `f`, mod + Shift + `f` | Fullscreen; maximize |
| mod + `t`, mod + `s` | Always on top; sticky |
| mod + `m`, mod + Shift + `m` | Minimize; restore |
| mod + 1 to 9, mod + Shift + 1 to 9 | Show a tag; send the window to it |
| Volume and brightness keys | `wpctl`; the backlight |
| mod + left drag, mod + right drag | Move (to an edge or corner to snap); resize from the nearest corner |

A button pressed on a surface keeps the pointer there, outside it too,
until the last button is up (Wayland's implicit grab): a slider, a
selection or callia's bar modules can be dragged past the surface's edge.

A `livia.conf` from before a version keeps its keys: a new default only
reaches it by hand (or by deleting the file, which writes the new defaults).
A section it doesn't have takes the defaults below.

## Settings

| Section | Settings |
|---|---|
| `[mode]` | `default`: `floating` or `tiling` to start in |
| `[gaps]` | `inner`, `outer`: tiling's, in pixels |
| `[appearance]` | `border_width` (tiling's borders), `title_bar_height` (16 to 96, default 32), `cursor_theme` (an XCursor theme's name, from `~/.local/share/icons` or `/usr/share/icons`; `default` is the system's), `cursor_size` (8 to 256, default 24): applied on save, to livia's own cursor, the shapes it draws for apps, X's, and `XCURSOR_THEME`/`XCURSOR_SIZE` for apps started after |
| `[effects]` | `blur`: layer namespaces, by prefix and separated by spaces (`callia`), whose top and overlay surfaces have what's below the top layer (the wallpaper, the windows) blurred behind them, dual Kawase at half size and cut to where the surface is at least half opaque, so not its shadow; empty, none. Only with the GLES2 renderer. Each output is drawn again only when something on it changed |
| `[idle]` | `dim_after`, `lock_after`, `screen_off_after`, `suspend_after`: minutes without input before livia dims every output (half black over everything), runs `lock_command` (when not locked already), turns the outputs off (kept in the layout, as output power does it) and suspends (`systemctl suspend`, locking first when there's a lock command); 0, never. An idle inhibitor on a window shown holds them off. Input lifts the dimming and turns the outputs on again. livia still offers ext-idle-notify for an idle daemon of your own |
| `[input]` | Touchpads and mice through libinput: `tap_to_click`, `tap_and_drag`, `drag_lock` (true), `natural_scrolling` (false), `disable_while_typing` (true), `left_handed`, `middle_button_emulation` (false), `pointer_speed` (-1 to 1, 0), `accel` (`adaptive` or `flat`), `scroll_method` (`two_finger`, `edge`, `button`, `none`), `click_method` (`button_areas`, `clickfinger`, `none`). The keyboard: xkb's `layout`, `variant`, `options`, `model`, and `repeat_rate` (25 a second), `repeat_delay` (600 ms). dwl's `config.h` values are the defaults |
| `[monitor]` | One per output: `name` (or `*` for every one not named), `mode` (`1920x1080` or `1920x1080@60`), `scale`, `position` (`0,0`), `transform` (`normal`, `90`, `180`, `270`, `flipped`, `flipped-90`...), `enabled`. Left out, an output has its preferred mode, scale 1, and goes after the others |
| `[rule]` | One per rule: `app_id` and `title` match (an X11 window's class is its app ID), each a pattern with `*` and `?`; then `floating`, `size` (`800x600`, without the title bar), `position` (`100,50` from the usable area's corner, or `center`), `monitor`, `tag`, `always_on_top`, `sticky`, `title_bar = false`. A later rule's settings win over an earlier one's |

A layout xkb doesn't know keeps the keyboard as it was. Saving
`[monitor]` changes only what differs, so saving something else doesn't
flicker the screen; it also puts back a scale or mode `wlr-randr` changed.

## Remembered places

When a window closes, its place and size are kept by app ID in
`$XDG_STATE_HOME/livia/places` (`~/.local/state/livia/places`), a line
`X Y WIDTH HEIGHT APP_ID` each, the most recent first, 200 apps at most.
The app's next window opens there, unless that's off every output now, when
it's centred. Dialogs (windows with a parent) aren't kept: they open over
their parent.

## Files

| File | What |
|---|---|
| `livia.c` | Startup, outputs, spawning, signals, shutdown |
| `window.c` | xdg-shell windows and popups: placement, focus, stacking, maximize and fullscreen, snapping, edge resistance, tags, on top and sticky, directions |
| `input.c` | Keyboards (a group, and virtual ones), pointers, the seat, bindings, moving and resizing |
| `config.c` | `livia.conf`: the defaults, parsing, the reload |
| `decoration.c` | Title bars: xdg-decoration, their buffers, the palette and its reload, clicks on them |
| `title.c` | Drawing a title bar |
| `places.c` | The remembered places |
| `test/` | `probe`, a test client, and `check.sh` |

`make lines` counts what the 5,000-line budget counts: 1,213 lines at 0.1,
1,877 at 0.2, 2,155 at 0.3, 2,895 at 0.4.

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
For 0.2, in a second livia: moving and resizing by mod + drag (from either
corner, stopping at the minimum, the clicks not reaching the window), an
app's own title bar moving it, maximize then fullscreen then out of both
back to the box, a closed window's place kept and used, tags, sticky,
always on top, directional focus and swap. For 0.3: snapping to the left
half, a quarter and maximized by drag (only on release), dragging a snapped
window off with its size back and the pointer as far across it, mod + arrows
on a window never dragged, two halves filling the screen, and edge
resistance. For 0.4: title bars given and not, by what each app asks;
the bar above the window, its clicks not the window's, dragging, double
clicking, the three buttons, the edges resizing, snapping by the bar, and a
palette rewritten mid-run. For 0.7: the mode by key and by protocol;
tile sizes worked out by hand for dwindle (a lone tile, side by side, the
second split one above the other, a split after the focused window, no
gaps); borders; focus following
the pointer; swapping; floating by key and by rule; a tile dropped on another swapping with it; and every
window back at its size floating again. For 0.6, with `xprobe`, an X11 client on
xcb: XWayland started only for the first X11 app; X11 windows placed under
a title bar or without one, as they ask, focused by a click on the bar,
dragged with X told where they went, clicked inside, maximized, fullscreen,
snapped and closed; an override-redirect menu where X put it, over the
window, with the pointer and the click; a game mapped fullscreen, under a
window focused after it and over everything once focused again, going
windowed at the size it asked for while fullscreen, and mapped again at its
own size, not its last place's; one fullscreen the old way over the bar and
windowed again, minimizing itself with X told iconic and then normal when
brought back, and resized to where the drag ended. And a Wayland window's pointer lock,
holding against the mouse with the motion sent as it is. For 0.5: every protocol the desktop uses
offered; layer surfaces in each layer, exclusive zones shrinking what
maximize and snapping use and given back when they go, exclusive and
on-demand keyboard focus; the workspaces as callia reads them
(ext-workspace and `livia-mode-v1`'s places) shown, filled and emptied, and
a window moved by `set_workspace`; and the lock, which holds the keys and the
pointer, stays locked when its locker is killed, and is unlocked by
another. For login 0.1, `--greeter`: livia exits as its command did (128 +
the signal when it's killed), writes no config, gives the command no X
display and offers no title bars. For 0.9: a rule by title giving size and position, one by app ID
giving a tag, `title_bar = false` refusing a bar asked for, the title bar's
height, `[input]`'s layout and repeat reaching the windows, open ones
included, and `[monitor]`'s mode and scale; and mistakes: a bad value
keeping the last good one rather than the default, a layout xkb doesn't
know keeping the keymap, a misspelt key or action keeping its binding. Where a window is gets checked
by moving the pointer off it and back: `probe` prints where it entered.

On the GPU renderer, `LSAN_OPTIONS=suppressions=test/lsan.supp` hides
Mesa's libdbus leaks, which aren't livia's. Mesa also leaks 112 bytes from
its driver, unloaded before the report so it has no name to suppress: a
livia with no clients shows it on the GPU renderer and not on pixman.

0.1, automated (2026-12-06): `make check` passes, 20 of 20. deal, files,
view and Helium (`--ozone-platform=wayland`) open and map in a headless
livia on the GPU renderer, with no sanitizer reports of livia's own.

0.9, automated (2026-12-06): `make check` passes, 233 of 233, three times
in a row.

0.9, by hand, from a TTY:

- [ ] Every setting takes effect on save, the touchpad's and the keyboard layout included
- [ ] A rule added while the app is closed applies when it opens (Steam's Friends List: 360x720, on top)
- [ ] A `[monitor]` scale on the laptop's screen, and an external one placed beside it
- [ ] dwl's `config.h` settings carried over produce the same desktop

0.7, automated (2026-12-06): `make check` passes, 191 of 191, four times
in a row.

0.7, by hand, from a TTY:

- [ ] Switching modes with five windows open and back again: every window returns to its floating place
- [ ] Directional focus and swap behave as in dwl
- [ ] page and blue float over the tiles; a file picker opens floating
- [ ] The gaps keys and the config's gaps apply

0.6, automated (2026-12-06): `make check` passes, 151 of 151, three times
in a row. An X11 window maps in a headless livia on the GPU renderer too.

0.6, by hand, from a TTY:

- [x] Steam opens; its menus and popups appear where they should; its window moves and snaps (2026-12-06)
- [ ] A native or Proton game and an older X11 game, fullscreen and windowed: the mouse locked and captured
- [ ] Leaving a fullscreen game (Super + another tag) and back

0.5, automated (2026-12-06): `make check` passes, 121 of 121, three times
in a row. callia (bar, wallpaper and workspace pill), files and deal in a
headless livia, captured by grim and shot.

0.5, by hand, from a TTY:

- [x] livia runs as the session with callia (2026-12-06)
- [ ] callia as under dwl: the bar, the launcher, the OSD, notifications, the mixer, the Bluetooth and Wi-Fi panels, the wallpaper picker, the bar's menu, Settings as a window
- [ ] The workspace pill follows mod + 1 to 9, and clicking it switches
- [ ] lock covers every output and unlocks
- [ ] shot takes a region and a monitor; clip keeps the clipboard after its source quits
- [ ] A video playing fullscreen in Helium keeps the screen from dimming
- [ ] `wlr-randr` changes a mode and a scale
- [x] Screen sharing through `xdg-desktop-portal-wlr`, in OBS (2026-12-06)

0.4, automated (2026-12-06): `make check` passes, 90 of 90, three times
in a row. deal, files and view open with a title bar in a headless livia on
the GPU renderer, Helium without one.

0.4, by hand, nested in dwl (deal, files and view rebuilt, and installed,
so they ask for title bars), reported working 2026-12-06:

- [x] deal, files and view have a title bar, Helium only its own
- [x] The bar looks right: the title, the buttons, the focused one tinted; hovering lights a button, close goes red
- [x] Dragging the bar moves and snaps; a double click maximizes; the buttons work; Alt + Shift + M brings back a minimized window
- [x] The edges around deal resize it
- [x] Changing the wallpaper with wall recolours the bars
- [x] cd in deal: the title follows

0.3, automated (2026-12-06): `make check` passes, 70 of 70, three times
in a row. files, deal and Helium still open in a headless livia on the GPU
renderer.

0.3, by hand, nested in dwl:

- [ ] Alt + drag a window to each edge and corner: the shade shows where it goes, and it goes there
- [ ] Dragged off, it has its old size, under the pointer; Helium's tab strip does the same
- [ ] Alt + arrows on deal and Helium
- [ ] The resistance at the edges feels light, not sticky

0.2, automated (2026-12-06): `make check` passes, 51 of 51, twice in a
row. deal, files and Helium open in a headless livia on the GPU renderer,
and their places are written when they close.

0.2, by hand, nested in dwl:

- [ ] Alt + left drag moves a window, Alt + right drag resizes it; Helium's tab strip drags it
- [ ] files opens where it was closed last time
- [ ] Alt + Shift + F maximizes, Alt + F fullscreens, and out of both it's back where it was; YouTube's fullscreen button in Helium too
- [ ] Alt + 2 shows an empty tag, Alt + Shift + 2 sends a window there; Alt + T and Alt + S
- [ ] On a real session later (0.5): the brightness keys

0.1, by hand, nested in dwl:

- [ ] `livia -s deal` opens a window in dwl; deal, files and Helium open in it
- [ ] Clicking a window focuses and raises it; typing goes to it
- [ ] Alt+Q closes the focused window, Alt+Shift+Q quits
- [ ] Changing a key in `livia.conf` and saving takes effect without a restart
