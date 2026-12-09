# Compositor roadmap (livia)

Implementation plan for our own Wayland compositor, the one that replaces dwl ([PLAN.md](../PLAN.md#phase-7-our-own-compositor-livia-very-last), Phase 7), from 0.1 to 1.0. Noted 2026-11-30. It's planned as the very last piece of the desktop, after everything else, but can be moved forward if needed (2026-12-06); dwl stays the daily driver until this can take over without losing anything.

It's called livia (named 2026-12-06): the binary `livia`, the directory `livia/`, the config `livia.conf`.

## What it is

A floating-first compositor with a tiling mode, on wlroots. Floating is the default and gets the care: title bars, Windows-style snapping, a taskbar. One key switches the whole desktop to tiling, which behaves like dwl does today, with the bar back at the top. Switching modes is meant to feel like swapping one window manager for another.

The shell is callia ([callia-roadmap.md](callia-roadmap.md)): the bar and its floating-mode taskbar, the launcher, the OSD, the notifications, the panels, the wallpaper and its picker are all callia components. The compositor draws none of them. It manages windows, draws title bars and borders, and tells callia what it needs through standard protocols plus one small one of its own.

## Starting point (2026-11-30)

dwl is the daily driver: `dwl/dwl.c` is 5,348 lines, plus `client.h` (395), `ime.h` (639) and `util.h` (70), on wlroots 0.20.2 and its scene graph (`wlr_scene`). It carries the patches this desktop depends on: the IPC callia's bar reads (`dwl-ipc-unstable-v2`, bar's own before callia), gaps, directional focus and swap, wallpaper-derived borders, maximize, brightness through logind, and `dwl.conf` with live reload for the theme, gaps and appearance. Keys, window rules, monitor rules, touchpad and keyboard settings are still in `config.h`, so changing them means recompiling.

dwl already creates almost every protocol the new compositor needs, which makes `dwl.c` the reference for each one: layer shell, session lock, screencopy and `ext-image-copy-capture`, data control (both), primary selection, idle notify and idle inhibit, gamma control, output management and output power, pointer constraints and relative pointer, cursor shape, xdg-activation, xdg-decoration, `ext-foreign-toplevel-list`, fractional scale, viewporter, presentation time, single-pixel buffers, DRM syncobj, virtual keyboard and pointer, and XWayland.

### The shell today (2026-12-06)

Since callia 0.7 every surface on the edge of the screen is a callia component: `bar.lua`, `launcher.lua` (in place of run), `osd.lua`, `notifications.lua` and `history.lua` (callia is the notification server), `mixer.lua`, `bluetooth.lua` and `wifi.lua`, `wallpaper.lua` (callia draws the wallpaper and serves wall's socket) and `wallpapers.lua` (the picker). Since 0.9 callia also makes app windows (`callia app`, Settings first). dwl reaches it through `callia msg`: Super + `d` runs `callia msg launcher toggle`, Super + `w` `callia msg wallpapers toggle`, each falling back to run and wall's browser when callia isn't running.

Components only see callia's `compositor` service (outputs, workspaces, windows, the mode, and focus, close, minimize, move to workspace). Its dwl backend (`callia/compositor.c`) reads `dwl-ipc-unstable-v2` and `ext-foreign-toplevel-list-v1`; the backend is picked by which globals the compositor advertises. What callia uses outside that service is standard: layer shell, xdg popups on layer surfaces (its menus), xdg-shell windows, fractional scale and viewporter, cursor shape, data control, xdg-activation, idle notify.

What stays outside callia and talks to the compositor itself: lock, shot, clip's daemon, wall's renderer (a fallback now that callia draws the wallpaper), and the apps.

### Decisions

- **On wlroots and `wlr_scene`, like dwl.** Our own renderer, input handling and DRM code are out: they alone would be far past the line budget. wlroots does the hard parts, and most protocols are a single `_create` call.
- **A small binary: under 5 MB, under 1 MB better** (decided 2026-12-06, replacing the 5,000-line budget, which 0.5 passed the pace of). Lines don't count; the installed `livia` does. At 0.5 it is 547 KB with debug info, 117 KB stripped. Any number of files (an exception to the one `.c`/`.h` rule).
- **No input methods.** dwl's `ime.h` relays an input method like fcitx5 for Chinese, Japanese or Korean. English and Indonesian both type straight from the US layout, so it's left out. Keyboard layouts through xkb still work, and the relay can come back if that changes.
- **The mode is global, not per tag.** Floating or tiling applies to the whole desktop, so callia's bar doesn't jump between the bottom and the top when changing tags. Windows that float in dwl today (dialogs, page, blue, rule-floated apps) still float over the tiles in tiling mode.
- **Floating behaves like a regular desktop.** Click to focus and raise. New windows open centered on the monitor under the mouse, or where that app was last. Title bars for apps that don't draw their own. Tiling keeps dwl's focus-follows-mouse and borders only.
- **Everything is in the config, and it applies on save.** Keys, window rules, monitors, the touchpad and the keyboard included. No recompiling. `config.h` only holds the built-in defaults written out on first start. The config reader is desk's INI parser, with `DeskWatch` for the reload.
- **callia is the shell; the compositor draws no shell of its own.** No bar, launcher, menu, OSD or notification code in `livia/`. What the compositor draws is only what belongs to windows: title bars, borders and the snap outline. Shell keys run `callia msg` (the launcher, the wallpaper picker), as dwl's do now. The session starts callia the way it starts it under dwl.
- **Standard protocols for the shell, not dwl's IPC.** callia's `compositor` service gets a second backend, for this compositor, in callia's `compositor.c`: `ext-workspace-v1` for workspaces and `wlr-foreign-toplevel-management-unstable-v1` for the window list with focus, minimize and close, plus a small protocol of the compositor's own for the floating/tiling mode, which no standard covers (0.7). callia picks the backend by the globals advertised, so no component changes. `dwl-ipc-unstable-v2` is spoken too while switching over, so callia's dwl backend keeps working, and dropped after 1.0 with callia's dwl backend (decided 2026-12-03).
- **Attention doesn't steal focus.** An `xdg-activation-v1` request from a window that isn't focused marks it urgent instead of raising it. A token from a key press or a click that the user just made still focuses it, so launching from callia's launcher or taskbar or a link from deal works as expected. For that callia has to start apps with an xdg-activation token, which it doesn't do yet (needed by 0.8).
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
| Super + Return, `e` | deal, files (as today) |
| Super + `d`, Super alone | callia's launcher (`callia msg launcher toggle`) |
| Super + `w` | callia's wallpaper picker (`callia msg wallpapers toggle`) |
| Super + Shift + `s` | shot (as today) |
| Volume and brightness keys | `wpctl` (vol until 2026-12-09) and the backlight, the level shown by callia's OSD (as today) |

### What already exists

| Piece | Where | Used for |
|---|---|---|
| Every protocol's setup and handlers | `dwl/dwl.c` | The reference for 0.1 to 0.6 |
| IPC protocol, callia's dwl backend | `dwl/protocols/dwl-ipc-unstable-v2.xml`, `callia/compositor.c` | The stopgap IPC (0.5) and the model for callia's new backend (0.5, 0.7, 0.8) |
| Wallpaper-derived borders, `dwl.conf` live reload | `dwl/dwl.c` | Colors and the reload model (0.9) |
| INI config, file watch, fonts, palette | desk | Config (0.1, 0.9), title bar text (0.4) |
| Brightness through logind's `SetBrightness`, `notify osd brightness` for callia's OSD | `dwl/dwl.c` | The brightness keys (0.2) |
| `bar.lua`, the shared style, Popup, the apps service | `callia/shell/`, `callia/` | The taskbar layout (0.8) |
| `launcher.lua`, `callia msg` | `callia/shell/`, `callia/ipc.c` | The super menu and the shell keys (0.2, 0.8) |
| The effects plan | PLAN.md, "dwl: compositor effects" | Ported after 1.0 |

---

## 0.1: Skeleton

- A new `livia/` directory. Outputs, the scene graph, xdg-shell windows, keyboard and pointer, the seat, focus on click.
- Everything floats. New windows open centered on the output under the pointer.
- Keys come from `livia.conf` from day one, with the defaults written out on first start. Spawning, closing and quitting work.
- Runs nested inside dwl (the wlroots Wayland backend) for all testing until 0.5. callia keeps running on dwl outside it; nothing of the shell runs inside the nested one until 0.5 adds layer shell.

Code done 2026-12-06 (`livia/`, 1,213 lines), the hand checks nested in dwl left. Where it differs from the list above:

- `mod` in a key is Super, or Alt while nested, since dwl takes Super keys first (`mod = super` chooses). Actions so far: `spawn`, `close`, `quit`.
- Virtual keyboard and pointer (planned for 0.5) came early, so `make check` can drive livia headless: `test/probe` opens windows that print what they get and sends keys and clicks, and `test/check.sh` runs the checks under ASan and UBSan.
- Maximize and fullscreen requests get a configure that changes nothing until 0.2, as xdg-shell asks; the windows are told livia offers neither.

### Checks

Automated (`make check`, headless, 2026-12-06): every one below except the nested start, plus the defaults written on first start, SIGTERM, a bad config line reported by number, spawn, and no leaks. deal, files, view and Helium open in a headless livia on the GPU renderer.

- [ ] Starts nested in dwl and opens deal, files and Helium (`--ozone-platform=wayland`): headless done, nested by hand left
- [x] Clicking a window focuses and raises it; typing goes to it
- [x] Super + `q` (mod + `q`) closes the focused window, quitting exits cleanly with no leaks under ASan
- [x] Changing a key in `livia.conf` and saving takes effect without a restart

## 0.2: Floating

- Super + left drag moves, super + right drag resizes from the nearest corner. Resizing respects the app's minimum and maximum size.
- Maximize, fullscreen and restore, each remembering the window's previous box.
- Tags: super + number and super + shift + number, nine of them, as in dwl.
- Always on top and sticky (shown on every tag), each a flag set from a key or a rule.
- Remembered places: the last position and size per app ID, kept in `$XDG_STATE_HOME/livia/`, used when the app opens again.
- The rest of the default shortcuts, including the brightness keys through logind.

Code done 2026-12-06 (1,877 lines in all). Where it differs from the list above, or adds to it:

- Tags are one view for the whole desktop, like Windows' virtual desktops, not one per output as in dwl (decided 2026-12-06, settling the open question below). A new window opens on the tag shown, a dialog on its parent's.
- An app's own title bar (Helium's tab strip, GTK's header bars) moves and resizes its window through xdg-shell's requests, the same as mod + drag.
- Dragging a maximized or fullscreen window puts it back in its box under the pointer, which keeps its place across the window. A maximized window can't be resized.
- A dialog opens centred over its parent; only windows without a parent are remembered, in `$XDG_STATE_HOME/livia/places` (200 apps at most, the oldest dropped).
- Directional focus picks the nearest window whose centre is that way; floating, a swap trades the two windows' places and sizes.
- New actions: `view N`, `tag N`, `focus DIR`, `swap DIR`, `fullscreen`, `maximize`, `always-on-top` (mod + `t`), `sticky` (mod + `s`), `brightness STEP`.
- Whether livia is nested now comes from the backend (no session, not headless) rather than from `WAYLAND_DISPLAY`.

### Checks

Automated (`make check`, headless, 2026-12-06): all four below, with the places checked on a probe window rather than files, plus the drag's clicks not reaching the window, resizing from the top-left keeping the opposite corner, an app's own title bar moving its window, tags (a window sent away, the tag shown, the other tag's windows unclickable), directional focus and swap. files, deal and Helium open in a headless livia on the GPU renderer and their places are written when they close.

- [x] Moving and resizing with the mouse, a window resized past its minimum stops there
- [x] Maximize, then fullscreen, then out of both returns to the original box
- [x] An always-on-top window stays above one that's clicked; a sticky one follows tag changes
- [ ] files opens where it was closed last time: by hand, nested (headless, a probe window does)

## 0.3: Snapping

- Dragging to the left or right edge snaps to that half, a corner to a quarter, the top edge maximizes. An outline (a `wlr_scene_rect`) shows the target while the button is held.
- Dragging a snapped window away restores its size before the snap, with the pointer keeping its place on the window.
- Super + arrow left and right snap to halves, up maximizes, down restores.
- Light edge resistance: a moved window sticks for a few pixels at the screen's edges and at other windows' edges.
- Snapping respects the exclusive zones of layer surfaces (callia's bar), so a half never goes under the taskbar.

Code done 2026-12-06 (2,155 lines in all). Where it differs from the list above, or adds to it:

- The usable area is the whole output until 0.5 brings the layer shell; snapping, maximize and the halves already go through one function for it (`output_usable`), which 0.5 shrinks by the exclusive zones.
- No gaps yet: two halves meet edge to edge. A gap setting waits for the tiling settings (0.6).
- The target is shaded (a translucent `wlr_scene_rect` under the dragged window) rather than outlined.
- An edge snaps only where no output continues past it, so dragging between monitors doesn't snap. The pointer within 8 px of an edge snaps; within 96 px of a corner, along an edge, a quarter. The bottom edge's middle does nothing.
- A snapped, maximized or fullscreen window comes out only once the pointer has moved 4 px, so mod + click alone leaves it be. Resizing a snapped window makes it float where it is first.
- Snapped windows are told they're tiled (xdg-shell's tiled states), so apps draw square corners. A swap trades snaps and maximize too, and directional focus goes by what's shown.
- Snapping by drag moves the floating box onto that output whole, so mod + down later brings it back on screen.
- Resistance: 12 px, at outputs' edges and at the facing edges of windows beside it (a left edge at another's right edge). A window already on an edge leaves it freely.
- New action `snap DIR`, defaults mod + arrows.

### Checks

Automated (`make check`, headless, 2026-12-06), with the halves filling the whole screen until there's a taskbar and gaps:

- [x] Each edge and corner snaps where the outline showed (the left edge, the top-right corner, the top edge; not before the release)
- [x] A snapped window dragged off the edge has its old size again, the pointer as far across it
- [ ] Two windows snapped left and right fill the screen above the taskbar with the gap between: filling the screen is checked; the taskbar and the gap wait for 0.5 and 0.6
- [x] Super + arrows work on a window that was never dragged

Plus mod + down putting a corner-snapped window back whole on screen, and edge resistance (stopping, leaving an edge freely, going once pushed).

## 0.4: Title bars

- Server-side decorations through `xdg-decoration`: apps that ask for them (or don't speak the protocol) get a title bar. GTK apps keep their own.
- The title bar: the app's title, minimize, maximize and close. Dragging it moves the window, double-clicking it maximizes, and clicking the buttons does what they say. Text through desk's fonts, colors from the palette, the focused window highlighted.
- Rendered into a buffer per window and redrawn only when the title, the width, focus or the palette changes.
- Tiling mode (0.7) hides them. A rule can turn them off per app.

### Checks

Code done 2026-12-06 (2,895 lines in all). Floating and title bars have taken about 1,700 lines against the 900 budgeted for them,; the line budget has since been replaced by the binary size. Where it differs from the list above, or adds to it:

- Only apps that speak xdg-decoration and ask for server-side (or ask nothing) get a title bar. An app without the protocol is taken to draw its own: GTK doesn't speak it and draws its own, so "don't speak the protocol" can't mean a title bar. deal, files, view, page, vol and callia's settings window didn't speak it either; they do now and ask for livia's (desk's window layer for the five, deal's own code, where `decorations = false` in `deal.conf` asks for none). wall's `--browse` window never did; callia's picker replaced it (2026-12-09).
- The bar is 32 px: the title on the left in desk's font (`sans-serif:medium`, 14 px), cut with an ellipsis; minimize, maximize (restore when maximized) and close on the right, 46 px each, their icons drawn as anti-aliased lines. The focused bar is tinted 14% toward the accent, an unfocused one's title muted; a hovered button lit, close in the urgent colour. Drawn at the output's scale.
- A 6 px invisible margin around a decorated window resizes it from the edges (20 px from a corner, both edges), with the cursor to match. Undecorated apps resize themselves.
- The window's box is now its whole frame: the title bar and the window. Remembered places, snapping and maximize work on the frame; fullscreen has no bar.
- A button acts when released over itself. A double click is two presses on the same bar within 400 ms.
- Minimize hides the window. Until callia's taskbar (0.8) can bring it back, `restore` (mod + shift + m) brings back the one minimized last on the tag shown; `minimize` is mod + m. Apps' own minimize buttons (`request_minimize`) do the same.
- Tiling hiding the bars comes with tiling (0.7), the per-app rule with the rules (0.9).

### Checks

Automated (`make check`, headless, 2026-12-06): what each side asks for (a server-side and a client-side probe), the bar above the window and its pointer and clicks not reaching it, dragging it, a double click maximizing and another restoring, maximize and restore, minimize (and a button let go of elsewhere doing nothing), restore by key, the right and bottom edges resizing, dragging the bar to the left edge snapping, close, and wall's palette rewritten while it runs. deal, files and view map with a title bar in a headless livia on the GPU renderer, Helium without.

- [x] deal gets a title bar; Helium and files don't get a second one (files gets livia's, having none of its own)
- [x] Dragging the title bar moves the window and snaps like a super-drag
- [x] Changing the wallpaper recolors the title bars: by hand, nested, 2026-12-06
- [x] The title updates as deal's tab title changes: by hand, nested, 2026-12-06

## 0.5: Desktop protocols

- Layer shell for callia: every layer it uses (the wallpaper in `background`, the bar in `top` with its exclusive zone, the cards, OSD, launcher and panels in `overlay`), keyboard focus for the launcher, the panels and the picker (`exclusive` and `on_demand`), input regions (callia's `input = "shape"`, so clicks fall through around the cards), and xdg popups on layer surfaces for callia's menus, placed again when they're repositioned as dwl now does.
- The session starts callia, as under dwl; the shell keys run `callia msg` with the same fallbacks.
- `ext-session-lock-v1` for lock, with every output covered and nothing shown on a crash of the locker.
- `ext-workspace-v1` for callia's workspaces, with callia's backend for this compositor started in callia's `compositor.c` beside the dwl one. Until it's done, the `dwl-ipc-unstable-v2` IPC as a stopgap, so callia's dwl backend works unchanged.
- Screencopy and `ext-image-copy-capture` for shot, data control and primary selection for clip and callia, idle notify and idle inhibit, gamma control, output management and output power, cursor shape, xdg-activation (focus for now, attention in 0.8), viewporter, fractional scale, presentation time, single-pixel buffers, DRM syncobj, virtual keyboard and pointer.
- From here it runs as a real session from a TTY, not only nested.

Code done 2026-12-06 (4,099 lines; the binary 547 KB, 117 KB stripped). Where it differs from the list above, or adds to it:

- The layer shell runs in dwl's order: background, bottom, the windows, top, overlay, then the lock. Exclusive zones shrink the area maximize, snapping and placement use, and give it back when the surface goes. The window that's active is kept apart from the keyboard's focus, so a launcher closing hands the keyboard back to it.
- callia's workspaces come through `dwl-ipc-unstable-v2` (livia serves the protocol with dwl's XML, in `livia/protocols/`): callia's dwl backend reads it unchanged, so the pill works now. Tags are one view for the whole desktop, so every output gets the same status; asking for several tags shows the lowest. `ext-workspace-v1` is offered too, the nine as one group with activate, but it carries no window counts or titles, so callia's backend over it waits for the window list in 0.8 (foreign toplevels). The IPC is dropped then.
- The lock is a black cover over every output with the locker's surfaces over it. Locked, no key binding runs but VT switching. A locker that dies leaves the cover, and a new locker can take over (`lock` run again).
- The session: `livia -s callia` from a TTY, or `livia.desktop` from a display manager, installed into `wayland-sessions`. The shell keys are `callia msg` with dwl's fallbacks (`run`, `wall --browse`) since 0.2's defaults.
- The wlroots scene does viewporter, presentation time, fractional scale, gamma and syncobj itself once they're created; output management is ported from dwl.

Automated (`make check`, headless, 2026-12-06, 121 of 121, three times in a row): every global the desktop uses is offered; layer surfaces and their exclusive zones, keyboard focus exclusive and on demand; the tags through dwl's IPC; the lock holding keys and pointer, a killed locker leaving it locked, another unlocking. callia's bar, wallpaper and workspace pill, files and deal in a headless livia, captured by grim and shot.

### Checks

- [x] livia runs as the session from a TTY with callia: by hand, 2026-12-06
- [ ] callia as under dwl: the bar, the launcher, the OSD, notifications and history, the mixer, Bluetooth and Wi-Fi panels, the wallpaper and its picker, the bar's menu, and Settings as a window
- [ ] callia's workspaces follow the tags, and clicking one switches: through the dwl IPC for now; from `ext-workspace-v1` with the IPC off waits for 0.8
- [ ] lock covers every output and unlocks
- [ ] shot takes a region and a monitor; clip keeps the clipboard after its source quits
- [ ] A video playing fullscreen in Helium keeps the screen from dimming
- [ ] The display settings tool (Phase 6) or `wlr-randr` changes a mode and a scale
- [x] Screen sharing through `xdg-desktop-portal-wlr`: in OBS, by hand, 2026-12-06 (with dwl not running, and `livia-portals.conf`)

## 0.6: XWayland and games

- XWayland started lazily, only when the first X11 client connects.
- X11 windows: placement, focus, title bars, popups and menus in the right place, override-redirect windows above the rest.
- Pointer constraints and relative pointer for games, tearing control for fullscreen games, direct scanout for fullscreen windows (the scene graph does it when nothing covers them).

Code done 2026-12-06 (4,773 lines; the binary 630 KB, 129 KB stripped). Where it differs from the list above, or adds to it:

- An X11 window is a livia window like an xdg one, with `xsurface` set in place of `toplevel`: placing, focus, tags, snapping, maximize, fullscreen, minimize and remembered places (by its class) are shared. What differs is behind a few calls in `window.c` (its surface, title, app ID, closing, resizing within its size hints); the X11 side is `xwayland.c`.
- An X11 window gets livia's title bar when its Motif hints leave decorations to the window manager, and not when it's a splash screen. Steam and most games ask for none.
- X11 apps move and size themselves while floating (`request_configure`); maximized, fullscreen or snapped they're told where they are again. Moving a window tells X where it went, so its menus open in the right place.
- Override-redirect windows (menus, tooltips, drop-downs) go where X puts them, over every window, fullscreen ones too, and under the overlay layer. One that asks for the keyboard gets it, and gives it back to the window when it closes.
- `DISPLAY` is set from the start and printed (`livia: X11 apps on :1`); XWayland itself starts with the first X11 client.
- The pointer lock holds against the mouse; an absolute move (a tablet, a virtual pointer) still takes the pointer away and lets it go. A lock let go puts the pointer where the game last said it was.
- Tearing is for the focused fullscreen window, when it asks (`wp_tearing_control_v1`) and the output can.
- There's no Alt + Tab yet (callia's switcher, "After 1.0"), so leaving a fullscreen game and coming back is by tag keys or minimize.

Automated (`make check`, headless, 2026-12-06, 151 of 151, three times in a row), with `test/xprobe`, an X11 client on xcb: no XWayland before the first X11 app, and one started for it; an X11 window centred under a title bar, focused, with the keyboard; one asking for no decorations without; a click on a title bar focusing it, and dragging it, X told where it went; a click inside at the right place; its menu where X put it, over the window, with the pointer and the click; maximize, fullscreen, back, snapping, closing, focus back. A Wayland window's pointer lock: taking hold under the pointer, the mouse's motion arriving as it is, the pointer staying put, let go and taking hold again. On the GPU renderer, an X11 window maps with glamor and no leaks of livia's.

### Checks

- [x] Steam opens, its menus and popups appear where they should, and its window moves and snaps: by hand, from a TTY, 2026-12-06
- [ ] Two games, one native Proton and one older X11 game, in fullscreen and windowed: the mouse is locked and captured
- [ ] Leaving a fullscreen game (Super + another tag) and back
- [x] No XWayland process when no X11 app has run: automated

## 0.7: Tiling

- Super + Space switches the whole desktop between floating and tiling. Each window keeps its floating box, so switching back puts everything where it was.
- Tiling mode is Hyprland's dwindle (master and stack until 2026-12-06): each window halves the space left along its longer side; directional focus and swap, gaps from the config, focus follows the mouse, borders without title bars. Windows marked floating (rules, super + middle click, dialogs) stay floating over the tiles.
- The mode protocol: a small protocol of the compositor's own that sends the mode and lets a client switch it. callia's backend reads it into `compositor.mode`, so the bar can follow it (0.8) and a component can switch it. Named `livia-mode-v1`; its version 2 (0.8) says which windows are urgent, version 3 ties its window handles to ext-foreign-toplevel-list's identifiers for Alt + Tab's thumbnails, and version 4 will also send how livia's title bars look (height, buttons, font, tint, the resize margin, the double-click time), again on every `livia.conf` change, so callia's apps draw a bar that matches (callia 0.10, asked 2026-12-06). Tiled windows get xdg-shell's `tiled_*` states, which is how those bars know to hide in tiling mode.

Code done 2026-12-06 (5,268 lines; the binary 676 KB, 141 KB stripped). Where it differs from the list above, or adds to it:

- Tiles are per output, by where each window's floating box is. A new window splits the focused one's space (each window remembers the one it split, Hyprland's tree); swapping, by key or by dropping a tile on another with mod + left drag, trades places in the tree. Each split starts at half: mod + right drag on a tile moves the lines at its nearest edges (Hyprland's resize, the ratio kept per split), and `toggle-split` (mod + o) turns the focused window's split side by side or one above the other.
- Tiled windows have no title bar and a border in wall's palette (`border_active` focused, `border_inactive` otherwise), `[appearance] border_width` wide, and all four `tiled_*` states. A floating window in tiling mode keeps its title bar, over the tiles in a layer of its own.
- Floating over the tiles: dialogs (a parent, or X11's dialog, splash, utility and toolbar types, or modal), windows of one size, and `[rule]`s with `floating = true`, which arrive here ahead of 0.9 (only `app_id` and `floating` so far; each rule starts at its `app_id`, since desk's INI reader doesn't mark where a section begins). mod + middle click and `toggle-floating` switch one; an app's own resize of a tiled window floats it from its tile.
- Focus follows the pointer in tiling mode, raising nothing. Snapping is floating mode's only.
- `[gaps] inner` and `outer` (8 each), `gaps STEP` and `toggle-gaps` keys; `[mode] default` is what livia starts in, and saving the file leaves the running mode alone.
- `livia-mode-v1` is version 1 here (`livia/protocols/`): a `mode` event on binding and on every change, and `set_mode`; 0.8 made it version 2, with `urgent`, version 3 (Alt + Tab) the identifiers, so the title-bar look is version 4's, for callia 0.10. callia binds it: `compositor.mode()` and `compositor.set_mode()`. dwl's IPC carries the mode too, as the layouts `><>` and `[]=`, and its `set_layout` switches it.
- The default `livia.conf` carries dwl's float rules (net, blue, vol, wall's browser, view, page, the file picker) and the tiling keys: mod + space, mod + shift + space, mod + o, mod + minus and equal, mod + shift + g.

Automated (`make check`, headless, 2026-12-06, 191 of 191, four times in a row): the mode protocol both ways and super + space; a lone tile inside the gaps, with its border; dwindle's splits (side by side, then one above the other in the focused window's half, a split of the focused window leaving the other tiles where they were, a closed window's space back to the one it split); focus following the pointer; swapping; toggle-floating giving a window its own size back; a rule's window floating centred over the tiles; a tile dropped on another trading places with it, neither floating; toggle-gaps; a floated window tiled again in its old half; a split dragged with mod + right, the tile staying tiled; toggle-split keeping the ratio; back to floating, every window at its floating size.

### Checks

- [ ] Switching modes with five windows open and back again: every window returns to its floating place
- [ ] Directional focus and swap behave as in dwl
- [ ] page and blue float over the tiles; a file picker opens floating
- [ ] The gaps keys and the config's gaps apply

## 0.8: Taskbar and attention

### The compositor's side

- `wlr-foreign-toplevel-management-unstable-v1`, so callia can list windows and focus, minimize, restore and close them. The existing `ext-foreign-toplevel-list` stays for anything that only reads the list.
- Minimize: the window leaves the scene but stays in the list. Restoring brings it back where it was.
- Attention: an `xdg-activation-v1` request without a fresh user token sets the window urgent instead of focusing it. Urgency is sent to callia through both the workspace's urgent state and the toplevel handle's state.
- Super pressed and released alone runs `callia msg launcher toggle`; Super held with another key or a click doesn't.

Done in livia (2026-12-06):

- `toplevels.c`: `wlr-foreign-toplevel-management-unstable-v1` (version 3) and `ext-foreign-toplevel-list-v1`, a handle per mapped window with its title, app ID, output and state (activated, minimized, maximized, fullscreen), brought up to date with the workspaces' status once the event loop is idle after a change. Activate (restoring it and showing its tag), minimize, restore, maximize, fullscreen and close are honoured.
- Urgency has no state in foreign toplevel management, so it goes through `livia-mode-v1` version 2: an `urgent` event naming the client's own `zwlr_foreign_toplevel_handle_v1` for the window, on every change and on binding. livia creates the toplevel manager's global before the mode's, so a client binding them in order has the handles. Tags with an urgent window are urgent in dwl's IPC and ext-workspace.
- xdg-activation focuses a window only with a token carrying a seat (wlroots checks its serial against the client's recent input when the token is made); otherwise the window turns urgent. X11 has no tokens: an app may bring its own windows forward while it has the focus, and from the background it only turns urgent. Focusing a window clears its urgency.
- A key line of one modifier alone is a tap, run when the modifier is let go with no other key or click since it was pressed: the default `super = spawn callia msg launcher toggle || exec run`.

### callia's side

- callia's backend for this compositor finished: the window list from foreign toplevel management into `compositor.windows`, with `focus`, `minimize`, `restore` and `close`.
- callia starts apps with an xdg-activation token, from the launcher and the taskbar, so they get focus.
- A second layout of `bar.lua`, chosen by `compositor.mode`: at the bottom, a super button on the left, a button per window (icon from its desktop entry through callia's apps service, its title, the focused one highlighted, urgent ones flashing), the tray and the clock on the right. Its layer moves to the bottom edge with its exclusive zone, so snapping (0.3) and tiling stay above it.
- The super button opens `launcher.lua`, placed above the button in floating mode.
- A click on a window's button focuses it, or minimizes it if it's already focused. Middle click closes it.
- In tiling mode the bar is the top bar it is today, with urgent workspaces highlighted.

Done in callia (2026-12-06):

- `compositor.windows()` from `zwlr_foreign_toplevel_manager_v1` (bound before `livia-mode-v1`, at version 2 for each window's `urgent`), with `compositor.focus`, `minimize`, `restore` and `close`. Workspaces still come over dwl's IPC, which livia speaks; ext-workspace can replace it when dwl's backend goes (after 1.0).
- `apps.launch` and `apps.run` hand the app an xdg-activation token made from callia's last key or click, asked for on a queue of its own so nothing else is dispatched while waiting.
- `apps.for_window(app_id)` finds a window's application by its desktop file, `StartupWMClass`, program or name, for the icon and the name.
- `bar.lua` in floating mode is a taskbar island along the bottom (`[bar] taskbar_height`, 44): the start button (the launcher), a button per window (icon, title, a pill under the focused one, minimized ones dimmed, urgent ones pulsing in the urgent colour), then the workspaces, the status and the clock; there's no tray yet, as callia has none. Its layer moves to the bottom with its exclusive zone. In tiling mode, and under dwl, it's the top bar as before.
- The launcher opens from the start button's corner, above the taskbar; the mixer, Wi-Fi, Bluetooth and history panels open over the taskbar's right end instead of under the top bar.

### Checks

- [ ] Switching modes moves callia's bar between the bottom and the top, with the right layout
- [ ] Minimizing from the title bar and restoring from the taskbar
- [ ] A Steam download finishing in the background flashes its button without taking focus
- [ ] Launching from callia's launcher or taskbar, or clicking a link in deal, focuses the new window (a user token)
- [ ] Super alone opens the launcher; Super + `d` still does, and Super + a key opens nothing

## 0.9: Config

`$XDG_CONFIG_HOME/livia/livia.conf`, written with the defaults on first start, reloaded on save. A bad value or unknown key is reported with its line and the last good value kept.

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
super+d = spawn callia msg launcher toggle
super = spawn callia msg launcher toggle
super+w = spawn callia msg wallpapers toggle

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
- Live palette from wall for borders and title bars, as dwl does, so they match callia, which reads the same palette.
- The shell's own settings stay in callia (`callia.conf`, the components, Settings); `livia.conf` holds only the compositor's.

Done in livia (2026-12-06):

- `[rule]`s are told apart by their `[rule]` lines (desk's reader doesn't pass sections, so livia finds them itself), so a rule can match on `app_id`, `title` or both, each a pattern with `*` and `?` (`fnmatch`). They set floating, size (asked for in the first configure, so the window opens at it), position from the usable area's corner or `center`, monitor, tag, always on top, sticky, and `title_bar = false` (client-side decorations whatever the app asks). Later rules win field by field.
- `[input]`: dwl's `config.h` touchpad and pointer settings, applied through libinput to each pointer when it appears and to all of them on save; xkb's layout, variant, options and model, and the repeat. A saved layout or repeat makes the real keyboards the seat's keyboard again, so open windows get it at once.
- `[monitor]` by name or `*`: enabled, mode (a size, with or without its refresh; any size for nested and headless outputs), scale, position, transform, committed only where they differ.
- `[appearance] title_bar_height`; a window's floating box keeps the window's own size when it changes.
- Mistakes: a bad value keeps the last good one, not the default. A misspelt key name keeps the old binding for that action, unless the action is bound to other keys now; a misspelt action keeps the binding for those keys. A layout xkb doesn't know keeps the keymap.
- Theme source, live palette: already there since 0.4 (wall's palette, reloaded on change), so nothing new.

### Checks

- [ ] Every setting above takes effect on save, keys and input included
- [ ] A rule added while the app is closed applies when it opens
- [ ] A typo in a key name keeps the old binding and says which line
- [ ] dwl's current `config.h` settings carried over by hand produce the same desktop

### Alt + Tab (brought forward, 2026-12-06)

- livia offers `ext_foreign_toplevel_image_capture_source_manager_v1`: each window captured gets a scene of its own (its surface tree, sway's way), copied through ext-image-copy-capture.
- `livia-mode-v1` version 3 ties each window list handle to its ext-foreign-toplevel-list identifier (`identifier(handle, string)`), on binding, the most recently focused first, and as windows open, so callia can capture the window it lists and order a switcher the way it was used. The title-bar look planned as version 3 moves to version 4.
- `alt+tab` / `alt+shift+tab` = `spawn callia msg switcher next|previous`; callia's `switcher.lua` shows a card per window, most recent first, with a live thumbnail (refreshed twice a second while open), and switches when Alt is let go (a Layer's `on_mods`). Escape stays, a click picks.

- [ ] Alt + Tab from a game or a fullscreen video switches and shows real thumbnails

## 1.0: Switch over

- **Headless tests.** wlroots' headless backend runs the compositor without a screen. A script opens windows, switches modes, snaps, minimizes, adds and removes a fake output, reloads the config, and checks nothing crashes, under ASan and UBSan. callia runs in the same session, so its backend sees every change, and restarting callia mid-test changes nothing for the windows.
- **Fuzzing** what comes from elsewhere: `livia.conf`, the remembered-places file.
- **Line count** checked against the budget, without generated headers.
- **Weeks as the daily driver**, started from a TTY beside dwl, with Steam and games in use.
- **The switch:** the session and `login` start `livia`, dwl's directory is removed, PLAN.md's project list updated. Then `dwl-ipc-unstable-v2` comes out of `livia/` and callia's dwl backend out of callia. READMEs: livia's (keys, config, rules, the checks) and callia's (the backend, the mode, the taskbar layout). Tag `livia-1.0.0`.

## Later, not scheduled

- **Let the NVIDIA GPU sleep** (found 2026-12-07, left for later the same day: the laptop runs plugged in). livia holds it open (`/dev/nvidia0`, `renderD129`, card0 for its DP-2 port), so it never powers down. Open it only while an output on it is connected, or render on the Intel GPU and hand that output's frames across. A setting to leave the NVIDIA GPU out altogether (`WLR_DRM_DEVICES` on card1 alone, about 105 MB less) was offered on 2026-12-08 and declined: it would lose the DP-2 port.

Extensions and effects. None of these count toward the 5,000 lines; each goes in its own files, or in callia.

- **Alt + Tab:** a switcher for recently used windows with thumbnails, in both modes, drawn by callia (the accordion switcher in callia's roadmap, "After 1.0"). The compositor's part: the windows in most-recently-used order and thumbnails through `ext-foreign-toplevel-image-capture-source`. Tiling mode takes after niri's recent-windows switcher, floating mode after Windows' Alt + Tab.
- **Super + Tab:** a zoomed-out overview of every workspace and its windows, to pick one or drag windows between workspaces. Tiling mode takes after niri's overview, floating mode after Windows' Task View. It replaces dwl's super + Tab (back to the previous tag). Drawn by the compositor, not callia (decided 2026-12-06): it zooms out the live windows as niri does, so they keep updating, and zooming in on the one picked is one animation with no screenshots taken. `wlr_scene` can't scale a whole tree, so each window's buffers are placed and sized (`wlr_scene_buffer_set_dest_size`) for the zoom, the same work the animations need. callia's bar stays on screen above it.
- **Effects:** the animations and blur planned for dwl (PLAN.md, "dwl: compositor effects"), ported or written here, later rounded corners and shadows. Blur behind callia's layer surfaces, chosen by their namespace, is what lets callia's glass (its 0.8 shared style) go on the cards, panels and launcher over windows, not only on the bar.
- **Snap Assist:** after snapping one window, picking another for the empty half.
- **Resizing snapped pairs:** dragging the line between two snapped windows resizes both.

## Open questions

- **Tags in floating mode.** Settled 2026-12-06: kept but hidden, like Windows' virtual desktops, reachable with super + number, one view for the whole desktop rather than per output, so switching modes never loses which window was on which tag.
- **Minimized windows in tiling mode.** callia's tiling-mode bar has no window list, so either minimizing is off in tiling mode, or switching to tiling restores every minimized window.
- **Where to start.** tinywl (about 1,000 lines, already has floating moves and resizes) grown up, or dwl cut down. The lean is tinywl: it starts floating-first, and dwl's tiling assumptions don't have to be removed. `dwl.c` stays the reference for every protocol.
- **Monitors.** What happens to windows when an external monitor is unplugged and plugged back in, and when the lid closes while docked. Not on the list yet.
