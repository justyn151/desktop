# callia roadmap

Implementation plan for callia, the desktop shell (project 31 in [PLAN.md](../PLAN.md#the-32-projects)), from 0.1 to 1.0 and on to the expressive look (1.2 to 1.8). Decided on 2026-12-03, and first in the order: the existing system is rebuilt in callia before anything new starts, then clip, power, cal and todo are written as callia components. callia takes after [Quickshell](https://quickshell.org): one process in C draws every panel, popup and bar on the edge of the screen, and the panels themselves are Lua scripts that reload the moment they're saved, with animations as fluid as Quickshell's.

It was called caliv until 2026-12-06 (the commits before then say caliv); the compositor it will run on is livia ([compositor-roadmap.md](compositor-roadmap.md)).

## Why

The desktop's surfaces (bar, run, notify's cards and OSD, vol's mixer, blue, net, wall's browser, and later clip's picker, power, cal and todo) are each a C program today: their own event loop, layer-shell setup, D-Bus code, config parser and drawing. Their config files reload, but anything past a setting (a new module in bar, a different layout for the OSD) means editing C, rebuilding, reinstalling and restarting. With 20 of them that is 20 builds to keep working and 20 places to change when desk changes.

callia splits that in two:

- **The host, in C on desk.** Wayland surfaces, a GPU renderer, input, animation, and the services that talk to the system (dwl, D-Bus, PipeWire, BlueZ, NetworkManager, files, processes). Written once, rebuilt rarely.
- **Components, in Lua.** A bar, a popup, a panel is a file that declares its widgets and binds them to services. Saving it reloads that component only, in place, while the rest keep running.

## Starting point (2026-12-03)

- bar, run and wall's browser have their own fonts, shm buffers and layer-shell code; notify, files, view and page are on desk's (`-DDESK_FONT`, `-DDESK_WAYLAND`, `-DDESK_LAYER`, `-DDESK_WINDOW`). Everything draws on the CPU into shm buffers, except deal, which renders with OpenGL and a glyph atlas.
- bar reads workspaces and the focused window over `dwl-ipc-unstable-v2` (`bar/dwl-ipc-protocol.c`), which only dwl speaks. dwl also has `ext-foreign-toplevel-list-v1` (a read-only window list) and none of `ext-workspace-v1` or `wlr-foreign-toplevel-management`.
- notify (sd-bus), vol (libpulse), blue (BlueZ over sd-bus), net (NetworkManager over sd-bus) and files' portal hold the service code callia's services start from.
- Lua 5.4 (`lua54`), Lua 5.5 (`lua`) and LuaJIT are installed. Mesa's EGL and GLES are there for deal.

## Decisions

- **One process, one `poll` loop.** Wayland, sd-bus, libpulse, timers, file watches and child processes on one loop; worker threads only for slow work in C (thumbnails, folder scans, image decoding), handing results back through an eventfd. One process instead of five or six also saves the memory of each one's fonts, buffers and libraries.
- **Lua 5.4.** About 30,000 lines of C, built to be embedded, starts in a millisecond, one small dependency (it fits Phase 8's small base as a recipe). 5.4 over 5.5 for the tooling: lua-language-server and StyLua support it fully. Pinned like everything else. LuaJIT was considered and left out: it's stuck at 5.1's language, and speed isn't where the time goes (the renderer and layout are in C).
- **Declarative trees with bindings, as in QML.** A component returns a tree of widgets as nested tables. Any property can be a function instead of a value; callia records which service values the function read and runs it again only when one of them changes. Scripts don't write update loops.

  ```lua
  return Bar {
    anchor = "top", height = 28,
    Row {
      Workspaces { },
      Spacer { },
      Text { text = function() return clock.format("%H:%M") end },
      Text {
        text  = function() return ("Vol %d%%"):format(audio.sink.volume) end,
        color = function() return audio.sink.muted and theme.muted or theme.fg end,
        on_click  = function() callia.open("mixer") end,
        on_scroll = function(d) audio.sink.volume = audio.sink.volume + d * 5 end,
      },
    },
  }
  ```

- **Reload per component, never a blank screen.** Each component runs in its own Lua environment. Saving its file rebuilds its tree; state it marks as kept (`callia.keep`) survives the reload. An error, at load or later in a callback, leaves the last working tree on screen with the error drawn over it in the palette's urgent color, and the message in callia's log. A component stuck in a loop is stopped by an instruction-count hook after 50 ms.
- **The GPU renders, not the CPU.** EGL and GLES 2 on `wl_egl_window`, as deal does. Animation at 60 Hz (more on faster outputs) over full-width panels, with rounded corners, soft shadows, gradients and fading, is too much to redraw on the CPU every frame. The renderer draws a retained scene: rectangles with per-corner radius, borders and gradients from one signed-distance shader, shadows from the same shader blurred analytically, text from a glyph atlas filled by desk's FreeType code, images as textures, clipping and opacity layers for fading whole groups. Only damaged regions are redrawn, and the damage is passed to the compositor.
- **Animation is built in, not added by each component.** Driven by the output's frame callback, so frames come only while something moves and an idle shell costs nothing.
  - Every numeric and color property can animate: position, size, opacity, scale, rotation, corner radius, colors, clip, scroll offset.
  - `animate = { volume = spring() }` on a widget makes every change to that property animate (QML's `Behavior`). `spring { stiffness, damping }` and `ease { duration, curve }` are the two kinds; curves are the usual set (out-cubic, out-expo, in-out, a cubic-bezier of your own).
  - Interruptible: a new target starts from the current value and, for springs, the current velocity, so reversing halfway through never jumps.
  - Enter and exit: a component or widget can have `enter` and `exit` animations. On hide, its surface stays mapped until the exit animation has played, then unmaps.
  - Lists animate: items added fade and grow in, removed ones fade and shrink out, and moved ones slide, keyed by an `id` (notifications, the clip history, the window list).
  - `[animation] speed` scales every duration, and `enabled = false` makes everything instant, for checks and for slow days.
- **Surfaces don't resize every frame.** Growing a popup on Wayland by resizing its layer surface means a configure round trip per frame, and that stutters. A surface is created at the largest size its component can take; the visible shape animates inside it, the input region follows the visible shape so clicks fall through elsewhere, and the exclusive zone is set on its own.
- **Services, in C, for the scripts to bind to.** Each one is a table of values that changes and functions to call:

  | Service | What it gives | From |
  |---|---|---|
  | `compositor` | Outputs, workspaces, windows (title, app ID, focus, urgent), the layout, the mode (floating or tiling), and focus, close, minimize, move to workspace | dwl's IPC now; standard protocols on the new compositor (see below) |
  | `theme` | The palette, following the wallpaper live; fonts and opacity from `desktop.conf` | desk's palette and watch |
  | `clock`, `timer` | Time with formatting, timers and intervals | timerfd |
  | `exec` | Running commands, their output as lines or whole, detached launching | desk's spawn |
  | `apps` | Desktop entries, `mimeapps.list`, icons as Nerd Font glyphs, fuzzy matching | desk (`-DDESK_APPS`), run's ranking |
  | `audio` | Outputs, inputs, streams, volume, mute, peak levels, the default | vol's libpulse code |
  | `bluetooth` | Adapter, devices, battery, connect, pair (as BlueZ's agent), search | blue |
  | `network` | Wi-Fi state, networks, connect with a password field, wired | net |
  | `notifications` | The `org.freedesktop.Notifications` server itself, the history, do not disturb | notify's server code |
  | `clipboard` | clip's history and its `Copy` and `Delete` over `org.desk.Clip` | clip's daemon |
  | `wallpaper` | The image list, thumbnails from a worker, setting the wallpaper through wall's socket | wall's browser |
  | `battery`, `brightness` | `/sys/class/power_supply`, logind's `SetBrightness` | dwl's brightness key code |
  | `files` | Reading, writing and watching files the component names | desk's atomic write and watch |
  | `dbus` | Any other D-Bus call or property, for one-off widgets | sd-bus |

- **The compositor service hides the compositor.** Components only ever see `compositor.workspaces`, `compositor.windows`, `compositor.mode` and its functions. Behind it is one backend per compositor:
  - **dwl:** `dwl-ipc-unstable-v2`, as bar reads it today, with `ext-foreign-toplevel-list-v1` for the window list.
  - **The new compositor (Phase 7):** only standard protocols, `ext-workspace-v1` for workspaces and `wlr-foreign-toplevel-management-unstable-v1` for the window list with focus, minimize and close, plus a small extension of its own for the floating/tiling mode, which no standard covers.

  The backend is picked by which globals the compositor advertises, so the same scripts run on both, and moving to the new compositor changes no component.
- **Only standard protocols outside that service.** Layer shell, xdg popups and positioners, fractional scale and viewporter, cursor shape, data control, xdg-activation (to start apps with a token, so they get focus), idle notify. Everything the new compositor has to support anyway.
- **Keyboard focus only when asked.** Surfaces take no keyboard focus by default. A component sets `keyboard = "exclusive"` (run, the clip picker) or `"on_demand"` (a panel with a password field) while it needs it.
- **What stays in C.** Until 2.0 (decided 2026-12-04, see below), real applications and anything that isn't a panel on the edge of the screen: dwl and the new compositor, deal, lead, files, page, view, mark, shot, lock (the session lock has to be as small and certain as possible), wall's renderer and palette generation, and clip's daemon. Daemons whose state must outlive a reload are services in callia's C side, not scripts.
- **The source layout is an exception to one `.c` and one `.h`.** Like the compositor, callia is split by file: the host, the renderer, the Lua bindings, the animation, and one file per service. Components ship in `callia/shell/` and install to `~/.config/callia/`, where they're yours to change; `callia --defaults` shows what changed against the shipped ones.
- **Started by dwl.** dwl's startup command starts callia in place of bar. A crash restarts it (dwl's `-s` child, as bar is now).

## What moves into it

Each one moves when callia has what it needs, runs beside the old program until it does everything the old one did, and then the old one is removed.

| Today | In callia | Version |
|---|---|---|
| bar | `bar.lua`, and in Phase 7 its floating-mode taskbar layout | 0.3 |
| notify's OSD (volume and brightness) | `osd.lua` | 0.4 |
| run | `launcher.lua` | 0.4 |
| vol's mixer window, blue, net | `mixer.lua`, `bluetooth.lua`, `wifi.lua` as panels from bar | 0.5 |
| notify's cards, history panel and server | `notifications.lua`, the server in callia's C side | 0.6 |
| wall's browser | `wallpapers.lua` on Super+W | 0.7 |

New components, written in callia once 1.0 is done:

| Project | In callia |
|---|---|
| clip's picker (clip 0.3), with clip's daemon | `clipboard.lua` on Super+V |
| power (project 14) | `power.lua` |
| cal and todo (projects 28, 29) | Widgets and panels, once their stores exist |

vol and blue keep their command lines (`vol up`, `blue connect …`) for scripts and keys. net and blue's TUIs can stay for use over SSH. (Changed 2026-12-07 and 2026-12-09: net, blue and vol were removed; the volume keys run `wpctl`.)

---

## 0.1: The host

Done 2026-12-03 (`callia/`, checks on the real session pending, listed in `callia/README.md`). Where it differs from the list below: text is a texture per string rather than a glyph atlas (an atlas pays off once text animates or changes every frame, 0.2); the whole surface is redrawn on a change, with damage left for 0.2; `clip` is rectangular and `opacity` per widget until offscreen layers come with animation. Added: `callia --snapshot`, which draws a component into a PNG through surfaceless EGL, for checks without a compositor. desk gained `desk_window_present`, the frame callback and scale for a buffer EGL commits.

- `callia` starts, loads every component in `~/.config/callia/`, and draws them.
- Layer surfaces per component and per output, scale and fractional scale, the palette.
- The renderer: rectangles with radius, borders and gradients, text from the atlas with desk's fallback fonts, images, clipping, opacity, damage.
- Widgets: `Box`, `Row`, `Column`, `Stack`, `Spacer`, `Text`, `Icon`, `Image`. Layout in C: sizes, padding, gaps, alignment, flex.
- Reload on save, the error overlay, the instruction-count hook.
- Check: a bar-shaped component with the clock, edited live without a restart.

## 0.2: Bindings and animation

Done 2026-12-03 (checks on the real session pending, listed in `callia/README.md`). Where it differs from the list below:
- A component's whole tree is built again when anything a binding read changes. Bindings don't each rerun on their own; a bar's tree builds in well under a millisecond, and animation follows widgets across builds by key (their place, or `id`).
- Timers are `callia.every` and `callia.after`; `timer` isn't a separate name.
- Scale and rotation are about the widget's center; there's no origin property yet.
- A surface takes its size from the build, not from where an animation is, so a surface sized by its content jumps to its new size while its content animates.
- Still deferred: damage tracking, the glyph atlas, rounded `clip` and group `opacity`. Frames are drawn only while something moves.
- Added: `exec.run`, `state()` cells beside `callia.keep`, `Layer.visible` with exit animations before the surface closes, and `callia.conf` beside the components.

- Bindings that track what they read and rerun on change; `callia.keep`.
- `clock`, `timer`, `exec`, `files`, `theme`.
- Springs and eased tweens, `animate` per property, enter and exit, interruptible, `[animation] speed` and `enabled`.
- Shadows, soft edges, scale and rotation about a point.
- Check: no dropped frames at 60 Hz on the iGPU with a full-width panel sliding and fading; zero wakeups when idle (`powertop`).

## 0.3: Input and the bar

Done 2026-12-03 (checks on the real session pending, listed in `callia/README.md`). Where it differs from the list below:
- A component on every output is built once per output: a `screen` names it, and the compositor service answers for it. This wasn't in the plan but workspaces need it.
- Network, Bluetooth and notify's count come forward from 0.5 as read-only services, ported from bar's sd-bus code, so the new bar does everything bar did. Their actions still come in 0.5.
- `hovered` and `pressed` looks and a `cursor` property beside the `on_*` handlers. The input region is the whole surface, or none with `input = false`; following the visible shape waits for surfaces that are larger than what they show (0.4's popups).
- The bar is a new design (a floating island with workspace dots, a centred clock and status chips), not a copy of bar's layout.
- dwl still starts bar until the checks on the real session pass.

- Pointer: hover, press, click, scroll and touchpad scroll, the cursor shape, `on_*` handlers; the input region following the visible shape.
- `compositor` with the dwl backend, `audio` (levels only), `battery`.
- `bar.lua` with every module bar has today (workspaces, title, network, Bluetooth, volume, notify's unread count, clock), run beside bar until it matches, then bar is removed and dwl starts callia.
- Check: bar's README checklist, passed by `bar.lua`.

## 0.4: Popups, keyboard, the launcher and the OSD

Done 2026-12-04 (checks on the real session pending, listed in `callia/README.md`). Where it differs from the list below:
- Popups move to 0.5, where the panels dropping from bar first need them. The launcher and the OSD are full-screen and edge layer surfaces and don't.
- The OSD doesn't take messages from vol or dwl's keys. It watches the `audio` and `brightness` services through a new `callia.on_change(source, callback)`, so every change shows, whatever made it. notify leaves its own popup out while `callia msg osd` answers. `brightness` came forward from 0.5, read on the backlight's uevent.
- `callia msg NAME WORD...` reaches a component's `callia.on_message` through a socket per Wayland display, which also keeps a second callia from starting. dwl's Super+D runs `callia msg launcher toggle`, falling back to run.
- `Scroll` is a widget of its own (a clipped column with a spring offset, a fling and `follow = "id"`), and `List` is a column whose children get `animate.position` (a slide to their new place), `enter` and `exit` by default. A widget with `exit` that a build leaves out plays it before it goes, in any parent.
- Shipped components are written once each, tracked in the directory's `.shipped`, so a new callia adds `launcher.lua` and `osd.lua` to an existing setup.
- `apps` finds icons in the GTK icon theme, then hicolor, Adwaita and breeze, and SVGs are drawn through librsvg.
- Both components are new designs, not copies of run's or notify's.
- Not yet: pasting into an `Input`, input methods, drag-selecting, a blinking cursor.

- xdg popups from a component, keyboard focus modes, xkb with key repeat (desk's), the text field (desk's `DeskText`).
- `List` with keyed items that animate in, out and between places; scrolling with momentum.
- `apps` with run's matching and ranking; `launcher.lua` replaces run, Super+D unchanged.
- `osd.lua`: the volume and brightness popup; vol and dwl's keys send to callia instead of `notify osd`.

## 0.5: Services over D-Bus, and the panels

- xdg popups from a component (moved from 0.4), with the input region following the visible shape.
- Renderer shapes the panels and 0.7 need (decided 2026-12-04): `skew_x`/`skew_y` beside `scale` and `rotation`; a perspective tilt about the vertical axis (`tilt`, degrees), so a card can lean away like a page; arcs and rings as a widget (`Arc { from, to, width }`, for gauges such as the battery ring); `clip` to the rounded rectangle and to a circle (`clip = "circle"`, with an animatable radius, for panels that open as a growing circle).
- `dbus`, then `audio` in full, `bluetooth` (with the pairing agent), `network`, `brightness`'s actions.
- `mixer.lua`, `bluetooth.lua` and `wifi.lua` as panels dropping from bar, replacing the mixer window and the TUIs as the default; bar's clicks open them.
- Check: vol's and blue's open checks in `docs/sound-roadmap.md`, passed in the panels.

Progress and deviations (2026-12-04):

- Done: the renderer shapes. `skew_x`/`skew_y`, `tilt` with `perspective`, and `Arc { from, to, thickness, color, track }` are in, all one projective transform per quad that hit testing inverts. `clip` cuts to the rounded shape through any transform; the circle came as `reveal` (0 to 1, from `reveal_x`/`reveal_y`), a circle clip that animates like any property, rather than `clip = "circle"`.
- Done: `audio` in full (outputs, inputs, streams, cards and profiles, peak meters on demand, levels, mute, default, moving streams), `apps.icon`, `on_drag` for sliders, and `callia.send` for one component to message another. `mixer.lua` is the sound panel (Output, Input, Apps, Devices); the bar's right-click on the volume chip opens it.
- Popups are deferred: the panels are `overlay` layers below the bar (exclusive zone 0) that close on a click outside, which needs no xdg popup. Popups come when a menu off the bar needs one. The bar stays clickable while one is open: a click on it closes the panels and does what it does, in one click.
- Done: `bluetooth` in full, ported from blue (every device, power, search, connect, disconnect, pair, forget, and the pairing agent, whose questions the panel answers and which opens the panel when a device starts pairing), and `bluetooth.lua`, the panel; the bar's Bluetooth chip opens it. It lives in `status.c` beside the network rather than a separate `dbus` layer: sd-bus already is one. With callia as the default agent BlueZ keeps the adapter pairable while callia runs, as blue did while open.
- Done: Wi-Fi in the `network` service, ported from net's core (the networks in range, read only while the panel reads them; on and off, scanning, joining saved, open and new WPA2/WPA3 networks with a password saved to the user, leaving, forgetting; a profile made with a wrong password is deleted and the password asked again), `Input { secret = true }` for the password, and `wifi.lua`, the panel; the bar's network chip opens it. Left to net: enterprise (802.1X) and hidden networks, IP details, autoconnect.
- Done: `origin_x`/`origin_y` for scale and rotation, so the panels grow out of the bar's top-right corner and shrink back into it on closing, in place of the circle reveal; the launcher grows from its top edge. A row in the panels opens on a click into a card with its actions. The bar's workspaces can show their numbers (`workspace_numbers` in `bar.lua`).
- Done: `brightness.set(p)` and `brightness.change(d)`, through logind's `SetBrightness` on the system bus callia already holds, stepping as dwl's keys do; a change shows at once and the kernel's uevent confirms it.
- Done (2026-12-05): the 0.5 checks, automated and by hand with real devices (in callia's README), and the release, 0.5.0.

## 0.6: Notifications

- notify's server moves into callia's C side as `notifications`; the `notify` binary keeps its command mode (`notify send`) and the daemon is removed.
- `notifications.lua`: cards, actions, markup, icons, urgency, do not disturb and the history panel, with cards sliding in and the stack moving up as one closes.
- Check: notify's 1.0 checks against callia.

Released 2026-12-05. Progress and deviations:

- Done: `Text` over lines (`wrap`, `max_lines` with "…", `markup` with links and `on_link`), laid out in `rich.c` from notify's parser and kept between frames; images given as pixels (`render_image_put`, under `memory:` names) for `image-data`; Layer `input = "shape"`, the input region only where widgets have handlers.
- Done: the server in `notifications.c` (Notify with every hint notify read, replacing in place and from history, CloseNotification, actions, persistence, do not disturb kept in `~/.local/state/callia/notifications`, a flood bounded, `org.desk.Notify` for the command line). It asks for the name in a queue, so with another server running callia takes over when it quits. Level popups (the `value` hint) are taken and left to the OSD.
- Deviation: two components, not one: `notifications.lua` for the cards (a strip on the right with `input = "shape"`, so exit animations aren't cut by a surface shrinking) and `history.lua` for the panel, since a component has one Layer. The cards step aside while the history is open.
- Done: notify is only its command line (0.5.0); its daemon, config and D-Bus service file are gone.
- Done: shot announces every capture, and screenshots (the `category` hint) show their image at full card width.
- The hand checks past the first (callia takes the name and shows cards) carry over to 1.0's week of use; the automated ones cover them headless.

## 0.7: The wallpaper, its picker and its transitions

Decided 2026-12-04, from two r/unixporn videos the user picked: callia draws the wallpaper itself, so changing it can animate and the bar can show it frosted. The picker follows one video, the transition the other.

- `wallpaper` with thumbnails on a worker and the disk cache wall's browser has. wall's palette generation (`colors.conf`) stays wall's; its renderer and browser are retired.
- `wallpaper.lua`: a `background` layer on every output drawing the current wallpaper (wall's `fill`, `fit`, `center` and the background color), so the image is callia's texture.
- The picker, `wallpapers.lua` on Super+W, as an accordion of strips: every wallpaper a thin upright strip leaning away in perspective (0.5's `tilt`), the selected one opening into a full card at the centre while its neighbours stay compressed beside it, sliding with a spring as the selection moves. The screen behind dims and blurs. A row of colour dots above filters the wallpapers by hue (from each one's palette), and a search field by name. Keys, wheel and clicks move and pick.
- The transition when it changes, drawn by a shader in three overlapping phases:
  1. The new wallpaper's lines are drawn over the old one as thin strokes, as if sketched (its edges, found once by edge detection).
  2. Its subject (a person, a figure, the main object) fills in first, cut out of the image.
  3. The rest spreads outward from the subject in irregular, ink-blot shapes (a reveal mask shaped by noise and the distance from the subject) until it covers the screen.

  What each image needs is computed once when it's added and cached beside its thumbnail: the edge map, and the subject's mask from a background-removal model run as an outside command (rembg or similar; optional: without it the reveal spreads from the centre). Duration and style in `callia.conf`; `[animation] enabled = false` cuts straight to the new one.
- The bar's frosted glass: the island's background can be the wallpaper behind it, blurred and darkened (`background = "wallpaper"` with `blur` and a tint). Windows never go under the bar, so this is true glass without the compositor's help; it follows the transition as the wallpaper changes.
- Check: every surface the desktop had on 2026-12-03 outside the real applications is now drawn by callia, and bar, run, notify's daemon and wall's renderer and browser are uninstalled.

Progress and deviations (2026-12-05):

- Done: the wallpaper itself. `wallpaper.c` keeps wall's state and serves wall's control socket (`WALL1` SET, GET, RELOAD, STOP) under wall's lock, so `wall --set`, `wall --get` and wall's browser work against callia; the selection is saved in wall's file and the palette written by `wall --generate-colors`. While wall's renderer holds the lock callia waits and takes over when it quits. `wallpaper.lua` draws it on every output in the background layer, with wall's modes (`Image` gained `fit = "center"`), the new one fading in over the old until the transition comes. dwl no longer starts wall's renderer.
- Done: the picker, `wallpapers.lua` on Super+W (dwl falls back to wall's browser without callia): the accordion of leaning strips around a card, the selected wallpaper blurred as the backdrop (a tiny blurred thumbnail stretched), colour dots from each wallpaper's dominant hue, search by name. `gallery.c` scans wall.conf's `[browser]` directories and makes thumbnails and hues on a worker thread, cached in `~/.cache/callia/wallpapers`; the same worker decodes the wallpaper itself, so a change never holds the surfaces.
- Deviation: the screen behind the picker isn't blurred (a layer surface can't read the windows under it); the selected wallpaper, blurred, stands in for it.
- Done: the transition. The worker makes a map with each new wallpaper (Sobel edges, the subject from `rembg`'s cut-out when it's installed, and reveal times from the distance to the subject, or the middle, bent by three octaves of noise); a fifth shader mode draws the three phases from one `progress`, which `wallpaper.lua` animates over 2.6 s. Other modes, and changes before the map is ready, fade.
- Deviation: rembg runs on a thread of its own, niced, with the `isnet-anime` model (`CALLIA_REMBG_MODEL`), cutting out every wallpaper in the picker's folders ahead of its first change (the one just set first); the cut-out is kept as a small grey JPEG. Until it's ready, or without rembg, a blot in the middle stands in. `[animation] enabled = false` cuts straight to the new one, as for every animation.
- Done: the frosted bar. xdg-output gives each output's logical size, and each surface's place on it comes from its anchors and margins; `Image`'s `fit = "screen"` covers the output and shows the part behind the widget. The worker makes a small, very blurred copy of each wallpaper (`wallpaper.soft`), and the bar draws it under a translucent tint with the same transition as the wallpaper (`frost = true` at the top of bar.lua).
- Done (2026-12-05): the hand checks on the real session (every mode and an external output left for 0.8), and the release, 0.7.0.

## 0.8: Polish

- Several outputs: components per output or on the focused one, outputs coming and going. Done (2026-12-07), checked headless on livia: two outputs at scales 1 and 2 each get a bar built for its own `screen`, sharp at its scale; the wallpaper covers each at its size; the launcher opens on the focused one only; turning the second output off and on in livia.conf's `[monitor]` twice closes its surfaces and brings them back, callia running throughout. A real external monitor is still a hand check.
- `callia --defaults`, a reference of every widget, property and service in `callia/README.md`, type annotations for lua-language-server. Done (2026-12-07): the annotations (`callia/types/`, written to the directory's `.types/` on every start, with a `.luarc.json` when there's none); the reference checked against them, `compositor.available` added. Checking them with lua-language-server on the shipped components is left until it's installed. Also done: `callia --defaults` (each shipped component as shipped, edited, an earlier callia's, deleted or not there yet, and your own; with a name its `diff -u` against the shipped one, with `--print` the shipped one).
- Measuring: memory against the programs it replaced, startup time, frame times.
  - First measures (2026-12-07), headless livia on the Intel GPU, the shipped components: the bar's first frame 92 to 103 ms after start, at 105 to 114 MB resident of which 65 to 73 MB callia's own. Opening each panel once raises its own memory to about 165 MB (the launcher about 50 MB, the wallpaper picker about 55, the mixer and Wi-Fi less), where it stays: opening them again adds nothing, and on the real session it sat at 178 MB after 20 minutes without growing. Not memory glibc keeps after a free (`malloc_trim` after each closed surface took back about 10 MB, so it isn't kept): the next step is heaptrack on the launcher's first opening, to see whether it's icons, fonts (fontconfig's fallbacks, FreeType faces), Lua trees or Mesa.
  - glvnd loads NVIDIA's EGL beside Mesa's in callia, though callia draws on the Intel GPU (`renderD128`) and opens nothing of NVIDIA's: about 20 MB resident and 7 ms of start for nothing. `__EGL_VENDOR_LIBRARY_FILENAMES` set to Mesa's file avoids it; doing that from callia only when the compositor's main device isn't NVIDIA's is the fix to try.
  - Done (2026-12-08): callia reads the compositor's main device (linux-dmabuf's default feedback) and, when it isn't NVIDIA's, loads only Mesa's EGL (`__EGL_VENDOR_LIBRARY_FILENAMES` just for `eglInitialize`, unset after so what callia starts keeps both; a user's own setting wins; if Mesa alone fails it starts again with every vendor). Resident 282 to 164 MB headless, private 38 to 20. A `memory:` image keeps its pixels in one place: freed once on the GPU, read back before an unused texture is trimmed (the wallpaper's decoded copy was most of 30 MB at start). The picker's thumbnails (fitting 1280 by 800, about 4 MB each) go a minute after they were last drawn and come back from the disk cache when it opens: private memory after the picker 106 MB, staying, to 55 a minute later.
  - Found on the way, livia's not callia's: livia holds the NVIDIA GPU open (`/dev/nvidia0`, `renderD129`, card0 for its DP-2 port), so it never sleeps; in the compositor roadmap's later list (the laptop runs plugged in, so it waits).
  - Left: frame times while panels animate, and the old programs' memory side by side.
- Done: the shared style (2026-12-05). `lib/style.lua`, embedded, runs before every component and makes `style` from the palette and `callia.conf`'s new `[style]` (glass, tint, opacity, roundness, danger): the colours, edges, shadows, motion, radii by roundness, button kinds and the bar's frost. Every shipped component reads it, so `glass = false` or `roundness = 0` changes them all. Glass stays on the bar only; glass over windows is still the open choice below.
- One look for every component (asked 2026-12-05). Today each component picks its own colours, surface, radii and buttons, so the bar is frosted and the notifications, launcher, panels and OSD aren't. A shared style that every shipped component reads, and that a user's copy can read too: the surface (frosted or solid, the tint), tones, radii, fonts, and button kinds such as the red one for destructive actions. One setting changes them all.
  - The catch: the bar's glass is the wallpaper drawn again, which is right only because no window goes under the bar. Cards and panels sit over windows, so glass there would show the wallpaper through them. Real glass over windows needs dwl to blur what's behind a layer surface, or callia to read the screen behind it. Deciding which of the two (or glass only where only the wallpaper is behind) comes first.

## 0.9: The app toolkit, and the settings window (moved before 1.0 on 2026-12-05)

Moved from 2.0 (asked 2026-12-05): the settings for 0.8's shared look want a real window, and cal wants the same toolkit, so callia learns to make app windows before 1.0. What 2.0 describes below as the runtime comes here; porting the existing C apps to it stays in 2.0.

**Done 2026-12-06**, ahead of 0.8, and checked on the real session (the bar's menu, Tab and the ring, sliders and the speed choice by keys, scrolling to the focus, the font picker, Ctrl+Q, the mixer's sliders). Everything below is in: `Window` and `callia app`, partial rebuilds (scopes), the virtualised `Scroll`, `Popup`, the keyboard and shortcuts, the shared `ui` module, the desk bindings, and Settings. Left for later (under "Later, not scheduled"): submenus, a shadow outside a popup, and Tab past the built rows of a Scroll of items.

- A `Window` root beside `Layer`: xdg_toplevel, title, `app_id`, resizing, dialogs; one process per app (`callia app NAME`), the same binary as the shell.
- Partial rebuilds: sub-components with their own state rebuild only their subtree. Designed first; the biggest change to the runtime. The design is below, for review.

### Partial rebuilds: the design (2026-12-05, for review)

**How it works today.** Any state a binding read, or any service it watches (clock, audio, wallpaper, …), marks the whole component dirty. The next build runs every binding again into a fresh tree. Animations and widget state (fields, scroll) carry over by each widget's key, and handlers are kept per surface by key. Hover and press also rebuild the surface, because `hovered = { ... }` and `pressed = { ... }` are applied while building. Layout and drawing are always the whole surface.

**What it costs (measured, headless, five runs of each).** One full build:

| Component | Widgets | Build |
|---|---|---|
| Settings, on hover or each motion of a slider drag | 134 | 0.4 to 0.9 ms |
| The bar | 44 | about 0.2 ms |
| The launcher, first build | 147 | 2.7 to 5 ms |
| Everything else | | under 0.4 ms |

A frame at 60 Hz has 16 ms, so a full build is a few percent of one at today's sizes. That rules out the general version (every function tracked, every change spliced in): it is the most bookkeeping for the least gain. Full builds stop being cheap in three places:
- **Hover and press:** most builds in practice, for what is only a style swap.
- **Long lists:** the files app, view's thumbnails, the launcher, the history. A change anywhere builds every row.
- **Per-motion changes:** a slider drag sets a state on every pointer motion and rebuilds everything each time.

**The plan, in this order.**

1. **Hover and press without Lua.** Done (2026-12-05): hovering the rows in Settings builds nothing now, where each one was a full build. `read_style` keeps both variants of each widget: its own values, and the `hovered` and `pressed` values when they're plain values, not functions. The pointer code switches between them in C, and the animation store eases to them as it does now. A style table with a function in it keeps today's path, so that surface rebuilds on hover. Moving the pointer over buttons, rows and chips then runs no Lua.
2. **Scopes.** Done (2026-12-05), with one change from below: a scope that reads nothing new itself but has a scope inside it that does reads again what its function returned last time (kept by reference) without calling it, so only the inner scope runs. A slider drag in Settings builds in 0.14 ms, where a full build took 0.46. `CALLIA_CHECK=1` found nothing in Settings, the bar, the launcher, the mixer, Bluetooth, Wi-Fi, the history and the wallpaper picker. Each function child (`function() return ... end` among the children) becomes a scope. While it runs, it records:
   - what it read: states, the services it watches, `theme`;
   - the subtree it made.

   A property binding (`width = function() ... end`) belongs to the scope around its widget, and anything outside every scope belongs to the root scope.

   A change marks dirty only the scopes that read it. The next build walks the last tree:
   - **A clean scope:** its subtree is copied (`tree_copy`, with keys unchanged so animations and widget state carry over), and its handlers are copied by key from the last handler table. No Lua runs.
   - **A dirty scope:** it runs as now, and the scopes inside it are made new.
   - **The root scope dirty:** this is today's full build. A new file, the theme or a failed build all go this way.

   Each surface of an `output = "all"` component keeps its own scopes.
3. **A virtualised `Scroll`.** Done (2026-12-05): a 5,000-row list builds about 150 rows, scrolls building the rows that come into view, and passes `CALLIA_CHECK`. Rows are reused when `row` and the item are the same Lua values (`rawequal`) and nothing they read changed. `List` is already taken (the animated column), and the part on screen is the `Scroll`'s to know, so these are options on it: `Scroll { items = ..., key = function(item) ... end, row = function(item, i) ... end, row_height = 40 }`.
   - Only the rows in view, plus a screen's margin, are built.
   - Each row is a scope keyed by its item's key. Scrolling builds only the rows that come into view, and a change to one item rebuilds only its row.
   - A fixed `row_height` comes first, since the launcher, files and history all use one. Variable heights come later: measure the rows that have been built and estimate the rest.

**The one behaviour change, and its check.** Today a callback can change a plain Lua variable along with an unrelated state, and the full rebuild picks the variable up as a side effect. With scopes, a scope that didn't read that state keeps its old subtree. The rule becomes: a binding is redone when a state or service it read changes. To catch places that relied on the old behaviour, `CALLIA_CHECK=1` builds both ways and names any scope whose tree differs. The shipped components and Settings must pass it before scopes become the default.

**Done when:**
- Hovering a row in Settings runs no Lua.
- A 5,000-row virtualised `Scroll` scrolls at 60 Hz, with build and layout under 2 ms a frame.
- Dragging a slider in Settings rebuilds only its row.
- `CALLIA_CHECK=1` finds nothing in any shipped component or app.

**Not part of this.** Drawing only what changed (damage tracking): every frame still draws the whole surface. That's a separate item, to start with measuring GPU time per frame on real hardware.
- Popups and menus as xdg_popup on windows, shortcuts, and scrolling containers with virtualised lists.
- Done (2026-12-05): `Popup { place, offset, on_close }`, a menu in an xdg_popup of its own (a layer surface's through `get_popup`), placed against the widget it's in or the pointer, built with its parent and sharing its handlers, with its own animations, scrolls and hover. It grabs, so a click on another client closes it (wlroots does the grab; dwl now places a popup again when it's repositioned, so a growing menu stays on screen); a press on callia outside it closes it and does nothing else. Its surface takes the keyboard while it's open, for Escape. The bar's first menu: right-click between the chips for the wallpaper, do not disturb and Settings. Arrow keys through its items came with the keyboard (below). Not yet: popups from popups (submenus), a shadow outside the popup's own size.
- Done (2026-12-06): the keyboard and shortcuts. A key no handler took moves the focus with Tab and Shift+Tab, through Inputs and widgets with `on_click` that hold none of their own, and Return or Space clicks the one it's on, until the pointer moves. In a Popup, Down and Up move it too (the arrow keys through a menu's items). `ui.keys { ["ctrl+q"] = ... }` makes shortcuts into an `on_key`; `callia.quit()` ends an app, and Settings quits on Ctrl+Q and Ctrl+W. Since 2026-12-06 the widget it's on has a ring in the accent (a popup's item looks hovered instead, as a menu's does). Widgets with on_drag are stops too, and a slider (ui's and the mixer's) moves with Left and Right, Home and End. The Scrolls around the focus scroll to show it. Fixed on the way: a Scroll in a column with too much in it took its content's height and ran past the window (Settings' longer pages didn't scroll on a short screen); it now gives up room. Left and Right go through a segmented choice too, the focus with them (`callia.focus(id)`), and the font picker opens at the font in use (a Scroll of items' `start`). Not yet: Tab in a Scroll of items goes only through the rows built.
- Shared widget modules (buttons, switches, sliders, lists, dialogs) that the shell's components and the apps both `require`, reading 0.8's style. This settles the `require` question below.
- Done (2026-12-06): the desk bindings the settings window needs. `config` is the `conf` module (in Lua: callia.conf, dwl.conf and the rest read and written in place) and the palette is `theme`, both from earlier; the fonts are `fonts.families()` from fontconfig, all or the monospaced ones. Settings has a font picker by each font field: a Popup with a search and the families in a Scroll of items, each with a sample in its own font; choosing one puts it first and keeps the fallbacks after it.
- Done (2026-12-05): `Window` and `callia app NAME`. An app is `apps/NAME.lua` returning a `Window { title, app_id, size, min_size }`, an xdg toplevel through desk, in its own process; closing it ends the app. It follows its own file and `callia.conf`, and leaves the notification server, the wallpaper, the pairing agent and `callia msg` to the shell. Shipped apps are embedded and written to `apps/` like the components.
- Done (2026-12-05): shared modules. `require` finds `DIRECTORY/lib/NAME.lua`, then the modules callia ships (embedded from `callia/lib/`); a save in `lib/` runs everything again. The first is `ui`: text, buttons by kind, icon buttons, the switch, the slider, segmented choices, list rows and sections, all from `style`. Moving the panels onto it is left for when they're next reworked.
- Done (2026-12-05): Settings, the first app (`apps/settings.lua`, `callia app settings`, a launcher entry): glass, tint, panel opacity, corners, animations and speed, and the wallpaper picker. It edits `callia.conf` in place (comments and other sections kept, written whole and renamed), sliders after a quarter second still; the shell and the app restyle from the file.
- Done (2026-12-05): Settings grows to a sidebar of pages: Appearance (adds the fonts), Bar (workspace numbers, height, the clock's hours and seconds), Notifications (do not disturb, card time, cards at once, history size), Wallpaper (fit, background, the picker's folders), Windows (dwl.conf's gaps, smart gaps, border width and colours, which dwl reads again on save), Screenshots (shot.conf), Devices (the sound, Bluetooth and Wi-Fi panels). callia.conf's sections other than callia's own belong to components, read with the new `conf` module; a change in them runs the components again. `ui.field` and `ui.nav` join `ui`. Later, each needing more: keyboard and touchpad (dwl reads them from config.h today), displays (output management), night light, idle and lock times, default apps, a list of shortcuts.
- **The settings window** (PLAN's `ctl`), the first app: the shared look (surfaces and glass, tint, tones, radii, fonts, the accent), the bar's options, notification timeout and do not disturb, wallpaper modes. It writes the same files a hand edit would, and the shell redraws as you change them.
- Done (2026-12-06): the costs from 2.0, measured on the settings window (`CALLIA_TIMING=1`, the real session on an RTX 3050 Ti, four runs): the first frame 57 ms after start, under the 100 ms asked; memory 88 MB proportional, 26 MB of it the app's own, of which Lua is 0.3 MB (the rest is the GL driver, fontconfig and the fonts). Headless under Mesa's software renderer: 67 ms and 37 MB of its own.
- Done (2026-12-05): the frosted glass works again (an Image with `fit = "screen"` has no size of its own now, so it stretches; since the shared style it had been drawn at 0 by 0) and its blur is `[style] blur`, a slider in Settings, redone live from the backdrop kept unblurred. The bar is an island or three capsules (`[bar] layout`), chosen in Settings.
- Measured first (2026-12-05, headless dwl, Mesa in software, five runs): Settings' first frame 67 to 73 ms after launch, at full size by 73 to 79 ms; 111 MB PSS, 44 MB of it anonymous. Superseded by the real-session figures above; memory is still the one to watch as apps multiply.

## 0.10: A title bar for callia's apps, tied to livia (asked 2026-12-06)

callia's app windows draw their own title bar, made to be livia's: the same look, the same buttons in the same places, the same behaviour, and the same settings, read from livia while it runs. Today a callia window asks livia for a server-side bar through xdg-decoration (desk's window layer does this for Settings), which looks right but leaves the app no room in it: cal's month and view switcher, todo's add field and note's tabs and search want to sit in the title bar the way modern apps put them there. Drawing it in callia gives that room, and tying it to livia keeps every window on the desktop, livia-decorated or callia's, looking like one family.

**How it's tied to livia:**

- **livia tells callia how its title bars look**, through livia's own small protocol, `livia-mode-v1`, which sends the floating/tiling mode (compositor roadmap 0.7); its version 2 adds a `title_bar` event. It carries the height (32 px today), the button width (46), the button order and which are shown, the font (`sans-serif:medium`, 14 px), the tint toward the accent for the focused bar (14%), the resize margin (6 px) and corner size (20 px), and the double-click time (400 ms). It's sent again when `livia.conf` changes, so a new `title_bar_height` changes callia's bars with livia's own. Colours aren't in it: both read the same palette from wall.
- **The window asks for client-side decorations** (`xdg-decoration`'s client-side mode) when it draws its own bar, so livia draws none. Apps that say `titlebar = false` keep asking for livia's bar, as Settings does today.
- **Everything the bar does is livia's doing.** Dragging it is `xdg_toplevel.move`, so livia snaps it to halves, quarters and the top edge as it does any window; the edges are `xdg_toplevel.resize` from the margin livia gave; minimize, maximize and close are the toplevel's own requests; a right click asks livia for the window menu (`show_window_menu`). callia never moves or resizes a window by itself.
- **The state comes from livia.** Focus is the toplevel's `activated` state, and the bar is tinted or muted as livia's are. Maximized shows the restore icon. When livia tiles the window (snapped, or tiling mode, sent as the `tiled_*` states), the bar does what livia's does in that mode: in tiling mode it hides, and an app with content in its bar keeps only that content as a slim toolbar. `wm_capabilities` hides a button the compositor can't act on.
- **On other compositors** (dwl while it's still here, anywhere else) there's no `livia-mode-v1` at version 2: the bar uses the same values built in, and the window asks for server-side decorations first and draws its own only if refused, so it never gets two.

**For apps:**

```lua
return Window {
  title = "Calendar", app_id = "cal",
  titlebar = TitleBar {
    left   = Row { ui.icon_button("chevron-left", prev), ui.icon_button("chevron-right", next), Text { text = month_name } },
    center = ui.segmented { "Month", "Week", "Day" },
    right  = ui.search { on_change = search },
  },
  ...
}
```

- `TitleBar { left, center, right }` beside the window's content: the title is drawn when `center` is empty; the window buttons are always last, on livia's side, and never part of the app's tree, so a component error can't take them away. The parts of the bar that aren't a widget are drag handles.
- A window without `titlebar` gets one with only the title, so every callia app has a bar by default.
- Clicks on the app's widgets in the bar act as clicks do; a press that moves past livia's threshold (4 px) on empty bar starts the move.
- The buttons aren't Tab stops; Super-key shortcuts stay livia's.

**Done when:**

- Settings, with a bar of its own, can't be told apart from deal's livia-drawn bar beside it: height, buttons, icons, tint, title font.
- Dragging it snaps like any window; double click maximizes; the edges resize; minimize, maximize and close work, and minimize is restored from livia's key (and callia's taskbar from livia 0.8).
- Changing `title_bar_height` in `livia.conf` and the wallpaper both restyle callia's bars live.
- In livia's tiling mode the bar hides, and a bar with content becomes the slim toolbar.
- Under dwl, no window has two bars or none.

Checks run headless in livia (its `make check` probe gets a callia window) and by hand nested.

## 1.0

The week of use is dropped (decided 2026-12-07): 1.2 starts after 0.8. What's left of 0.8 (frame times, the old programs' memory) and the rest of 1.0 (fuzzing, failure checks, the tag) come when there's a reason to.

- A week as the only shell.
- Fuzzing what comes from elsewhere: D-Bus input to the notification server, markup, the thumbnail decoder, IPC messages, under ASan and UBSan.
- A component written to fail in every way (errors, loops, huge trees) never takes down the others or the host.
- README, tag `callia-1.0.0`.

## 1.1: Video wallpapers (asked 2026-12-06)

Done after 1.2 to 1.5 and cal and todo (decided 2026-12-07; the order is in the 1.2 to 1.8 section): its number stays, its place doesn't.

The wallpaper can move: a short looping clip (an MP4 or WebM of a few seconds), an animated GIF or WebP, or a longer ordinary video, played behind the windows on every output. Everything 0.7 built around the still wallpaper keeps working: the picker, the palette, the transition, the frosted bar, and later login's background ([login-roadmap.md](login-roadmap.md)).

**Decisions:**

- **Decoding with FFmpeg's libraries** (`libavformat`, `libavcodec`), already on the system as mpv's dependency. Not libmpv: it would bring a player, its Lua and its config into the shell for what is only a muted loop.
- **On the GPU, without copies.** Video is decoded by VA-API (Intel's `intel-media-driver`; NVIDIA through `nvidia-vaapi-driver`, or the Intel GPU while the NVIDIA one sleeps), exported as a dmabuf and imported into GLES as an `EGLImage` (`EGL_EXT_image_dma_buf_import`), so a frame never passes through the CPU. Without VA-API, or for a codec it can't do, decoding falls back to the CPU on the worker thread with frames uploaded as textures; above 1080p that fallback is refused and the poster frame shown instead, with a note in the log.
- **GIF and animated WebP through desk,** which already decodes them for view (`-DDESK_IMAGE_GIF`, libwebp). Their frames are uploaded once and looped from the GPU; they're small.
- **Muted, always.** No audio track is decoded. Ordinary videos play muted too; a wallpaper with sound is not a wallpaper.
- **A loop without a seam.** The decoder runs ahead a few frames on the worker, and at the end it seeks to the start before the last frame is shown. Frames are timed by their timestamps against the output's presentation time, not by frame callbacks, so a 24 fps video doesn't play fast on a 144 Hz screen.
- **It stops when no one can see it.** livia (and dwl) stop sending frame callbacks to a background covered by opaque windows, and callia pauses decoding when they stop: a maximized window or a game costs the video nothing. Also paused: while the session is locked, during the greeter's handoff, and when idle notify says the user is away. `[wallpaper] video_on_battery` chooses between playing, a lower frame rate (`half`), or the poster frame (the default, `still`).
- **One decode for every output.** Outputs showing the same video share its frames; each draws them with its own fit.
- **The poster frame is the still.** Each video gets a poster frame chosen once (a frame a second in, or one chosen in the picker), cached with its thumbnail. It's what wall's palette is made from, what the transition's edge map and subject come from, and what the frosted bar blurs, so none of those run per frame.

**What changes elsewhere:**

- `wallpaper` service: `wallpaper.video` with `playing`, `position`, `duration`, `pause()` and `play()`; `Video { source, fit, loop, playing }`, a widget beside `Image` that any component can use.
- `wallpaper.lua` draws a `Video` when the current wallpaper is one; the modes (`fill`, `fit`, `center`) apply to it unchanged.
- The picker (`wallpapers.lua`): videos are listed with the images (`.mp4`, `.webm`, `.mkv`, `.gif`, `.webp` that animates), their strips showing the poster frame, the selected card playing a low-resolution preview the worker made when it scanned the folder. A small badge marks them as video.
- The transition: the sketch-and-reveal runs on the poster frame and the video takes over when it finishes, starting from that frame, so the change reads as one movement.
- The frosted bar blurs the poster frame by default. `[style] live_frost = true` blurs the playing video instead, at a quarter of its frame rate, for those who want it and can spend the GPU time.
- `wall --set` accepts a video path, and `wall --generate-colors` gets the poster frame from callia.
- Settings' Wallpaper page: play on battery, the poster frame chooser, and whether the frosted bar follows the video.

- Done (2026-12-10): videos play, on the CPU. `video.c`: an `Image` whose path is a video (MP4, WebM, MKV, MOV, M4V, AVI, GIF) plays it muted and looping through FFmpeg's libraries on a thread of its own, paced by the frames' timestamps, scaled to RGBA no larger than 1080p, the newest frame uploaded when the surface draws (`glTexSubImage2D`); at the end it seeks back; nobody drawing it for half a second pauses it (a covered wallpaper stops getting frame callbacks), and the image cache's trim closes it. One decode for every output and the editor's card (the cache is the process's). The poster frame (a second in) stands for it wherever a still is read: gallery's `load()`, so the palette, the transition's map, the frost and the picker's thumbnails. `wall --set` takes a video; `wallpaper.video` is its path, and wallshow plays it over the poster once a change is over. The picker lists videos. Checked headless on livia: a 3 s 720p H.264 clip as an Image and through `wall --set`, looping. Left: VA-API with the frames kept on the GPU (needs intel-media-driver, not installed: `pacman -S intel-media-driver`), since the CPU path costs about a quarter of a core for 720p; redrawing at the video's rate, not the output's; pausing on lock, idle and battery (`video_on_battery`); the badge and the playing preview in the picker; `Video` with controls; `live_frost`; Settings.

**Done when:**

- A 10-second 1080p H.264 loop plays without a visible seam on the laptop's screen and on an external one at once.
- On the Intel GPU, callia's CPU use while it plays stays under 2% of one core, and drops to nothing with a maximized window over it.
- A 4K HEVC video and a 30 MB GIF both play, or fall back to their poster frame, without a hitch in the bar's animations.
- On battery with the default setting, only the poster frame is shown.
- The palette, transition and frosted bar behave as they do for a still wallpaper.

## 1.2 to 1.8: The expressive look (decided 2026-12-07)

**Changed 2026-12-07, after clip 0.3:** power, cal, todo and clip 0.4 wait; 1.6 comes next. The calendar parts of 1.6 (the bar's calendar, the dashboard's events) wait for cal.

**Order (decided 2026-12-07):** 1.2 to 1.5 come straight after 1.0, before clip, power, cal and todo, so those are built on the widget library and the scheme instead of being redone on them. 1.1 (video wallpapers) waits: nothing depends on it. 1.6 and 1.7 come after cal and todo or alongside them (the bar's calendar and the desktop's calendar and to-do widgets want cal and todo to exist). 1.8 goes with livia's effects, whenever they land. The whole order: 0.8, 0.10, 1.0, 1.2 to 1.5 (changed the same day: 1.2 straight after 0.8, without 1.0's week of use), clip, power, cal, todo, then 1.6, 1.7, 1.1 and 1.8.

The goal for how the shell looks and moves is [ii-p3drovfx](https://github.com/P3DROVFX/ii-p3drovfx), a Quickshell setup for Hyprland in Material 3 Expressive (a fork of ii-vynx, itself a fork of end-4's illogical-impulse). Its rules are in its `dots/.config/quickshell/ii/docs/design/material3-expressive.md` and are worth reading before any milestone below. In short:

- No borders: depth comes from fills, gaps, corner radii and shadows. The one outline allowed is a dashed one on unselected chips.
- No card inside a card.
- Colours come in pairs: text on a surface is always the `on*` colour of that surface. Each role has one job: secondary container is the neutral default, primary is real emphasis, tertiary is status, error is only for destroying things and real failures.
- A ladder of surfaces: window, pane, row, sheet, field.
- Shape is state: a circle when idle, a rounded square when active, and a change of state morphs one Material shape into another. Rotation only where it means something (time passing, a swap).
- Type carries the hierarchy: the one number a screen is about is set tall, condensed and rounded in a variable font, and weight animates instead of switching.
- Motion: expressive springs that overshoot slightly; no loops, no pulses, no decorative scale (only 0.95 on press and 1.02 on hover); one animation per geometry, never two stacked on the same size.
- Space is used: dense grids and panes side by side; editors are side sheets that push the page, not centred dialogs.

**Its code and assets are a reference, not a source.** ii-p3drovfx is GPL-3.0: copying its QML, shaders or images into this repository would make what they go into GPL too, with its notices kept and its source offered with every copy. This repository has no license of its own yet, so nothing is copied; each part below is written here from the published Material 3 specs and the open algorithms. The fonts and icons we take are under licenses that ask only for their notice: Material Symbols (Apache-2.0), Google Sans Flex or Roboto Flex (OFL).

What we have and what's missing, as of 2026-12-07:

| | Today | Missing |
|---|---|---|
| Palette | wall's k-means in Oklab, ten flat roles, one mode chosen in wall.conf; `style.lua` mixes containers from background to foreground | Material's tonal palettes and full role scheme, both modes |
| Fonts | FreeType in desk, no font axes | Variable axes (`wght`, `wdth`, `ROND`, Material Symbols' `FILL`) |
| Shapes | The shader draws rounded rectangles, arcs, clipping | Material's rounded polygons and morphing between them |
| Shadows | Done: Gaussian shadows (`style.shadow`, `shadow_high`) | Nothing |
| Blur | The bar's frost is the wallpaper blurred ahead of time | Blur of what's behind, in livia |
| Motion | Springs and bezier eases (`anim.c`), `quick`, `slide`, `soft` | Material's motion tokens, shared transitions |
| Widgets | `lib/ui.lua`'s buttons and the 0.9 toolkit; components still build their looks from `Box` and `Text` | A Material widget library that gets the rules right by itself |

### 1.2: The Material scheme, light and dark

The base the rest stands on.

- wall picks a seed colour from the wallpaper (its k-means clusters, scored as Material's quantizer scores them) and builds Material's tonal palettes in HCT from it: primary, secondary, tertiary, neutral, neutral variant and error, then every role of the scheme, **light and dark both, every time**. Written in C from the published material-color-utilities algorithm (Apache-2.0); a few hundred lines.
- `colors.conf` gains `[light]` and `[dark]` sections with the Material roles (`primary`, `on_primary`, `primary_container`, `on_primary_container`, the same for secondary, tertiary and error, `surface`, `surface_container_lowest` to `_highest`, `on_surface`, `on_surface_variant`, `outline`, `outline_variant`, `inverse_*`, `scrim`, `shadow`). The ten old keys stay in `[colors]`, made from the current mode, so desk's apps, deal and the browser keep working unchanged.
- A scheme variant like Material's (tonal spot as the default, vibrant, expressive, fidelity, content, monochrome), and a seed colour of your own instead of the wallpaper's.
- Built-in themes as fixed schemes in the same format (gruvbox, catppuccin, and so on), chosen instead of the wallpaper's.
- **The mode belongs to callia, not wall:** `[style] mode = dark | light | auto`; `auto` by sunset and sunrise (a fixed time, or the location from settings) or by the wallpaper's brightness. Switching crossfades every component's colours with the `soft` motion.
- The mode reaches everything else: the portal's `org.freedesktop.appearance color-scheme` (GTK, Qt, Firefox and Electron follow it), the GTK theme's `gtk.css` colours from the scheme, and desk's apps through the shared palette.
- `style.lua` reads the real roles; `tone()` and the containers mixed from background to foreground go.
- Done (2026-12-07): the scheme in desk (`DESK_MATERIAL`: HCT, the five variants, the seed's score; within one step per channel of Material's own, against its published values) and wall writing `[scheme]`, `[light]` and `[dark]` after `[colors]`, with `variant` and `seed` in wall.conf. 20 wallpapers × 5 variants × both modes: 4,600 text pairs, none under 4.5:1 (the worst 5.4).
- Done (2026-12-07): callia reads the roles. `theme` has every Material role for the mode (`desk_scheme_load`; made from `theme.accent` when the palette is older), `theme.mode`; `[style] mode = dark | light | auto` light from sunrise to sunset at the time zone's place (tzdata's zone tables, NOAA's approximation; Jakarta today 05:31 to 17:58), or `light` and `dark` times when set, checked each minute; the portal's colour scheme told through `gsettings` (GNOME's `color-scheme`, which xdg-desktop-portal-gtk reads); `style.lua` built from the roles (surfaces up the container ladder, the accents in pairs, the state layers), danger the scheme's error unless set; the widgets' defaults (text, links, inputs, arcs, the error panel) on roles; Settings' Appearance page has the mode. Left in 1.2: the crossfade (every component reloads on a theme change, since `style` reads `theme` at the top: fading would reload them each frame, so it needs the theme to change without reloading first); `[colors]` and desk's apps following the mode (they read `[colors]`, made by wall.conf's `theme`); the GTK theme's colours; variants and built-in themes in Settings.
- **Done when:** five wallpapers give schemes whose pairs all pass 4.5:1 for text in both modes; switching mode changes the shell, a GTK app and Firefox within a second; desk's apps and deal still read their palette.

### 1.3: Fonts and icons

- Font axes in desk's FreeType text (`FT_Set_Var_Design_Coordinates`) and on `Text`: `axes = { wght = 760, wdth = 40, ROND = 100 }`. Glyphs are cached per face and per axis value; an animated axis is stepped (every 20 of `wght`, say) so an animation renders a handful of glyph sets, not one per frame.
- Google Sans Flex as the shell's default font (Roboto Flex if it isn't installed), shipped in login's and callia's packages.
- Material Symbols Rounded instead of the Nerd Font for the shell's icons, its `FILL` axis for the active state, its `wght` following the text's.
- `style.type`: Material's type scale (display, headline, title, body, label; large, medium, small), plus `digits` and `digits_bold` for the big numbers.
- Done (2026-12-07): axes. desk reads a pattern's `fontvariations` and sets them on each variable face (`FT_Set_Var_Design_Coordinates`, keeping a named instance's other axes); `Text` has `weight`, `stretch`, `round` and `axes`, the first three animated properties, stepped (weight by 20) and the patterns kept, so a cycling animation is served from the font and text caches (about 15 ms of CPU a second, continuously animating a 150 px clock; a new step costs about 1.7 ms the first time, mostly fontconfig's sort). Google Sans Flex is the default interface font, Roboto Flex then Nunito after it, with a `google-sans-flex` recipe pinned to google/fonts. `style.type` and `style.text`: Material's scale with Expressive's emphasized weights, `digits` and `digits_bold`. Material Symbols Rounded are the icons: `Icon { "wifi" }` by name from the codepoints built in (4,304, `symbols.codepoints` from the commit the `material-symbols` recipe pins), `fill` (animated) and `weight`, the optical size following `size`, a named symbol's box 1.2 times `size` so the sizes the components had still fit; every shipped component's icons moved to names, the selected ones filled (nav, icon buttons, the sound panel's tabs) and the bar's status icons filled; the Nerd Font kept after it for older characters. Each font file is mapped once and shared by every variant and every face of it, with one FreeType library (a 46-weight sweep took 84 MB more than one weight, now 8 MB).
- **Done when:** a clock in condensed, rounded digits animates its weight on hover at the output's full frame rate with no new glyphs rendered after the first time.

### 1.4: Shapes and motion

- Material's rounded polygons in the shader: the shape library's set (circle, square, cookies of 4 to 12 sides, sunny, soft burst, clover, flower, pill, and so on) drawn by distance, with shadows and clipping working on them as on rectangles.
- Morphing: a shape widget whose `shape` changes animates from one polygon to the other (Material's morph, its vertices matched) with the widget's motion.
- Wavy progress: the M3 Expressive wavy line and ring for sliders, progress and the media position, the wave's height animating to flat when paused.
- Motion tokens: Material 3 Expressive's springs (fast, default and slow for movement; fast, default and slow without bounce for colour and opacity) as `style.motion.*`, replacing `quick`, `slide` and `soft`, which stay as names for them.
- Panels that grow from what opened them: a popup or panel opened from a bar item starts as that item's shape and grows into the panel, and shrinks back into it on close (one progress value drives position, size and corner radii). The mixer from the volume pill, the calendar from the clock, the dashboard from its button.
- `StaggeredEntrance` for lists and grids on their first build, `reduced_motion` in `[style]` honoured by every one of these.
- Done (2026-12-07): shapes by distance in the shader (20: circle, pill, square, diamond, triangle, pentagon, hexagon, five cookies, two clovers, flower, sunny, very sunny, burst, soft burst; rounded polygons exactly, the scalloped and rayed ones as a radius by angle), shadows following; morphing as the two distances mixed, so any shape morphs into any other and into the rectangle, with no vertex matching; `shape` an animated property (from, to, progress) restarting from the nearer shape when changed mid-way. `style.motion`, Material 3 Expressive's six springs (damping from their ratios), `quick`/`slide`/`soft` now them and `style.morph`; `delay` on springs and eases; `style.stagger` (the launcher's rows); `[style] reduced_motion` (no bounce, shapes jump, the mixer fades). `callia.bounds(id)`: the bar sends the volume chip's place and the mixer's card grows out of it and shrinks back (width, height, corners and place on one spring, the content at its own width fading in). `ui.icon_button` morphs circle to square when selected. The wave: `Wave`, the wavy progress line (wavy to its progress, a gap, the flat track, round ends), and `Arc`'s `amplitude`, `waves` and `speed`; the amplitude animates (to flat when paused), and a travelling wave keeps its surface drawing (about 9 ms of CPU a second for one) until it's flat. Left in 1.4: the calendar and dashboard growing from the clock and their button come with them (1.6); clipping to a shape (children are clipped to the rectangle).
- **Done when:** the volume panel grows out of the bar's pill and back with no visible jump; a toggle morphs its shape; with `reduced_motion` both are fades.

### 1.5: The Material widget library

So a component can't get the design wrong by hand. In `lib/ui.lua`, each widget choosing its colours from the surface it's on (a `surface` context passed down the tree), so the `on*` pairs never cross:

- Buttons (filled, tonal, outlined dashed, text, icon), the extended FAB that unfolds its label on hover, button groups and the segmented button.
- Chips (assist, filter, input), switch, checkbox, radio, slider (wavy), progress (wavy, line and ring).
- Text field, search bar, menus, tooltips.
- List rows and grouped lists (one shape for the group, the selected row a pill, its neighbours following), cards, the navigation rail and bottom bar, side sheets, the scrim and modal picker for time and date.
- Empty states (a shape, a title, a call to action).
- Done (2026-12-07): the surface context, `ui.surface(kind, build)` (a function, since Lua builds children before their parent) with `ui.colors()` and `ui.on()`, `ui.text` and `ui.icon` taking the surface's content colour; `callia check FILE...` (colours written out, the old palette's roles; 57 in the shipped components, which 1.6 clears).
- Done (2026-12-07): the controls. Buttons (filled, tonal, outlined, text, danger; small, medium, large; corners tighten when pressed), icon buttons (standard, filled, tonal, outlined, the morphing toggle, wide), the FAB unfolding its label on hover, chips (filter with the dashed off state, assist, input, counts), switch with its check, checkbox, radio, the thick slider with its thin handle and the large one with an icon inside, wavy progress as a line or a ring; `border_dash`; `ui.control_colors` so controls on a coloured surface take its content colour.
- Done (2026-12-07): fields and overlays. `ui.field` (filled and outlined, label, supporting text, error), `ui.search`, `ui.tooltip` and `ui.tip` on a passive `Popup` (no keyboard, no grab, input goes through), the icon-only taskbar's window titles as tooltips, `ui.menu` (icons, shortcuts, dividers, danger, selected, disabled), `ui.scrim`, `ui.date_picker` and `ui.time_picker` (the input form; the dial is for later). Fixed: a nil before or between children could drop the rest (children are now counted to the last integer key), and panels toggled quickly froze half-faded and then didn't open.
- Done (2026-12-07): layout. `ui.section` as the grouped list (segments a little apart, round outside, tight between), `ui.row` with `selected`'s pill and leading icons in circles, `ui.nav` as a pill with badges, `ui.card` (filled, elevated, outlined), `ui.stat`, `ui.empty` (an icon in a cookie), `ui.rail`, `ui.nav_bar`, `ui.sheet`. Settings picks up the grouped list and the pills now; the components move to the rest in 1.6. **1.5 is done.**
- **The visual reference (given 2026-12-07):** a screenshot of ii-p3drovfx's sidebars (AI chat, translator, phone, dashboard), which the widgets should look like. Keep a copy beside this roadmap if it's wanted again; what it shows:
  - **Tabs:** a row of pill tabs, icon and label, on a surface-container track; the selected one a filled container pill.
  - **Sliders:** thick (about 28 px) full-width rounded bars, the filled part in primary with the icon inside its end, a thin vertical handle just past the fill, the rest a tonal track; brightness and volume stacked.
  - **Stat tiles:** a huge condensed number (`51` with a small raised `%`) beside an icon in a Material shape badge, a label under it with a small up/down chevron that opens a picker (the Wi-Fi network, the Bluetooth device).
  - **Icon button rows:** equal-width rounded-square tonal buttons filling a row (call, ring, clipboard, upload, link, files); round icon buttons in headers, settings tonal-filled, power as a filled error circle.
  - **Chips:** filled tonal chips with an icon for what's on, dashed-outline chips for what's off (In sidebar, Screen off, Stay awake, Audio, Wireless, Clipboard).
  - **Buttons:** a big full-width primary-container pill with icon and label for the main action (Mirror here); a filled model chip with a sparkle icon; round `+` and send buttons beside a text field.
  - **Fields:** two caption-over-value pills (From English, To Português) with a round swap button between them in tertiary; a large text area on a container with a hint and a copy button at its foot.
  - **Cards:** a list row card (icon in a shape badge, title, subtitle, chevron); a big primary card with a large scalloped shape clipped at its corner as ornament; an empty state with an expressive shape icon, a title and one line.
  - **Notifications:** app icon, app name, title and body, the time, and a count pill with a chevron to expand the group; a wide pill counter ("6 notifications") between two icon buttons.
  - **Calendar:** a month grid, today a primary-container rounded square, dots for days with events; a vertical rail of icon-over-label destinations with the selected one in a tonal pill.
  - **Floating:** a small "Scroll to bottom" pill over a scrolling list.
- **The app reference (given 2026-12-07):** a second screenshot, ii-p3drovfx's app windows (Clock, App usage, Cheatsheet, Easy Effects, Modes & Routines), for cal, todo, Settings and 2.0's apps:
  - **The frame:** a title and subtitle at the top left (World clock, America/Bahia · UTC−03:00) with a rail toggle, a close button at the top right; a left rail of icon-and-label destinations, the selected one a tonal pill, live badges (counts, a dot) at their right, Settings as a tonal pill at the rail's foot; panes as slabs on the window with gaps, no lines.
  - **The large FAB:** a big rounded-square primary button at the page's bottom right (add, new schedule, lightning).
  - **Hero panes and big digits:** the time `23:12` in huge condensed digits with small seconds beside it; a ring around `5:46 focused today` on a primary-container hero; `1:00 left` on a primary tile with its switch; an analogue dial carrying the cities as tags.
  - **List rows with big numbers:** a city's row (a day/night shape badge, name, relation, date) with its time large at the right.
  - **Charts:** a week of rounded bars, today's in primary with its value in a pill above; stat tiles under it (0 reached, 0 extra time, 0 closed).
  - **Chips with counts:** filter chips such as `All 11`, a selected one filled; app chips with an icon, a name, a time and a `+`.
  - **Tiles in a grid:** preset cards (an icon in a shape badge, a wavy line, a name and a count), the one in use filled primary with an "In use" chip; a tall hero card in primary with a topographic pattern, a big shape icon, a huge title, tonal chips and two buttons (Edit effects filled, Bypass outlined).
  - **Routine cards:** "1 routine armed" in big type on a container with a large shape cut into it; a card with its icon badge, title, description, a play button and a switch; Discover cards, each a coloured icon badge, title, two lines and an `+ Add` pill at the foot.
  - **Dense pages:** the cheatsheet's month grid with coloured event pills in each day, an agenda list beside it in the accent; a keybind library in a grid of cards with key-cap chips (CTRL, SHIFT, ALT); a tool page with a coloured header card, chips for options and a large output field.
- `callia check FILE`: warns on a raw colour, a `border`, a radius or a duration not from `style`, and on a text colour that isn't its surface's pair.
- **Done when:** the settings window and one panel are rebuilt from the library alone and `callia check` passes on every shipped component.

### 1.6: The components, again

The shipped components rebuilt on 1.2 to 1.5. Each one announced before it's reworked.

- **Bar:** pills on surface containers, workspaces as shapes that morph between idle, occupied and focused, the clock in the condensed digits, **media in the centre** (cover, title, a wavy position) coloured from the cover art with 1.2's scheme code.
- **Dashboard** (replacing the separate mixer, Bluetooth and Wi-Fi panels as the first stop): quick toggles as tiles that morph when on, volume and brightness sliders, the network and Bluetooth lists one tap deep in side sheets, notifications below; growing from its bar button.
- **Launcher:** search with no prefixes: apps, maths, unit and currency conversion, commands, files and settings pages in one list, each kind in its own section.
- **OSD, notifications, the polkit dialog, the switcher, the wallpaper picker:** onto the library and the motion tokens.
- **Lock and login:** the `callia` login theme ([login-roadmap.md](login-roadmap.md)) in the same style, so the look holds from boot to the desktop.

- Done (2026-12-07): the bar. `media`, the MPRIS service (the player playing, else the last to play; track, position, cover and its seed colour; play, pause, next, previous, seek) and `callia.scheme(seed)`. The bar on the style roles (`callia check` clean); workspaces as shapes (a circle empty, a cookie with windows, a pill in view, morphing on `style.morph`); the clock in narrow rounded digits; the start button on the primary container; the menu from `ui.menu`; what's playing as a pill in its cover's colours (cover, title, the wave on the taskbar; click to play or pause, right-click for next, scroll to step). Left: the cover clipped to a shape waits for clipping to shapes; the media pill sits beside the status on the top bar, since the clock holds the centre.

- Done (2026-12-07): the dashboard ([dashboard.lua](../callia/shell/dashboard.lua)), the first stop from the bar's status chips (the bell still opens the history): the time and date with Wallpaper and Settings; tiles for Wi-Fi, Bluetooth, sound, the microphone, do not disturb and dark mode (filled and tighter-cornered when on, the icon's circle morphing to a cookie; an arrow to a sheet); large volume and brightness sliders; what's playing as a card in the cover's scheme (cover, track, a wave to drag for seeking, previous, a play button morphing circle to cookie, next). Sheets slide in over it: Wi-Fi's networks, Bluetooth's devices (searching while shown, pairing through the Bluetooth panel's prompt), outputs and microphones; each leads on to its full panel. Web covers (Spotify's) are fetched into the cache, so they colour things too. The bar's media pill is now flat like the chips: play or pause in a slow wavy ring, the title and artist. Left: growing from the exact button (as the mixer does) rather than the corner; the separate panels stay for their details.

- Done (2026-12-07): the island ([island.lua](../callia/shell/island.lua)) and [lib/player.lua](../callia/lib/player.lua): what's playing as a pill at the top that grows into the player on hover (click keeps it); the timeline's bars follow the output's level (beats above a running average) with a glow, a thin handle where it is, and the play button's cookie turns while it plays. `[bar] media` (island, bar, off) and more of the bar in Settings (workspaces and how many, the date, each status chip, the percentages). The mixer on `ui.slider`. Colours animate premultiplied, so fading from `style.clear` no longer flashes.
- Done (2026-12-07): the launcher. One search, sections: an answer card (maths through a sandboxed `load` over a few functions, `15% of 80`; units of length, mass, data, time, volume, speed and temperature; currencies at the ECB's rate from frankfurter.dev, fetched once a day and only when a currency pair is typed; Enter copies it), Apps, Settings' pages by keyword (opened on that page through `CALLIA_SETTINGS_PAGE`), Files under home (`find`, from three letters, after a pause), Commands. `callia msg launcher show TEXT`. Left: ranking across sections (each section keeps its own order).
- Done (2026-12-07): the OSD on the large slider (the icon in the filled end, the number in the narrow digits; the microphone a badge morphing circle to cookie) and the notification cards on surface containers (the app in a cookie badge, an image in a rounded square, the library's close and action buttons, critical ones in the danger colours); the history panel off the old palette. Then the polkit dialog (its shield in a cookie that turns while the password is checked, red when it's wrong), the switcher (the chosen window on the secondary container, larger, its corners tighter) and the wallpaper picker (colour dots from each hue's scheme, morphing to a cookie as the filter; captions and badges on the roles). Every shipped component passes `callia check` now, but one colour in Settings. Then login's `callia` theme: Material 3's scheme grown from one seed (the user's shared accent, the desktop's, or `accent_color`; `mode` dark or light), the clock in the narrow digits in primary, avatars on the primary container (the chosen one ringed; `avatar_shape = cookie` for initials), a filled pill field with a round login button that turns into a turning cookie while it checks, chips and menus on the containers, Material Symbols for its icons. lock (project 10) isn't written yet; it draws the same theme when it is. **1.6 is done.**

### 1.6.1: Motion and style, refined (asked 2026-12-07)

After 1.6's components, before 1.7. ii-p3drovfx's settings and sidebar stay the reference for the look (nothing copied from it). The user's examples: the selection pill in `ui.segmented` (Dark, Light, Auto) jumps between buttons; it should slide. And the buttons generally should look more like Expressive's.

**Asked 2026-12-08, done:** the island's compact bars no longer freeze (the player samples the sound whenever the island or the bar shows it, not only while the island is open; nothing builds while it's quiet). The bar's media pill is the island's compact form (`player.compact { pill = true }`: the cover, the title, dancing bars, in the cover's colours) instead of the ring, and both are washed with the cover's colour from the left as the track goes (`fill = true`, two parts of the width shared by `grow`). The bar's cover plays and pauses, dimmed under a play mark while paused. Checked headless with Spotify playing.

**Motion**
- **Selection that travels.** One indicator per group that moves and stretches to the chosen item instead of each item fading its own background: `ui.segmented`, `ui.nav` and the rail, the mixer's and Settings' tabs, the dashboard's tile rows, the launcher's selection, the switcher's chosen card. Needs a way to animate a widget between two places in a layout (a shared element: the pill measured where it was and where it goes, springing between them, stretching on the way, Expressive's way), in C, not faked per component.
  - Done (2026-12-07): `travel = "name"`, in C (widgets.c). The widget of that name springs from where it was last drawn, in any parent, each edge on its own spring: the edge it moves towards leads and the one behind follows softer, so it stretches and gathers up. `animate.travel` sets its spring. `ui.segmented` is the first user: one primary pill that travels between options, the labels cross-fading as it passes. Checked headless on livia, frame by frame.
  - Done (2026-12-07): `ui.indicator(name, radius, colour)` in the library, and the groups on it: `ui.nav` (a `group`, `nav` by default; Settings' sidebar), `ui.rail`, `ui.nav_bar`, the mixer's tabs, the switcher's chosen card (across rows) and the launcher's selection. Travel is measured inside a Scroll's content, so scrolling doesn't set it travelling. The nav and the rail checked headless; the mixer, switcher and launcher need a real session's audio, windows and keyboard, so they're a hand check. Not moved: the dashboard's tiles and `ui.row`'s `selected`, which are switches and states, several on at once, not one choice; Settings has no tabs besides its sidebar.
- **Containers that morph into what they open.** The dashboard from the chip that was clicked (as the mixer does), a menu from its button, the island already; the same helper for all.
  - Done (2026-12-08): `ui.from(id)`, `ui.origin(...)` and `ui.grow_from(origin, at, leaving)` in the library, the mixer's container transform made shared (its origin a state now, so a new one rebuilds the enter). The dashboard grows out of the chip that opened it (Bluetooth, network, volume, battery, media) and shrinks back into it, its content at its own width, pinned to the card's corner and fading in; the mixer is on the same helpers. Menus are popups sized when built, so they can't take the button's size: `ui.menu` unfolds from the edge touching its button (by `place`), its rows staggered in. Checked headless; the dashboard and the stand-in chip there were on opposite edges (headless livia floats), so the bar's own chips are a hand check.
- **Content changes that move rather than cut:** numbers that roll (the clock's digits, percentages, the OSD), text that cross-fades when it changes (titles, the island's track), lists that reorder with movement (notifications, the workspaces).
  - Done (2026-12-08): numbers that roll. `ui.roll`: a character to a clipped slot, counted from the right (9 to 10 keeps the units in place), the changed ones sliding out as their successors slide in as one strip, up as a number grows and down as it shrinks (a fade with reduced motion). The bar's clock, the dashboard's and the OSD's level roll. Checked headless. 
  - Done (2026-12-08): text that cross-fades. `ui.fade_text`: keyed by what it says, the new text fades in over the old, rising a little, in a box clipped to a width that eases between them, so a longer old title doesn't spill while it fades. The playing track's title and artist on the bar, the island and the dashboard's player. Checked headless.
  - Done (2026-12-08): lists that reorder with movement. The notification stack, the history and the panels' device lists were `List`s already (rows slide to their places). The taskbar's window buttons now slide when a window comes or goes, and the focused one's container is a travelling indicator, so the focus visibly moves between windows. Travel now starts only on a new place in the layout, measured with the enclosing slides and scroll at that moment, so a pill inside a sliding button rides along with it. Checked headless with foot windows on livia. The workspaces don't reorder; their dots already morph.
- **Press feedback everywhere:** the shape squeeze (corners tighten, the width gives a little) on every button, tile and chip, not only some.
  - Done (2026-12-08): `style.squeeze(radius, give)`: the corners tighten to about half and the control gives a little, the radius animated. On the library's buttons, icon buttons, FAB, chips, button groups, rows, nav, cards, the rail and the navigation bar, and in the shell on the bar's chips and window buttons, the panels' buttons and rows (Bluetooth, Wi-Fi, history, the mixer's badges, the player's controls), the launcher's and clipboard's rows, the switcher's cards; a notification card squeezes less (28 to 20). The clipboard's selection travels too now. Not checked headless (it needs a pointer pressing): a hand check.
- **An Animation page in Settings,** its own page: overall speed (there today under Appearance), reduced motion, springiness (Expressive's bouncy or a calmer standard set), and per kind on or off: surfaces opening, selection travelling, shapes morphing, the wave and visualiser, numbers rolling. A preview at the top that plays them.
  - Done (2026-12-08): Settings' Animation page, after Appearance (whose Motion section moved here): a preview card playing each kind over and over while the page shows (a panel growing in, a selection travelling, a shape morphing, a wave, a number rolling); animations on or off, speed, springiness (`[animation] springs`: expressive, or standard's calmer springs), reduced motion; and each kind on or off (`opening`, `travel`, `morph`, `waves`, `rolling`), read by style.lua as `style.animation` and honoured by ui.indicator, ui.roll, ui.grow_from, menus, sheets, ui.progress and the player (waves off stops its sampling too). callia checks the new keys and builds everything again when one changes. Checked headless: the page, the preview cycling, and the keys read back from callia.conf.

**Style**
- **Button groups.** Expressive's connected buttons: a row of choices touching, the outer corners round and the inner ones tight, the chosen one filled and fully round (its neighbours give it room), icons with the labels. For `ui.segmented` and Settings' choices (Island, In the bar, Off; Draggable / Least busy / Most busy in the reference).
  - Done (2026-12-07): `ui.segmented` is a connected button group: tonal buttons 2 px apart (40 high, `small` 32), the outer corners round and the inner ones tight, the chosen one fully round and wider (its corners and width animate), the primary pill travelling under it; an option's icon as its third entry, filled when chosen. Settings' choices pick it up. Checked headless.
- **The other buttons:** icon plus label in tonal and filled pills of consistent heights (32, 40, 56), a FAB-like action for a page's main thing (the reference's "Config file"), number steppers (− 107 +), split buttons, and the toolbar of icon buttons in a header (the reference's dashboard header).
  - Done (2026-12-08): `ui.stepper` (− 26 px + as connected buttons, the number rolling; Settings' taskbar icon size and workspaces shown), `ui.split_button` (a main action and a chevron opening a menu of the rest; Settings' wallpaper Choose, with Draw it again and Open its folder), `ui.toolbar` (Settings' header: Config file and the components' folder). Settings' dropdowns are `ui.menu` now. Layout: a wrapping Text without a width narrows to what its row leaves it, so a long subtitle wraps instead of pushing the control out of the window (it did on the Bar page); `ui.row`'s title and subtitle wrap. Checked headless: the Bar, Wallpaper and Appearance pages. Not checked headless: a menu opening (popups need a real click there), so the split button's menu is for the hand check.
- **Settings' rows:** a leading icon on every row, switches and controls aligned in a column, two settings to a row where they're short (the reference's two-column toggles), section headings with an icon, an info button for a row's detail.
  - Done (2026-12-08): section headings with an icon (`ui.section { "Title", icon = ... }`), an info button on a row (`info`: a tooltip on an ⓘ after the title; on Frosted glass, Speed, Springiness, Reduced motion and Workspaces shown), two short settings to a row (`ui.pair`: the bar's Bluetooth and Network, the percentages, workspace numbers and window titles; the Animation page's kinds), and a leading icon on every row (the login screen's options by kind). Layout: a child with `width = 0, grow` gets its share when text is fitted, so a pair's halves are equal and their text wraps in them. The controls already sit in one column, at the row's end. Checked headless: the Bar, Animation and Login screen pages.
- **Notifications grouped by app** with a count and an expand chevron, as in the reference's sidebar.
  - Done (2026-12-08): the history groups an app's notifications: one alone shows as before; more get a header (the app, a count badge, a dot while any is unread, a clear for the app's, a chevron that turns), the newest shown with the edges of two more under it until the header or an edge opens the group. Groups go by their newest. Checked headless (its own D-Bus session, five notifications from three apps): collapsed and open.
- **Sliders with an icon at each end** (brightness low and high) and a value bubble while dragging.
  - Done (2026-12-08): `ui.slider`'s `from` and `to`, an icon at each end outside the track that steps a tenth when clicked (`on_from`, `on_to` instead: the dashboard's volume mutes from its low end, which shows when it's muted); the dashboard's volume and brightness have them. While dragged, a bubble over the handle in the inverse colours shows the value (`bubble(value)`, a percentage by default); Settings' sliders show their own values in it. Checked headless with the bubble forced on (a drag can't be made there): its place over the handle and the end icons. The dashboard's sliders need sound and a backlight, so they're for the hand check.
- **Done when:** every selection in the shell travels instead of jumping, the Animation page changes each kind live, and Settings and the dashboard use button groups and the new buttons throughout.
  - Built (2026-12-08): every item above. Left: the hand checks on the laptop (the Animation page's switches changing the shell live, the split button's and the Login page's menus, the dashboard's slider ends and a drag's bubble, a group of notifications opening).

### 1.6.2: Consistency (asked 2026-12-08)

After 1.6.1, before 1.7. Everything that opens should open the same way, close the way it opened, and behave the same once it's open. Today it doesn't, because each component wrote its own numbers. Found on 2026-12-08:

- **Four ways to open.** The dashboard and the mixer grow out of the chip that opened them (`ui.grow_from`). The history, Wi-Fi and Bluetooth panels scale from the bar's corner (0.9, 12 px), three copies of the same code, even though each has a chip in the bar. The launcher, clipboard, switcher, polkit dialog and wallpaper picker fade and scale in place, each with its own scale (0.92, 0.94, 0.96, 0.97). Notification cards and the OSD slide in from their edges.
- **Menus close without an animation.** The bar's right-click menu (`ui.menu`) has an exit written, but it doesn't play. Most likely the `Popup`'s surface goes away as soon as it closes, before the exit can run. The same goes for every Popup: Settings' dropdowns, the split button's menu, the font picker, tooltips.
- **Springs written by hand.** Some components carry their own `spring { stiffness = 340, damping = 28 }` in place of the style's tokens, so the Animation page's springiness and speed don't reach them.

The plan:
- **A few kinds of surface, each with one motion**, in the library, so a component picks a kind instead of writing numbers:
  - *opened from something* (a chip, a button, a menu's item): grows out of it and shrinks back into it (`ui.grow_from`); from a key or `callia msg` with nothing to grow from, out of the bar's nearest corner.
  - *modal, in the middle* (launcher, switcher, clipboard, polkit, wallpaper picker): one scale-and-fade pair.
  - *transient* (notification cards, the OSD): slides in from its edge and back out.
  - *menus and tooltips*: unfold from the edge touching their button and fold back into it.
- **The history, Wi-Fi and Bluetooth grow from their chips**, as the dashboard does.
- **Popups that close animated:** a closing Popup keeps its surface, passing input through, until its exit has played. This is in C, shared by every Popup.
- **The same behaviour once open:** every panel closes on Escape and on a click outside, takes the keyboard the same way, and has one at a time open (opening another closes the first, back into where it came from). Lists reorder with movement, changed content cross-fades, and every control squeezes when pressed (1.6.1's pieces, used everywhere).
- **No hand-written springs or eases in the shell:** components use the style's tokens, and `callia check` warns about a literal `spring {}` or `ease {}` in `shell/`.
- **An audit table here**, one line per surface: what it opens from, what it closes into, Escape, a click outside, its keys. Filled in as each one is brought in line.
- **Done when:** the audit table has no gaps, every Popup closes animated, and the Animation page's speed and springiness change every surface.
  - Done (2026-12-08): a popup the compositor dismisses (a click on another client, wlroots unmapping it at once) comes back passive in the same place with its tree and animations, plays its exit, and goes; checked headless with a virtual pointer, the bar's menu fading over the following frames instead of vanishing. `ui.motion(kind, options, card)` with the panel, modal and transient kinds; every surface below on one. The history grows out of the bell (the bar sends its place). `style.fade`, `style.fade_late`, `style.spin`; every hand-written spring and timed ease in `shell/` replaced, and `callia check` warns about new ones. `ui.only(name)`: opening a panel or modal surface closes the others, however it was opened. Checked headless: each surface opening, the history growing out of the bell and back, one at a time.

| Surface | Kind | Opens from, closes into | Escape | A click outside | Keyboard |
|---|---|---|---|---|---|
| Dashboard | panel | the chip that opened it (Bluetooth, network, volume, battery, media); the bar's corner from a key | back a page, then closes | closes | on demand |
| Mixer | panel | the chip or tile that opened it; the bar's corner | closes (an open row first) | closes | on demand |
| History | panel | the bell; the bar's corner | closes | closes | on demand |
| Wi-Fi, Bluetooth | panel | the bar's corner (opened from Settings or a key) | closes | closes | on demand |
| Launcher | modal | rises from the start button (floating), drops from the top (tiling) | closes | closes | exclusive |
| Clipboard | modal | drops from the top | closes | closes | exclusive |
| Wallpaper picker | modal | in place | closes | closes | exclusive |
| Switcher | modal | in place; closes as its key is let go | closes | closes | exclusive |
| Polkit dialog | modal | in place | cancels | stays (it's asking for a password) | exclusive |
| Notification cards | transient | the right edge | | | none |
| OSD | transient | the bottom | | | none |
| Menus, tooltips | menu | unfold from their button or the pointer, fold back (also when the compositor dismisses them) | closes | closes | the menu's grab |
| Island | its own | morphs between its compact and open forms in the bar | | | none |

### 1.7: Desktop widgets and the editor

- Widgets on the background layer, above the wallpaper and below windows: clock, date, media, weather, calendar and to-do (with cal and todo), system stats, a photo. Each is a Lua component with a size class (1×1, 2×1, 2×2, 4×2) on a grid that follows the output.
- Edit mode (Super + Shift + E, or the dashboard): the grid shows, widgets drag, snap and resize, a side sheet adds them, sets their options and removes them. The layout is saved per output in `~/.config/callia/desktop.conf`.
- A widget's colours follow the scheme, or the part of the wallpaper under it.
- **On the lock screen too.** The lock screen is drawn by callia from the login theme in a restricted environment without services, so the widgets that show there get a read-only feed of what they need (time, media, battery, weather) through the greeter API; nothing that reads files or D-Bus runs there. To settle with login's roadmap before starting.
- **Done when:** five widgets placed, moved and resized in edit mode survive a restart and an output being unplugged and plugged back.
  - Done (2026-12-08): `shell/desktop.lua` and `lib/widgets.lua`. Five kinds: clock (2×1, 2×2, 4×2; seconds, 12 or 24 hours, the date under it; straight on the wallpaper), date (the day in 1×1, the month with today filled in 2×2), now playing (the player's card at 4×2, its compact form at 2×1), system (processor and memory rings, from `/proc` every 2 s while one is placed), photo (a picture from a folder, a new one every 5, 15 or 60 minutes). A grid of cells of about 120 px over what the bars leave (`screen.width` and `screen.height`, new, with `WATCH_SCREEN`). Edit mode on Super + Shift + E (Super + E was already the file manager's in livia.conf), the dashboard's widgets button, or `callia msg desktop edit`: the grid shows; a widget drags to another cell, its corner resizes it to the nearest size it comes in, a landing outline shows where it goes (red where it won't fit); a click chooses it, and the panel at the right sets its size and options, removes it, and adds new ones in the first free place. Escape or Done ends it, Delete removes the chosen one. `desktop.conf` beside callia.conf, a section per widget per output (`[eDP-1: clock]`, `kind`, `at`, `size`, its options), written whole on each change; with no file a clock shows on every output. Outside edit mode the surface is only the box the widgets take (so no full-screen buffer), one pixel on an output without any. Checked headless with a virtual pointer: adding, moving, resizing, choosing, Done; each kind drawn; the layout read back after a restart. Not checked: an output unplugged and plugged back (headless outputs are fixed); the layout is kept by the output's name, so it should come back with it.
  - Left for later: the colours of the wallpaper under a widget (they follow the scheme now). Widgets on the lock screen wait for lock (project 10): the lock screen isn't written yet, so there's nothing to put them on; login's roadmap already has callia drawing it from the login theme once it is. Weather wasn't built: it needs a web service and a location, a decision of its own; skipped (decided 2026-12-08).
  - The editor's second pass (2026-12-08), after the first felt plain; the model, a video of another shell's editor. The editor is its own component now, `shell/editor.lua` on the top layer, and `shell/desktop.lua` only draws (the layout itself in `lib/layout.lua`, shared). Opening, the desktop shrinks into a card in the middle (the wallpaper as `fit = "screen"` and the widgets at their own size, under one `scale`: they look as they do on the desktop, and the hit test maps presses back through it), over the wallpaper blurred and dimmed. A toolbar above it: the screen's name; the Widgets, Wallpaper and Style tabs, each a panel sliding in at the right as the card shrinks and moves over to make room; Bar and Dock, dimmed, for 1.7.1 and 1.7.2 to fill; the grid; undo and redo; Done. Each widget in the card has its ⋯ and its resize corner; a click chooses it and opens its panel (its size, options, Remove, and the kinds to add as tiles). Wallpaper: how it fits, every wallpaper as a thumbnail, Browse for the picker. Style: the mode, frosted glass, tint, blur, panel opacity, corners, and Settings for the rest. Undo and redo take back the layout, the wallpaper and the style keys alike (a slider dragged is one step), from when the editor opened. Closing, the card grows back to exactly where the desktop's widgets are, plain, and only then goes, so the desktop takes over without a jump. The editor's states are `callia.keep`s (undo's steps as a string), because a new wallpaper's colours and a style change run the components again; the desktop's menu keeps its page the same way.
  - The desktop's menu (2026-12-08), a right-click on the wallpaper (which takes input now) or a widget: `lib/deskmenu.lua`, a `Popup` at the pointer. A strip of wallpapers (the current one, the next ones, then the picker), Colours & themes (dark, light, sunrise to sunset, frosted glass, more in the editor), Edit desktop, New widget (a kind, in the first free place), Settings. Its pages are one height, so a page never outgrows where it opened. Checked headless with a virtual pointer: the menu and both pages, a widget added from it, the editor opening and closing over the desktop, a widget chosen, dragged and undone, the wallpaper changed from the panel and undone, the style tab.
  - Fixes after the first hand check (2026-12-08): a Layer's `margin` was only read once, for no output, so the desktop's surface never moved from the top left and widgets placed elsewhere showed there after Done (each surface takes its own margin now); the editor covers the whole output, bars too, so the blur is everywhere (`screen.x`, `screen.y`, `screen.output_width`, `screen.output_height`, new), and its card goes back to exactly where the desktop's area is; Done no longer snapped the card back small for a frame as the surface went; the wallpaper list stays inside its panel; the widgets to add show themselves, each its own first size on the wallpaper, with its sizes as chips; a widget's ⋯ and resize handles sit on its corners, outside it; widgets no longer flickered as a drag began (a wrapper without an id was keyed by its place, which the landing outline shifted). Wallpaper transitions after another video: four beside ink, each from the new one's subject (`Image { transition }`, in the shader; `lib/wallshow.lua` draws the wallpaper with them for the desktop and the editor's card; `[wallpaper] transition`, random by default, in Settings and the editor's Wallpaper panel). After the second hand check: dust reworked (the subject flashes white, grains gather from it), shards and static replaced by pencil (a sheet sweeping across, pencil on paper, then paint) and cutout (the subject traced, filled flat, pictured; a dark slab brings the background), and sketch added (outlined, inked black with white lineart, painted, the old one folding away); progress linear, each pacing its own phases (the in-out curve had squeezed the middle into half the time). The wallpaper picker sits in the middle of the screen; the desktop's menu has even room above its wallpapers. Not reproduced: the picker not moving with the arrows or the wheel (headless, the wheel moves it opened by Super+W, from the desktop's menu and from the editor).
  - The widgets restyled bolder (2026-12-08), after the same video: each takes its colours from the wallpaper under it (`wallpaper.sample`, new, reads that part of the small backdrop kept for the glass: its colour seeds a scheme, dark where the wallpaper is dark there, so the ink always stands out), cards included. The clock in heavy condensed digits, the hours in the accent, small seconds, the date in a filled pill, on a soft card where the wallpaper is busy; the day in a filled square; the month with today in a cookie and the weekend in the accent; the system's rings thicker, in the accent, the numbers condensed and the labels in pills. Checked headless on a dark and a light wallpaper, and in the editor.
  - After the third hand check (2026-12-08): one scheme for every widget on an output, from the wallpaper under them all (each took its own part's, so one came out light and the next dark); one drawn straight on the wallpaper puts a soft card under itself where its part is busy or its ink would sink in. A right-click no longer redraws the widgets (the menu's popup came first in the desktop's tree, so opening it shifted the widgets' unnamed wrappers: they have ids now, the popup last). The editor's panel text wraps inside it, wide choices sit under their titles. More kinds: an analog clock (a cookie face, pill hands, seconds optional), battery (a ring, wavy while charging, with what it's doing and the time left at 2×1), a note (text set in the editor), days until (a date, the new year by default) and storage (the system and home filesystems, every minute while placed). Weather still waits for its own decision (a web service and a location).
  - Presets (2026-12-08): `lib/presets.lua`, the whole look (desktop.conf, the wallpaper and its fit, the transition, the [style] keys) under a name in `presets.conf`, which the editor's undo now shares (a step is a look). The Style panel shows them first, each a tile on its wallpaper (a click applies it as one undo step, a check on the one in use, × forgets it), with a field to save the look now; the desktop's menu has a Presets page (the first four, then the editor). livia now keeps a popup on its output when it's moved, not only when it opens (`reposition`), so a menu page of another height no longer runs off the screen. Checked headless: applied from the panel and the menu, saved, the menu's page in place.
  - Still to come here: Lock screen and AOD tabs wait for lock (project 10), AOD may not apply to a laptop at all; desktop icons, if wanted.

### 1.7.1: The bar and the dock apart (asked 2026-12-08)

After 1.7, whose editor it builds on. In floating mode today the bar turns into a taskbar along the bottom: the super button, the window buttons, the tray and the clock. Instead there will be two things:
- **The bar:** workspaces, clock, media, tray, status chips and the bell, the same in both modes.
- **The dock:** the launcher's button, pinned apps and the running windows. Floating mode only; tiling keeps today's bar and no dock (tiling is left as it is for now).

The dock, everything a setting (Settings, Bar and dock):
- **How it shows:** always (it reserves its space, so windows never cover it); hidden while a window covers it (it slides away when a window overlaps it and comes back when the edge is touched, or when nothing covers it); or auto-hide (hidden until the pointer touches its edge). Hiding while covered needs the windows' places from livia; see the open questions.
- **Its shape:** a floating pill sized to what's in it, a gap from the edge, aligned to the start, centre or end; or full width along the edge.
- **Its edge:** bottom, left or right.
- **What's in it:** the launcher's button first, then pinned apps (`[dock] pinned`, desktop ids in order), then running apps that aren't pinned. An app's windows are one button with a dot per window. A click focuses it (again: the next window; on the focused one: minimizes); a middle click opens a new window; the right-click menu has New window, Pin or Unpin, and Close all. Today's taskbar options (icon size, titles) move here.
- Pinning: from the launcher's menu, from the dock's menu, or by dragging an app from the launcher onto the dock.
- **Done when:** in floating mode the bar and the dock are separate surfaces, each dock setting works and survives a restart, and switching to tiling and back puts both back.
  - Done (2026-12-08), checked headless on livia with probe windows and a virtual pointer. bar.lua is the top bar in both modes, the taskbar gone from it; the panels and the notification cards stay under it in floating mode too. `shell/dock.lua`, floating mode only: the launcher's button (a square that turns into a cookie on hover; the launcher opens beside it, from whichever edge), pinned apps, a divider, then the running ones; an app's windows one button (grouped by the desktop ID `apps.for_window` now gives), a dot per window (the focused one long, minimized ones faint) or a line, the focused app's container travelling between buttons; click, again, middle click and the right-click menu (New window, Pin or Unpin, Close all) as above; a tooltip with the app's name. `[dock]`: `show` always (exclusive zone), covered or auto; `edge` bottom, left or right; `shape` pill or full; `align`; `icon_size`, `gap`, `indicator`, `titles`; `pinned`, desktop IDs. Hidden, the dock slides off past its shadow and only a 2 px strip at the edge takes the pointer; touching it brings the dock back, and the gap under it keeps it while the pointer rests there. Pinning from the dock's menu, the launcher's right-click on an app, or dragging an app from the launcher onto the dock's edge (a drop zone fills as the pointer comes over it, the app's icon under the pointer; `on_drag` now also gives where the pointer is on the surface, unclamped). `apps.app(desktop)` and `apps.launch(desktop)` by desktop ID. Settings' Bar page is "Bar and dock", with a Dock section; the taskbar's options are gone from it.
  - Hiding while covered: `livia-mode-v1` version 5's `get_cover` (the open question, settled below); a Layer with `cover = true` reads it as `screen.covered`. livia also lays out exclusive zones bars first, so a dock on a side starts below the bar.
  - Fixed on the way: scrolling outside an open menu closes it (`on_close` with `"scroll"`), as a press outside does: a Settings dropdown stayed put while the page scrolled its button away.
  - Left: the hand checks on the laptop (real apps grouping and their icons, pinning by drag with a real pointer, hiding behind a real maximized window, each Settings choice live, an external monitor). Reordering the pins by dragging comes with 1.7.2's live edit.

### 1.7.2: The bar and the dock, arranged (asked 2026-12-08)

On 1.7's edit mode and 1.7.1's split. Where things are, decided by the user:
- **The bar's style, one of three** (asked 2026-12-08, with a screenshot of the latched look as the reference):
  - *floating:* today's default (called `island` now), one bar along the edge with a gap from it.
  - *island:* today's `capsules` (the workspaces, the clock and the status apart, islands with the wallpaper between them).
  - The names swap meaning (asked 2026-12-08), so the style goes under a new key, `[bar] style = floating | island | latch`, and an old `layout` is read once and translated: `layout = island` is `style = floating`, `layout = capsules` is `style = island`. Settings writes only `style`.
  - *latch:* the bar against the edge, the full width, no gap. Where its inner edge meets the screen's sides, the corners curve inward (concave fillets in the bar's colour), so the bar seems to grow out of the edge. Optionally the screen's other corners are rounded the same way, so the desktop looks framed. On a side edge (below) it latches the same way, the fillets at its top and bottom ends. Grouping (capsules of modules) shows as sections inside the latched bar rather than separate pills.
  - Each style keeps its own options: the island's and floating's gap and corner radius, latch's fillet radius and screen corners on or off. Switching style animates: the bar's ends morph between the round ones (floating, island) and latch's fillets.
- **The bar on any edge:** top, bottom, left or right (floating mode; tiling keeps the top for now). On a side the bar is a column: the workspaces stack, the clock stacks its hours over its minutes, and a module without a vertical form shows its compact one.
- **Modules:** each piece of the bar (workspaces, clock, media, tray, Wi-Fi, Bluetooth, volume, battery, the bell, and what comes later) is a module, placed in the start, centre or end section, in an order.
- **Grouping:** modules side by side in one capsule, or each in its own. 1.6's capsules layout becomes a case of this: which modules share a capsule is the user's.
- **Live edit**, as on the desktop (1.7's Super + E): the bar and the dock show handles; modules drag between sections and capsules, onto each other to group, or off to remove; a side sheet adds modules and holds the chosen module's own options (the battery's percentage, the clock's seconds, ...); the whole bar drags to another edge. The dock's pinned apps reorder the same way.
- **Settings has it too**, as a list you can use with the keyboard: the bar's Layout page shows the sections and their modules, with buttons to move, group and remove.
- **More styling options:** for the bar, its thickness, gap from the edge (floating and island), corner radius, background (solid, glass, none), module spacing and icon size. For the dock, its icon size, gap from the edge, background, and whether running apps show a dot or a line.
- **Stored** as one line per section (`[bar] start = workspaces`, `centre = media clock`, `end = tray (network bluetooth volume battery) bell`, the brackets a capsule), so it can be written by hand too.
- **Done when:** a layout made by dragging (the bar on the left, latched, Wi-Fi and Bluetooth in a capsule of their own, the clock at the end) looks the same in Settings' list, in callia.conf, and after a restart; and each of floating, island and latch works on every edge.
  - Done (2026-12-08), checked headless on livia with probe windows and a virtual pointer. `[bar] style = floating | island | latch` (an old `layout` read as floating or island while there's no style), `edge` on any side in floating mode (a column on a side: the workspaces stacked, the clock's hours over its minutes, the status chips as icons), and `start`, `centre`, `end` lines of modules with capsules in brackets, all in `lib/barlayout.lua` with the changes Settings and the edit mode make (move, join, split, remove, place). Latch: against the edge, solid, its inner corners concave fillets (`style.fillet`, a ring's inside clipped to a square); `corners = true` rounds the screen's other two corners too (`corners.lua`, a strip along the far edge taking no input). Thickness, gap, radius, fillet, background (solid, glass, none), spacing between capsules, icon size. The panels open beside the bar on its edge.
  - Settings' Bar and dock page: the style, edge and background, latch's corners, the sizes, and a Modules list (a row per capsule in each section, with move, join, split and take-out buttons; the modules not in the bar with where to add them), usable with the keyboard. `conf.set` takes several keys at once, so a change is one write and one rerun.
  - Live edit: Super + E's Bar tab (Dock opens Settings' page), the bar's menu or `callia msg bar edit`. Modules drag along the bar with a mark where they'd go, onto a capsule (it lights up) to join it, or off the bar to go; a click picks one for the side sheet (`barsheet.lua`: style, edge, modules to add, the picked one's options, Own capsule, Take out); the grip drags the bar to the nearest edge; the dock's pins reorder live. The edit state is a `callia.keep`, so it lasts through the reruns its own writes start.
  - Fixed on the way: the dock's auto-hide. The input region was taken from the content-sized layout `surface_request` left, not the surface's, for any commit before the next frame, so the pointer fell out of the dock as it rose and it bounced; now a strip along the edge, the dock's own box once shown, holds the hover and the input. And livia had no implicit grab: the pointer's focus followed it while a button was held, so a drag couldn't leave its surface (the bar's modules off the bar; a slider or a selection in any app). Now the surface a button went down on keeps it until the last one is up.
  - Not done: switching style morphs the ends only as far as a rerun's enter animation goes (the bar slides in again in its new shape), not a true morph between round ends and fillets; a module dragged off the bar isn't drawn outside the bar's surface while held; latch with glass is solid.
  - Left: the hand checks on the laptop (dragging with a real pointer, each style on each edge with the dock beside it, a restart keeping a dragged layout, the framed corners on the panel).

### 1.7.3: The wallpaper, again (asked 2026-12-09)

After a look through [skwd-wall](https://github.com/liixini/skwd-wall), a wallpaper manager with 44 transitions in six families (fade, wipe, warp, break up, sand, staged "studio" pieces) and seven picker styles (slices, depth, geometric, wall, sandy, card hand, collection). Like ii-p3drovfx above, **it's a reference for ideas, not a source:** our shaders and layouts are our own, written for callia's renderer. Where we stood: five transitions, all from the subject (ink, dust, sketch, pencil, cutout, about 3 s each, with a fade where they can't play), and one picker style, the accordion, which is close to skwd-wall's slices.

In this order:

1. **Simple transitions.** A second family beside the subject's: short (about 1 s), from the two pictures alone, so they need no map and play the moment a wallpaper is set. `[wallpaper] transition` takes a name, a family (`subject`, `simple`: another of it each time) or `random` (another of any). Settings and the editor's Wallpaper panel choose the family, then one of it.
   - Done (2026-12-09): twelve, in the shader beside the subject's (`render.c`'s `fragment_simple1` to `3`, kinds 5 to 16): fade, wipe, iris, blinds, pixels, shatter, burn, swirl, zoom, glitch, tiles, ripple. `lib/transitions.lua` names both families with their lengths, icons and a line each; `lib/wallshow.lua` picks from it. Settings: the family as a segmented row, then "Which one" (a split button whose menu lists the family with each one's length, or another each time); the editor's panel: the family, then the family's chips. Checked headless on livia (GLES on the Intel GPU): each of the twelve captured through its run, Settings' rows and the editor's chips on each family.
   - Left: the hand check on the laptop (each one at the real size and refresh rate, the frosted bar following each).
2. **A second picker style: a wall.** A justified grid of thumbnails (rows of equal height, each wallpaper at its own aspect), scrolling down, for folders too big for the accordion's dozen at a time. The same colour dots, search and keys, with up and down moving between rows. `[wallpapers] style = accordion | wall`, and a switch in the picker's header.
   - Done (2026-12-09): `shell/wallpapers.lua`'s wall. Rows of one height (200) in a Scroll of items, so only the rows near the view are built; each row takes as many as fit at their own shapes, then widens or narrows them a little to fill it (the picture covers its tile: a small crop, not a stretch), the last row left as it is. The chosen tile has a ring that travels to the next; the one that's on has a check. Left and Right move, Up and Down go to the tile nearest straight above or below, Page Up and Page Down a screenful of rows, Home and End, the wheel scrolls; Tab and Shift+Tab step through the colours in both styles (Up and Down still do in the accordion). The style buttons at the end of the header, and a Style row in Settings' Picker section. Underneath: `wallpaper.list()` gives each wallpaper's `width` and `height` (the thumbnail's, kept with the hue in the cache; an older cache is indexed again once for them); `wallpaper.thumbnail(path, "tile")`, small tiles (up to 480×300, cached as JPEGs, 200 kept in memory) so a wall of them doesn't push the 40 big thumbnails out and back in a loop; `follow = i` on a Scroll of items keeps row `i` in view, built or not; a `focused` Layer anchored to every edge gets its own size as `screen.width` and `.height`, which the wall is laid out by; the picker's state is kept across runs (`callia.keep`), as writing callia.conf runs it again. Checked headless on livia with 289 wallpapers (portrait, square and wide): the layout, each key, the wheel, a click to choose and again to apply, both header buttons.
   - Left: the hand check on the laptop (a real folder, the wheel and touchpad, 1080p's rows).
3. **A showpiece style, one of** (the user's choice when it starts): *depth*, cards stacked going back into the screen, the selected one at the front and the rest stepping away behind it; or *card hand*, a fan of cards held at the bottom of the screen, dealt out and in when the page turns.
   - Chosen (2026-12-09): depth, the calmer of the two, for one wallpaper at a time large; the wall covers seeing many.
   - Done (2026-12-09): `[wallpapers] style = depth`. The chosen card in front (half the screen's width at most, less on a short screen), six behind, each 0.88 of the one before, a step higher and darker; moving on, the front one grows, drops and fades past you as the stack springs a step closer, and a new one fades in at the back. Right, Up and the wheel go deeper, Left and Down come back; a click on a card behind brings it forward, on the front one applies it. The third header button and Settings' Style row. Checked headless on livia, with animations slowed to see the move.
   - Left: the hand check on the laptop (how the move feels at full speed, 1080p's size).
4. **Transition settings:** a duration of your own beside each one's, and a preview in Settings that loops the chosen one on two thumbnails while the page shows.
   - Done (2026-12-09): `[wallpaper] length = own | seconds` (`transitions.seconds`), a Length row in Settings (its own, 0.6, 1, 2, 3, 5 s). Under it a preview: another wallpaper's thumbnail changing into the current one's, with its subject map, over and over while the Wallpaper page shows, the chosen transition (or another of the family each time) at the chosen length, named under it. For that an app now sees the wallpaper read only (`wallpaper_watch`: wall's selection, the decoded wallpaper and its map, the list and thumbnails; no lock, no rembg, no login-screen copy). Checked headless: iris at 3 s, ink with its map.
5. **Later, the heavy ones:** sand, every pixel a grain flying along a path into the new picture (a particle pass in `render.c`, drawing a point per grain from the two pictures, not a per-pixel trick like dust); once it exists, a *sandy* picker style whose cards change in sand. And a card flip: a card in the picker turning over to show its details (name, size, folder, colours) on the back.
   - Sand done (2026-12-09): a third family, `vortex`, `globe`, `galaxy`, `tornado` (each grain lifts off in the old colour, flies into the shape, turns the new colour there and lands, the middle first) and `bloom`, `drift` (the old picture's grains fly away as the new one's fly in). Not one grain a pixel as skwd-paper draws (four million quads with `gl_VertexID`, GL 3.3): a grain a cell of about 3 pixels at 1080 lines (some 230 000, at most 262 144, twice for bloom and drift), each a point, numbered by a buffer so it runs on GLES 2 as well as 3, in a second small program after the transition's base, which shows each cell's old colour until its grain leaves and its new one once it lands. Checked headless on livia at 1280×720, all six.
   - Left: how it runs on the laptop's GPU at 1080p (the grain size is the knob).
   - Sandy picker style done (2026-12-09): `[wallpapers] style = sand`, the fourth header button and Settings' Style row. One large card (about half the screen's width) over a strip of the four either side, the chosen ringed; moving on, the card changes in 1.4 s of sand (bloom, which faces no way, as the strip moves either way), from the picture it showed, which stays while the next one's thumbnail is read. The keys, the wheel, the colours and the flip as in the others. Checked headless on livia. Left: the hand check on the laptop (holding Right, so a change starts before the last ends; the grains' cost at the card's size).
   - Card flip done (2026-12-09): in each style, Ctrl+I, a right-click on the chosen card or the (i) in its corner turns it over: two faces in one place, the one showing turning edge on in perspective and the other turning in from the far edge (`tilt` now goes to ±90). On the back, over the picture blurred and darkened: its name, its own size from the file's header (`wallpaper.info`, with 4K, 1440p and its shape when it's wide), the format and file size, the folder, the date, and five swatches of the scheme its hue grows; a wall's tile shows the first three. Moving on or Escape turns it back. Checked headless on livia, slowed to see the turn. Left: the hand check on the laptop.
   - The subject's, again (2026-12-09), after skwd-paper's drawing transition, whose photo floods in behind liquid glass: ink's dark rim is now a glass one, its normal from the map's reveal times, the picture bending outward along it with its colours split, lit from the top left, a soft shadow just ahead. The others keep their own endings (dust's grains, sketch's folding sheet, pencil's sweep, cutout's slab).
6. **More transitions** (asked 2026-12-09, after sand).
   - Done (2026-12-09), all fifteen: hourglass, gather and shards with sand's grains (shards as triangles from the same program, two a cell of a jittered grid about nine high); lift, watercolour, focus, spotlight, silhouette, neon, hologram, halftone, glass and shadow from the subject; peel and origami simple. The map gives the subject's middle and size (worked out once when it loads), which spotlight, lift, shadow, gather and shards aim at. Checked headless on livia at 1280×720 with the blot standing in for the subject (no rembg there): each plays through.
   - Left: the hand check with real cut-outs on the laptop; how hourglass, gather and shards run there.
   - As planned:
   - *Hourglass* (sand): the old picture crumbles from the top, the grains fall with gravity, bounce a little and pile up from the bottom into the new one. The grain pass with a new motion.
   - *Peel* (simple): the old one peels off from a corner like a sticker, curling back, its underside lit, a shadow on the new one under it.
   - *Lift* (subject): the new subject rises out first in front of the old picture, with a drop shadow and a little parallax, a cut-out held above the page; then its background grows in behind it.
   - *Watercolour* (subject): the new one bleeds in from the subject like wet paint, pooled darker edges, the paper's grain.
   - *Origami* (simple): the old one folds in half twice and flies off.
   - *Shards* (sand): the old one breaks into glass pieces that tumble and fall in perspective; triangles, not points.
   - From the subject, the family the user wants to grow most (asked the same day), all nine:
     - *Focus pull*: the old picture goes soft, the new subject comes into focus while its background stays blurred (bokeh in its highlights), then the background sharpens.
     - *Spotlight*: the stage goes dark, a spotlight sweeps across and settles on the new subject, lit first in the beam; then the lights come up.
     - *Silhouette*: the subject black over the old picture, backlit, light glowing round its outline; colour fills it from inside, then the background dawns.
     - *Neon*: the subject's outline flickers on as a glowing tube over the darkened old picture, buzzes once, then the subject fills and the rest lights up.
     - *Gather* (sand): grains swirl in and pile into the subject first, then the background. The grains read the map in the vertex shader: GLES 3; on GLES 2 it plays middle-out.
     - *Hologram*: the subject materialises as a blue, scan-lined, flickering projection, then turns solid.
     - *Halftone*: the subject printed in big comic CMYK dots with an ink outline; the dots shrink into the picture, the background follows.
     - *Stained glass*: the subject assembled from coloured glass cells with lead lines, light through them, then the picture through the glass.
     - *Shadow first*: the subject's shadow falls across the old picture before the subject arrives.

Not planned from it: browsing Steam Workshop or Wallhaven, schedules and playlists, search by description, wallpapers per workspace.

### 1.7.4: The palette in callia, and wall goes (asked 2026-12-09)

callia draws the wallpaper, serves wall's socket and has the picker, but each wallpaper change still forks `wall --generate-colors` for the palette (`wallpaper.c`'s `wall_program()`). That's the last thing wall does in the session, so it's the last reason to keep it.

- **The palette as a callia service**, `palette.c`: wall's sampling, the k-means clusters, the seed's score, the ten-role palette with its contrast fixes, and `[scheme]`, `[light]` and `[dark]` through desk's `DESK_MATERIAL`, which is already shared. It runs on a worker thread when the wallpaper changes, reading the picture callia has already decoded, and writes `~/.cache/wall/colors.conf` as now, so desk's apps, deal and livia read it unchanged.
- The settings stay in `wall.conf`'s `[colors]` for now (`enabled`, `theme`, `method`, `samples`, `contrast`, `variant`, `seed`), with `[browser]` beside them for the picker; Settings' Wallpaper page edits the same file. Moving them into callia's own config is a later choice.
- **wall's command line as `callia msg`:** `callia msg wallpaper set FILE [MODE]`, `get`, `reload`, and `callia msg palette` (what `wall --colors` prints) and `palette FILE` (what `--generate-colors` prints), so scripts have a way to do what `wall --set` did.
- **Check first:** the same `colors.conf`, byte for byte, as `wall --generate-colors` for 20 wallpapers in both modes and every variant, before wall goes.
- **Then wall goes:** tag `wall-last`, remove `apps/wall`, its recipe and `wall_program()`, and the renderer fallback with it, so callia is the only wallpaper program. The socket wall's CLI used can go too, once nothing sends to it. dwl starts wall's renderer and has `DWL_WALL`; both go with dwl (restructure step 7), or dwl starts callia for the wallpaper like livia does.
- **Done when:** a wallpaper change in the picker changes the shell's, deal's and livia's colours with no `wall` on the machine, and callia's binary has grown by no more than the palette code (a few tens of KB).

### 1.7.5: Closer to ii-p3drovfx (asked 2026-12-09)

Taken ahead of 1.7.4. A comparison with ii-p3drovfx as of its commit `3cf4bfe` (2026-12-09), against its `docs/design/material3-expressive.md` and `settings-expressive.md`: what callia already has that lacks the reference's polish, the widgets the library doesn't have, and the surfaces it doesn't draw. Still a reference, not a source. In this order:

1. **The sweep**, mechanical and cheap:
   - No outlines on surfaces: the 1 px edge goes from the panels and sheets (dashboard, mixer, history, launcher, Wi-Fi, Bluetooth, clipboard, the island, Settings' menus, the frost's edge); depth comes from the surface ladder and the shadow. Outlined buttons, fields, the checkbox and the radio keep M3's outline (they're controls, not surfaces); the dashed unselected chip stays.
   - Selection as a ring standing off: a chosen card or swatch fills with the secondary container (where it has a fill) and gets a primary ring 2.5 px wide, 2 px out from it, instead of a border on the thing itself (the wallpaper picker's styles, Settings' swatches, the editor's chosen widget).
   - Hover scale 1.02 and press 0.95 only: the 1.03 to 1.1 hovers in the picker, the mixer, the desktop menu and the editor come down.
   - Done (2026-12-09): the outlines are gone from the dashboard, mixer, history, launcher, Wi-Fi, Bluetooth, clipboard, the island and its player pill, the frost's edge, Settings' two menus, the editor's grid and the picker's scheme dots; a critical notification says so in its fill (half the error container) instead of a red edge. `ring` and `ring_color` on any widget (render.c's `draw_selection`, animated like `border`): 2 px outside the edge and `ring` wide, following the corners and the shape, primary by default. The picker's styles, its colour dots, Settings' swatches, the desktop menu's wallpapers and the editor's chosen widget and presets use it. Every hover is 1.02 and every press 0.95 (`style.squeeze`'s give too). `callia check` gives the same four warnings as before. On a scalloped shape the ring is the shape scaled, not offset, so its gap narrows in the valleys; only the colour dots have one.
   - Left: the hand check on the laptop (the panels without their edge over a light wallpaper, the rings in each picker style at 1080p).
2. **Settings, rebuilt as pages rather than lists**, after the reference's settings pattern: a hero (the subject of the page, big), a main pane whose header states the current value and names the option under the pointer, feature tiles (on fills primary container and morphs the icon's shape; a summary that says the live state), then the grouped rows for what's left.
   - Wallpaper: the wallpaper itself as the hero, the picker's style and the transition beside it.
   - Appearance: mode as a connected group beside the title, the scheme's variants as a grid that tries itself on while hovered, glass and reduced motion as tiles.
   - Login screen: the theme live as the hero, drawn by the real greeter component.
   - Search across pages; the sidebar folding to a rail, and a narrow layout; editors as side sheets that push the page. Page changes: the old page fades out, the new one fades in rising 24 px.
   - Done (2026-12-09): Wallpaper. The hero is the wallpaper (radius 32, height from the width, 220 to 460), its fit as a chip and the scheme's colours as a strip on top, its name and Choose (primary) as pills along the bottom, a scrim while hovered and a click anywhere opening the picker; the next three in the folder beside it from 620 px of page, under it below. "Changing it" is a pane (`ui.pane`: a Material shape for the family, the title in the rounded face, a subtitle saying the value or naming the option under the pointer): the family as filter chips with counts, its transitions as a grid balanced by `ui.columns` (fewer columns rather than a lone one at the end), chosen with the secondary container and the ring, the preview beside it from 640 px; the length under it. The picker's style as four cards. The rest are rows; a text field narrows on a narrow page. Checked by snapshot at 680, 880 and 1100 (an app's `screen` is now its window: `surface_fills` takes toplevels; `--snapshot` draws `apps/` files as apps, `-d` their directory).
   - Done (2026-12-09): Appearance. "Colours" is the pane: Dark, Light and Auto beside the title (under it below 560 px of pane), the subtitle saying the variant and the mode (or what the variant under the pointer does); the five variants as cells with their colours from `callia.scheme(seed, dark, variant)`, and beside them a small window drawn in the scheme of the one under the pointer, else the chosen one. Choosing writes wall.conf's `[colors] variant` and reloads, which makes the palette again. Frosted glass and reduced motion are tiles (`ui.feature`: off a container with the icon in a circle, on the primary container with it morphing to the tile's shape; a summary that says the state, two lines kept), two columns from 612 px; the glass's tint and blur show as rows while it's on, then the surfaces and the fonts. Checked by snapshot at 680 and 1100.
   - Done (2026-12-09): Login screen. The hero is the chosen theme drawn by the greeter from the copies (now at 960×600), 16:10 and centred, capped at 460 high; its status (in use, not applied yet, applying, trying it on), the theme's name, Revert, Try it and Apply in a row under it rather than on it, since the screen's corners hold its own controls. The themes are a pane of cards (their previews, the chosen filled and ringed, a warning where `--check` found something); the one under the pointer is tried on in the hero and described in the subtitle. Apply's failure and `--check`'s findings show on the error container. Checked by snapshot at 680 and 1100, with the themes stubbed in (a snapshot doesn't wait for `exec.run`).
   - Fixed after the first look on the laptop (2026-12-09): `-t callia` drew the checkout's `callia/` folder when Settings was started in the repository (a bare name is now always an installed theme; a folder is a path); a pane's subtitle wrapped after two words (it's given the pane's width now); at full screen the theme cards were 800 px wide (`ui.cells`: a largest cell size for every grid).
   - Done (2026-12-09): search. A field at the top of the sidebar (Ctrl+F; Escape clears it). The index is made as the pages are: every row helper and section heading adds its title, subtitle and id, and each page names its panes, heroes and tiles (`landmarks`). While something's typed the results take the page's place, titles that start with it first; a result (or Enter, for the first) opens its page, `callia.show(id)` (new: any widget scrolled into view once its Scroll is laid out) brings it into view, and the row is selected for 1.6 s. Rows a page makes only while showing (inline `ui.row`s) aren't indexed unless a landmark names them. Left: the hand check of the scroll and the light on the laptop.
   - Done (2026-12-09): the sidebar folds to a navigation rail below 1100 px of window, or by its button (kept); the search field moved into every page's header, narrower as the page is. Editors as side sheets: a slot right of the page whose width animates while the sheet slides in, the page laid out on the width it will have (`page_width` counts the sheet); the font pickers (callia.conf's two and the login themes' font options) are the first in it, Escape closing it. Left: the colour editor and the folder pickers could move there too.
   - Fixed (2026-12-09, from the laptop): a pane's subtitle shrank a frame at a time to one word (`ui.fade_text` animated its width while wrapped: the text wrapped to the narrower width, which narrowed the width); the Windows page still wrote `dwl.conf`, which livia doesn't read: it writes `livia.conf` now (arranging, title bars, gaps, borders) and the pointer's theme (a side sheet of the installed XCursor themes) and size, which livia applies on save (`[appearance] cursor_theme`, `cursor_size`). The dock's hide: measured headless, frames steady at 16 ms, but the spring was at its fastest as it left the screen; it goes on a tween slow at both ends now, fading.
3. **Widgets the library lacks:** `ui.snackbar` (inverse surface, an Undo: clearing the history, removing a pin); a loading indicator (M3 Expressive's, a shape morphing as it turns) for the spinner; a shake for a wrong password (polkit); edge fades on a `Scroll` that overflows; marquee text for a long title; a collapsible section; actions revealed on hover (history rows); ornaments (a large clipped scalloped shape at about 8 % behind a hero tile).
   - Done (2026-12-09): the page change. The page's card stays and what's in it changes: the old page fades out where it was while the new one fades in rising 24 px (`exit`, which keeps a left-out widget in its place while it plays). Left: the hand check on the laptop.
   - Done (2026-12-09): edge fades. `Scroll { fade = px }` thins the content out to nothing at the top and bottom where there's more past them, each edge as deep as it's scrolled past it (up to `fade`), so it comes in as the content goes under; one more term in the shaped clip the shader already applies, the scrollbar left solid. `style.edge_fade` (28) on Settings' pages, sidebar, search and sheets, the launcher, clipboard, history, mixer, dashboard lists, Wi-Fi, Bluetooth and the editor's panels. Checked by snapshot.
   - Done (2026-12-09): the collapsible section. `ui.section { collapsible = true, id, open, summary }`: the heading a button the section's width, its chevron turning; folded, the rows fade out while the section closes over them (its body clipped, its height from the content animating), the summary on the heading's right. `ui.fold(id, open)`, and Settings' search opens a folded section before scrolling to a row in it. Wallpaper's More starts folded ("Fit, background, folders"). Checked by snapshot.
   - Done (2026-12-09): actions revealed on hover. `ui.reveal(key)`: `.on_hover` on the row, `.wrap(action, also)` faded out and at 0.8 until the pointer is on the row or `also` holds, in a scope of its own. The history's close on each card, and the clipboard's delete on the row under the pointer as well as the one chosen by keys. Left: the hand check on the laptop.
   - Done (2026-12-09): marquee text. `Text { marquee = true | speed }`: wider than its box, it rests 1.6 s at the start, then moves along with a copy 40 px behind, its ends faded (the shaped clip's fade now on all four sides); `tree_waving` keeps frames coming only while one moves. The player's and the island's titles use it, cut with "…" under reduced motion. Checked by snapshot.
   - Done (2026-12-09): the shake. `ui.shake(props, on)`: entering from 18 px aside on an underdamped spring (stiffness 900, damping 10), so it swings through its place and settles in about half a second; none under reduced motion. polkit's field, which is new with each question, shakes in when the question comes after a wrong password. Left: the hand check with `pkexec true` and a wrong password.
   - Done (2026-12-09): ornaments. `ui.ornament`: a Material shape 1.15 times the tile's height at 5 to 12 %, its middle on the tile's corner, cut by its edge, morphing and turning only with the tile's state. `ui.feature` (a Box now, clipped) puts its own shape there: a faint circle while off, the tile's shape in the primary and turned 30° while on. Checked by snapshot.
   - Done (2026-12-09): `ui.snackbar` and `ui.toasts()` (Settings: the wallpaper, a font and the pointer with Undo, the login screen applied); `ui.loading` (made at a file's top: bindings can't make its clock), in the login hero while it's drawn and in its status while Apply runs. The rest of this item is done below.
   - Done (2026-12-09): the snackbar in the shell. `shell/snackbar.lua`, a layer of its own at the foot of the focused screen, input only on the snackbar; `callia.send("snackbar", "show", from, token, text, icon, action)`, its action answering `undo token` to `from`, which keeps its own clock. The history's clear is held back 6 s (the cards hidden, then dismissed by id, so one arriving meanwhile stays) with Undo; the dock's Unpin offers the app back to its place. Both keep what they hold in `callia.keep`, since a new palette runs a file that read the theme again from the start (found headless: the message vanished as the palette settled). Checked headless on livia: the message shown, Undo's answer delivered. Left: the hand check (does it clear a bottom dock?).
4. **The surfaces, again:**
   - The OSD: the main slider stays on its edge and further sliders open inward from it (the microphone, the playing app's volume), with the output device to choose.
   - The dashboard's tiles: small or wide, reordered by dragging, more than one page, chosen from a list.
   - Notification cards dismissed by a swipe.
   - The island's other states: a timer, recording, a device connecting, the camera or microphone in use, the keyboard layout, a progress, a copy.
   - A cheatsheet of the key bindings.
   - Done (2026-12-10): the OSD. The pill keeps its place on the bottom edge; with the pointer on it it stays, its slider drags (volume, brightness), and for the volume it opens upward into the microphone's slider and the playing app's own (each icon a mute), then the outputs, the one in use filled, a click making another the default (up to four, long names in a marquee). The layer takes the pointer only on the pill (`input = "shape"`), its surface tall enough to open into. Checked by snapshot with `audio` stubbed. Left: the hand check.
   - Done (2026-12-10): the dashboard's tiles. Small (the icon alone in a square, a right-click for its sheet) or wide (as before), four cells to a row, three rows to a page with dots and the wheel; edit mode from the pencil under them: a click changes a tile's size, its badge removes it, a drag moves it (taking the place of the tile under the pointer, live), and the kinds not shown are chips to add. Three new kinds: airplane mode, a screenshot of a part of the screen, the clipboard. Kept in `dashboard.conf` beside callia.conf (its own file, so a change doesn't run the dashboard again). Checked by snapshot, edit mode included. Left: the hand check of the drag; in the snapshot one add chip (Sound) drew a dashed outline the others didn't.
   - Done (2026-12-10): swiping a card away. `ui.swipe(key, width, on_dismiss, toward)`: the card follows the pointer toward the screen's edge, fading, and goes past 35 % of its width (its exit carrying it off from there), else springs back; the other way it gives a fifth; the click that ends a swipe is dropped. On the notification cards and the history's. Left: the hand check (it needs a real pointer).
   - Done (2026-12-10): the island's other states, the most pressing shown: a flash for a moment (something copied, from clipboard.lua; a Bluetooth device coming or going; `layout NAME`; a progress done), a progress (`progress ID PERCENT LABEL`, its bar along the foot), recording (`recording start|stop`, how long), a timer (`timer 5m LABEL`, counting down, a right-click stops it, "time's up" until clicked), then what's playing; the camera (`fuser /dev/video*` every 3 s) and the microphone (the new `audio.recorders()`, PulseAudio's source outputs without callia's meters or monitors) as icons at the end of any of them, or alone. Timer and recording kept through a reload. The island now shows whenever any of them is on, whatever `[bar] media` says about the music. Checked by snapshot (progress, timer, recording). Left: the hand checks, and something to send `layout` when livia gets more than one layout.
   - Done (2026-12-10): the cheatsheet. `shell/cheatsheet.lua` on Super + / (livia.conf, the default and the user's), or `callia msg cheatsheet toggle`: livia.conf's [keys] read as it's saved, each binding in words (the desktop's own commands named, livia's actions said) and grouped (apps and the shell, windows, moving around, arranging, workspaces, the hardware keys), the keys as caps, a run of 1 to 9 folded into one line; two columns, a search. Checked by snapshot.
5. **The bar and the dock, after the reference's** (asked 2026-12-09; its `modules/ii/bar`, about 235 files, and `modules/ii/dock`, about 100):
   - **Each module with a card on hover.** The reference's bar widgets open a `StyledPopup` of cards on hover or a press (the clock: the date, a month and alarms; the battery: time left, health and power profile; the weather: the hour by hour; the media: the player; resources: the graphs). callia's modules only open the dashboard's pages on a click. A hover card for the clock, battery, network, volume and media, in the bar's own surface, opening after a short dwell and closing as the pointer leaves for anything but the card.
   - **A style for each module.** The reference picks a look per widget (default, expressive and others: the workspaces as dots, pills, numbers or the expressive ones, where the active one is a pill 1.5 dots long and every dot slides), and a colour theme for the whole bar (content, primary, secondary, surface). callia has one look per module; Settings' bar list gets a style per module where there's more than one worth having (workspaces, clock, battery), and `[bar] theme`.
   - **Latch welded to a frame.** The reference's hug style can join a thin frame round the screen (its "wrapped frame"), the bar and frame one surface with one shadow and concave corners where they meet; callia's latch has the concave corners but no frame. A frame option for latch, after 1.8 if livia has to leave the frame's room.
   - **More modules:** the system tray, keyboard layout, a timer and a recording indicator (the island's states, in the bar when there's no island), resources, network speed, weather, the active window's title, and power.
   - Done (2026-12-10): the hover cards. `Popup { hover = true }`: no grab and no keyboard, as a tooltip, but the pointer works on it. The clock (the time to the second, the date, the month), the battery (its level as a bar, time to full or empty, plugged in), the network (the connection, its signal, Networks), the volume (output and microphone sliders, the mixer) and what's playing (the player) open one beside the bar after the pointer rests 0.35 s, moving from chip to chip at once, closing 0.3 s after the pointer leaves chip and card; on whichever side of the bar faces the screen. `[bar] hover_cards = false` turns them off. Checked headless on livia (the clock's and the battery's).
   - Done (2026-12-10): a look per module and the bar's theme. `[bar] workspaces_style` (expressive, dots: the reference's, the one in view a pill 1.5 dots long; numbers; pills), `clock_style` (plain, pill, accent: the hours in the accent), `battery_style` (icon, a capsule filling with the level and its number, a ring with a bolt while charging); `[bar] theme` (surface, primary, secondary, tertiary: the container fills the bar over glass too, its capsules a tone of it, the latch's fillets and the corners in it). All in Settings' Bar page, with Cards on hover. Checked headless on livia, two themes and every style.
   - Done (2026-12-10): six more modules: title (the focused window's, moving along when long, its own pill and gone with no window), keyboard (livia.conf's layout), resources (processor and memory as rings with their percentages, from /proc every 2 s), netspeed (down and up, from /proc/net/dev), weather (wttr.in every half hour, `[bar] weather_place`) and power (a menu: lock, log out, suspend, restart, shut down; the drastic ones ask for a second click). They sample only while they're on the bar. Checked headless on livia. Left: the tray (a StatusNotifierItem host in C), and timer and recording as bar modules (the island shows both).
   - **The dock: magnification.** The icons under the pointer grow as a lens and the rest make room, with the dock's surface following; callia's dock has none.
   - Done (2026-12-10): `[dock] magnify` (1 to 2, 1.5 by default; Settings' Dock section: Off, Small, Medium, Large). The icon under the pointer grows and rises off the edge, its neighbours less (a cosine over 2.6 buttons), their buttons widening so the rest make room; measured from where the buttons sit at rest along the layer's fixed edge row, so the growing never moves what it's measured from. The layer has room above the dock for it; the exclusive zone is unchanged. Off with titles and under reduced motion. New in callia: `on_motion(x, y)`, the pointer on a widget in px. Checked headless on livia with probe's virtual pointer, bottom and right edges.
   - **The dock: window previews.** Hovering a running app opens its windows as live captures after a dwell of about 70 ms (none while sweeping across the dock); a click on one focuses it. Needs livia's screencopy of a toplevel (`ext-image-copy-capture` with a foreign-toplevel source).
   - Done (2026-12-10): livia already captures toplevels (0.10, the switcher's thumbnails), so: resting 70 ms on a running app opens a card of its windows beside the dock, each a live thumbnail (captured again every 0.5 s while shown) with its title and a close button; the focused one on the secondary container. Moving to another app's button switches at once; sweeping across the dock opens nothing; it closes 0.25 s after the pointer leaves the button and the card. A click focuses the window (restoring a minimized one), a middle click closes it. It takes the tooltip's place on running apps. `[dock] previews`, a switch in Settings. Checked headless on livia with probe windows and its virtual pointer.
   - **The dock: launch and attention.** A bounce (or another kind, chosen in Settings) when an app starts or wants attention, instead of only the red dot.
   - Done (2026-12-10): `[dock] bounce` hop (the default), wiggle or off, in Settings' Dock section. Launched from the dock (a click on a pinned app, middle click, New window), the icon hops until a new window of it opens or 6 s pass; a window turning urgent makes it hop three times, over its red container. Off under reduced motion. Checked headless on livia (a launch forced in a copy; frames 0.1 s apart show it up and down). Left: the urgent hop by hand.
   - **The dock: stacks and widgets.** A pinned folder opens as a stack of its recent files; widgets in the dock (the player, the weather, a live preview), several in one slot paged with the wheel; edit mode for the dock as for the desktop, with undo.
   - Done (2026-12-10): stacks and widgets. A path among `[dock] pinned` (`~/Downloads`; `callia msg dock pin ~/Downloads`) is a folder button; a click opens its twelve newest files as a grid beside the dock, images as themselves, the rest by kind; a click opens one with xdg-open, Open folder opens the folder; its menu opens or unpins it (with the snackbar's Undo). `[dock] widgets`: slots at the dock's end after a divider, several joined by + paged with the wheel and dots showing which: player (compact, the cover plays and pauses; on a side the cover alone) and clock. Checked headless on livia: the stack of a test folder, the wheel paging a slot. Left: the weather and a live window preview as widgets, and arranging the widgets in the dock's edit mode.
   - **The dock: full width.** A style flush with the screen's edge with concave corners into it, like latch for the bar.
   - Done (2026-12-10): `shape = full` is now flush and solid with fillets at both ends curving into the screen's sides, as the latched bar's (`[dock] fillet`, 14 px); they slide with it when it hides, and windows keep clear of them. Checked headless on livia, bottom and left.
- Already elsewhere: the session screen is `power.lua` (after 1.5), the lock screen is project 10, the overview is 1.8.
- **Done when:** no surface in `shell/` draws an outline, every selection is a ring standing off, no hover passes 1.02; each Settings page leads with a hero or a main pane; and the widgets above are in `ui` with `callia check` clean on every shipped component.

### 1.8: Glass, blur and the overview, with livia

- Blur behind callia's surfaces in livia (dual Kawase, chosen by the layer's namespace or a protocol of livia's own), so the glass of 0.8's shared style can go on the cards, panels and launcher over windows. The bar's frost keeps working where livia doesn't blur.
- The overview (Super + Tab) is livia's, drawn by the compositor ([compositor-roadmap.md](compositor-roadmap.md)); callia's part is the bar above it and the workspace names.
- Done (2026-12-10): the blur. livia's `[effects] blur` (namespace prefixes, `callia` for all; empty by default): for each top or overlay layer surface it names, livia draws what's below the top layer again at half size into a buffer of its own (walking the scene's buffers with `wlr_render_pass`, so the scene's damage isn't touched and a still screen stays still), blurs it with dual Kawase in GLES (three passes down to a sixteenth and back), and cuts it to where the surface is at least half opaque (its card, not its shadow) into a scene buffer just under it. Only redone on a frame with something new; only with the GLES2 renderer. The buffers are ARGB8888 in a layout both drawn into and sampled (the renderer's render formats, which wlroots 0.20 exports without a header, crossed with its texture formats). callia's `[style] compositor_blur`: the bar's and dock's frost becomes a 62% tint over the real blur, and the launcher, dashboard, clipboard and cheatsheet turn 74% glass (`style.panel`). Checked headless on livia: a card and the launcher over stripes, blurred and cut to their corners. Left: the frame rate on the Intel GPU over a moving browser (by hand: `[effects] blur = callia` in livia.conf, `compositor_blur = true` in callia.conf); popups (menus, hover cards) aren't blurred yet; `ext-background-effect-v1` (in wayland-protocols' staging) as the way for any client to ask, in place of namespaces.
- Done (2026-12-10): the overview, `overview` on Super + Tab in livia's default keys. Every window in view on the output under the pointer zooms (0.28 s, ease out) from where it is into a grid that leaves them largest (never larger than they are; the last row centred) over the desktop dimmed to 96%, under callia's bar; each drawn again into a buffer of livia's own whenever something on the output changes, so they stay live. Clicking one, or the arrows or Tab and Return, zooms back and brings it forward; Escape, a click elsewhere or Super + Tab again leaves; keys don't reach the apps while it's open. Checked headless on livia: three probe windows, the grid, a click focusing the one clicked. Left: workspaces in it (niri's rows, dragging a window to another), callia's workspace names over it, closing a window from it, and the frame rate by hand. (Your livia.conf gets `mod+tab = overview` once the new livia is installed: an older one doesn't know the action.)
- **Done when:** a panel over a browser shows the browser blurred behind it at the output's full frame rate on the Intel GPU.

**Left out on purpose:** ii-p3drovfx's AI chat, mail client, phone mirroring and video editor. Its own README calls it unstable; scope like that is why.

## After 1.5: new components

In this order, after 1.2 to 1.5 (decided 2026-12-07), each one built on 1.5's widget library.

- clip (its own roadmap): the daemon in C, then `clipboard` and `clipboard.lua` on Super+V as its 0.3. **Done 2026-12-07** (clip 0.1 to 0.3; 0.4's config and pause to come).
- `power.lua`: lock, logout, suspend, reboot, shut down.
- A window switcher on Alt+Tab in the picker's accordion style: each window a strip with its preview (from screencopy) or icon, the selected one open. Needs foreign toplevels (the new compositor, or dwl with that protocol).
- cal, the calendar, as a callia app on 0.9's toolkit and 1.5's widgets (month, week and day views), and its widget in the bar's clock; todo after it. Both on one store of iCalendar files, a `calendar` service in callia, and 0.10's title bar; the plan is [todo-cal-roadmap.md](todo-cal-roadmap.md).
- note, the note-taking app, as a callia app on its own markup language: [note-roadmap.md](note-roadmap.md).

## 2.0 (decided 2026-12-04, after 1.0): callia as the toolkit for the apps

Decided 2026-12-04; scheduled after 1.0, details to settle then. Since 2026-12-05 the runtime itself (the `Window` root, partial rebuilds, menus, virtualised lists, shared widgets) comes in 0.9 with the settings window; 2.0 is porting the existing C apps onto it. desk is the shared library for functions; callia would become the shared program for UI. Every app's windows, buttons, lists and dialogs would be written in Lua, the same way the bar is, and the C that's left would do only the work Lua shouldn't: decoding, rendering documents, file operations and protocols. This replaces the decision above that real applications stay in C: from 2.0 on, only deal, lead, lock, wall's renderer, shot's capture, clip's daemon and the compositor do. It's possible because the hard parts already exist for the shell: the GPU renderer, layout, text, animation, pointer input, reloading on save and errors that keep the last good version. QML apps and web apps work the same way, with a declarative UI in a script language over a native engine.

**Shape:**

```text
desk      C functions: files, config, palette, spawn, clipboard, images, text editing
callia     the runtime: renderer, layout, input, animation, Lua, and desk exposed to Lua
apps      Lua: files.lua, view.lua, page.lua, ... (+ their own C, if any, as modules)
```

- **One process per app** (`callia app files`, or a `files` launcher that runs it), separate from the shell. A crash or a hang in an app doesn't take the bar down, each app is its own client with its own `app_id` to the compositor, and its memory goes when it closes. It's the same binary and runtime as the shell.
- **Apps are plain xdg-shell clients:** they work on dwl, on our compositor and anywhere else.
- **Heavy work stays in C, behind Lua modules,** and runs on worker threads that hand results back to Lua through callbacks, so a UI never blocks. Examples are page's MuPDF rendering, view's image decoding, files' copying with progress and thumbnails, and directory scans. A `Canvas` or `Texture` widget shows what C drew, such as a rendered PDF page or a zoomed image.
- **Saving an app's Lua reloads the running window,** as it does for components now.

**What callia needs beyond the shell** (most of this is new work; some of it 0.4 and 0.8 start):

- A `Window` root beside `Layer`: xdg_toplevel, title, `app_id`, resizing, several windows per app, and dialogs.
- Popups and menus (xdg_popup), keyboard focus, shortcuts, and text fields: one line first, then multi-line, with selection, the clipboard and input methods.
- **Partial rebuilds.** Today a change rebuilds the component's whole tree, which is fine for a bar but not for a file manager. Sub-components with their own state would rebuild only their subtree. This is the biggest change to the runtime, and the one to design first.
- Scrolling containers and virtualised lists, so only the visible rows of a 10,000-file directory are built.
- Damage tracking and a glyph atlas: optional in 0.8, required here.
- Drag and drop, the file chooser portal (files serves it now), and opening with another app.
- Lua bindings for desk: `fs` (list, stat, watch, trash, copy), MIME and open-with, `config`, `clipboard`, `image`, `spawn`.

**Which apps, in order** (each one keeps its C version until the Lua one reaches parity, then the C UI is removed):

1. **vol's mixer, blue and net as windows:** they're already panels in 0.5, so they only need the `Window` root.
2. **view:** a small app that tests textures, async decoding and zoom gestures.
3. **files:** the biggest win and the biggest test (11k lines of C, most of it UI), covering lists, text fields, drag and drop and the portal. The plan is [files-callia-roadmap.md](files-callia-roadmap.md).
4. **page and mark:** the Lua UI around their C renderers.

**What stays C:** deal and lead (a terminal's grid renderer is the app; their config could move to Lua), lock (security), wall's renderer, shot's capture, clip's daemon and the compositor.

**Costs to measure before committing:**

- Time to the first window: target under 100 ms, including EGL and Lua start-up.
- Memory per app: a Lua VM and a GL context for each.
- Scrolling a large directory at the output's refresh rate.

If these miss the target, the fallback is one process hosting several apps, which gives up the crash isolation.

**Open questions:**

- Where apps live (`~/.local/share/callia/apps/<name>/`?) and how their C modules are built and loaded.
- Settled (2026-12-05): apps and the shell share Lua widget libraries through `require` and `lib/` (the `ui` module).
- Accessibility (AT-SPI): there is none today, in callia or in the C apps.

## Later, not scheduled

- The floating-mode taskbar layout of `bar.lua`, with the new compositor (Phase 7).
- Blur behind callia's surfaces comes from the compositor, not from callia: planned with livia in 1.8 above.
- A system tray (`StatusNotifierItem`), if an app that needs one shows up.
- From 0.9 (left 2026-12-06): submenus (a Popup from a Popup), when a menu needs one; a shadow outside a popup's own size, which means growing its surface around the menu without moving it; Tab past the built rows of a Scroll of items (today it goes through the rows built and wraps).

## Open questions

- Settled (2026-12-08): the windows' places for the dock (1.7.1). A request in `livia-mode-v1` version 5, `get_cover(surface)`: livia says whether any shown window overlaps the client's own layer surface, and nothing about where windows are; the dock hides itself.

- Settled (2026-12-05): components share code with `require`, from `lib/` and then the modules callia ships; saving a file in `lib/` runs everything again.
- How much of bar.conf-style configuration survives, or whether editing the Lua is the configuration.
- Settled (2026-12-06): lock's appearance is drawn by callia from the current login theme, with the locking itself (`ext-session-lock`, PAM) in a separate small C program; see [login-roadmap.md](login-roadmap.md).
