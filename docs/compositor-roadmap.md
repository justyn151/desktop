# Compositor roadmap

Implementation plan for our own Wayland compositor, the one that replaces dwl ([PLAN.md](../PLAN.md#phase-7-our-own-compositor-very-last), Phase 7), from 0.1 to 1.0. Noted 2026-11-30. It's the very last piece of the desktop: it starts after everything else is done, and dwl stays the daily driver until this can take over without losing anything.

It has no name yet. `wm` is the working name below, for the binary, the config directory and the IPC.

## What it is

A floating-first compositor with a tiling mode, on wlroots. Floating is the default and gets the care: title bars, Windows-style snapping, a taskbar. One key switches the whole desktop to tiling, which behaves like dwl does today, with bar back at the top. Switching modes is meant to feel like swapping one window manager for another.

## Starting point (2026-11-30)

dwl is the daily driver: `dwl/dwl.c` is 5,348 lines, plus `client.h` (395), `ime.h` (639) and `util.h` (70), on wlroots 0.20.2 and its scene graph (`wlr_scene`). It carries the patches this desktop depends on: the IPC bar reads (`dwl-ipc-unstable-v2`), gaps, directional focus and swap, wallpaper-derived borders, maximize, brightness through logind, and `dwl.conf` with live reload for the theme, gaps and appearance. Keys, window rules, monitor rules, touchpad and keyboard settings are still in `config.h`, so changing them means recompiling.

dwl already creates almost every protocol the new compositor needs, which makes `dwl.c` the reference for each one: layer shell, session lock, screencopy and `ext-image-copy-capture`, data control (both), primary selection, idle notify and idle inhibit, gamma control, output management and output power, pointer constraints and relative pointer, cursor shape, xdg-activation, xdg-decoration, `ext-foreign-toplevel-list`, fractional scale, viewporter, presentation time, single-pixel buffers, DRM syncobj, virtual keyboard and pointer, and XWayland.

### Decisions

- **On wlroots and `wlr_scene`, like dwl.** Our own renderer, input handling and DRM code are out: they alone would be far past the line budget. wlroots does the hard parts, and most protocols are a single `_create` call.
- **Under 5,000 lines for the window manager.** Any number of files (an exception to the one `.c`/`.h` rule). Not counted: generated protocol headers, the effects, the extensions, and bar's taskbar (that's bar's code). The rough budget, 2026-11-30:

  | Part | Lines |
  |---|---|
  | Core: outputs, input, focus, xdg-shell windows, tags | 1,500 |
  | Floating: move, resize, snapping, placement, title bars, on top, sticky | 900 |
  | Tiling and the toggle | 250 |
  | Layer shell, session lock and the other protocols | 500 |
  | XWayland | 300 |
  | IPC, the window list, attention | 430 |
  | Config: keys, rules, input settings, live reload | 300 |
  | **Total** | **about 4,200** |

- **No input methods.** dwl's `ime.h` relays an input method like fcitx5 for Chinese, Japanese or Korean. English and Indonesian both type straight from the US layout, so it's left out. Keyboard layouts through xkb still work, and the relay can come back if that changes.
- **The mode is global, not per tag.** Floating or tiling applies to the whole desktop, so bar doesn't jump between the bottom and the top when changing tags. Windows that float in dwl today (dialogs, page, blue, rule-floated apps) still float over the tiles in tiling mode.
- **Floating behaves like a regular desktop.** Click to focus and raise. New windows open centered on the monitor under the mouse, or where that app was last. Title bars for apps that don't draw their own. Tiling keeps dwl's focus-follows-mouse and borders only.
- **Everything is in the config, and it applies on save.** Keys, window rules, monitors, the touchpad and the keyboard included. No recompiling. `config.h` only holds the built-in defaults written out on first start. The config reader is desk's INI parser, with `DeskWatch` for the reload.
- **Standard protocols for the shell, not dwl's IPC.** bar becomes `bar.lua` in caliv ([caliv-roadmap.md](caliv-roadmap.md)), whose `compositor` service has a backend per compositor. This one gives it `ext-workspace-v1` for workspaces and `wlr-foreign-toplevel-management-unstable-v1` for the window list, plus a small protocol of its own for the floating/tiling mode, which no standard covers (0.8). `dwl-ipc-unstable-v2` is spoken too while switching over, so caliv's dwl backend keeps working, and dropped after 1.0 (decided 2026-12-03).
- **Attention doesn't steal focus.** An `xdg-activation-v1` request from a window that isn't focused marks it urgent instead of raising it. A token from a key press or a click that the user just made still focuses it, so launching from run or a link from deal works as expected.
- **No dwl fallback session after 1.0.** dwl is removed at the switch-over. The cost is that a crash takes every open window with it, so 1.0 requires headless tests and weeks of daily use first.

### The default shortcuts

A short list, nothing complicated. Super is the modifier.

| Keys | Action |
|---|---|
| Super + `h` `j` `k` `l` | Focus the window in that direction |
| Super + Shift + `h` `j` `k` `l` | Swap with the window in that direction |
| Super + 1 to 9 | Go to that workspace |
| Super + Shift + 1 to 9 | Send the window to that workspace |
| Super + `f` | Fullscreen |
| Super + Shift + `f` | Maximize |
| Super + `q` | Close the window |
| Super + Space | Switch between floating and tiling |
| Super + arrow left, right | Snap to that half (floating) |
| Super + arrow up, down | Maximize, restore (floating) |
| Super + left drag | Move a window |
| Super + right drag | Resize a window |
| Super + middle click | Float or tile one window |
| Super + Return, `e`, `d`, `w` | deal, files, run, wall's browser (as today) |
| Super + Shift + `s` | shot (as today) |
| Volume and brightness keys | vol and the backlight (as today) |

### What already exists

| Piece | Where | Used for |
|---|---|---|
| Every protocol's setup and handlers | `dwl/dwl.c` | The reference for 0.1 to 0.6 |
| IPC protocol, bar's client side | `dwl/protocols/dwl-ipc-unstable-v2.xml`, `bar/` | Unchanged IPC (0.5) |
| Wallpaper-derived borders, `dwl.conf` live reload | `dwl/dwl.c` | Colors and the reload model (0.9) |
| INI config, file watch, fonts, palette | desk | Config (0.1, 0.9), title bar text (0.4) |
| Brightness through logind's `SetBrightness` | `dwl/dwl.c` | The brightness keys (0.2) |
| Bar layout, modules, layer surface | `bar/` | The taskbar variant (0.8) |
| Search, ranking, `run --menu` (from clip 0.3) | `run/` | The super menu (0.8) |
| The effects plan | PLAN.md, "dwl: compositor effects" | Ported after 1.0 |

---

## 0.1: Skeleton

- A new `wm/` directory. Outputs, the scene graph, xdg-shell windows, keyboard and pointer, the seat, focus on click.
- Everything floats. New windows open centered on the output under the pointer.
- Keys come from `wm.conf` from day one, with the defaults written out on first start. Spawning, closing and quitting work.
- Runs nested inside dwl (the wlroots Wayland backend) for all testing until 0.5.

### Checks

- [ ] Starts nested in dwl and opens deal, files and Helium (`--ozone-platform=wayland`)
- [ ] Clicking a window focuses and raises it; typing goes to it
- [ ] Super + `q` closes the focused window, quitting exits cleanly with no leaks under ASan
- [ ] Changing a key in `wm.conf` and saving takes effect without a restart

## 0.2: Floating

- Super + left drag moves, super + right drag resizes from the nearest corner. Resizing respects the app's minimum and maximum size.
- Maximize, fullscreen and restore, each remembering the window's previous box.
- Tags: super + number and super + shift + number, nine of them, as in dwl.
- Always on top and sticky (shown on every tag), each a flag set from a key or a rule.
- Remembered places: the last position and size per app ID, kept in `$XDG_STATE_HOME/wm/`, used when the app opens again.
- The rest of the default shortcuts, including the brightness keys through logind.

### Checks

- [ ] Moving and resizing with the mouse, a window resized past its minimum stops there
- [ ] Maximize, then fullscreen, then out of both returns to the original box
- [ ] An always-on-top window stays above one that's clicked; a sticky one follows tag changes
- [ ] files opens where it was closed last time

## 0.3: Snapping

- Dragging to the left or right edge snaps to that half, a corner to a quarter, the top edge maximizes. An outline (a `wlr_scene_rect`) shows the target while the button is held.
- Dragging a snapped window away restores its size before the snap, with the pointer keeping its place on the window.
- Super + arrow left and right snap to halves, up maximizes, down restores.
- Light edge resistance: a moved window sticks for a few pixels at the screen's edges and at other windows' edges.
- Snapping respects bar's exclusive zone, so a half never goes under the taskbar.

### Checks

- [ ] Each edge and corner snaps where the outline showed
- [ ] A snapped window dragged off the edge has its old size again
- [ ] Two windows snapped left and right fill the screen above the taskbar with the gap between
- [ ] Super + arrows work on a window that was never dragged

## 0.4: Title bars

- Server-side decorations through `xdg-decoration`: apps that ask for them (or don't speak the protocol) get a title bar. GTK apps keep their own.
- The bar: the app's title, minimize, maximize and close. Dragging it moves the window, double-clicking it maximizes, and clicking the buttons does what they say. Text through desk's fonts, colors from the palette, the focused window highlighted.
- Rendered into a buffer per window and redrawn only when the title, the width, focus or the palette changes.
- Tiling mode (0.7) hides them. A rule can turn them off per app.

### Checks

- [ ] deal gets a title bar; Helium and files don't get a second one
- [ ] Dragging the title bar moves the window and snaps like a super-drag
- [ ] Changing the wallpaper recolors the title bars
- [ ] The title updates as deal's tab title changes

## 0.5: Desktop protocols

- Layer shell for bar, run, wall and notify, with exclusive zones and keyboard focus for run.
- `ext-session-lock-v1` for lock, with every output covered and nothing shown on a crash of the locker.
- `ext-workspace-v1` for caliv's workspaces, and the `dwl-ipc-unstable-v2` IPC as a stopgap, so caliv's dwl backend works unchanged until its own backend is done.
- Screencopy and `ext-image-copy-capture` for shot, data control and primary selection for clip, idle notify and idle inhibit, gamma control, output management and output power, cursor shape, xdg-activation (focus for now, attention in 0.8), viewporter, fractional scale, presentation time, single-pixel buffers, DRM syncobj, virtual keyboard and pointer.
- From here it runs as a real session from a TTY, not only nested.

### Checks

- [ ] bar, run, wall, notify and lock all work as they do under dwl
- [ ] shot takes a region, a window and a monitor; clip keeps the clipboard after its source quits
- [ ] A video playing fullscreen in Helium keeps the screen from dimming
- [ ] The display settings tool (Phase 6) or `wlr-randr` changes a mode and a scale
- [ ] Screen sharing through `xdg-desktop-portal-wlr` in Helium

## 0.6: XWayland and games

- XWayland started lazily, only when the first X11 client connects.
- X11 windows: placement, focus, title bars, popups and menus in the right place, override-redirect windows above the rest.
- Pointer constraints and relative pointer for games, tearing control for fullscreen games, direct scanout for fullscreen windows (the scene graph does it when nothing covers them).

### Checks

- [ ] Steam opens, its menus and popups appear where they should, and its window moves and snaps
- [ ] Two games, one native Proton and one older X11 game, in fullscreen and windowed: the mouse is locked and captured
- [ ] Alt-tabbing out of a fullscreen game and back
- [ ] No XWayland process when no X11 app has run

## 0.7: Tiling

- Super + Space switches the whole desktop between floating and tiling. Each window keeps its floating box, so switching back puts everything where it was.
- Tiling mode is dwl's: master and stack, directional focus and swap, gaps from the config, focus follows the mouse, borders without title bars. Windows marked floating (rules, super + middle click, dialogs) stay floating over the tiles.
- The mode is sent over the IPC, so bar can follow it (0.8).

### Checks

- [ ] Switching modes with five windows open and back again: every window returns to its floating place
- [ ] Directional focus and swap behave as in dwl
- [ ] page and blue float over the tiles; a file picker opens floating
- [ ] The gaps keys and the config's gaps apply

## 0.8: Taskbar and attention

### The compositor's side

- `wlr-foreign-toplevel-management-unstable-v1`, so bar can list windows and focus, minimize, restore and close them. The existing `ext-foreign-toplevel-list` stays for anything that only reads the list.
- Minimize: the window leaves the scene but stays in the list. Restoring brings it back where it was.
- Attention: an `xdg-activation-v1` request without a fresh user token sets the window urgent instead of focusing it. Urgency is sent to caliv through both the workspace's urgent state and the toplevel handle's state.

### bar's side

- A second layout of `bar.lua` in caliv, chosen by the mode from the compositor's mode protocol: at the bottom, a super button on the left, a button per window (icon from its desktop entry, its title, the focused one highlighted, urgent ones flashing), the tray and the clock on the right.
- The super button and the super key alone open the menu: caliv's launcher, placed above the button.
- A click on a window's button focuses it, or minimizes it if it's already focused. Middle click closes it.
- In tiling mode bar is the top bar it is today, with urgent workspaces highlighted.

### Checks

- [ ] Switching modes moves bar between the bottom and the top, with the right layout
- [ ] Minimizing from the title bar and restoring from the taskbar
- [ ] A Steam download finishing in the background flashes its button without taking focus
- [ ] Launching from run or clicking a link in deal focuses the new window (a user token)

## 0.9: Config

`$XDG_CONFIG_HOME/wm/wm.conf`, written with the defaults on first start, reloaded on save. A bad value or unknown key is reported with its line and the last good value kept.

```ini
[mode]
default = floating

[keys]
super+h = focus left
super+shift+h = swap left
super+1 = view 1
super+shift+1 = tag 1
super+f = fullscreen
super+shift+f = maximize
super+q = close
super+space = toggle-mode
super+return = spawn deal
super+e = spawn files
super+d = spawn run

[rule]
app_id = view
floating = true

[rule]
app_id = steam
title = Friends List
size = 360x720
always_on_top = true

[input]
tap_to_click = true
natural_scrolling = false
pointer_speed = 0.0
accel = adaptive
layout = us
repeat_rate = 25
repeat_delay = 600

[monitor]
name = eDP-1
scale = 1.0

[gaps]
inner = 8
outer = 8

[appearance]
border_width = 2
title_bar_height = 24
```

- Rules match on app ID, title, or both, and can set floating, size, position, tag, monitor, always on top, sticky and no title bar.
- Everything in dwl's `dwl.conf` and `config.h` has a place here: theme source, gaps, appearance, monitors, input, rules, keys.
- Live palette from wall for borders and title bars, as dwl does.

### Checks

- [ ] Every setting above takes effect on save, keys and input included
- [ ] A rule added while the app is closed applies when it opens
- [ ] A typo in a key name keeps the old binding and says which line
- [ ] dwl's current `config.h` settings carried over by hand produce the same desktop

## 1.0: Switch over

- **Headless tests.** wlroots' headless backend runs the compositor without a screen. A script opens windows, switches modes, snaps, minimizes, adds and removes a fake output, reloads the config, and checks nothing crashes, under ASan and UBSan.
- **Fuzzing** what comes from elsewhere: `wm.conf`, the remembered-places file.
- **Line count** checked against the budget, without generated headers.
- **Weeks as the daily driver**, started from a TTY beside dwl, with Steam and games in use.
- **The switch:** the session and `login` start `wm`, dwl's directory is removed, PLAN.md's project list updated. READMEs: wm's (keys, config, rules, the checks) and bar's taskbar section. Tag `wm-1.0.0`.

## Later, not scheduled

Extensions and effects. None of these count toward the 5,000 lines; each goes in its own files.

- **Alt + Tab:** a switcher for recently used windows with thumbnails, in both modes. Tiling mode takes after niri's recent-windows switcher, floating mode after Windows' Alt + Tab.
- **Super + Tab:** a zoomed-out overview of every workspace and its windows, to pick one or drag windows between workspaces. Tiling mode takes after niri's overview, floating mode after Windows' Task View. It replaces dwl's super + Tab (back to the previous tag).
- **Effects:** the animations and blur planned for dwl (PLAN.md, "dwl: compositor effects"), ported or written here, later rounded corners and shadows.
- **Snap Assist:** after snapping one window, picking another for the empty half.
- **Resizing snapped pairs:** dragging the line between two snapped windows resizes both.

## Open questions

- **The name.**
- **Tags in floating mode.** Kept but hidden, like Windows' virtual desktops, reachable with super + number (the lean: switching modes never loses which window was on which tag), or one desktop with every window in the taskbar.
- **Minimized windows in tiling mode.** Tiling's bar has no window list, so either minimizing is off in tiling mode, or switching to tiling restores every minimized window.
- **Where to start.** tinywl (about 1,000 lines, already has floating moves and resizes) grown up, or dwl cut down. The lean is tinywl: it starts floating-first, and dwl's tiling assumptions don't have to be removed. `dwl.c` stays the reference for every protocol.
- **Monitors.** What happens to windows when an external monitor is unplugged and plugged back in, and when the lid closes while docked. Not on the list yet.
