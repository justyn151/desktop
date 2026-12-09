# Desktop Plan

Roadmap for the custom Arch Linux + dwl desktop in `~/Projects/desktop`.

Ground rules that apply to every phase:

- One `.c` and one `.h` per app, with as few external libraries as possible.
- Shared code lives in `desk/` (one `.c`/`.h` pair) once Phase 3 starts.
- Each stage gets built and manually tested before the next one starts.
- Build on working code. Don't reset it.

---

## Where things stand (2026-11-30)

**Now:** the daily-driver basics are in. Bluetooth works (`rtkit` installed, headphones paired), and `blue` 0.3 manages it from a TUI and bar. Volume has keys in dwl, a bar module, and `vol` 0.4, and the brightness keys work through logind: the command line plus a mixer window built like files (`vol mixer`, opened from bar's click). Helium is installed as the browser. `files` 0.1 to 0.6 are in, with the file picker live through `xdg-desktop-portal`; files, `mark` and `view` all have their features in and 1.0 checks to go, alongside daily use. `page`, the document viewer (first called `read`, a shell builtin), is at 0.6: PDF, EPUB, DOCX, ODT and markdown (through `mark --html`) as a continuous scroll, zoom, rendering on a worker thread, an outline sidebar, go to page, links, back and forward, search, text selection and copying, passwords, reload on change, dark reading, a config, remembered places and the palette's colors, on libmupdf (installed), and the default for documents and markdown. It floats over the focused window in dwl, and links to other documents open in the same window. `notify` 0.1 to 0.4 are in: the notification server, the volume and brightness popup, a config with live reload, do not disturb, a history panel and bar's `[notify]` module. Details are in [docs/notify-roadmap.md](docs/notify-roadmap.md), [docs/page-roadmap.md](docs/page-roadmap.md), [docs/sound-roadmap.md](docs/sound-roadmap.md), [docs/files-roadmap.md](docs/files-roadmap.md), [docs/view-roadmap.md](docs/view-roadmap.md) and [docs/mark-roadmap.md](docs/mark-roadmap.md).

**Next, in order:**

1. `callia`, the desktop shell, first (decided 2026-12-03; 0.1 to 0.3 done the same day, 0.4 on 2026-12-04, 0.5, 0.6 and 0.7 on 2026-12-05, 0.9 on 2026-12-06 ahead of 0.8): one C process on desk that draws the bar, the launcher, the popups and the panels, with the panels written in Lua and reloaded on save, and animations built in. The existing system is rebuilt in it before anything new starts: bar (0.3), run and the OSD (0.4), vol's mixer and blue's and net's TUIs as panels (0.5), notify's server, cards and history (0.6), wall's renderer and browser (0.7, with animated transitions and a frosted bar, decided 2026-12-04), each replacing the old program once it does everything the old one did. The plan is [docs/callia-roadmap.md](docs/callia-roadmap.md). See its section in Phase 5
   - After callia 0.8 (1.0's week of use dropped, 2026-12-07) comes its expressive look's foundation, 1.2 to 1.5 (decided 2026-12-07): the Material scheme in both modes, variable fonts and Material Symbols, shapes and motion, the widget library. Everything after it (clip's picker, power, cal, todo) is built on that library instead of being redone on it later. 1.6 to 1.8 (the components rebuilt, desktop widgets, blur with livia) and 1.1's video wallpapers come after cal and todo, or alongside them
   - notify 1.0, and the hands-on checks for vol's mixer and blue (below, items 3 and 5), are done against callia's versions rather than the C ones they replace: notify's open checks (the panel's clicks, Escape and wheel, Helium's notifications) become callia 0.6's, and the mixer and Bluetooth checks in [docs/sound-roadmap.md](docs/sound-roadmap.md) become callia 0.5's
2. Then `clip`, the clipboard manager (pulled forward 2026-11-30, now after callia 1.5): the daemon on `ext_data_control_v1` that keeps copies alive (0.1), its history on disk (0.2), and its picker on Super+V as a callia component (0.3, in place of `run --menu`). The plan is [docs/clip-roadmap.md](docs/clip-roadmap.md). After it, the other new components in callia: power, then cal and todo
3. `notify` toward 1.0, through callia: 0.1 to 0.4 are in and installed (cards, the volume and brightness popup, `notify.conf` with live reload, do not disturb, a history panel and bar's `[notify]` module). Its server moves into callia in callia 0.6 and the `notify` command keeps its command mode; 1.0's checks on real senders, fuzzing and a week of use follow. The plan is [docs/notify-roadmap.md](docs/notify-roadmap.md)
4. `page` toward 1.0: its features (0.1 to 0.6) are in. Left: restart dwl (the float rule and brightness keys), the checks on dwl in `page/README.md`, a week as the only PDF and EPUB reader, fuzzing its own input (the places file, the config, the go-to field), README, tag `page-1.0.0`. One known crash is outside page: MuPDF 1.28.6's repair of some cut-off PDFs frees memory twice; reloads avoid it, opening such a file directly doesn't. The plan is [docs/page-roadmap.md](docs/page-roadmap.md)
5. Sound and Bluetooth, hands-on (see [docs/sound-roadmap.md](docs/sound-roadmap.md)); vol and blue are removed (2026-12-09), so these are callia's checks now:
   - The audio keys, scrolling and clicking bar's volume and Bluetooth modules (in `bar.lua`)
   - The open mixer checks, in callia's mixer panel: a browser tab's stream moved to headphones stays there, a headset switched to HFP adds its mic under Input, removing the default output moves its streams
   - A week of use: calls with a headset, HDMI out, suspend with headphones connected
6. The browser's last steps: check Helium is the default for `http`, `https` and `text/html` in `mimeapps.list`, and that its upload and download dialogs come up as files through the portal (the reason for files 0.6)
7. `files` toward 1.0: live checks, a week of daily use, fuzzing the listing and the portal input, final README, tag `files-1.0.0`. After 1.0: dialogs as windows of their own that can be dragged. files is a mouse-first explorer, not a keyboard-first one.
8. Alongside `files`, `mark` toward 1.0: the 0.1 to 0.5 live checks in deal (`mark/README.md`), a week of daily use, fuzzing the parser and the pager's input, final README, tag `mark-1.0.0`
9. Alongside `files`, `view` toward 1.0:
   - 0.5 live checks: `make -C view install`, `make -C dwl install`, restart dwl, then the four checks in `view/README.md` (floating, the launcher, wallpaper recolor; `xdg-open` waits for xdg-utils)
   - 0.4 live checks once there are sample files: a portrait phone photo, a WebP, an animated GIF
   - A week as the default image viewer, with annoyances in `docs/view-papercuts.md`
   - Fuzz `desk_image_load` (PNG, JPEG, GIF, WebP, EXIF) under ASan/UBSan for a few hours, especially the hand-written GIF decoder
   - Final README pass and tag `view-1.0.0`
10. Back to the open items: deal 0.10.4 and 0.11.0 (Phase 1), the week on deal and removing foot (Phase 1.4), shot 0.5 and 1.0 (Phase 4), then Phase 3 (for the apps that stay in C)

**Recently finished:**

| What | Result |
|---|---|
| notify 0.4, bar | `notify.conf` (corner, width, margin, gap, how many show, timeout, body lines, the OSD's place, width and timeout, font, history size), reloaded live. Cards show the time. Do not disturb sends non-critical ones straight to history, kept across restarts. History with `persistence`: expired cards stay open to their sender, so their actions work from the panel, a layer surface down the stack's side (`notify history`) with Do not disturb, Clear and close. `org.desk.Notify` (`Unread`, `Dnd`), and bar's `[notify]` module shows `Notif 3` / `Notif DND` (click: history, middle: DND) |
| notify 0.3, vol 0.5 | The level popup: a notification with the `value` hint is drawn bottom-centre (icon, bar, percent, 1.5 s), replaced in place by its synchronous tag. `notify osd KIND N [--muted]` sends one without waiting; vol sends one after each change (`-q` to skip); dwl's brightness keys run `notify osd brightness N` |
| notify 0.1–0.2 | The notification daemon on sd-bus (`Notify`, `CloseNotification`, `GetCapabilities`, `GetServerInformation`, both signals), started by D-Bus activation. Cards stacked top-right under bar on a layer surface (desk gained `-DDESK_LAYER`), at most five with the rest waiting; expiry paused while the pointer is over them; click to dismiss or invoke the default action, right click dismisses all. Body markup (`<b>`, `<i>`, `<u>`, `<a>`, `<br>`, entities), clickable web links, icons from `image-data`, files and named icons as Nerd Font glyphs, urgency colors, action buttons. `notify send` and `notify close` for scripts |
| dwl brightness keys | XF86MonBrightnessUp/Down change the backlight by 5% (a percent at a time below 10%, never dark) through logind's `SetBrightness` via `busctl`, so no root, udev rule or `brightnessctl`. notify shows the level since 0.3 |
| dwl page rule | page floats centred over the focused window, or over files when opened from it |
| page 0.6 | `page.conf` (zoom, page gap, dark at start or following the wallpaper, colors, outline, places, cache); places remembered per file in `$XDG_STATE_HOME/page/places`; the interface in the palette's colors, live; linked documents open in the same window with Back across files; dwl floats page centred; reloads skip cut-off PDFs, which crash MuPDF's repair |
| page 0.5 | EPUB, DOCX and ODT laid out by MuPDF at a fixed reading width; markdown through `mark --html --anchors` as one joined sheet, with links to other files opening new windows (the same window since 0.6); a desktop entry and `make default` (markdown included); a password field for locked PDFs; reload on change that keeps the place and skips half-written files; dark reading in the palette's colors that keeps hues |
| page 0.4 | Search as you type on the worker thread between renders, with highlights painted over the tiles, a count and `n`/`N`; text selection in reading order by drag, word or line; Ctrl+C and the primary selection through desk's new `DeskClipboard` |
| page 0.3 | An outline sidebar (F9, `o`) that follows the section being read, folds and resizes; go to page by label or number (`g`); links that jump or open with `xdg-open` (web and mail only), with a hand cursor and the target shown; back and forward across jumps (Alt+Left/Right, Backspace, side buttons). Outline and labels read at startup, links sent by the worker |
| page 0.2 | Continuous pages, zoom around the pointer (keys, Ctrl+wheel, touchpad), fit width and fit page, 100%, sideways scrolling and middle drag; rendering in tiles on a worker thread with a 256 MiB cache and cancelling; a fading page counter. `read` was renamed `page`, as `read` is a shell builtin |
| page 0.1 | `page [-p PAGE] FILE` on libmupdf: fit width, scrolling within the page that turns pages at its edges, Page Up/Down, Space, Home/End, the wheel and touchpad, stdin, errors per page in the title |
| vol 0.6 | The mixer window, `vol.desktop` and `[mixer]` removed, callia's mixer replaced them (restructure step 3; tag `vol-last-mixer`). The command line alone, on desk's Layer 0: 131 to 44 KB stripped |
| vol 0.4 | `[mixer] start_view` and `show_monitors`, one mixer window at a time, `vol.desktop`, dwl floats and centers app ID `vol`, bar's `[volume] click` defaults to `vol mixer` |
| vol 0.3 | The mixer, first as a TUI and then rebuilt as a desk window like files (`vol mixer`): Output, Input, Playback and Devices tabs, sliders with live peak meters, mute buttons, the default dot, a stream's output and a card's profile as dropdowns. One libpulse main loop drives Wayland and the sound server |
| vol 0.1 | `vol get/up/down/set/mute` and `--follow` over libpulse, replacing the `wpctl` stopgaps in dwl's keys and bar. 0.2, the popup, moved to `notify` |
| blue 0.1–0.3 | Bluetooth TUI over BlueZ's D-Bus API: known devices, connect, power, searching and pairing as BlueZ's agent; bar's `[bluetooth]` module (`BT`, device and battery) opens it; dwl rule; config |
| Sound Stage 0 | `rtkit` installed, headphones paired from `bluetoothctl`, volume keys in dwl, a `[volume]` module in bar |
| Browser | Helium installed from Chaotic-AUR (the default and portal checks are still to do) |
| Portal setup | `xdg-desktop-portal` installed and live: dwl sets `XDG_CURRENT_DESKTOP=dwl` and hands it and `WAYLAND_DISPLAY` to D-Bus and systemd activation at startup, the session file names `DesktopNames=dwl`, and file dialogs reach files through `~/.config/xdg-desktop-portal/dwl-portals.conf`. dwl floats the dialog (`files-picker`) centered |
| files 0.6 | The file picker: `files --pick` (`--multiple`, `--directory`) and `--save NAME`, a bottom bar with the name, type filter, Cancel and Open/Save, exit 3 on cancel, the last folder per application. `files --portal` serves `org.freedesktop.impl.portal.FileChooser` (OpenFile, SaveFile, SaveFiles) with sd-bus, one dialog process per request. The background is 0.8 opaque by default (`[layout] opacity`) |
| files 0.5 | `files.conf`, a view per folder, tooltips for cut-off names, single-click option, `files.desktop` as the folder handler, Super+E in dwl |
| files 0.4 | Selecting (Ctrl, Shift, rubber band), rename, new folder, trash and restore, delete, undo; copy, cut and paste on a worker thread with progress, conflicts and cancel; the clipboard and drag and drop with other apps; properties. `/` and everything outside home are protected unless root or listed in `[safety] writable`. Apps opened from files float over it in dwl |
| files 0.3 | Opening with double-click through `mimeapps.list`, the right-click menu and Open with, typing a path, bookmarks, the standard keys |
| files 0.2 | An explorer layout: a toolbar (sidebar toggle, back, forward, up, clickable path) and a sidebar of places (home folders, `/`, mounted drives) beside the list; date and time on every entry. The mouse works: click, double-click, wheel, side buttons, dragging the sidebar's edge, kept between runs. Tabs, a search field beside the path, list and icon views, and zoom (Ctrl+wheel) followed in 0.2.3; in 0.2.4 zooming crosses from the list into icons and back, 0.2.5 put a Name, Type, Size, Modified header over the list, and 0.2.6 made it sort and resize, with folder sizes summed on a thread. Outside home is read-only unless root (the rule 0.4's operations follow). It began as Miller columns with previews on worker threads (`14b4e7f`), replaced in 0.2.2. desk gained `desk_canvas_blit` |
| files 0.1 | One directory: keyboard navigation, selection remembered per directory, live refresh, Nerd Font icons, palette colors. desk gained fonts with fallback (`-DDESK_FONT`), the keyboard and an xdg-shell window; view moved onto the last two. Key checks pending |
| shot 0.1–0.3, 0.5 binding | Monitor and region capture to PNG and the clipboard, Super+Shift+S, a notification per capture (open, show in folder, delete). 0.4 (window capture) skipped |
| view 0.1 | One image fitted to the window, sharp at any scale |
| view 0.2 | Zoom (keys and scroll around the pointer), pan, rotate, flip; smooth shrinking, crisp enlarging; key repeat |
| view 0.3 | Browse a directory or a list, preload neighbours, reload a replaced file |
| view 0.4 | GIF (built-in decoder) and WebP, EXIF orientation, checkerboard behind transparency, unsupported formats named. Live checks for portrait photos, WebP and GIF still to do once there are sample files |
| view 0.5 | `view.conf` (background, transparency, fit_enlarge, filter, start, wrap, sort), palette background that follows the wallpaper, no-argument start directory, dwl float rule, `view.desktop` and `make default`, shot's `[save] open` |
| mark 0.1 | CommonMark parser (all 652 spec examples), wrapped output with deal's bold, italic, underline colors and OSC 8 links, shaded code |
| mark 0.2 | GitHub tables (box drawn, columns fitted to the width), strikethrough, task lists, bare-URL autolinks; all 21 GitHub examples |
| mark 0.3 | The pager: scrolling by key and wheel, resize reflow that keeps your place, sideways scrolling of wide tables, status line with the current heading, clean exit on every key and signal. Code blocks got padding and wrap instead of being cut |
| mark 0.4 | Tab through links and follow them (other markdown files open in the pager, anchors jump, the rest go to `xdg-open`), Backspace back, `/` and `?` search with highlights, `]`/`[` heading jumps, an outline on `o` |
| mark 0.5 | `mark.conf`, colors from the wallpaper's palette that follow it live, reload on save as a live preview, `e` to edit in lead at the current line (lead learned `+N`), desktop entry |
| deal 0.13.3 | Box-drawing characters drawn from the cell size instead of the font, so table and frame lines meet exactly |
| Fonts | monospace is Noto Sans Mono, sans-serif Noto Sans, serif Libertinus Serif, with Nerd Font symbols as a fallback (`~/.config/fontconfig/fonts.conf`); bar, wall and run follow `monospace` |
| desk | Image decoding moved from wall (`desk_image_load`), key repeat (`DeskRepeat`), alongside shot's atomic files, shm, INI config and buffer pool |

---

## Phase 1: Finish deal and replace foot

Goal: deal is the only terminal on the system.

### 1.1 Verify 0.10.3 (Clipboard, Selection and Mouse)

The code is already in the repo. What's left is the manual checklist in `deal/README.md`.

- [x] Work through every item in the "Manual verification on dwl" checklist
- [x] Fix whatever fails
- [x] Tick the checklist and tag 0.10.3

### 1.2 0.10.4: Scaling and rendering polish

dwl already supports `wp_fractional_scale_v1` and `wp_viewporter`.

- [ ] Integer scale with `wl_surface.preferred_buffer_scale` and `wl_surface_set_buffer_scale`
- [ ] Fractional scale with `wp_fractional_scale_v1` (scale = N/120) and `wp_viewport_set_destination`
- [ ] Rasterize glyphs at `font_size × scale`
- [ ] Compute the cell size in physical pixels first, then the grid, so there are no seams at 1.25× or 1.5×
- [ ] Re-rasterize when the window moves to an output with a different scale

### 1.3 0.11.0: Wayland feature parity

- [ ] Compose and dead keys with `xkb_compose_*` (part of libxkbcommon, no new dependency)
- [ ] Urgency bell (`xdg_activation_v1` or dwl urgency)
- [ ] Decide what to do about IME: implement it or defer it to after 1.0

### 1.4 Make deal the default terminal

- [x] `dwl/config.def.h`: `termcmd` → `deal`
- [x] `bar.conf`: the network `command` → `deal --app-id net --columns 84 --rows 26 -e net`
- [ ] dwl floating rule: confirm it matches app ID `net` when launched from deal
- [x] `run`: desktop entries with `Terminal=true` launch in deal (`terminal = deal -e`)
- [ ] Use only deal for a week, then uninstall foot

### Deferred deal milestones

- **0.12.0 (wallpaper-derived theming):** after Phase 3 step 1, so it uses `desk_palette_load` instead of adding a 6th palette parser
- **0.13.0 (optimization):** after Phase 3
- **1.0.0 (daily driver):** once 0.12 and 0.13 are done and nothing has needed foot for a while

**Phase 1 is done when:** foot is uninstalled and nothing in the repo references it.

---

## Phase 2: Bug fixing

Goal: fix existing problems before refactoring, so the migration to desk starts from known-good behavior.

### Known issues

- [x] **dwl config mismatch:** `config.def.h` still uses `MODKEY = Alt` and `Alt+Shift+Enter` for the terminal. The README documents a Super-based layout (Super+Enter, Super+Q) that only exists in the gitignored `config.h`. Commit the real layout as `config.def.h`. `config.h` is tracked too, so the running layout is in git.
- [ ] **Remaining foot references:** sweep the repo after Phase 1.4 (`grep -rn foot`)
- [ ] **dwl TODO/FIXME:** review the 4 markers in `dwl.c`
- [ ] **page breaks on every libmupdf upgrade:** MuPDF puts its full version in the library's name (`libmupdf.so.28.6`, then `.28.7`), so each pacman upgrade, even a patch release, leaves `page` failing to start until it's rebuilt (found 2026-11-30, 1.28.6 to 1.28.7). Fix by hand: `make -B && make PREFIX=$HOME/.local install` in `page/`. The plan is a pacman hook (`/etc/pacman.d/hooks/`, on `libmupdf` upgrades) that rebuilds and reinstalls page. Linking MuPDF statically was the alternative, rejected for the size and for missing MuPDF's security fixes. Only page links MuPDF today; anything else that does later goes in the same hook. Since 2026-12-06 that hook is pkg 1.2's, for every project at once ([docs/pkg-roadmap.md](docs/pkg-roadmap.md)).

### My own list

- [ ] …
- [ ] …

**Phase 2 is done when:** every app builds without warnings, and its README checklist passes on the current session.

---

## Phase 3: Design desk and migrate to it

Goal: one copy of shared code instead of five or six.

### Shape

```text
desk/
├── desk.h
├── desk.c
└── README.md
```

- Each app compiles `../desk/desk.c` into its own binary. No `.so`, nothing extra to install.
- Feature macros keep dependencies opt-in:
  - **Layer 0** (always): paths, atomic write, INI config, palette, inotify watch, argv split and spawn, UTF-8
  - **Layer 1** (`-DDESK_WAYLAND`): shm buffer pool, layer-shell setup, scale tracking, keyboard (xkb, compose, repeat timerfd)
  - **Layer 2** (`-DDESK_FONT`): Fontconfig/FreeType loading, glyph cache, text measuring, drawing into ARGB buffers
- Rules: no event loop, no global state, no widgets, no printing (return errors), nothing app-specific.

### Shared configuration

Precedence order, implemented once in `desk_conf_load`:

1. Command-line options
2. `~/.config/<app>/<app>.conf`
3. `~/.config/desktop/desktop.conf` (shared `[font]`, `[theme]`)
4. Built-in defaults

Opacity is configured per application today: `[window] opacity` in deal (and `[appearance] opacity` in wall's browser, until callia's picker replaced it). It applies to the background only. Move it to `[theme] opacity` in `desktop.conf` in step 3, so every app reads one value. A compositor-wide setting in dwl (`wlr_scene_buffer_set_opacity`) would be simpler, but it fades text and images too, so the shared app setting is the better fit.

### Migration order

Migrate one step at a time. Behavior must stay identical, verified with each app's README checklist.

| Step | Code | Duplication today | Apps |
|---|---|---|---|
| 1 | Palette load, save and watch | 5 copies | net, dwl, then bar, run, wall |
| 2 | INI config parser | 6 copies | all except lead |
| 3 | Shared `desktop.conf` | n/a | all |
| 4 | shm buffers and layer-shell | 3 copies | bar, run, wall |
| 5 | Font rasterizing and glyph cache | 4 copies | bar, run, wall, deal (rasterizer only; GL atlas stays in deal) |
| 6 | Keyboard, repeat and compose | 2 copies | run, deal |

deal 0.12.0 started `desk/` early with `desk_palette_load` and `desk_watch_*`. deal already uses them, so step 1 now means moving net, dwl, bar, run and wall onto the same functions. The palette has no `ansi[16]`, so deal derives its ANSI colors from the roles.

shot and view have grown desk further ahead of this phase. What's already there and who uses it:

| desk piece | From | Used by | Step it pre-empts |
|---|---|---|---|
| Palette and file watch | deal 0.12.0 | deal, view (background since 0.5) | 1 |
| INI parser, config paths, `desk_write_default` | shot 0.2 | shot, view | 2 (the other apps still have their own) |
| shm buffer pool (`-DDESK_WAYLAND`) | shot 0.2 | shot, view | 4 (layer-shell setup still in each app) |
| Key repeat (`DeskRepeat`, a timerfd) | view 0.2 | view | 6 (keymap and compose still in each app) |
| Atomic files, `desk_shm_open` | shot 0.1 | shot | none |
| Image decoding (`-DDESK_IMAGE`, PNG, JPEG, optional GIF and WebP, EXIF orientation) | wall, moved for view 0.1 | wall, view, files (thumbnails) | none |
| Fonts with fallback, glyph cache, canvas (`-DDESK_FONT`) | files 0.1 | files | 5 (bar, run, wall and deal's rasterizer still have their own) |
| Desktop entries, `mimeapps.list`, MIME types and detached launching (`-DDESK_APPS`) | files 0.3 | files | none yet (run still parses desktop entries itself) |
| Popups (`desk_popup_open`, an `xdg_popup` with a grab) | files 0.3 | files | 4, for popups (bar's menus could move onto it) |
| A one-line text field (`DeskText`, `desk_text_key`: cursor, selection, word moves) | files 0.3 | files | none yet (run's prompt could move onto it) |
| A glyph's ink bounds (`desk_char_ink`), for centering icon glyphs | files 0.4 | files | none |
| xkb keymap and modifiers (`-DDESK_KEYBOARD`) | files 0.1 | files, view | 6 (run and deal still have their own; compose to come) |
| xdg-shell window with scale tracking (`-DDESK_WINDOW`) | files 0.1 | files, view | 4, for toplevels |

**Phase 3 is done when:** no app contains its own palette parser, config parser, shm buffer code or font loader.

---

## Phase 4: shot

Built on desk from its first commit, so it's also a test of whether the desk API is pleasant to use. The detailed plan is in [docs/shot-roadmap.md](docs/shot-roadmap.md).

dwl already supports `ext-image-copy-capture-v1`, `ext-image-capture-source-v1` and `ext-foreign-toplevel-image-capture-source`.

| Version | Milestone | Status |
|---|---|---|
| 0.1 | Full-monitor capture to PNG (libpng, already used by wall) | Done (multi-monitor and rotation untested) |
| 0.2 | Region capture: freeze all outputs first, select on a layer-shell overlay, crop from the frozen frame | Done (cancel, edge and scale checks pending) |
| 0.3 | Clipboard (`image/png`). The process stays in the background until the selection is cancelled | Done |
| 0.4 | Skipped: focused-window capture, not needed for now | Skipped |
| 0.5 | Config, Super+Shift+S for region capture, save to `~/Pictures/Screenshots/%Y-%m-%d_%H-%M-%S.png` and copy | Binding added, pending a dwl restart; install left |
| 1.0 | Checklists, exit codes, README | Not started |

Notes:
- Handle XRGB8888 and XBGR8888 shm formats
- For v1, limit a region to the output where the drag started
- Write to a temp file, then rename

---

## Phase 5: Remaining core apps

Rough order, based on what gets touched most often day to day. `callia` comes before all of it (decided 2026-12-03): the existing system is rebuilt in it first, then the list below continues, with each new edge-of-screen app (clip's picker, power, cal, todo) written as a callia component.

1. `lock`
2. `notify`: pulled forward (2026-11-29), ahead of `lock`, because the volume and brightness keys have no feedback without it; 0.1 to 0.4 done, 1.0 in progress
3. `clip`: pulled forward (2026-11-30), now right after `callia` 1.0; its picker is a callia component
4. `vol`, with `blue` beside it: both pulled forward after the browser; features done, 1.0 in progress (see [docs/sound-roadmap.md](docs/sound-roadmap.md))
   - `page` follows them, pulled forward ahead of the rest of this list (see below)
5. `power`
6. `mount`
7. `view`: pulled forward; features done, 1.0 in progress (see below)
   - `mark` followed `view`, ahead of the rest of this list; features done, 1.0 in progress
8. `files`: pulled forward next, ahead of `lock` to `mount`
9. `ctl`
10. Then everything else from the project list below

### view

The detailed plan is in [docs/view-roadmap.md](docs/view-roadmap.md). Built on desk: image decoding, shm buffers, key repeat and the file watch.

| Version | Milestone | Status |
|---|---|---|
| 0.1 | One image fitted to the window, scale-correct; decoders move from wall to desk | Done (fractional scale check skipped: 1× only for now) |
| 0.2 | Zoom, pan, rotate, flip; area-average shrinking from mip levels, bilinear then nearest enlarging; key repeat | Done |
| 0.3 | Browse a file's directory, a directory or a list; preload neighbours; reload a replaced file | Done |
| 0.4 | GIF (built-in) and WebP, EXIF orientation, checkerboard, unsupported formats named | Done (live checks wait for sample files) |
| 0.5 | Config, palette background, start directory, dwl float rule, desktop entry, shot's open-after-capture | Code done, live checks pending |
| 1.0 | Live checks, a week of use, fuzzing the decoders, README, tag | In progress alongside `mark` |

### page

The detailed plan is in [docs/page-roadmap.md](docs/page-roadmap.md). A desk window over libmupdf, which parses and renders PDF, EPUB, DOCX and ODT (markdown comes through `mark --html`), so page never parses a document itself. MOBI, FB2, XPS, CBZ and SVG were dropped: they wouldn't be used often. It shares files' pieces: the pointer handling, the sidebar, the text field, the clipboard and a worker thread. The text field and clipboard move into desk when page needs them (0.4), the first real step toward the toolkit.

| Version | Milestone | Status |
|---|---|---|
| 0.1 | One PDF, turn pages, fit width, sharp at any scale | Code done, checks on dwl pending |
| 0.2 | Continuous scrolling, zoom around the pointer, rendering on a worker thread with a bounded cache | Code done, checks on dwl pending |
| 0.3 | Outline sidebar, go to page, links, back and forward | Code done, checks on dwl pending |
| 0.4 | Search with highlights, text selection and copy; text field and clipboard move into desk | Code done, checks on dwl pending |
| 0.5 | EPUB, DOCX, ODT and markdown; passwords; reload on change; dark reading | Code done, checks on dwl pending |
| 0.6 | Config, remembered place per file, palette, desktop entry and default for documents | Code done, checks on dwl pending |
| 1.0 | Checks, a week of use, fuzzing and sanitizers, README, tag | Next |

### notify

The notification daemon (`org.freedesktop.Notifications`) and the desktop's popups, chosen 2026-11-29 as the next app. Volume and brightness keys change things silently today, browsers and other apps expect a notification server, and page, files and shot can report through it. Built on desk (fonts, palette, INI config, shm buffers, the file watch) with sd-bus as bar and files already use it, drawn on a layer-shell surface so it floats above windows without taking focus.

| Version | Milestone | Status |
|---|---|---|
| 0.1 | The daemon: `Notify`, `CloseNotification`, `GetCapabilities`, `GetServerInformation` and the `NotificationClosed` signal over sd-bus; popups stacked in the top-right corner of the focused output with the app name, summary and body; expiry (the app's timeout, or a default), a click to dismiss; `replaces_id`; D-Bus activation through a `.service` file so it starts on first use. `notify-send` works against it | Done |
| 0.2 | Richer popups: the body markup subset (`<b>`, `<i>`, `<u>`, `<a>`), icons from `image-data` and `image-path` (desk's image decoding; named icons fall back to a Nerd Font glyph, as files has no icon theme either), urgency (critical stays until dismissed, with the palette's urgent border), actions as buttons with `ActionInvoked`, palette colors that follow the wallpaper | Done |
| 0.3 | The OSD: a level popup (an icon and a bar, centered low on the screen) for the `value` hint with a synchronous tag, so repeats replace it in place. `vol` sends its level after each change (its old 0.2 popup); dwl's brightness keys send theirs (`notify osd brightness N`, a small command mode beside the daemon) | Done |
| 0.4 | `notify.conf` (corner, width, default timeout, how many show at once, font), do not disturb (critical ones still show), a history of recent notifications, and a bar module with the unread count and DND that opens the history | Done (panel clicks pending) |
| 1.0 | Checks (Helium's notifications, `notify-send` options, many at once, a crashed sender, outputs coming and going), a week of use, fuzzing the D-Bus input and the markup, README, tag | Planned |

The detailed plan is in [docs/notify-roadmap.md](docs/notify-roadmap.md). It settles the history question (a panel notify draws itself, toggled from a `[notify]` bar module) and how volume reaches the OSD (vol sends it after each change). Still open: how `lock` shows (or hides) notifications on the lock screen.

### clip (decided 2026-11-29, next as of 2026-11-30)

The clipboard manager keeps a history of what was copied, and keeps the latest copy alive after the app it came from closes. Its history is a window of its own built on `run`: the same search-as-you-type list, fed with clipboard entries instead of desktop entries, where picking one puts it back on the clipboard. So it's a customized `run`, not a new UI. The detailed plan is in [docs/clip-roadmap.md](docs/clip-roadmap.md). run takes another source through a dmenu-like menu mode (`run --menu`) that clip feeds; the history is kept in `$XDG_STATE_HOME/clip/` (200 entries, 64 MiB, 14 days by default); images are stored and shown as labels; copies marked as passwords are left out.

| Version | Milestone | Status |
|---|---|---|
| 0.1 | The daemon keeps the latest copy alive after its source quits | Next |
| 0.2 | History on disk, `clip list/get/copy/delete/clear` over `org.desk.Clip` | Not started |
| 0.3 | The picker: `run --menu`, `clip pick`, Super+V | Not started |
| 0.4 | Config, pause, keeping the primary selection | Not started |
| 1.0 | Checks on real sources, fuzzing, a week of use, README, tag | Not started |

### files

A graphical file manager that works like a normal explorer, mouse first with the standard shortcuts: a toolbar, a sidebar of places and the list, pulled forward after view and mark. The detailed plan is in [docs/files-roadmap.md](docs/files-roadmap.md). Icons are Nerd Font glyphs in palette colors, so it needs no icon theme; opening files resolves `mimeapps.list` and desktop entries itself, so it doesn't need xdg-utils. It's also the file picker for other apps (choosing uploads, where downloads go, Open and Save dialogs) through its own FileChooser portal backend, which needs `xdg-desktop-portal` installed.

| Version | Milestone | Status |
|---|---|---|
| 0.1 | One directory, keyboard navigation, live refresh; desk gains the font layer, keyboard and window, view moves onto them | Done (key checks and fractional scale pending) |
| 0.2 | Sidebar of places, toolbar with back, forward, up and the path, mouse, tabs, search, list and icon views, zoom, sortable resizable columns, folder sizes | Done (live key and mouse checks pending) |
| 0.3 | Double-click to open, the right-click menu and Open with, typing a path, bookmarks, standard keys | Done, but for the "Other application…" dialog (put off) |
| 0.4 | Selecting with Ctrl/Shift/rubber band, cut, copy, paste, rename, new folder, trash, undo, drag and drop, dialogs, progress, properties | Done, but for the slow second click to rename and the trash on other drives |
| 0.5 | Thumbnails in the icon view, drag and drop with other apps, hover, config, palette, desktop entry | Done in 0.5.0 |
| 0.6 | File picker: `--pick` and `--save`, the FileChooser portal backend so browsers' upload and download dialogs are files | Done in 0.6.0, live through xdg-desktop-portal |
| 1.0 | Checklists, a week of use, fuzzing, README, tag | Not started |

### mark

A terminal markdown viewer, started once `view`'s features were done (0.5), while view 1.0's week of use runs. It renders headings, emphasis, lists, tables, code blocks and links in a pager, using deal's text attributes (real bold and italic faces, strikethrough, colored underlines, OSC 8 links). The detailed plan is in [docs/mark-roadmap.md](docs/mark-roadmap.md). Built on desk's Layer 0 only (INI config, palette, file watch), so it links nothing beyond libc.

| Version | Milestone | Status |
|---|---|---|
| 0.1 | CommonMark block and inline parsing, rendering with deal's attributes, print to stdout | Done (live checks in deal pending) |
| 0.2 | GitHub tables, strikethrough, task lists, extended autolinks | Done (live checks in deal pending) |
| 0.3 | Pager: alternate screen, scrolling, mouse wheel, resize reflow, synchronized output | Done (live checks in deal pending) |
| 0.4 | Following links, back stack, search, heading jumps, outline | Done (live checks in deal pending) |
| 0.5 | Config, palette colors, reload on save, `e` to edit, desktop entry | Done (live checks in deal pending) |
| 1.0 | Spec corpus, fuzzing, a week of use, README, tag | In progress alongside `files` |

### callia (decided 2026-12-03, first)

Named caliv until 2026-12-06, so the git history and older notes say caliv. The compositor is livia (Phase 7).

The desktop shell, after Quickshell. Today every surface on the edge of the screen is a C program of its own, and anything beyond a config setting means editing C, rebuilding and restarting it; with 20 of them that's 20 builds to keep up. callia is one C process on desk (Wayland surfaces, a GPU renderer on EGL and GLES, input, animation, and services for dwl, D-Bus, audio, Bluetooth, Wi-Fi, notifications, the clipboard and wallpapers) with the panels themselves written in Lua 5.4 as declarative trees with bindings, as in QML. Saving a component reloads it in place; an error keeps the last working version on screen with the error over it. The detailed plan is [docs/callia-roadmap.md](docs/callia-roadmap.md).

- **Fluid animation is part of the host, not each component:** springs and eased tweens on any property, interruptible from the current value and velocity, enter and exit animations, lists whose items animate in, out and between places, all paced by the output's frame callback so an idle shell costs nothing.
- **It outlives dwl.** Components only see a `compositor` service (workspaces, windows, the mode); behind it, a dwl backend reads `dwl-ipc-unstable-v2`, and the new compositor's backend reads standard protocols (`ext-workspace-v1`, `wlr-foreign-toplevel-management`) plus a small extension for the floating/tiling mode. Everything else callia uses is standard, so moving to the new compositor changes no component.
- **What moves into it:** bar, run, notify's cards, OSD and server, vol's mixer, blue and net as panels, clip's picker, wall's browser, power, and later cal and todo widgets. **What stays in C:** real applications (deal, lead, files, page, view, mark, shot), lock, wall's renderer, clip's daemon, and the compositor.
- It changes Phase 3 for the apps it replaces: bar and run move into callia rather than onto desk, and desk becomes callia's foundation.
- **0.9, before 1.0 (moved 2026-12-05, done 2026-12-06):** the app runtime (`Window`, partial rebuilds, menus, virtualised lists, shared widgets, keyboard focus and shortcuts) and its first app, the settings window for 0.8's shared look (project 18, `ctl`): 57 ms to its first frame, 26 MB of its own. cal comes after 1.5 (and clip and power) as a callia app on it.
- **The expressive look, 1.2 to 1.8 (decided 2026-12-07):** the target is [ii-p3drovfx](https://github.com/P3DROVFX/ii-p3drovfx)'s Material 3 Expressive, rewritten here rather than copied (it's GPL-3.0): a real Material scheme in both modes, variable fonts, morphing shapes, expressive motion, a widget library that keeps the rules, the components rebuilt on it, desktop widgets with an editor, and blur from livia. Details in the roadmap's 1.2 to 1.8 section.
- **2.0, after 1.0 (decided 2026-12-04):** callia as the UI toolkit for the apps too. Windows and widgets would be in Lua, with the heavy work in C modules on desk, one process per app, starting with vol's mixer, blue and net, then view, files and page. This replaces "what stays in C" above for everything but deal, lead, lock and the compositor. Details are in the roadmap's 2.0 section.

| Version | Milestone | Status |
|---|---|---|
| 0.1 | The host: layer surfaces, the GPU renderer, basic widgets and layout, Lua components reloaded on save, the error overlay | Done (checks on the real session pending) |
| 0.2 | Bindings, clock, timers, commands, the palette; springs, tweens, enter and exit animations | Done (checks on the real session pending) |
| 0.3 | Pointer input, the `compositor` service on dwl; `bar.lua` replaces bar | Done (checks on the real session pending; dwl still starts bar) |
| 0.4 | Keyboard, text fields, scrolling and animated lists, `callia msg`; the launcher replaces run; the OSD replaces notify's | Done (checks on the real session pending; popups moved to 0.5) |
| 0.5 | Popups; skew, perspective tilt, arcs and shape clipping; D-Bus services; the mixer, Bluetooth and Wi-Fi panels | Done |
| 0.6 | The notification server and cards; notify's daemon removed | Done |
| 0.7 | callia draws the wallpaper: an accordion picker, sketch-and-reveal transitions, a frosted bar; every existing surface now in callia | Done (every mode and an external output left for 0.8) |
| 0.8 | Several outputs, one look for every component, reference docs, measuring | In progress (the shared style done; outputs, `--defaults` and the reference left) |
| 0.9 | The app toolkit (`Window`, partial rebuilds, menus, virtualised lists, shared widgets, the keyboard) and the settings window | Done 2026-12-06, ahead of 0.8 (submenus and menu shadows left for later) |
| 0.10 | A title bar for callia's apps, drawn by callia and tied to livia: its look from livia's `livia-mode-v1` (version 2), every move, snap and resize done by livia, room in it for the app's own widgets | Planned (asked 2026-12-06) |
| 1.0 | A week of use, fuzzing, failure checks, README, tag | Planned |
| 1.1 | Video wallpapers: short loops, GIFs and ordinary videos, muted, decoded on the GPU (FFmpeg and VA-API), paused when covered, on battery or locked; the poster frame for the palette, the transition and the frosted bar | Planned (asked 2026-12-06) |
| 1.2 | The Material scheme from the wallpaper, light and dark both, the mode (dark, light, auto) in callia and passed on to GTK, Qt and the portal | Done (2026-12-07) |
| 1.3 | Variable font axes, Google Sans Flex, Material Symbols, the type scale | Done (2026-12-07) |
| 1.4 | Material shapes and morphing, wavy progress, M3 Expressive motion tokens, panels that grow from what opened them | Done (2026-12-07) |
| 1.5 | The Material widget library in `lib/ui.lua`, and `callia check` | Done (2026-12-07) |
| 1.6 | The bar (media in the centre), a dashboard, the launcher's search and the rest rebuilt on 1.2 to 1.5, and the login screen's theme | Done (2026-12-07) |
| 1.6.1 | Motion and style, refined: selections that travel, panels growing from what opened them, rolling numbers, press feedback everywhere, Settings' Animation page; connected button groups, steppers, split buttons, header toolbars, Settings' rows, notifications grouped by app, sliders with end icons and a value bubble | Built (2026-12-08); the hand checks on the laptop left |
| 1.6.2 | Consistency: every surface opens from what opened it and closes back into it, menus close animated, the same keys and clicks everywhere | Built (2026-12-08); the hand checks on the laptop left |
| 1.7 | Desktop widgets and their editor, on the lock screen too | Built (2026-12-08): five widgets, the editor (the desktop shrunk into a card, tabs, undo) and the desktop's right-click menu; presets, the widgets' restyle and the lock screen's to come; the hand checks on the laptop left |
| 1.7.1 | The bar and the dock apart (floating): the dock for the launcher, pinned and running apps, its showing (always, hidden while covered, auto-hide), its shape (pill or full width) and edge all settings | Planned (asked 2026-12-08) |
| 1.7.2 | The bar and the dock arranged: the bar's style (floating, island, or latch: against the edge with inward-curving corners), on any edge, modules placed and grouped by dragging in edit mode or in Settings, more styling options | Planned (asked 2026-12-08) |
| 1.7.3 | The wallpaper, again, after skwd-wall: a family of short simple transitions beside the subject's, a wall-of-tiles picker style, a depth one and the transition's length with a preview in Settings, sand transitions and fifteen more, ten of them from the subject (all done 2026-12-09), then a sandy picker style and a card flip | Started (asked 2026-12-09) |
| 1.8 | Blur behind callia's surfaces, with livia | Planned |
| 2.0 | The existing C apps ported to callia's toolkit: the mixer, blue and net as windows, then view, files, page and mark | Decided, after 1.0 |

### note (idea, not scheduled)

Noted 2026-11-28 so it isn't forgotten. No place in the order above yet. The roadmap is [docs/note-roadmap.md](docs/note-roadmap.md) (2026-12-06): the language first, then a callia app on it.

- A note-taking app taking after Obsidian (plain-text notes in a folder, links between them) and Excalidraw (hand-drawn-looking freehand drawing on a canvas, which is the part to learn most from).
- Notes are written in a new markup language of its own:
  - Markdown-like for ordinary writing.
  - LaTeX-like for math and math diagrams, rendered by the app itself. A real TeX install is too big to depend on.
- mark's CommonMark parser is the natural starting point for the text half.
- Open questions for the roadmap: the language's syntax and how drawings are stored in the same file, GUI on desk vs a terminal front end, and how much of TeX's math layout is worth reimplementing.
### todo and cal (ideas, not scheduled)

Noted 2026-11-28. Two separate apps, connected later, after callia 1.0 and clip. The roadmap is [docs/todo-cal-roadmap.md](docs/todo-cal-roadmap.md) (2026-12-06): both callia apps on one store of iCalendar files, which settles the storage and GUI questions below.

- **`todo`:** a to-do list. Tasks with a title, optional notes, a due date and time, done or not; lists or tags to group them.
- **`cal`:** a calendar with month, week and day views and events on them, mouse first, as a callia app on the toolkit from callia 0.9 (decided 2026-12-05).
- **Connected later:** tasks with a due date show on the calendar, and finishing one there marks it done in `todo`. Both read the same store, or `cal` reads `todo`'s, so neither keeps a copy of the other's data. `notify` could remind of both.
- Open questions for the roadmaps: the storage format (plain text in a folder like `note`, or one file each; iCalendar `.ics` would let them sync with phones and other calendars later), whether `todo` is a GUI or a terminal app, and recurring tasks and events.

---

## dwl: compositor effects (planned)

Noted 2026-11-29: animations and blur, nothing more for now (rounded corners and shadows could come later, almost free with the same library). Not yet in the order above; a good point to start is after page 1.0, before `lock` and `notify`, since both of those are surfaces that would want to fade in.

dwl draws with wlroots' scene graph (`wlr_scene`), which has positions, sizes and opacity per node but no blur or custom shaders. The two pieces need different routes:

- **Animations** fit `wlr_scene` as it is. They're timed by the output's frame callback and done by moving, resizing and fading scene nodes over a few frames.
- **Blur** needs a renderer that can sample what's behind a surface. [scenefx](https://github.com/wlrfx/scenefx) is a drop-in replacement for `wlr_scene` (the one SwayFX uses) with blur, shadows and rounded corners. It's packaged in Arch's extra (0.5) and built against wlroots 0.20, the version dwl uses. Writing a blur pass into wlroots' renderer ourselves would mean a renderer of our own, too much for one effect.

| Step | What | Notes |
|---|---|---|
| 1 | Animation core | A small tween list in dwl.c: per client, a start and end box and opacity, a start time, a duration; advanced on each output frame with an ease-out curve, scheduling frames only while something moves. Durations and an `enabled` switch in `dwl.conf` (`[animation]`), so it can be turned off entirely |
| 2 | Windows opening and closing | Fade and scale in from 90% on map; on unmap keep a snapshot of the last buffer (`wlr_scene` buffer copy) fading out, since the client's surface is gone |
| 3 | Layout changes | When tiling moves windows (open, close, swap, gaps), each slides from its old box to its new one. Resizing a client mid-slide shows its old buffer scaled until it commits the new size, then snaps |
| 4 | Tags and floating | Switching tags slides or fades the outgoing and incoming sets; floating windows moved by keys glide. Fullscreen and interactive drags stay instant |
| 5 | Move to scenefx | Swap `wlr_scene` for scenefx's API (mostly renames), behind a build option at first so a plain-wlroots build stays possible. Check the IPC, screenshots (shot's capture paths) and the cursor still work |
| 6 | Blur | Blur behind translucent windows (deal's `[window] opacity`, files' 0.8 background, wall's browser) and the layer surfaces (bar, run, notify later). Per-rule on or off by app ID, the radius and passes in `dwl.conf`. scenefx's blur is dual Kawase with an optimized mode that blurs the wallpaper once, which matters on battery |
| 7 | Checks | No dropped frames at 60 Hz on the laptop's iGPU with several windows sliding; power draw idle and while animating; everything still instant with `[animation] enabled = false` |

Open questions: whether scenefx's API covers dwl's patches (the IPC, gaps, directional focus) without conflicts; the cost of blur on the Intel iGPU; and whether app opacity should move to the compositor once blur is there (the opacity note in Phase 3 chose apps, because compositor opacity fades text too).

---

## Phase 6: Gaps (last)

These are the pieces a laptop daily driver needs that aren't one of the 32 projects. They come after the core apps exist.

| Gap | Current state | Route |
|---|---|---|
| Volume keys | Bound to `wpctl` in livia and dwl (vol until 2026-12-09), the level shown by callia's OSD, the mixer in callia | `vol` + XF86Audio bindings in dwl, plan in [docs/sound-roadmap.md](docs/sound-roadmap.md). Stopgap: bind `wpctl` in `config.h` |
| Bluetooth | `blue` 0.3: lists, searches, pairs, connects; bar shows it and opens blue; floats in dwl | `bluetoothctl` to start, then `blue` and a bar module ([docs/sound-roadmap.md](docs/sound-roadmap.md)) |
| Browser | Helium installed; default and portal dialogs to check | Default for web links, file dialogs through the portal |
| Brightness keys + OSD | Keys done in dwl (logind `SetBrightness`), the popup through `notify osd brightness` (2026-11-29; needs a dwl restart) | The popup through `notify` (shared with volume); a `[brightness]` bar module could show the level meanwhile |
| Idle dim/lock/suspend | Missing | `ext-idle-notify-v1` (dwl supports it) → `lock` |
| Polkit agent | callia is the agent (2026-12-07): `polkit.c` over sd-bus, the dialog in `shell/polkit.lua`, passwords checked by polkit's helper | Tried headless (the dialog, typing, Cancel and Escape); a real password on the laptop next |
| Portals | `xdg-desktop-portal` running with files as the FileChooser (files 0.6) | `xdg-desktop-portal-wlr` for screen sharing |
| Display configuration | Missing | `wlr-output-management` (dwl supports it) |
| Night light | Missing | `wlr-gamma-control` (dwl supports it) |
| Battery in bar | Missing | `/sys/class/power_supply` |

---

## Phase 7: Our own compositor, livia (very last)

Noted 2026-11-30: replace dwl with a compositor of our own, after everything else is done. It's called livia (named 2026-12-06), and may be moved forward if needed. dwl stays the daily driver until the new one can take over without losing anything.

The versions, from 0.1 to 1.0, are in [docs/compositor-roadmap.md](docs/compositor-roadmap.md). Started early, on 2026-12-06, as it can't disturb anything: it runs nested in dwl until 0.5. 0.1 (the skeleton: windows, focus on click, keys from `livia.conf` reloaded on save, headless checks with `make check`) 0.2 (floating: mod + drag to move and resize, maximize and fullscreen, tags as virtual desktops, always on top, sticky, remembered places, directional focus, the brightness keys) 0.3 (snapping to halves, quarters and maximized by drag or mod + arrows, edge resistance) 0.4 (title bars for apps that ask through xdg-decoration, which deal and desk's windows now do, in wall's palette) and 0.5 (the desktop's protocols: the layer shell for callia, the session lock, workspaces through dwl's IPC and ext-workspace, screencopy, data control, idle, output management and the rest; it runs from a TTY with `livia -s callia` or `livia.desktop`), 0.6 (X11 apps through XWayland, started with the first one, as livia's windows; pointer lock, relative motion and tearing for games) and 0.7 (tiling: mod + space switches the desktop to Hyprland-style dwindle tiling and back, floating rules, `livia-mode-v1` for callia's `compositor.mode()`) are in `livia/`. It runs from a TTY. 0.4's checks by hand are done, and 0.5's and 0.6's mostly; 0.3's and 0.7's are left.

What it has to be:

- **Light.** No limit on the number of files (an exception to the one `.c`/`.h` rule), but the window manager itself under 5,000 lines if possible. For scale: sxwm fits in about that on X11, and dwl is 5,348 lines in `dwl.c` alone. Like dwl, it builds on wlroots and its scene graph; writing our own renderer, input and DRM handling is out, since that alone would be far past the budget.
- **What the budget counts.** The effects (animations, blur, later rounded corners and shadows) have no line limit: they live in their own files and don't count toward the 5,000. On Wayland they run in the same program as the window manager, so the split is by file, not by process. Generated protocol headers don't count, and the taskbar is bar's code.
- **No input methods.** dwl's `ime.h` (639 lines) relays an input method like fcitx5 for typing Chinese, Japanese or Korean. English and Indonesian both type straight from the US layout, so it's left out; keyboard layouts through xkb still work. It can come back if that ever changes.
- **Floating first, tiling second.** Windows float by default, and a key (and an IPC command for bar) switches the whole desktop between floating and tiling, like swapping one window manager for another: the mode is global, not per tag, so bar doesn't jump between top and bottom when changing tags. Windows that float in dwl today (dialogs, page, blue, rule-floated apps) still float over the tiles in tiling mode, as they do now. Floating gets the care: moving and resizing with the mouse and keys (super + left drag moves a window, super + right drag resizes it, as in most window managers), snapping like Windows (below), remembered positions per app. Tiling keeps what dwl has now: master and stack, directional focus and swap, gaps.
- **Window snapping like Windows.** Dragging a window to the left or right edge snaps it to that half, to a corner snaps it to a quarter, to the top maximizes it; an outline shows where it will land before the button is let go. Dragging a snapped window away gives it back its old size. The same from the keyboard: super + arrow left or right snaps to a half, up maximizes, down restores. Windows also stick lightly to screen edges and to each other's edges while being moved. Later, as extensions: picking a window for the empty half after a snap (Windows' Snap Assist), and dragging the divider between two snapped windows to resize both.
- **Title bars in floating mode.** A floating desktop needs them: the compositor draws a thin title bar with the app's name and minimize, maximize and close buttons, for apps that don't draw their own (deal, Steam's games, most terminal-style apps; GTK apps keep their own through the decoration protocol). Dragging it moves the window, double-clicking it maximizes. Colors come from the palette, text through desk's fonts. Tiling mode hides them and keeps dwl's borders only.
- **Floating behaves like a regular desktop.** New windows open centered on the monitor under the mouse, or at the app's remembered place, never piled in a corner. Clicking a window focuses and raises it; tiling keeps dwl's focus-follows-mouse. A window can be kept always on top, or shown on every workspace (both one flag per window, from a key or a rule).
- **Idle inhibit.** A video or game playing keeps the screen from dimming and locking (`idle-inhibit-unstable-v1`, a few lines).
- **A taskbar variant of bar for floating** (built in callia; to be split into a bar and a dock in callia 1.7.1, asked 2026-12-08). In floating mode bar looks more like a regular Windows desktop: at the bottom of the screen, a super button on the left (opening a menu on the super key or a click, callia's launcher), and a button for each open window that focuses, minimizes or restores it, with the tray and clock on the right. Tiling keeps today's bar at the top: workspaces and the rest of the information. Switching modes switches bar's layout with it. bar is `bar.lua` in callia by then; callia's compositor backend for the new compositor reads workspaces from `ext-workspace-v1`, the window list from `wlr-foreign-toplevel-management`, and the mode from a small protocol of the compositor's own, so no script depends on dwl's IPC.
- **A short list of shortcuts.** Nothing complicated by default. Super + `hjkl` moves focus between windows, super + shift + `hjkl` swaps them; super + number goes to a workspace, super + shift + number sends the window there; super + `f` is fullscreen, super + shift + `f` maximizes, super + `q` closes the window. Launchers keep today's keys: super + Return for deal, super + `e` for files, super + `d` for run, super + `w` for wall's browser, super + shift + `s` for shot, and the volume and brightness keys. Super + left drag moves and super + right drag resizes, as above. The floating/tiling toggle needs a key of its own (super + space, which toggles one window's floating in dwl now, is the obvious one; rules and super + middle click still float single windows).
- **No recompiling for config.** Every setting lives in the config file and applies on save, keys and window rules included, the way `dwl.conf`'s theme and gaps already reload today. `config.h` only holds built-in defaults. That covers the touchpad and keyboard too, which dwl keeps in `config.h` now: tap to click, natural scrolling, pointer speed and acceleration, keyboard layout and key repeat.
- **Window rules in the config.** Matched by app ID or window title, a rule can set floating, size, position, workspace, monitor, always on top, or no title bar. dwl's rules do part of this but live in `config.h`; these reload on save like everything else.
- **Windows asking for attention.** An app that wants the user (a finished download, a message) through `xdg-activation-v1` doesn't steal focus: its taskbar button flashes in floating mode, its workspace is highlighted in tiling mode's bar, and a click or a key jumps to it.
- **Works with everything dwl does today.** Steam and other X11 apps through XWayland; the layer shell (bar, run, wall, notify), `ext-session-lock-v1` (lock), `ext-workspace-v1` and foreign toplevel management for callia (in place of dwl's IPC), screencopy for shot, the portals, idle notify, gamma control, output management, pointer constraints and relative pointer for games, the cursor shape protocol, wallpaper-derived borders and `dwl.conf`'s settings.
- **The effects planned for dwl** (animations, then blur through scenefx) carry over, outside the line budget. Whatever is built for dwl first should be written so it can move across.

| Step | What | Notes |
|---|---|---|
| 1 | Skeleton | Outputs, xdg-shell windows, keyboard and pointer, floating only; runs nested in dwl for testing |
| 2 | Floating | Move and resize, snapping, title bars, placement, click to focus, always on top and sticky, tags, fullscreen and maximize, per-app rules |
| 3 | Tiling | The toggle, master and stack, directional focus and swap, gaps |
| 3b | Taskbar | bar's bottom variant: super menu, a button per window, minimize and restore; switches with the mode |
| 4 | Desktop protocols | Layer shell, `ext-workspace-v1` and foreign toplevel management for callia (dwl's IPC only as a stopgap while switching), session lock, screencopy, idle and idle inhibit, gamma, output management, decorations, activation (attention) |
| 5 | XWayland and games | Steam, its games, pointer constraints, relative pointer, tearing control |
| 6 | Config and colors | `dwl.conf`'s settings through desk's config, keys, window rules, touchpad and keyboard settings, all reloading on save; live palette from wall |
| 7 | Switch over | Daily driver for a while beside dwl, then the session and `login` start it instead and dwl is removed. No fallback session is kept, so it has to be solid before this step (a crash takes every open window with it) |

**Extensions, after the core is done.** These don't count toward the 5,000 lines either; they go in their own files like the effects.

- **Alt + Tab:** a switcher for recently used windows, with thumbnails, in both modes.
- **Super + Tab:** an overview of all workspaces and their windows, zoomed out, to pick one or drag windows between workspaces, in both modes, drawn by the compositor zooming out the live windows as niri does. It replaces dwl's super + Tab (back to the previous tag).
- **Tiling mode takes after niri** for both: niri's recent-windows switcher and its zoomed-out overview are the models for how they look and move. Floating mode can use the same two views, closer to Windows' Alt + Tab and Task View.

Open questions: whether to start from dwl and cut it down or from tinywl and grow it (tinywl is about 1,000 lines and already has floating moves and resizes); and how far under 5,000 lines the protocols in step 4 allow. A rough budget (2026-11-30) is in the roadmap: about 4,200 lines.

**On idle RAM (1.3 to 1.5 GiB):** a new compositor alone won't change much. Measured 2026-11-30, dwl's own private memory is about 30 MB; most of its resident size, and deal's and Xwayland's, is the shared GPU driver libraries (Mesa) every GPU program maps, which `free` partly counts once per page. Xwayland is about 55 MB private and only needs to run while an X11 app is open (wlroots can start it lazily). Finding the rest is a measuring job of its own: `smem` or `/proc/*/smaps_rollup` per process at an idle boot, plus `Shmem` in `/proc/meminfo` (GPU buffers and tmpfs, 0.8 GiB with Steam running).

---

## Phase 8: Our own distro (scrapped 2026-12-06)

**Scrapped 2026-12-06**, with its LFS build (`lfsdev/`, removed 2026-12-09; at the `distro-last` tag). The focus is `pkg` instead: on Arch it takes the dependencies from Arch's mirrors and builds only this repo's projects, with a pacman hook that rebuilds them when an upgrade changes a library they link and `pkg hold` for the few that matter; on other distros it builds everything from upstream source. New machines get Arch through the install script. See [docs/pkg-roadmap.md](docs/pkg-roadmap.md) (1.2), [docs/arch-install-roadmap.md](docs/arch-install-roadmap.md), and the top of [docs/distro-roadmap.md](docs/distro-roadmap.md). The section below is kept as the record.

Noted 2026-11-30: an independent Linux distribution, not based on Arch or any other distro: our own toolchain, packages, package manager and repository, with this desktop on top. The reason is control over updates. Nothing changes unless the user decides it should: packages update when a newer feature is wanted or for a security fix, never because one package moved on its own. page breaking on a libmupdf patch release (Phase 2, known issues) is the kind of thing this is meant to end.

The versions, from 0.1 to 1.0, are in [docs/distro-roadmap.md](docs/distro-roadmap.md). Its early versions (the toolchain, a system booting in a VM, the package manager) can start now as experiments, since they touch nothing on the running system. Started as an experiment on 2026-11-30, in `lfsdev/`. As of 2026-12-03:

- **Done:** 0.1 to 0.4: a toolchain, a base system with runit booting in QEMU, `pkg` building every package from `recipes/` in a clean root, and sync, upgrade and rollback on the system. pkg 1.0 is built (the apps as recipes, packages checked before use, a man page); its week of use and tag are left.
- **0.5, half done:** the network in QEMU (curl, git, dhcpcd), and a live ISO (Limine, squashfs) that boots on the laptop from the Ventoy stick with the screen, Wi-Fi, the touchpad and sound working. Arch's disk isn't touched.
- **Next:** the rest of 0.5, in order: eudev, D-Bus, Linux-PAM and elogind, GLib, polkit, NetworkManager with nftables and chrony, BlueZ, then a new ISO for the laptop. All of it in QEMU first. The steps are in the roadmap's 0.5.

What it has to run: this desktop, a browser (Helium), Steam with Proton, and the NVIDIA driver, as well as Mesa for the iGPU. Also:

- **Tailscale.** Packaged from its prebuilt static release (it's Go). Needs the `tun` module in the kernel config, nftables, and a service for `tailscaled`.
- **Spotify with Spicetify.** Spotify only ships as a `.deb` (or Snap and Flatpak), so its package unpacks the `.deb` into `/opt/spotify` with its libraries as dependencies (GTK 3, NSS, ALSA, libcurl), as the AUR does. Spicetify (Go) patches Spotify's own files, so Spotify's directory is made writable by the user's group, or Spotify is installed per user. Spotify is an X11 app, so it runs through XWayland unless Wayland flags are passed.
- **Vesktop** (Discord). Packaged from its prebuilt release (Electron, like Spotify's dependencies: GTK 3, NSS, ALSA). Runs natively on Wayland. Screen sharing goes through `xdg-desktop-portal-wlr`, and sharing audio with it through PipeWire (Vesktop's venmic).
- **Programming basics.** GCC and G++ (the toolchain is there anyway), make, CMake, Meson and Ninja, pkg-config, git, gdb, Valgrind, and Python 3 (Meson and Mesa's build need it regardless). Clang and LLVM too: Mesa's software renderer needs LLVM, so it's in the base already. Python packages go in virtual environments with pip; the system Python is the distro's, not the user's.

### Decisions

- **No Flatpak.** Everything is a native package, Steam included.
- **glibc stays.** Steam and NVIDIA's driver need it.
- **runit, not systemd (decided 2026-11-30).** runit as init and supervisor, elogind for logind's API, eudev for devices, basu for sd-bus, as Void runs them. The reason is the distro's own: a service is a directory with a short `run` script that can be read and understood whole, and pinned versions take away elogind's usual risk of lagging behind systemd. The costs: PipeWire and WirePlumber, normally systemd user services, are started by the compositor at login as bar is now; a few packages need flags or small patches to build without systemd (Void's templates show which); and most documentation online assumes `systemctl`.
- **A small base.** The kernel, glibc, the toolchain, eudev, elogind and D-Bus, Mesa, the NVIDIA kernel module and user-space driver, the wlroots stack, PipeWire, NetworkManager, BlueZ, MuPDF, fonts, and this desktop's apps. Roughly 300 to 500 packages, against Arch's 14,000. Nothing goes in that the desktop doesn't use.
- **Wi-Fi from the start.** The laptop's card is a MediaTek MT7921 (`mt7921e` driver), which also carries the Bluetooth (`btusb` with `btmtk`). It needs the driver built into the kernel config, its firmware (`mediatek/WIFI_MT7961_*` and `BT_RAM_CODE_MT7961_*`, packaged from linux-firmware: only what the hardware uses, not the whole 1 GB set), `wireless-regdb` for the country's channels and power limits, and `wpa_supplicant` as NetworkManager's backend, as on Arch today. net and blue run on top unchanged. The installer needs Wi-Fi too, so the ISO carries the same pieces and a way to connect before installing (net, or `nmcli`).
- **32-bit libraries for Steam.** Steam is a 32-bit client and needs a 32-bit set beside the 64-bit one: glibc, libgcc, Mesa and its Vulkan drivers, NVIDIA's 32-bit user-space libraries, libdrm, and a few X11 and audio libraries, built from the same recipes (Arch has 78 `lib32-*` packages installed for Steam today, which is the checklist). Proton and games run in Steam's own runtime container (pressure-vessel), so the host needs little beyond that.
- **Steam and the browser update themselves.** Steam's client updates in the user's home and Proton versions are picked inside Steam; neither touches the system. Helium is packaged from its prebuilt release, never compiled from source (Chromium takes hours), and updated by hand like everything else. A browser is the most exposed program on the system, so its security releases are worth taking promptly.
- **Our own package manager, grown from `pkg` (project 24), source-based** (decided 2026-12-01). Recipes in this repo's `recipes/`, a clone on each machine, packages built on the machine and kept in a local cache for rollback; prebuilt software (Steam, Helium, NVIDIA) is a recipe whose source is the upstream archive. No binary repository. A POSIX shell script in the spirit of KISS Linux's (about 1,000 lines). Plan in [docs/pkg-roadmap.md](docs/pkg-roadmap.md).
- **Pinned versions and rollback.** Nothing upgrades unless asked: `pkg upgrade` shows what would change, and a single package can be upgraded alone. When a library's version changes, everything linked against it is rebuilt in the same upgrade, so nothing is left asking for a library that's gone. The previous package files are kept, so an upgrade can be rolled back, and a filesystem snapshot (btrfs) before each upgrade is an option.
- **Security updates are the one duty.** Following the kernel, glibc, OpenSSL, the browser and Mesa's security announcements (oss-security, Repology for outdated versions) and shipping fixes within days.

| Step | What | Notes |
|---|---|---|
| 1 | Bootstrap | A cross toolchain and a first minimal system, following the Linux From Scratch book, booting to a shell in a VM |
| 2 | Package manager | Recipes, building from source, clean-root builds, install, remove, sync with git, upgrade, rollback |
| 3 | Base system | eudev, D-Bus and elogind, the kernel config for this laptop, firmware, Wi-Fi (NetworkManager, wpa_supplicant, the MT7921 firmware, wireless-regdb) and wired networking, all as packages built by the package manager. Connecting to Wi-Fi is the check that ends this step |
| 4 | Graphics and sound | Mesa, the NVIDIA module and libraries, the wlroots stack, PipeWire, BlueZ |
| 5 | The desktop | The compositor and every app as packages, their configs as defaults |
| 6 | Steam and the browser | The 32-bit set, Steam, Helium; Proton and a few games as the check |
| 7 | Installer | A bootable ISO and an install script: partitions, bootloader, user, the right GPU driver |
| 8 | Switch over | Installed on the laptop as the daily system, Arch removed |

**Replacing systemd.** systemd is large, but what this desktop leans on isn't its init: it's sd-bus (bar, notify, net, vol, blue and files' portal use it), logind (dwl's brightness through `SetBrightness`, seat and device access for wlroots, sessions for polkit, suspend and the lid) and udev (libinput, Mesa, wlroots). Replacing systemd means replacing each:

| systemd piece | Replacement | Notes |
|---|---|---|
| Init and services | runit | About 5,000 lines of C, a directory per service with a `run` script. Void's default. Tailscale, NetworkManager, BlueZ and PipeWire all run fine under it |
| logind | elogind | logind cut out of systemd, the same D-Bus API, so dwl and polkit don't change. `seatd` is the smaller choice for wlroots alone, but brightness, polkit and suspend need logind's API |
| udev | eudev or systemd's udev built alone | Needed by libinput, Mesa and wlroots |
| sd-bus | basu | sd-bus taken out of systemd, the same API; the apps relink against it |
| journald | runit's `svlogd` | Plain log files per service |

Writing our own init is possible later (PID 1 and a supervisor are small), but the work is in logind, not init, and elogind already exists. The idle RAM saved is modest, tens of MB.

Open questions: the name; our own init in place of runit, much later, if ever; the kernel (mainline, LTS, or both); the bootloader (Limine boots the live ISO; for an installed system, Limine or systemd-boot); and how much of the toolchain bootstrap to automate.

---

## Restructuring the repository (planned 2026-12-06)

The programs callia replaced (run, bar, net, blue, vol; vol's mixer window and wall's browser as parts) are removed from the tree, each tagged first (`<name>-last`), and dwl goes the same way after livia 1.0; wall follows once callia makes the palette itself (callia 1.7.4). The rest is grouped into `apps/` and `install/` beside callia, livia and desk, with one Makefile at the root. The plan is [docs/restructure-roadmap.md](docs/restructure-roadmap.md).

## Installing on Arch (planned 2026-12-06)

One script, run from the Arch ISO, that installs vanilla Arch with only what the desktop needs (NetworkManager, BlueZ, git, PipeWire, the fonts and libraries), then clones, builds and installs this repository, with livia as the session and login (greetd) as the way in. `--desktop` does only the desktop part on an Arch that's already installed. It's the way onto this desktop until the distro (Phase 8) replaces Arch. The plan is [docs/arch-install-roadmap.md](docs/arch-install-roadmap.md); login's is [docs/login-roadmap.md](docs/login-roadmap.md).

---

## The 32 projects

### Existing (7)

| # | Project | What it does | Status |
|---|---|---|---|
| 1 | `dwl` | Wayland compositor: tiling, directional focus and swap, gaps, IPC, wallpaper-derived borders | Daily driver |
| 2 | `bar` | Status bar: workspaces, network status, clock, live palette | Removed (replaced by callia's `bar.lua`); tag `bar-last` |
| 3 | `run` | Launcher for desktop entries and `$PATH` commands, with fuzzy search | Removed (replaced by callia's `launcher.lua`); tag `run-last` |
| 4 | `wall` | Wallpaper renderer (callia's fallback), transitions, palette generation; the browser went to callia's picker (2026-12-09, tag `wall-last-browser`) | Daily driver |
| 5 | `net` | Wi-Fi manager TUI over NetworkManager | Removed (replaced by callia's `wifi.lua`); tag `net-last` |
| 6 | `deal` | Terminal emulator, native Wayland, tabs, wallpaper colors | 0.13.3, Phase 1 |
| 7 | `lead` | Modal terminal text editor (installed as `editor`) | Early (Phase 0.3) |

### Planned (25)

| # | Project | What it does |
|---|---|---|
| 8 | `desk` | Shared library: config, palette, paths, buffers, fonts, keyboard |
| 9 | `shot` | Screenshots: region, monitor, window; to file and clipboard |
| 10 | `lock` | Screen locker on `ext-session-lock-v1` |
| 11 | `notify` | Notification daemon (`org.freedesktop.Notifications`), also the volume and brightness popups; 0.4 done, plan in [docs/notify-roadmap.md](docs/notify-roadmap.md) |
| 12 | `clip` | Clipboard manager and history. It also keeps a copy alive after the app it came from closes, which page (and files) don't do themselves. The history window is a customized `run` |
| 13 | `vol` | Removed 2026-12-09: callia's mixer, audio service and OSD replaced it, and the volume keys run `wpctl`; tags `vol-last-mixer`, `vol-last` |
| 14 | `power` | Session and power controls: logout, suspend, reboot, shutdown |
| 15 | `mount` | Storage and removable-device manager (udisks2) |
| 16 | `view` | Image viewer |
| 17 | `files` | Graphical file manager, a normal mouse-first explorer; roadmap in `docs/files-roadmap.md`, its rewrite in callia (2.0) in `docs/files-callia-roadmap.md` |
| 18 | `ctl` | Desktop configuration tool for fonts, theme and shared settings; the settings window, callia's first app, in its 0.9 |
| 19 | `music` | Local music player |
| 20 | `video` | Video frontend, with mpv as the playback backend |
| 21 | `page` | PDF and document reader on libmupdf (PDF, EPUB, DOCX, ODT, and markdown through mark); 0.6 done, 1.0 next; roadmap in `docs/page-roadmap.md` |
| 22 | shell | Lightweight Fish-inspired command interpreter |
| 23 | `login` | Login manager after SDDM: greetd for the logging in, themes as Lua folders drawn by callia in livia's greeter mode, styled through options or written whole, a test mode; 0.1 to 0.4 in use on the laptop (2026-12-07), 0.5 (Settings' Login screen page) built; roadmap in `docs/login-roadmap.md` |
| 24 | `pkg` | Build and install tool for the desktop repo: on Arch, dependencies from Arch's mirrors through pacman and the projects built from the repo; elsewhere, everything from upstream source (the distro it was for is scrapped); roadmap in `docs/pkg-roadmap.md` |
| 25 | toolkit | Shared GUI widgets, extracted from `desk` once `files` shows what is really common |
| 26 | `mark` | Markdown viewer for the terminal: renders headings, emphasis, lists, tables, code blocks and links with deal's text attributes, in a pager |
| 27 | `note` (working name) | Note-taking app in the spirit of Obsidian and Excalidraw, on its own markup language; roadmap in `docs/note-roadmap.md` |
| 28 | `todo` | To-do list; tasks with due dates, connected to `cal` later; roadmap in `docs/todo-cal-roadmap.md` |
| 29 | `cal` | Calendar with month, week and day views; shows `todo`'s due tasks once they're connected; roadmap in `docs/todo-cal-roadmap.md` |
| 30 | `blue` | Removed 2026-12-07: callia's Bluetooth panel replaced it; tag `blue-last` |
| 31 | `callia` | Desktop shell after Quickshell: one C host with a GPU renderer and built-in animation, panels written in Lua and reloaded on save; bar, run, the popups and panels move into it; roadmap in `docs/callia-roadmap.md` |
| 32 | `livia` | Our own Wayland compositor, floating first with a tiling mode, callia as its shell; replaces dwl (Phase 7). 0.7 done (tiling), runs from a TTY, hand checks left; roadmap in `docs/compositor-roadmap.md` |
