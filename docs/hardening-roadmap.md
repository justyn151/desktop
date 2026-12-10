# Hardening roadmap

Bugs, odd buttons, style that drifts between surfaces, settings that only exist in a config file, animation glitches and slow paths, across livia, callia and the apps. Started 2026-12-10, after cal 0.6 and todo 0.5, from a quick pass over the tree; each step starts with a full sweep of its area, so the lists below are a starting point, not the whole of it.

No new programs here. Something found that needs a real feature (more than an afternoon) goes to its own roadmap and gets a line here pointing at it.

## How it's worked

- **One area at a time, in the order below.** Each step: sweep (open every surface of the area, every button, every setting, both light and dark, reduced motion on and off, at 1× and fractional scale), write what's found into the step's list, fix, tick.
- **A finding is one line:** where (`file:line` or the surface and button), what's wrong, what's right. Ticked with the commit that fixed it.
- **Bugs get a test where desk, livia or callia have one** (`livia/test`, `desk/test`, the headless callia runs); visual things get a screenshot before and after (`make -C apps/shot`).
- **Sizes stay in budget:** livia under 5 MB (it's 0.98 MB today), callia 2.2 MB.
- Papercuts noticed while using the desktop go in the **Inbox** at the bottom, dated, and get sorted into a step later.

## 1. Settings: everything in a config file has a place in Settings

Settings (`callia/apps/settings.lua`) covers appearance, animations, bar, workspaces, dock, clock, notifications, wallpaper, gaps, apps and session. livia.conf has sections Settings doesn't touch at all:

- [x] **Input** (`[input]`): keyboard layout, variant and options; repeat rate and delay; pointer speed and acceleration; touchpad tap to click, tap and drag, drag lock, natural scrolling, disable while typing, click method, scroll method, middle button emulation, left handed; cursor theme and size. Settings › Input (30be2c6).
- [x] **Displays** (`[monitor]`, commented out today): resolution and refresh rate, scale, position, rotation, which is primary; a live preview with "keep these settings?" and a revert after 15 s. Settings › Displays (30be2c6), from wlr-output-management; livia has no "primary" output, so there is none to choose.
- [x] **Keys** (`[keys]`): the bindings listed and editable, with a clash warning; the cheatsheet (`shell/cheatsheet.lua`) reads the same list so they can't disagree. Settings › Keys, `lib/keys.lua` shared (2dd6c8c).
- [x] **Window rules** (`[rule]`): app id / title → floating, always on top, workspace, size; "Add a rule for this window" from a window's menu. Settings › Window rules, "Rule for this app…" in the dock's menu (f3f1c15).
- [x] **Windows** (`[mode]`, `title_bar_height`, `border_width`): default layout, title bars, border width, where not already under Appearance. Already on the Windows page; the pointer settings there moved to Input (30be2c6).
- [x] **Missing outright, in neither place:** idle (dim, lock, screen off, suspend after), night light / colour temperature, date and time (timezone, 24-hour, first day of week; cal and the bar's clock read the same), default apps (browser, terminal, files, image viewer), sound devices (output/input default, per-app; mixer has the controls, Settings has no page). Sound (4a65561), Date and time with `[clock]` read by the bar, cal, the calendar panel, the dashboard and notifications (a1d6ec7), Default apps (8db80f8), Idle in livia's `[idle]` (9dec8a8; locking runs `lock_command`, as lock isn't written). Night light: [nightlight-roadmap.md](nightlight-roadmap.md).
- [x] **Dock gets its own page.** Its settings sit in a section of the bar's page today (`callia/apps/settings.lua:822`); it gets a page in the sidebar like the bar's, with a live preview. (b688ded)
- [x] **Hover cards are hard to find** (2026-12-10): the switch exists (`hover_cards`, `settings.lua:901`) but is buried under the bar's Colours section; it moves to a "Behaviour" section on the bar's page, and becomes per module (clock, battery, network, volume, media) instead of one switch for all. (b688ded)
- [x] **What a click on each bar module opens is the user's choice** (2026-12-10): today Wi-Fi, Bluetooth and volume open the dashboard. Per module in Settings, a choice of: its own panel (Wi-Fi menu, Bluetooth menu, mixer), the dashboard, or nothing; plus what right-click and scroll do. Read from `[bar]` in callia.conf, applied live. (b688ded)
- [x] **Arranging the bar** (2026-12-10, `shell/barsheet.lua`, `shell/editor.lua`):
  - [x] Removing a module is only "drag it off the bar", said in small print. Each module on the bar shows a remove (×) badge while arranging, and the sheet lists what's on the bar (left, centre, right) with a remove button and drag handles, not only what can be added.
  - [x] The sheet overlaps the bar: it starts at the top of the screen and covers the right end of the bar, so the modules there can't be dragged or clicked. It sits below the bar (or beside it, for a side bar) and the bar stays fully reachable.
  - [x] Two Done buttons (one on the bar, one in the sheet). One, in the sheet; the bar shows only the modules being arranged.
  - [x] "Add" shows modules already on the bar the same as ones that aren't; ones already placed are marked or left out.
  - [x] Keyboard: arrows move the selected module, Delete removes it, Escape is Done. (all five: 4f54f70)
- [x] **Glass is one switch for some surfaces only:** `[style] glass` makes the bar, dock, launcher and editor glass; the panels, cards and OSD stay solid at `opacity` unless compositor blur is on. Settings › Appearance › Glass gets one switch for glass on everything (with compositor blur where livia runs, the wallpaper blur elsewhere) and, under it, per surface: bar, dock, panels, notifications, launcher, OSD. (07c09ab)
- [x] **Compositor blur has no switch in Settings:** `[style] compositor_blur` (callia.conf) and `[effects] blur` (livia.conf) must both be set by hand for real glass over windows; one switch under Appearance › Glass sets both. (07c09ab)
- [x] Every setting is applied live, without a restart; a setting that does need one says so next to it. Swept: callia.conf reruns the shell and the apps that read it (cal too); livia re-applies livia.conf; the time zone needed `tzset` each minute (a1d6ec7). Not live, and said: `[mode] default` ("How livia starts"), the login screen (its next start).
- [x] Search in Settings finds every setting by its title and by the config key. (07643cc)

## 2. Style: one look across the shell and the apps

The shell draws with `style.*` tokens (`style.round`, `style.morph`, the colour roles); the apps drift from them.

- [x] **cal and todo use fixed corner radii** (`radius = 6`, `8`, `13`… in `callia/apps/cal.lua` 17 places, `callia/apps/todo.lua` 10) where the shell uses `style.round(...)`, so the Corners setting doesn't reach them. Same for `shell/calendar.lua`, `shell/todo.lua`, `shell/clipboard.lua`, `shell/editor.lua`, the few in `dashboard.lua`, `island.lua`, `bar.lua`, `dock.lua`. Cards, rows, chips and buttons take `style.round`; dots, swatches and markers stay as ui's do (9b0913b).
- [x] **Fixed text sizes** (`size = 11`, `12` in cal and todo) next to the type scale the shell uses; one scale for all. Swept: the shell's own scale is 11/12/13/14/15/16/22+ (ui's row titles 15, subtitles 13); cal's 10 and the editor's 17 were off it (9b0913b).
- [x] Raw colours: `shell/wallpapers.lua` and `apps/settings.lua` have one each; they become roles. settings.lua's is a setting's default value (`-- check: data`); wallpapers' black is the scrim; style's shadows the theme's shadow role (9b0913b).
- [x] Every button of one kind looks and behaves the same everywhere: icon buttons (size, hover, pressed scale), text buttons, toggles, chips, sliders, list rows. Sweep each surface against the dashboard's, which follow the M3 Expressive reference (ii-p3drovfx). Swept for controls made by hand: the calendar's arrows, history's dismiss and clear, Wi-Fi's show-password and rescan are `ui.icon_button` now (b26abb2); the rest were rows, chips and tiles of their own kind.
- [x] **Panels open next to what opened them** (2026-12-10): the clock is on the left of the bar but the calendar opens in the middle of the screen (`shell/calendar.lua:254` fills and centres, `origin_x = 0.5`). Every bar panel (calendar, mixer, Wi-Fi, Bluetooth, history, dashboard) is placed under the module that opened it, kept on screen, and grows out of it; the same on a side bar and on the dock. `barlayout.panel`'s `place.follow`, the calendar too (01453f3).
- [x] Every popup and sheet has the same padding, corner, shadow, blur and the same open/close; the same for empty states ("Nothing here") and error lines. Cards at 28 (the dashboard, launcher and cheatsheet were 32), one compact empty state for panels (754b38c).
- [x] The apps outside callia (deal, files, view, page, mark, lead, clip, shot, wall) take the shell's colours, fonts and corners from the one theme file, light and dark. Its own roadmap: [apps-look-roadmap.md](apps-look-roadmap.md).
- [x] Words: one name for each thing across the shell, Settings, notifications and the READMEs (e.g. "panel"/"sheet"/"popup"; "Do not disturb" everywhere). Swept: "Do not disturb" is the same everywhere; Settings called the bell's panel "the history" where the panel says Notifications (8e9287c).

## 3. Buttons that shouldn't be there, and ones that are missing

- [x] Sweep every surface for controls that do nothing, do the same as another next to them, or show when they can't act (a "Clear" on an empty list, media controls with nothing playing, Bluetooth actions with the adapter off, Wi-Fi scan while it's off). Hidden or disabled, with why on hover. Swept: Clear shows only with something to clear (clipboard, history, todo's done); media controls follow can_next/can_previous/can_seek; Bluetooth off shows Turn on in place of its list; Wi-Fi's rescan only while it's on. Nothing to change.
- [x] Sweep for the reverse: a thing shown with no way to act on it (a notification without its actions, a window in the switcher with no close, a task in cal that can't be opened in todo). Notification actions are on the cards and in the history; the switcher's × had no key (Delete or q now); "Open in Tasks" opened Tasks at whatever list, now at the task (dbad6d6).
- [x] Every action that destroys something (delete, clear history, forget network, remove collection) asks, or can be undone from the snackbar. Forget (Wi-Fi, Bluetooth), the clipboard's Clear all and the login picture's Remove asked nothing; they ask once now, as todo's Clear (3ac9191). The rest ask or have Undo.
- [x] Every control reachable by keyboard: Tab order, Enter/Space, Escape closes, focus ring drawn the same everywhere. Swept: every panel that takes keys closes on Escape; Tab, Enter/Space and the focus ring are callia's, for anything clickable.
- [x] Right-click menus: same items in the same order for the same kind of thing (a window in the dock, the switcher and the overview). Only the dock has a window menu; the switcher has its × and keys, and livia's overview none. Nothing to line up.

## 4. Animation

- [ ] **Spinners step instead of turn:** `shell/bluetooth.lua:90` (once a second) and `shell/polkit.lua:16` (every 0.6 s) move a `turns` count on a timer, so the badge jumps. They become one continuous animation run by the host while visible.
- [ ] Interrupted animations: open then close a panel before it finishes, drag while it's moving, switch workspace twice fast. Nothing jumps to its end or snaps back.
- [ ] Reduced motion: every surface honours it (fade, no bounce, no morph), including cal, todo, Settings and the dock's bounce.
- [ ] Each of the five per-kind switches in Settings › Animations actually turns its kind off everywhere it's used.
- [ ] Speed and springiness reach livia's own animations (workspace slide, overview, window open/close), not only callia's.
- [ ] No frame drawn at the wrong size: resizes, scale changes, a monitor plugged in mid-animation, a panel reopened on another output.

## 5. Performance

- [ ] **Timers that run while nothing is shown:** `shell/dock.lua:178` ticks every 0.26 s for the whole session whenever bounce is on; `bluetooth.lua`, `polkit.lua`, `island.lua`, `switcher.lua` check every 0.5–1 s and return. Timers start when they're needed and stop when they aren't, so an idle desktop has no wakeups (`powertop` / `perf trace` to check).
- [ ] `shell/dock.lua:355` and `shell/switcher.lua:105` capture window thumbnails every 0.5 s while shown: capture only on damage, and only the windows on screen.
- [ ] `bar.lua`'s CPU/memory rings read `/proc` every 2 s even when that module isn't on the bar.
- [ ] Bindings: find functions that re-run on every frame or on unrelated changes (log re-runs per binding in a debug build; anything over a few per second while idle is a bug).
- [ ] Startup: callia and livia to first frame, timed and kept under a number written here.
- [ ] Memory over a day: callia, livia and deal's RSS after 8 hours of normal use against after start; leaks found with ASan builds (`make check` with sanitizers) and the headless runs.
- [ ] Big inputs: a folder of 10,000 files in files, 5,000 clipboard entries, 2,000 notifications in history, a year of events in cal, long lines in deal and lead. Nothing freezes the shell's loop; slow work goes to the worker threads.
- [ ] Frame times: the overview, the dashboard opening and the wallpaper browser scrolling stay under the refresh interval on the Intel GPU at 1× and at fractional scale.

## 6. Bugs and robustness

- [x] Hotplug: monitors unplugged and replugged (panels move, nothing is left on a dead output), Bluetooth adapter off/on, Wi-Fi card rfkilled, headphones in/out, PipeWire restarted, NetworkManager restarted. Each service reconnects without restarting callia. Checked headless: an output taken out of the layout and back (the shell stays whole on the other, comes back on it). NetworkManager, BlueZ and PipeWire coming back are handled (owner changes, a context retry); found and fixed: a read that timed out while callia was busy left the bar saying offline or no adapter until the next change (140db16). Not done by hand: unplugging a real monitor, rfkill, restarting the real services.
- [x] A Lua component that errors shows the error and leaves the others running; fixing and saving it brings it back. Checked headless: the error card shows, the rest keeps running, saving the fix brings it back.
- [x] callia restarted under a running livia (and livia's IPC gone and back) restores every panel's state that should survive. Do not disturb comes back; the history lives as long as callia does (README, by design). Found and fixed: a callia started right after another was stopped was turned away for seconds while the old one shut down (dde2391).
- [x] Config files: a broken livia.conf or settings file is reported with the line and the rest still loads; nothing is lost when Settings writes it (comments and order kept). livia's check suite covers a bad line reported and the rest kept; callia.conf reports bad lines with their numbers; conf.set_blocks keeps comments and order (Settings' tests). Found and fixed: saving livia.conf turned screens off for [idle] back on (84fbf2b).
- [ ] Lock screen: suspend/resume, a monitor added while locked, wrong passwords, fingerprint-less machines; nothing on screen before it's drawn. Waits for lock itself (login roadmap, project 10): there's no locker yet; livia's lock is covered by its check suite.
- [ ] Xwayland and games (`livia/games.c`, `xwayland.c`): fullscreen, focus stealing, cursor confinement, scaling. By hand, in a real session.
- [ ] Fuzz the parsers that read outside files: desk's ical (already under `make -C desk soak`), the config parser, `.desktop` files, notification markup (`rich.c`), the greetd JSON (`greetd.c`). desk's ical: `make -C desk soak` (hours: yours to run). The config parser, `.desktop` files, `rich.c` and the greetd JSON have no fuzz harness yet.
- [x] Run the whole tree under ASan/UBSan once (`make check` in each project) and fix what it finds. livia's `make check` (ASan, all passed), desk's and mark's; callia built with ASan/UBSan and run headless through every panel, Settings, cal and todo: one finding, fixed (aa1b90a).
- [x] Upstream dwl carries `TODO`/`FIXME`s around the cursor (`dwl/dwl.c:3080`, `3957`, `5022`); check livia doesn't inherit the same cursor-at-0,0 bug after outputs are all off and back. livia turns outputs off through output power, which keeps them in the layout, so the cursor keeps its place; [idle]'s screens off and on again checked headless.

## 7. Missing small features

Small enough to do here; anything bigger goes to its own roadmap.

- [ ] Every list has search or type-to-find where it's longer than a screen (Settings pages, wallpapers, clipboard, launcher's categories).
- [ ] Every panel remembers its size/page/scroll between openings where that's what you'd expect.
- [ ] Every notification from the desktop itself (low disk, update done, screenshot taken) has an action that opens the thing.
- [ ] `callia` IPC: every toggle in the dashboard is also a `callia …` command, so it can be bound to a key.

## Inbox

Dated, one line each; sorted into a step when that step starts.

| Date | Where | What happened |
|---|---|---|
