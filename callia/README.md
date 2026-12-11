# callia

The desktop shell: one process that draws the panels on the edge of the
screen (the bar, and later the launcher, popups and panels), where each panel
is a Lua file that's reloaded the moment it's saved. It takes after
Quickshell. The plan, 0.1 to 1.0, is in
[docs/callia-roadmap.md](../docs/callia-roadmap.md).

This is 0.6: callia is the notification server, and draws the
notifications as cards ([shell/notifications.lua](shell/notifications.lua))
with a history panel ([shell/history.lua](shell/history.lua)) from the bar's
bell, an app's notifications grouped under its name and a count, opened
with the chevron; notify keeps only its command line. The bar
([shell/bar.lua](shell/bar.lua)) came in 0.3, the launcher and the OSD in
0.4, the sound, Bluetooth and Wi-Fi panels in 0.5. 0.7 is under way: callia
draws the wallpaper ([shell/wallpaper.lua](shell/wallpaper.lua)) and serves
wall's control socket, so `wall --set` changes it, and Super+W opens its
picker ([shell/wallpapers.lua](shell/wallpapers.lua)), as an accordion of
strips, a wall of tiles, a stack going back into the screen or one card
over a strip that changes in sand
(`[wallpapers] style = accordion | wall | depth | sand` in callia.conf, or the
buttons at the end of its header); Ctrl+I, a right-click or the (i) on
the chosen one turns it over to its size, file, folder, date and colours.
Super+V opens
the clipboard's history ([shell/clipboard.lua](shell/clipboard.lua)),
which clip keeps; the component keeps clip's daemon running
(`clip follow`). The dashboard ([shell/dashboard.lua](shell/dashboard.lua))
is the first stop from the bar's status: quick settings as tiles, volume and
brightness, what's playing, and sheets for Wi-Fi, Bluetooth and sound that
lead on to their full panels. What's playing rises as an island at the top
([shell/island.lua](shell/island.lua)) that grows into the player
([lib/player.lua](lib/player.lua): its timeline dances to the sound). Widgets sit on the desktop
([shell/desktop.lua](shell/desktop.lua), the kinds in
[lib/widgets.lua](lib/widgets.lua)): a clock, an analog clock, the date or
the month, what's playing, the processor and memory, the battery, storage, a
note, the days until a date, a photo from a folder, on a grid of cells per
output, kept in `desktop.conf` ([lib/layout.lua](lib/layout.lua)), all in
one scheme from the wallpaper under them. Presets keep the whole look (the
widgets, the wallpaper, the style) under a name in `presets.conf`
([lib/presets.lua](lib/presets.lua)): saved and applied in the editor's
Style panel, applied from the desktop's menu.
The editor ([shell/editor.lua](shell/editor.lua): Super+Shift+E, the
dashboard's widgets button, Edit desktop in the desktop's menu, or `callia
msg editor toggle`) shrinks the desktop into a card over its blurred
wallpaper, a toolbar above: the screen, the Widgets, Wallpaper and Style
tabs (each a panel at the right, the card making room), the grid, undo and
redo, Done. In the card the widgets are themselves, scaled: drag one to move
it, its corner to resize it, its ⋯ or a click for its size and options.
Undo (Ctrl+Z, Ctrl+Shift+Z) takes back the layout, the wallpaper and the
style alike; Escape lets go, closes the panel, then the editor; Delete
removes the chosen widget; G shows or hides the grid. Done grows the card
back over the desktop. A right-click on the wallpaper or a widget opens the
desktop's menu ([lib/deskmenu.lua](lib/deskmenu.lua)): a strip of
wallpapers, Colours & themes (the mode, frosted glass), Edit desktop, New
widget, Settings.

## Build and install

```sh
make
sudo make install   # into /usr; PREFIX=... for elsewhere
```

Needs wayland-client, wayland-egl, EGL and GLES 2 (Mesa), Lua 5.4 (`lua54`),
wayland-protocols, wlr-protocols, freetype2, fontconfig, libpng, libjpeg,
librsvg and cairo (for SVG icons), xkbcommon, libpulse (PipeWire's
pipewire-pulse serves it) and libsystemd (sd-bus).

## Usage

```text
callia [-d DIRECTORY]
callia msg COMPONENT [WORD...]
callia --snapshot COMPONENT.lua OUT.png [-w WIDTH] [-H HEIGHT] [-s SCALE]
callia --defaults [COMPONENT [--print]] [-d DIRECTORY]
```

`callia` loads every `*.lua` in `~/.config/callia/` (or `DIRECTORY`) in name
order and draws each on its layer surfaces. The shipped components
([shell/](shell/): `bar.lua`, `bluetooth.lua`, `cheatsheet.lua`, `clipboard.lua`, `calendar.lua`, `dashboard.lua`, `island.lua`, `history.lua`, `todo.lua`, `launcher.lua`,
`mixer.lua`, `notifications.lua`, `osd.lua`, `polkit.lua`, `snackbar.lua`, `switcher.lua`, `wallpaper.lua`, `wallpapers.lua`, `wifi.lua`) are written there
the first time a callia that has them starts. The directory's `.shipped`
lists them with a hash of what was written: a new callia adds the components
it brings and replaces the ones still exactly as an earlier callia wrote
them, while one you edited is left alone (callia says so on stderr) and one
you deleted stays deleted.

`callia --defaults` says where each shipped component stands in the
directory: as shipped, edited, an earlier callia's still unedited (updated
at the next start), deleted, there before callia wrote one, or not there
yet; and it lists the components of your own. With a component's name
(`bar` or `bar.lua`, `settings` for `apps/settings.lua`) it shows how yours
differs from the shipped one as `diff -u` does, shipped first, and with
`--print` it prints the shipped one, so `callia --defaults bar --print >
~/.config/callia/bar.lua` takes you back to it. It exits 0 when nothing
differs, 1 when something does, 2 on trouble.

For an editor, callia writes `.types/` into the directory on every start:
annotations for [lua-language-server](https://luals.github.io/) of every
widget and its properties, the services, `style`, `theme`, and the `ui` and
`conf` modules, so a component gets completion, hover docs and warnings as
it's written. `.luarc.json` points the server at them; it's written only
when there's none, so yours stays yours. `.types/` is callia's: edits there
are lost at the next start.

One callia runs per Wayland display: a second one says so and exits.
`callia msg NAME WORD...` hands the words to the running callia's `NAME.lua`
(its `callia.on_message`), and exits 0 when it took them, 1 with why on
stderr when it didn't (callia isn't running, there's no such component, it
has no `on_message` or failed in it). With no words it only checks that the
component is loaded. dwl's Super+D runs `callia msg launcher toggle`, and
`run` when that fails. The bar's status chips all open their panel on a
click and do their quick switch on a right-click. The volume chip opens the sound panel
(`callia msg mixer toggle`, or `toggle input`, `apps`, `devices` for a tab),
its Bluetooth chip the Bluetooth panel on a click (`callia msg bluetooth
toggle`), its network chip the Wi-Fi panel (`callia msg wifi toggle`), and
its bell the notification history (`callia msg history toggle`, or `notify
history`; `callia msg history dnd on` or `off` sets do not disturb). A right-click turns do not disturb on and off on the bell, Bluetooth
and Wi-Fi on and off on theirs, and mutes on the volume chip. The panels take the keyboard once clicked, so typing goes on to
the window until then; a click outside, or Escape, closes them. They sit
below the bar rather than over it, so a click on the bar closes them and
still does what it does: another chip's panel opens in the same click.

**Notifications:** callia owns `org.freedesktop.Notifications` on the
session bus (spec 1.2, with actions, markup, links, images and
persistence) and `org.desk.Notify` beside it, which `notify dnd`, `notify
history` and `notify clear` use. It asks for the name in a queue: with
another server running (mako, dunst, an older notify) it says so and takes
over when that one quits. Cards come in at the top right; the pointer over
them holds their timers; a click runs the default action or dismisses, a
middle click dismisses one and a right click all. What expires goes to
the history unread; what's dismissed goes there read. Do not disturb sends
everything but critical ones straight to the history, and is kept in
`~/.local/state/callia/notifications`. The history lives as long as callia
does. Level popups (the `value` hint, as vol and `notify osd` send) are
taken and left to the OSD, which shows the same changes from the services.
A notification whose `category` hint names a screenshot (shot sends
`x-desk.screenshot`) shows its image at full card width, in the history
too.

**Passwords for root (polkit):** callia is the session's polkit
authentication agent, so `pkexec`, Settings' Apply and anything else asking
polkit for root get a password dialog (`polkit.lua`): what's asking, who's
answering, the password, Cancel or Escape. polkit's own helper checks the
password, through its socket (polkit 126 and later) or the setuid helper;
callia only passes it along and keeps nothing. The helper starts when the
password is given, so a dialog cancelled before that isn't a failed login
for `pam_faillock`. Only polkitd may call the agent. When another agent
already has the session, callia says so on stderr and leaves it be;
`CALLIA_NO_POLKIT=1` keeps it from registering.

- **Saving a file reloads that component** and nothing else. Adding a file
  loads it; removing or renaming it away closes it.
- **A component that fails keeps its last working version on screen** with
  an outline in the palette's urgent color, and a panel at the top right of
  the focused output, below the bars, names the file and the error, such as
  `bar.lua:12: '}' expected` or `bar.lua: Layer > Row > Text: unknown
  property "colr"`. The panel stays 5 seconds, with a bar along its bottom
  that shrinks as the time runs out, then fades; each new failure shows it
  again. The outline stays until the file loads. Errors go to stderr too.
  An error in a timer or a callback shows the same way, once per distinct
  message, and the component keeps running.
- **Limits:** loading, each build and each callback are stopped after 50 ms
  (`while true do end` can't hang the shell), and a component may use 64 MiB.
- **The palette** is wall's (`~/.cache/wall/colors.conf`). When it changes,
  bindings that read `theme` build again; a file that read `theme` outside a
  binding (as `pill` below does) runs again from the start.
- **`callia.conf`**, beside the components, is read at start and on save:

  ```ini
  [animation]
  # 2 is twice as fast; from 0.05 to 20.
  speed = 1
  # false: everything jumps straight to its value.
  enabled = true
  # expressive: a little bounce as things land; standard: they settle calmly.
  springs = expressive
  # Each kind of motion, off by itself (Settings, Animation): panels growing
  # out of what opened them, selections travelling, shapes morphing, wavy
  # lines and the dancing bars, numbers rolling. Components read them as
  # style.animation.opening and so on.
  opening = true
  travel = true
  morph = true
  waves = true
  rolling = true

  [font]
  # theme.sans and theme.font.
  sans = Google Sans Flex, Roboto Flex, Nunito, Rounded Mplus 1c, NanumGothic, Noto Sans CJK JP, Noto Sans
  mono = JetBrains Mono, monospace

  [style]
  # dark, light, or auto: light from sunrise to sunset where the time
  # zone is (tzdata's zone1970.tab, else zone.tab), or from `light` to
  # `dark` when they're set (07:00 and 19:00 when the zone has no place).
  # The portal's colour scheme follows it, so GTK, Qt and Firefox do too.
  mode = dark
  # light = 07:00
  # dark = 19:00
  # Frosted glass where only the wallpaper is behind (the bar).
  glass = true
  # The glass's tint, 0 clear to 1 solid.
  tint = 0.32
  # How blurred the wallpaper behind the glass is, 0 to 1.
  blur = 0.35
  # Solid surfaces: panels, cards, the launcher, the OSD.
  opacity = 0.97
  # Movement without bounce; shapes jump, panels fade instead of growing.
  reduced_motion = false
  # Corner rounding, 0 square to 2 twice as round.
  roundness = 1
  # Buttons that destroy something; left out, the scheme's error colour.
  # danger = #d93a3f

  [login]
  # Your wallpaper and colours copied to /var/lib/login/USER/ for the
  # login screen (when that folder is yours). false empties it.
  share = true

  [style]
  # livia blurs what's behind callia's surfaces (livia.conf's [effects]
  # blur = callia): glass then shows the windows behind it, not the
  # wallpaper blurred ahead of time, and the launcher, dashboard, clipboard
  # and cheatsheet turn glass too. Settings › Appearance › Glass sets both.
  compositor_blur = false
  # Glass for each kind of surface, under glass (all true by default): the
  # bar (with its background = glass) and the dock over the wallpaper; the
  # panels, notification cards, launcher and the OSD over the windows, with
  # compositor_blur.
  glass_bar = true
  glass_dock = true
  glass_panels = true
  glass_notifications = true
  glass_launcher = true
  glass_osd = true

  [bar]
  # floating (one bar along the edge, a gap from it), island (each capsule
  # apart, the wallpaper between them) or latch (against the edge, the full
  # width, its inner corners curving into the screen's sides). Before 1.7.2
  # this was layout = island (now floating) or capsules (now island); an
  # old layout is still read while there's no style.
  style = floating
  # top, bottom, left or right: in livia's floating mode; tiling keeps the
  # top. On a side the bar is a column.
  edge = top
  # What's where, one line per section, a capsule in brackets: the modules
  # are workspaces, clock, media, bell, bluetooth, network, volume,
  # battery, title (the focused window's), keyboard (livia's layout),
  # resources (processor and memory), netspeed, weather and power. A module on its own is a capsule of its own. Left out, the
  # sections follow the on and off keys below.
  start = workspaces
  centre = clock
  end = media (bell bluetooth network volume battery)
  # Its thickness (24 to 64), gap from the edge and corner radius
  # (floating, island), latch's inward corners, and whether a latched bar
  # rounds the screen's other corners too, so the desktop looks framed.
  thickness = 34
  gap = 6
  radius = 17
  fillet = 14
  corners = false
  # solid, glass (frosted over the wallpaper; [style] glass sets the
  # default) or none; a latched bar is solid. The space between capsules,
  # the status icons' size.
  background = solid
  spacing = 8
  icon_size = 16
  # Its colours: surface, or primary, secondary or tertiary (the scheme's
  # container, which fills it over glass too).
  theme = surface
  # A look per module: the workspaces as expressive shapes, dots (the one
  # in view a pill 1.5 dots long), numbers or numbered pills; the clock
  # plain, in a pill, or with its hours in the accent; the battery as its
  # icon, a capsule filling with the level, or a ring.
  workspaces_style = expressive
  clock_style = plain
  battery_style = icon
  # A card beside the bar while the pointer rests on the clock, battery,
  # network, volume or what's playing; hover_clock, hover_battery,
  # hover_network, hover_volume, hover_media each one's own.
  hover_cards = true
  # What a click on each module does: panel (its own: the calendar, the
  # notifications, the Bluetooth or Wi-Fi menu, the mixer), dashboard or
  # none; click_clock, click_bell, click_bluetooth, click_network,
  # click_volume, click_battery, click_media. right_MODULE the same for a
  # right-click, with switch (do not disturb, Bluetooth, Wi-Fi, mute, the
  # next track); scroll_volume, scroll_media, scroll_workspaces true or false.
  click_network = dashboard
  right_network = switch
  # The weather module's place, for wttr.in; empty for where the
  # connection seems to be. Asked every half hour, only while it's on the bar.
  weather_place =
  # Before workspaces_style: each workspace's number in its dot.
  workspace_numbers = false
  # 24 or 12, and whether the clock shows seconds.
  hours = 24
  seconds = false
  # The date always beside the time.
  date = false
  # Today's next event beside the time ("Stand-up in 12 min").
  next_event = false
  # At least how many workspaces (ones past it show once something is on
  # them).
  workspaces_shown = 5
  # What's playing: island (a pill at the top that grows into the player),
  # bar (a chip in the bar) or off (only in the dashboard).
  media = island
  # The numbers beside the speaker and the battery (not on a side).
  volume_percent = true
  battery_percent = true

  [dock]
  # livia's floating mode only. Desktop IDs, in order, separated by spaces.
  pinned = firefox org.gnome.Nautilus foot
  # always (windows keep clear of it), covered (slides away while a window
  # is over it) or auto (hidden until the pointer touches its edge).
  show = always
  # bottom, left or right; pill (as long as what's in it) or full (the
  # whole edge); where the pill sits along it: start, center or end.
  edge = bottom
  shape = pill
  align = center
  # Its app icons, 24 to 64 pixels; its gap from the edge, for the pill.
  icon_size = 36
  # How much the icon under the pointer grows, as a lens, its neighbours
  # less (1 to 2; 1 is off). Not with titles.
  magnify = 1.5
  # An app's icon while it starts (until its window opens, at most 6 s)
  # and three times when a window of it wants attention: hop, wiggle or off.
  bounce = hop
  # Resting on a running app shows its windows as live thumbnails (livia);
  # a click on one focuses it. false: only the tooltip.
  previews = true
  # Full width: the radius of its inner corners, curving into the screen's
  # sides (it's solid then, as the latched bar is).
  fillet = 14
  # Widgets at the dock's end, slots separated by spaces; several joined
  # by + share a slot, paged with the wheel: player (its cover plays and
  # pauses) and clock. A path among the pinned (~/Downloads) is a folder:
  # a click opens its twelve newest files as a stack.
  widgets =
  gap = 8
  # A running app's windows as dots (one each) or a line.
  indicator = dots
  # Each running app's title beside its icon (a bottom dock).
  titles = false

  [notifications]
  # Seconds a card stays, cards on screen at once, entries the history keeps.
  timeout = 4
  max_visible = 4
  history = 100
  ```

  Comments go on lines of their own: a `#` after a value is part of it.
  `[animation]`, `[font]` and `[style]` are callia's; any other section
  belongs to the components (`[bar]` to bar.lua, `[dock]` to dock.lua, `[notifications]` to
  notifications.lua), which read it with `conf.get` (below). Saving one
  runs the components again.

  The bar can be arranged on itself: Super + E's Bar, "Arrange the bar" in
  its menu, or `callia msg bar edit`. Each module shows a handle: drag it
  along the bar (a mark shows where it goes), onto another module's capsule
  to share it, or off the bar to take it out; click it for its options in
  the side sheet (barsheet.lua), which also adds modules and sets the style
  and edge. The grip at its start drags the whole bar to another edge. The
  dock's pinned apps drag into another order meanwhile. Done (or Escape in
  the sheet) ends it; each change is saved to `[bar]` as it's made.

  `[style]` is the look every shipped component shares, through `style`
  (below); saving it redraws them all.

  Each is a list of font families, the first one installed winning.
  Characters it lacks (Japanese, Korean, Chinese, emoji, …) come from
  whatever installed font has them, through fontconfig, so CJK text needs
  only a CJK font installed (`noto-fonts-cjk`). The default puts Google
  Sans Flex first (the `google-sans-flex` recipe, or from Google Fonts into
  `~/.local/share/fonts`): a variable font whose weight, width and
  roundness `Text` sets and animates. Roboto Flex is next, then Nunito
  (`ttf-nunito`), M PLUS Rounded 1c for Japanese and Nanum Gothic for
  Korean, then Noto. The shipped components use
  `theme.sans`; saving the file rebuilds everything with the new fonts.

`callia check FILE...` warns where a component gets the design wrong by
hand: a colour written out (`"#d93a3f"`), the old palette's roles
(`theme.accent`, `theme.urgent`, …), and a `spring {}` or a timed
`ease {}` in a component (outside `lib/`; a linear one, a spinner's, is
fine), where the style's motion (`style.quick`, `style.slide`,
`style.soft`, `style.fade`, `style.fade_late`, `style.spin`) or
`ui.motion` follows the Animation page. Each with its line. It exits 1 when
it found something, so it can run before a commit.

`--snapshot` draws one component offscreen into a PNG, without a compositor
(through Mesa's surfaceless EGL), and exits: for checking a component, or
callia itself, without touching the screen. A bar anchored on both sides is
drawn 1280 wide unless `-w` says otherwise. A file in an `apps/` directory is drawn as
an app (its `Window` at `-w` by `-H`, which is also its `screen`), and `-d`
gives it a directory of its own to read `callia.conf` from.

### Apps

`callia app NAME` runs `~/.config/callia/apps/NAME.lua` as an app: a window
of its own, in a process of its own, beside the shell. In an app, `screen.width` and
`.height` are its window's, so a page can lay itself out by them. Its file returns a
`Window` where a component returns a `Layer`, and everything else is the
same: widgets, states, services, `style`, reloading on save.

```lua
return Window {
  title = "Settings",           -- Can be a binding.
  app_id = "callia.settings",    -- What the compositor's rules match.
  size = { 760, 540 },          -- To start at, when the compositor leaves it to the app.
  min_size = { 520, 400 },
  Column { self = "stretch", background = style.surface, ... },
}
```

An app gets its own arguments as `callia.args`: `callia app cal FILE.ics`
has `callia.args[1]`.

**Calendar** (`callia app cal`, or "Calendar" in the launcher, which also
opens `.ics` files) shows the month as a grid of days, from the `calendar`
service: each day's events as chips with their time, all-day and
multi-day ones as bars across the days they cover (lined up week by week),
"+N more" past what fits, which lists the day in a side sheet. A click on
an event opens it there, to change its title, place, notes or calendar
(Return keeps what's typed) or delete it (Delete too, with Undo); Ctrl+Z
undoes the last change. **Week** and **Day** (the header's buttons, or M,
W, D) show the hours as a grid under a row of the all-day events, opened at
the morning, with the time now as a red line and events that overlap side by
side: drag across the hours to make an event (a sheet asks its title, all
day or not, place, notes, calendar), drag one to move it, to another day of
the week too, or its foot to change its length, by quarters of an hour; a
double-click on an hour, the all-day row or a day of the month makes one
there. A change to a repeating event (moving, resizing, renaming, deleting)
asks which: this one, this and the ones after it, or all of them. The
sheet's repeat row sets the rule (every day, weekday, week on that day,
month on that date or that weekday, year, or a custom `RRULE`) and its end
(forever, N times, until a date). The sidebar has today's agenda and the
collections, each shown or hidden by a click. The arrows, the wheel over
the month, Left and Right, Page Up and Down move by month; T or Home goes
to today. `callia app cal FILE.ics` shows a file's events alone, read only,
at its first one; `callia app cal 2026-12-15` opens at that day. Tasks
with a due date show too, from Tasks' lists: in the all-day row (or the
month's day) when they have no time, at their time when they do, each with
a round box that ticks it (Ctrl+Z puts it back; a repeating one moves on).
Dragging a timed one moves its due date; a click opens it, with Done and
Open in Tasks. The sidebar's "Tasks with a date" switch hides them all, and
each list's toggle hides its own. `callia.conf`'s `[calendar]`: `week_start` (`monday`, or
`sunday`) and `clock` (`24`, or `12`).

**The clock's panel** ([shell/calendar.lua](shell/calendar.lua)): a click on
the bar's clock (or `callia msg calendar toggle`) drops it under the clock.
The month, each day with something on marked by up to three dots in its
calendars' colours, and the agenda of today and tomorrow: events (the one
on now tinted, past ones faded) and tasks due. The arrows or the wheel over
the month move it, the date goes back to today; a click on a day shows its
agenda instead, a second click (or Return) opens cal at that day, a click on
an event opens cal there and a task opens Tasks. Left and Right move the
day, Escape closes it. `[bar] next_event = true` puts today's next event
beside the time.

**Files** (`callia app files [FOLDER]`) is the file manager being moved
from files' C onto callia ([docs/files-callia-roadmap.md](../docs/files-callia-roadmap.md);
until it's done, `files` is still the C one). So far (0.4, its first part): a folder in a
list (name, size and modified; folders' sizes counted in the background) or
in icons, with thumbnails of images; folders first and then files, by name
in natural order (`file2` before `file10`), or by size or date from the
column headings. Folders are drawn as folders in their hue (Downloads,
Pictures, Music and the rest each their own), files as their kind's symbol
on a tile. The sidebar has the places, bookmarks and drives (how full each
is), the C one's order; drag its edge to resize it, narrow, to a rail of
icons. Tabs sit over the toolbar, the active one joined to it; the toolbar
has back, forward and up, the path as crumbs (a click on its empty part, or
Ctrl+L, types a path, the folders there suggested, Tab takes the first),
search in the folder, list or icons, split and details. Chips filter by
kind when a folder holds more than one. Split (F3) shows two folders side by side in a tab, each with its own
header and history, the swap button trading them; the details panel
(Alt+Enter) shows what's chosen, or the folder: a preview, its size, where
it is, its dates, owner and permissions, and what opens it. The folder is
watched: what's added fades in and what goes fades out, in place. A click
chooses one, Ctrl+click adds or takes one away, Shift+click chooses from
the last one to there, a drag from empty space draws a rubber band, Ctrl+A
chooses all, and typing letters jumps to the first name starting with them.
A right click opens a menu for what's chosen (Open, Open
with and its applications, Run for an executable, Copy path, Add to
sidebar, Properties), for the folder (New folder and file, hidden files,
sorting, the view, Add to sidebar) or for a place in the sidebar; Open
with's "Other application…" lists every application in a side sheet, and
"Always use for this kind of file" makes it the default
(`~/.config/mimeapps.list`). Bookmarks go in GTK's file, so GTK's dialogs
show them too. The mouse's side buttons go back and forward. Things
change: F2 renames in place, New folder and New file start renamed, Delete
moves to the trash and Shift+Delete deletes for good (asked first), as
Delete does in the trash, whose menu restores and empties it; Ctrl+X,
Ctrl+C and Ctrl+V cut, copy and paste (in files only, for now), a split's
other pane takes a copy or a move from the menu, and Ctrl+Z undoes the last
change. Copies, moves and deletes are jobs in `fs`'s worker, one at a time:
the running one is a card at the foot of the sidebar (a ring in the rail)
with its percentage, speed and time left, pause and stop, the rest behind
it; a name that's taken asks in a side sheet with both side by side. Only
home, the trash and `[safety] writable` may change. It reads
and writes the C files' settings, sizes and per-folder views
(`~/.config/files/files.conf`, `~/.local/state/files/`). Keys: Up, Down
(and Left, Right in icons), Page Up and Down, Home and End choose; Return
opens; Backspace or Alt+Up goes up, Alt+Left back, Alt+Right forward,
Alt+Home home; Ctrl+T, Ctrl+W, Ctrl+Tab, Ctrl+Shift+Tab, Alt+1 … 9 for
tabs (a middle click closes one, or opens a folder in one); Ctrl+F search;
Ctrl+H hidden files; Ctrl+1 and Ctrl+2 list and icons; Ctrl+plus, minus,
0 and Ctrl+wheel zoom, crossing from one view to the other at the ends;
Ctrl+Shift+N a new folder; F2 rename; Delete, Shift+Delete; Ctrl+X, C, V
and Z; F5 refresh; F9 the sidebar; Shift with the
moving keys chooses as it goes; Menu or Shift+F10 the right-click menu;
Ctrl+Q quits.

**Tasks** (`callia app todo`, or "Tasks" in the launcher) keeps to-do lists
in the same store: each list a collection that holds tasks (those that
hold only tasks first, then calendars that take both), with how many are
left in the sidebar and New list to make one; above them the smart lists,
Today, Upcoming (the next 7 days), Overdue and All, across every list. The
field at the top adds (Return adds and keeps it; Ctrl+N goes to it), in
plain words: `buy milk tomorrow 17:00 #home !!` is "buy milk", due tomorrow
at 17:00, tagged home, medium priority (`!!!` or `p1` high, `!!` or `p2`
medium, `!` or `p3` low). It reads today, tomorrow, tonight, weekdays
(`fri`, `next fri`), next week or month, the weekend, `in 3 days` (weeks,
months, hours, min), `15 dec`, `dec 15th`, `15/12`, `2027-01-31`, and
times (`17:00`, `5pm`, `at 9`, noon); what it took shows under the field as
you type. A task's row has when it's due (red once it's late), its tags,
its subtasks done of all, and a flag for its priority. The header sorts
by hand, by due date or by priority. A task's box ticks it, and
done ones fold under Done, which Clear empties (a second click sure, then
Undo). A click selects a task: its title turns into a field in place
(Return keeps it), and a pane beside the list has its due date (typed in
words, or Today, Tomorrow, Next week; × clears it), priority, tags,
subtasks (`RELATED-TO`, one level, shown under their task), notes, its list
as chips, Done and Delete (with Undo; its subtasks go with it). A task
repeats when typed so (`water plants every 3 days`, `bins every mon`,
`stand-up every weekday 9:30`, daily, weekly, monthly, every other week),
or set in the pane's Repeat field (the same words); ticking it moves it to
its next due date and keeps it open (a card says when, with Undo), a
`COUNT` one less, the last one done.

**Quick add** ([shell/todo.lua](shell/todo.lua)): `callia msg todo add`
(livia's Super+Shift+T), or `callia msg todo add LIST`, opens a field over
everything. The same plain words, what it took shown under it; Tab picks
the list, Return adds and closes, Escape closes.

**From scripts**: `callia todo add [-l LIST] TEXT...` adds a task the same
way (to the first task list, or LIST by its name or folder), `callia todo
list [LIST]` prints the open ones with the start of each one's ID, and
`callia todo done ID` ticks one (a repeating one moves on). They write the
files themselves; a running todo or cal shows the change at once. Its handle drags it: up and down to
order the list (`X-DESK-ORDER`), onto another list in the sidebar to move
it there. A task with a due date shows on the calendar too.

callia also ships **Settings** (`callia app settings`, or
"Settings" in the launcher), a page for each part of the desktop, and a
search over all of them at the top of its sidebar (Ctrl+F): every setting's
name and what it does, as the pages make them; a result opens its page,
scrolls to it and lights it a moment. Below 1100 px of window the sidebar folds to a rail
of icons (or by its button, kept between runs); a font is picked in a side
sheet that pushes the page aside, not in a pop-up. What can be undone (the wallpaper, a
font, the pointer) says so in a snackbar at the bottom, with Undo.

- **Appearance:** the colours as the page's pane (dark, light or auto;
  the scheme's variant, tonal spot, vibrant, expressive, neutral or
  monochrome, from wall.conf, each with its colours, and a small window
  drawn in the one under the pointer to try it on), frosted glass and
  reduced motion as tiles, the glass's tint and blur while it's on, panel
  opacity, corners and the fonts (`callia.conf`).
- **Bar and dock:** the bar's style (floating, island, latch), its edge,
  what's in each section and which modules share a capsule, its sizes and
  background, workspace numbers, the clock's hours and seconds; the dock
  (`callia.conf`'s `[bar]` and `[dock]`).
- **Notifications:** do not disturb, how long cards stay, how many show at
  once, how much the history keeps (`[notifications]`).
- **Wallpaper:** the wallpaper itself as the page's hero (its fit, its
  colours, Choose to open the picker; the next few in the folder beside it,
  a click away), then how the next one comes in as a pane (any, the
  subject's, the simple ones or sand as chips, each one as a grid that
  names what it does under the pointer, a preview playing it over and over,
  and the length), the picker's style as four cards (accordion, wall, depth
  or sand), and the rest as rows: the fit, the background around it, the
  folders (wall's selection and `wall.conf`; the transition and the style
  in `callia.conf`).
- **Windows:** how new windows are arranged, title bar height, gaps and
  borders, and the pointer: its theme (the installed XCursor themes, in a
  side sheet) and size (`livia.conf`, which livia reads again on save).
- **Login screen:** the chosen theme as the page's hero, drawn by the
  greeter itself (`callia greeter --check`) from copies of what Apply
  writes, with what's in use or waiting, Revert, "Try it" and Apply in the
  row under it; the installed themes as cards, the one under the pointer
  tried on in the hero; the chosen one's options as fields (read from the
  comments in its `theme.conf`), who's listed, the session, autologin and
  Num Lock. Apply puts them in `/etc` through `login-theme apply` and asks
  for the password once. Sharing your wallpaper and colours, and your
  picture, need no password: they're `callia.conf` and your folder in
  `/var/lib/login`.
- **Screenshots:** the folder, the clipboard, the notification, opening
  each one, the pointer (`shot.conf`).
- **Devices:** the sound, Bluetooth and Wi-Fi panels.

It writes each file as you change things, keeping your comments and
whatever it doesn't show, and follows the files, so a change made in an
editor shows there too.

Closing the window ends the app. An app follows its own file and
`callia.conf`, so the shell's look changes reach it too. It holds none of
what only the shell may: the notification server, the wallpaper and wall's
socket, Bluetooth's pairing agent and `callia msg`. It sees the wallpaper
all the same, read only: `wallpaper.path`, `.image` and `.map` are the one
wall last set (read when the app starts), and `wallpaper.list()` and
`.thumbnail()` work as in the shell, without cutting subjects out (the
shell does that). The shipped apps are
written to `apps/` like the shipped components, and updated the same way.

### The greeter

`callia greeter [-t THEME]` (a theme's name, or its folder as a path:
`-t ./mine`) is the login screen, run by login's wrapper
inside `livia --greeter`. It runs one theme's `main.lua`, by default the
theme `/etc/login.conf` names in `/usr/share/login/themes/`. The theme runs
in a sandbox with the `greeter` table (greetd's conversation, in
[greetd.c](greetd.c)), and a built-in fallback
([greeter/fallback.lua](greeter/fallback.lua)) takes over if the theme
fails. It holds none of the shell's services. It runs the theme again when
its options change (`theme.conf.user`, `/etc/login.conf.d/`), not when its
Lua does. `callia greeter --test` runs it in a window of the session
instead, with made-up users and a pretend login, reloading as it's
saved; `--check` runs it offscreen in each state it can be in and says
what's wrong (`login-theme` wraps both). Writing a theme is in
[docs/login-themes.md](../docs/login-themes.md).

In a session, callia shares the user's look with the login screen
([share.c](share.c)): it copies the wallpaper into `/var/lib/login/USER/`
with a `look.conf` naming it and holding the palette. It does this at
start and on every change of wallpaper or palette, deleting the old copy
once the new one is in place.

## Writing components

A component is a Lua file that returns one `Layer`. Widgets are functions
that take a table: properties by name, children in order.

```lua
return Layer {
  anchor = "top", height = 28, exclusive = true,
  background = callia.alpha(theme.background, 0.9),
  padding = { 0, 6 },

  Row {
    gap = 6,
    Text { "callia", bold = true, color = theme.accent },
    Spacer {},
    Text { function() return clock.format("%H:%M") end },
  },
}
```

### Widgets

| Widget | What it is |
|---|---|
| `Layer` | The surface: the root, and only the root. Lays its children over each other, stretched to fill it |
| `Box`, `Stack` | Children over each other, centered by default |
| `Row`, `Column` | Children side by side, or one under another |
| `Spacer` | Empty space that grows (`grow = 1`) |
| `Text { "text" }` | Text: one line, or wrapped, with markup and links |
| `Icon { "wifi" }` | A Material Symbol by name ([fonts.google.com/icons](https://fonts.google.com/icons) lists them), or any character of the icon font |
| `Image { "~/path.png" }` | A PNG, JPEG or SVG; or a video (MP4, WebM, MKV, MOV, M4V, AVI, GIF), played muted and looping through FFmpeg, paused when nothing has drawn it for half a second |
| `Arc { from = 0, to = 0.7 }` | A ring's stretch, as a gauge: turns from the top, clockwise, with round ends; wavy with `amplitude` |
| `Wave { progress = 0.6 }` | Material's wavy progress line: wavy to `progress`, a flat track after |
| `Input { value = ..., on_change = ... }` | A one-line text field |
| `Scroll { ... }` | A column taller than the room it has, scrolled by the wheel or touchpad; clips its children. In a column with too much in it, a Scroll without a `height` gives up room and scrolls the rest |
| `List { ... }` | A column whose children come in, go out and move to new places animated (give each an `id`) |
| `Popup { ... }` | A column in a popup of its own, next to the widget it's in: a menu |

A child can be `nil` or `false`, anywhere in the list (`{ icon or nil,
label }` keeps the label), so `muted and Icon { … }` works, or a
function (a binding) that returns a widget, `nil`, or a list of widgets.

A menu is a `Popup` that's there while a state says so:

```lua
local open = state(false)

Box { on_click = function() open.value = true end,
  Text { "Menu" },
  function()
    if not open.value then return nil end
    return Popup { place = "below", on_close = function() open.value = false end,
      Row { on_click = function() open.value = false ... end, Text { "Rename" } },
    }
  end,
}
```

It isn't laid out where it is: it shows in a popup surface, on the
`place` side of the widget it's in (`below`, `above`, `right`, `left`) and
`offset` away (6), lined up with its start, `center` or `end` along that
side (`along`, `start` by default), or at the pointer where it opened (`pointer`, for a
right-click), flipped or slid to stay on screen. `passive = true` makes it
only shown, as a tooltip: it takes no keyboard and no grab, the pointer
goes through it, and a press outside it isn't spent closing it. `hover = true` (with or without `passive`) is the same but takes the pointer: a card shown while something is hovered, which the pointer can move into and use (the bar's hover cards). It grows and shrinks with
what's in it, plays its `enter` and `exit`, and its widgets' handlers and
hover work as anywhere else. A click outside it, scrolling outside it,
Escape, or the compositor calls `on_close(why)` (`"outside"`, `"scroll"`,
`"escape"`); it stays until the state says otherwise. A press or a scroll
outside only closes it, so pressing what opened it again doesn't open it
again, and a list doesn't carry its button away from under it. While it's open its surface has the keyboard.
One at a time on a surface; a Popup inside a Popup isn't shown.

A long list goes in a `Scroll` of items, which builds only the rows near
what shows, so thousands cost no more than a screenful:

```lua
local function row(app, i)   -- At the top of the file: the same function each build.
  return Row { padding = { 0, 12 }, Text { app.name } }
end

Scroll { grow = 1, gap = 2, items = apps, row = row, row_height = 36,
         key = function(app) return app.id end }
```

`items` is a list (or a binding giving one); `row(item, i)` returns that
item's one widget, `row_height` high; `key(item)`, a string or number of its
own, follows the item where it moves (without it, an item is its place).
Each row is a scope: it's built again when the item, `row` or something it
read changes, so keep an item's table the same while it doesn't change.
`start = i` opens it at item `i` (two rows above it show), as the font
picker opens at the font in use; it applies when the Scroll first shows.
`follow = i` keeps row `i` in view, built or not: when it changes, the
Scroll scrolls just far enough to show it (the wallpaper picker's wall
follows the chosen tile's row). A Scroll with `items` takes no other
children.

### Properties

Every widget:

| Property | Value |
|---|---|
| `width`, `height` | Logical pixels; from the content when left out |
| `min_width`, `min_height`, `max_width`, `max_height` | Limits |
| `grow` | Share of the free space along the parent row or column |
| `padding` | A number, or `{ vertical, horizontal }`, `{ top, horizontal, bottom }`, `{ top, right, bottom, left }` |
| `gap` | Space between a row's or column's children |
| `align` | Children across the main axis (a box: both): `start`, `center`, `end`, `stretch` |
| `justify` | Children along the main axis when nothing grows: `start`, `center`, `end`, `between` |
| `self` | This widget's own `align`, overriding the parent's |
| `background` | A color |
| `gradient` | `{ "#from", "#to", angle = 90 }`, in place of `background`; 0° runs left to right, 90° top to bottom |
| `radius` | Corner radius: a number or `{ top-left, top-right, bottom-right, bottom-left }` |
| `shape` | One of Material 3 Expressive's shapes in place of the rounded rectangle, filling the square of the widget's shorter side: `circle`, `pill`, `square`, `diamond`, `triangle`, `pentagon`, `hexagon`, `cookie4`, `cookie6`, `cookie7`, `cookie9`, `cookie12`, `clover4`, `clover8`, `flower`, `sunny`, `very_sunny`, `burst`, `soft_burst`, or `rect` (the rectangle `radius` makes). Drawn by distance, with its border and shadow. With `animate = { shape = … }` a change morphs from one to the other, `rect` included; a change during a morph starts from the nearer of the two |
| `border`, `border_color` | Width inside the edge, and its color (the palette's `border_active` by default) |
| `ring`, `ring_color` | Selection: a ring this wide standing 2 pixels outside the edge, following the corners and the shape; primary by default. `ring = 2.5` is the chosen card or swatch |
| `border_dash` | A dashed border: `6` for dashes and gaps of 6, or `{ dash, gap }`; the dashes are spaced evenly, a whole number to each quarter |
| `opacity` | 0 to 1, multiplied down the tree |
| `clip` | `true` cuts the children to this widget's shape: its rounded corners, through its transform (two nested shaped clips at most; one further out cuts to its box) |
| `shadow` | `{ x = 0, y = 2, blur = 8, spread = 0, color = "#00000059" }`, each optional; follows the radius |
| `translate_x`, `translate_y` | Drawn moved by this much; layout doesn't see it |
| `scale`, `rotation` | Drawn scaled, and turned by degrees, about the widget's center; children follow |
| `origin_x`, `origin_y` | What `scale`, `rotation`, the skews and `tilt` turn about, as fractions of the widget: 0.5 and 0.5 (the center) by default; `origin_x = 1, origin_y = 0` grows a dropdown out of its top-right corner |
| `skew_x`, `skew_y` | Slanted by degrees (±80): `skew_x = -12` makes a parallelogram |
| `tilt`, `perspective` | Turned by degrees (±90; at 90 edge on, gone) about the vertical axis, in perspective: the near edge grows. `perspective` is the eye's distance, 1000 by default |
| `reveal`, `reveal_x`, `reveal_y` | 0 to 1: shows only a circle that grows from (`reveal_x`, `reveal_y`), fractions of the widget (the center by default), until at 1 it covers it; with `enter = { reveal = 0 }` it opens as a growing circle |
| `id` | A name that keeps a widget's animation when its place changes, as in a list |
| `travel` | A name that makes the widget one thing wherever a build puts it: when the widget of that name was drawn elsewhere (in another parent, at another size), its edges spring from there. See [Animation](#animation) |
| `animate`, `enter`, `exit` | See [Animation](#animation) |

`Text`: `text` (or the first entry), `font` (a fontconfig pattern, default
`theme.font`), `size` (pixels, default `theme.font_size`), `color` (default
`theme.on_surface`), `bold`, `italic`; a variable font's axes: `weight`
(100 to 1000, `bold` is 700; a font without the axis gets its nearest
face), `stretch` (its width, a percentage), `round` (0 to 100) and `axes`
for any other, `{ opsz = 36, GRAD = 50 }` (an axis the font lacks is
ignored). `weight`, `stretch` and `round` animate, the weight in steps of
20, so an animation renders each step once and the rest come from the
cache; over more than one line: `wrap`
(break at its `width`, or `max_width`, or narrower if its row has no more
room: a wrapping `Text` without a `width` gives way so the widgets beside it
stay in sight; `ui.row`'s title and subtitle wrap this way), `max_lines` (cut with `…` past
that many) and a newline in the text; `markup` (`<b>`, `<i>`, `<u>`,
`<a href>` for http, https and mailto, `<br>` and entities; other tags are
dropped with their text kept), `link_color` (default `theme.primary`), and
`on_link(url)` for a click on a link (the pointer shows a hand over one).
`marquee` (`true` for 30 px a second, or the speed): on one line, when it's
wider than its `width` or `max_width`, it rests at its start for 1.6 s, then
moves left until a copy following 40 px behind is where it began, and again,
its ends faded; the surface draws every frame only while one moves. Not with
`wrap`, `max_lines` or `markup`. The player's titles use it (cut with `…`
with reduced motion).
`Icon`: `icon`, a Material Symbol's name (`"wifi"`, `"battery_5_bar"`;
a name it doesn't know is an error) or a character, `font` (default
`theme.icon_font`: Material Symbols Rounded, then the Nerd Font for
older characters), `size` (the symbol's drawn size: a named one gets a
box 1.2 times larger, as Material draws a 20 px symbol in 24), `color`,
`fill` (0 outlined to 1 filled, for the active state; animates),
`weight` (its stroke, 100 to 700; animates); the optical size follows
`size`. `Image`: `path` (or the first entry),
`fit`: `contain` (default), `cover`, `fill`, `center` (the image's own pixels, one to one with the output's, centered), or `screen` (the image covers the whole output, and the widget shows the part of it that's behind it: frosted glass with `wallpaper.soft`; it has no size of its own, so give it one or `self = "stretch"`). `previous`, `map` and `progress` (0 to 1, animatable) draw a transition from `previous` to it while `progress` is below 1, for `cover`, `fill` and `screen`. `transition` says which, each starting from `map`'s subject (`wallpaper.map`'s kind of image; without one, a blot in the middle): `ink` (the default, and it needs `map`: the edges sketched first, then the image spreading in by the reveal times behind a rim of liquid glass, the picture bending and its colours splitting along the moving edge, lit on one side), `dust` (the subject flashes white, the old one goes dark, and grains gather from the subject outward, white, then coloured, settling into the picture), `sketch` (the subject outlined in strokes, filled black with its lineart in white, painted in patches, flat tones first; then the old one folds away into the distance and the background comes up), `pencil` (blue construction lines on the subject, then a slanted sheet sweeps across: pencil lines on paper, flat paint, the picture), `cutout` (a thin line traces the subject, it fills with flat colour from the top down, the picture comes down over that, then a dark slab sweeps the background in), `lift` (the subject rises out first with its shadow, the rest grows in behind), `watercolour` (the old one washes to paper, the new one bleeds in from the subject, its edges pooled), `focus` (all goes soft; the subject comes into focus first over bokeh, then the background), `spotlight` (the lights go down, a beam sweeps in and settles on the subject, then the lights come up), `silhouette` (the subject black and backlit, colour fills it from inside, the background dawns), `neon` (the subject's outline flickers on as a neon tube, then everything lights up), `hologram` (the subject projected in blue scan lines from the bottom up, then solid), `halftone` (printed in big CMYK dots with an ink outline, the subject first, the dots shrinking into the picture), `glass` (set in stained glass panes and lead, the subject's first, then the picture through it) or `shadow` (the subject's shadow sweeps in first, then the subject, then the rest); the ones that aim at the subject find its middle and size from the map; or one of the simple ones, which use the two pictures alone and ignore `map`: `fade` (one into the other, both drifting in a little), `wipe` (a slanted soft edge from the left), `iris` (a circle opening from the middle), `blinds` (upright slats turning over, left to right), `pixels` (into ever larger squares and back out), `shatter` (the old one cracking into cells that shrink away), `burn` (burning away in patches with a glowing edge), `swirl` (the old one twisting away, the new one untwisting), `zoom` (the old one rushing at you, the new one coming out of the blur), `glitch` (bands jumping with split colours), `tiles` (square tiles flipping in no order), `ripple` (a ring of waves from the middle), `peel` (peeling off from a corner like a sticker) or `origami` (folding in half, in half again, and flying off), or one of sand's, the picture as grains (about 3 pixels each at 1080 lines, drawn as points in a pass of their own) that leave their places with the old picture's colours and land with the new one's: `vortex` (lifting into a tilted turning ring), `globe` (wrapped round a turning globe), `galaxy` (a flat disc turning faster at its heart), `tornado` (a funnel, wide at the top), `bloom` (the old picture streaming out in curved strands as the new one streams in) `drift` (the old one blowing away to the right, the new one in from the left), `hourglass` (the old one crumbling and pouring down, the new one piling up from the bottom), `gather` (the old one blowing away, grains spiralling in and settling, the subject first; on GLES 2 without textures in vertex shaders, from the middle out) or `shards` (cracks running out from the subject, then the old one breaking away in tumbling, falling triangles of glass). `lib/transitions.lua` names them with their lengths (the subject's and sand's about 3 s, the simple ones about 1 s), and `lib/wallshow.lua` draws the wallpaper with them, as `[wallpaper] transition` in callia.conf chooses: one by name, `subject`, `simple` or `sand` (another of that family each time), or `random`, the default (another of any each time); `[wallpaper] length` is how long it plays, `own` (the default: each its own) or seconds for all (0.2 to 20). `Arc`: `from` and `to`
(fractions of the turn, so `to = 0.25` is a quarter), `thickness` (4),
`color` (`theme.primary`), `track` (a color drawn under the whole ring, or
nil), and Material 3 Expressive's wave: `amplitude` (pixels, 0 a plain
ring; animates, so a paused one can ease flat), `waves` around (12) and
`speed`, waves a second it travels (0 still; while one travels its surface
draws every frame); its size is its `width` and `height`. `Wave`: a line
across its box, wavy from the start to `progress` (0 to 1, animates), then
after a gap a flat `track` (`theme.secondary_container`) to the end, with
round ends: `thickness` (4), `color` (`theme.primary`), `amplitude` (3;
animates), `wavelength` (32 pixels), `speed` (waves a second it travels; under 1
reads as calm). Give it the height its
amplitude and thickness need.

`Input`: `value` (what it holds: setting it, as a binding, replaces what's
typed), `placeholder` (shown while empty), `font`, `size`, `color`,
`placeholder_color`, `selection_color`, `cursor_color`, `focus` (`true`: it
has the keyboard when the surface does), `secret` (`true` shows a dot for
each character, for passwords), `on_change = function(text)` (after
each edit by the user), `on_submit = function(text)` (Enter; when there's
none, Enter goes to `on_key`), `select = { from, to }` (characters, from 0,
chosen when the field is first made: a file's name without its extension). It edits with Left, Right, Home, End,
BackSpace and Delete, Ctrl with them by words, Shift to select, Ctrl+A to
select all; a click puts the cursor there.

`Scroll`: `follow = "id"` (keep the widget with this `id` in view: the
selected row), `scrollbar` (a color, default the foreground at 28%, or
`false`), `fade` (pixels, 0 by default: the top and bottom edges thin the
content out to nothing where there's more past them, each edge's fade as
deep as it's scrolled past it up to `fade`, so it comes in as the content
starts to go under; the scrollbar doesn't fade; the shipped components use
`style.edge_fade`, 28). Its height comes from `height` or `max_height`; when the content
is taller it scrolls with a spring, and a touchpad's fling coasts. `List`
is a `Column` whose children animate by default: `animate.position`
(below), `enter = { opacity = 0, translate_y = -6 }` and
`exit = { opacity = 0 }`, each overridden by the child's own.

`Layer`:

| Property | Value |
|---|---|
| `layer` | `background`, `bottom`, `top` (default) or `overlay` |
| `anchor` | `top`, `bottom`, `left`, `right` (that whole edge), a corner such as `top-left`, `center`, `fill`, or a table of edges such as `{ "top", "left" }`. Default `top` |
| `width`, `height` | The surface's size; along an axis anchored on both sides it fills the output |
| `margin` | From the anchored edges, as `padding` |
| `exclusive` | `true` reserves the surface's thickness so windows don't cover it; a number reserves that much; -1 ignores other surfaces' zones |
| `output` | `all` (default: one surface per output), an output's name such as `eDP-1`, or `focused` |
| `namespace` | The layer surface's namespace, for compositor rules (default `callia`) |
| `visible` | `false` plays the widgets' `exit` animations, then closes the surface; `true` opens it again with their `enter` (default `true`) |
| `input` | `false` lets the pointer through to what's below (default `true`); `"shape"` takes it only on the widgets with handlers, so clicks anywhere else reach the windows below (the notification cards) |
| `keyboard` | `none` (default), `exclusive` (takes the keyboard while shown, as a launcher) or `on_demand` (when clicked) |
| `cover` | `true` follows whether a window is over the surface, as `screen.covered` (livia-mode-v1 version 5; `nil` under another compositor). The dock hides with it |

A component with `output = "all"` is built once per output: `screen.name`
is the output it's being built for (`nil` for `focused`, and outside
bindings; a `focused` Layer anchored to every edge has `width`, `height`,
`output_width` and `output_height` all its own size once the compositor
has given it one), `screen.width` and `screen.height` what callia's bars leave of
it and `screen.x` and `screen.y` where that starts, `screen.output_width`
and `screen.output_height` the whole output, all in logical pixels, and
`screen.covered` whether a window is over this surface, for a `Layer` with
`cover` (a binding reading them builds again when that changes), and the
`compositor` functions answer for that output. The `Layer`'s own `visible`
is decided once for every output, where `screen` is `nil`; its other
settings, such as `width` and `margin`, for each (each surface takes its
own margin).

A desktop widget kind is a table in `lib/widgets.lua`'s `widgets.kinds`:
`title`, `icon`, `sizes` (`"2x1"`, `"2x2"`, … in cells, the first the
default), `options` (`{ key, title, kind = "switch" | "choice" | "field",
default, choices }`), and `build(t)`, its content in a build (`t.w`, `t.h`
its cells, `t.width`, `t.height` its inside in pixels, `t.options`, `t.id`);
optionally `frame = false` (no card), `bleed` (to the card's edges),
`uses(on)` (as the first is placed and the last goes) and
`prepare(options)` (outside a build, for each placed one, when the layout
changes).

Colors are `"#rgb"`, `"#rrggbb"` or `"#rrggbbaa"`.

### The pointer

| Property | Value |
|---|---|
| `on_click = function(button)` | A press and release on the widget; `button` is `"left"`, `"right"`, `"middle"`, `"back"` or `"forward"` |
| `on_press`, `on_release` | The same, for each half |
| `on_scroll = function(down, right)` | Wheel steps (negative up or left); a touchpad's every 40 px |
| `on_hover = function(inside)` | The pointer came onto the widget (or a child), or left |
| `on_motion = function(x, y)` | The pointer moving over the widget (or a child), in pixels from its top left corner (the dock's lens) |
| `on_drag = function(x, y, phase, surface_x, surface_y)` | The left button held on the widget: where the pointer is, as fractions (0 to 1) of the widget in its own frame, on `"start"`, each `"move"` and `"end"`, for sliders; then where it is on the surface in logical pixels, not held to the widget, for dragging something elsewhere (the launcher's apps onto the dock) |
| `hovered = { ... }`, `pressed = { ... }` | Values that apply while the pointer is over it, or a button is held on it: anything `animate` takes, such as `{ background = "#313244", scale = 0.95 }`. With `animate`, they ease in and out. Plain values switch as the pointer moves without running the component; a function among them makes the surface build again each time instead |
| `cursor` | `default`, `pointer`, `text`, `grab`, `not-allowed` or `col-resize` (a divider dragged sideways); widgets with `on_click` show `pointer` |

The deepest widget with a handler gets the event; one with `on_click` under
another gets the click, the outer one still gets its `on_scroll`. A box
that draws nothing (no background, border or shadow) and has no handler,
`cursor`, `hovered` or `pressed` lets the pointer through to what's under
it, as empty space does: a Stack's layer that only puts a button in a
corner doesn't take the clicks and the wheel from the list beneath. Handlers
are callbacks: they can set states and call actions, and run under the same
50 ms limit. Clicking the error panel dismisses it.

### The keyboard

A `Layer` with `keyboard` gets keys while it's shown and the compositor
gives it focus. A key goes first to the focused `Input`, which edits;
whatever it doesn't use goes to `on_key` handlers from the `Input` up to
the `Layer` (from the `Layer` alone when nothing has focus) until one
returns `true`:

```lua
on_key = function(key, mods, text)
  if key == "Escape" then open.value = false return true end
  if key == "Down" or (mods.ctrl and key == "n") then move(1) return true end
end,
```

`key` is xkb's name for the key (`Return`, `Escape`, `Up`, `Tab`, `a`,
`F5`, …; `Page_Up`, `Page_Down` and `Tab` for their variants, `Return` for
the keypad's Enter); `mods` is `{ shift, ctrl, alt, super }`; `text` what
it types, if anything. Held keys repeat at the compositor's rate.

A key no handler took does what it does in any app. Tab and Shift+Tab move
the focus through the widgets that take it, in the order they're drawn,
round from the end: Inputs, and widgets with `on_click` or `on_drag` (a
slider, whose `on_key` then moves it) that hold none of
their own (a backdrop that closes a panel when clicked holds the panel's
buttons, so Tab skips it). Return or Space then clicks the one it's on
(`on_click("left")`). The widget it's on has a ring around it in the
accent, following its corners, until the pointer moves onto another
widget, and the Scrolls around it scroll to show it. In a `Popup`, Down and Up move it too and the item it's on looks
hovered instead (its `hovered = { ... }` applied), as a menu's does;
Escape closes the popup. A handler that takes
Tab, as the launcher's does, keeps it.

Shortcuts are an `on_key` from `ui.keys`, which takes names such as
`"ctrl+s"` or `"ctrl+shift+Tab"` (modifiers in any order; letters in either
case; the modifiers held must be exactly those):

```lua
on_key = ui.keys { ["ctrl+q"] = callia.quit, ["ctrl+f"] = function() searching.value = true end },
```

A `Layer` with the keyboard also hears `on_mods(mods)` whenever the
modifiers held change (`mods` as `on_key`'s), and once as it gets the
keyboard: the switcher switches when Alt is let go.

### Services

Read in a binding, these build the component again when they change.

| Name | What it is |
|---|---|
| `compositor.workspaces()` | A list of `{ index, active, occupied, urgent, focused, windows }`, for the screen |
| `compositor.window()` | The focused window on the screen, `{ title, app_id, fullscreen, floating }`, or `nil` |
| `compositor.layout()`, `compositor.focused()` | The layout's symbol, such as `[]=`; whether the screen has focus |
| `compositor.available()` | Whether the compositor's workspaces are there to read |
| `compositor.view(i)`, `toggle_view(i)`, `move_window(i)`, `set_layout(i)` | Show workspace `i` alone; add or take it from the view (livia shows one at a time, so there it's `view`); move the focused window there; the layout by number (livia: 1 floating, 2 tiling) |
| `compositor.mode()`, `compositor.set_mode(name)` | livia's mode, `"floating"` or `"tiling"` (`nil` under another compositor), and switching it, through `livia-mode-v1` |
| `compositor.windows()` | Every window, in the order they opened: `{ id, title, app_id, focused, minimized, maximized, fullscreen, urgent, recent }`, from foreign toplevel management (livia; empty under dwl), `urgent` through `livia-mode-v1` version 2; `recent` is higher for the more recently focused (livia-mode-v1 version 3 gives the order from before callia started), and a captured window has `thumbnail` (an image name for `Image`), `thumbnail_width` and `thumbnail_height` |
| `compositor.focus(id)`, `minimize(id)`, `restore(id)`, `close(id)` | Bring a window forward (restored, its workspace shown), minimize it, restore it, ask it to close |
| `compositor.capture(id)`, `release_captures()`, `can_capture()` | Ask for a new thumbnail of a window (it comes in `windows()`), stop every capture and drop the thumbnails, and whether the compositor can capture windows (livia 0.10: ext-image-copy-capture of a toplevel) |
| `compositor.displays()` | Every output, on or off: `name`, `description`, `make`, `model`, `enabled`, the mode in use (`width`, `height`, `refresh` in Hz), `scale`, `x`, `y`, `transform` (0 to 7, as wl_output's) and its `modes`; nil where the compositor has no wlr-output-management. Read only: Settings changes them through livia.conf's `[monitor]` |
| `audio.output.volume`, `.muted`, `.name`, `.present` | The default output (1 is 100%); `audio.input` the same for the microphone |
| `audio.set_volume(v)`, `change_volume(d)`, `set_muted(b)`, `toggle_muted()` | Change it; `change_volume` stops at 100%. `set_input_volume` and the rest for the microphone |
| `media.present`, `.player`, `.status`, `.playing`, `.title`, `.artist`, `.album`, `.art`, `.art_url`, `.length`, `.position`, `.seed`, `.can_next`, `.can_previous`, `.can_seek` | The player shown (MPRIS on the session bus): the one playing, else the last to play. `status` is `"playing"`, `"paused"` or `"stopped"`; `length` and `position` in seconds (`position` moves while it plays: a binding reading it builds each second); `art` the cover's path when it's a local file, or one on the web once fetched (by curl, into `$XDG_CACHE_HOME/callia/covers`, the last 200 kept), and `seed` its seed colour, for `callia.scheme` |
| `media.play_pause()`, `.next()`, `.previous()`, `.seek(seconds)` | Each returns `true`, or `false` and why |
| `battery.present`, `.percent`, `.status`, `.charging`, `.plugged`, `.seconds` | The batteries together; `seconds` until empty or full, when known |
| `network.present`, `.connected`, `.kind`, `.ssid`, `.strength` | NetworkManager's primary connection: `kind` is `wifi`, `ethernet`, `other` or `offline` |
| `network.networks()` | The Wi-Fi networks in range, one entry per name: connected first, then saved, then by signal, each `{ ssid, strength, security, secure, saved, connected, connecting, band }`; `security` is `open`, `wep`, `wpa`, `wpa3` or `enterprise`, `band` `2.4`, `5` or `6`. Read only while something reads it, as the panel does |
| `network.wifi` | `{ ready, present, enabled, hardware }`: read once, a Wi-Fi device, on, and not off by a switch |
| `network.set_wifi(b)`, `scan()`, `connect(ssid, password)`, `disconnect()`, `forget(ssid)` | `connect` joins a saved or open network at once; a new secured one needs `password` (saved with it, to this user, or replaced if one was saved). A profile made with a wrong password is deleted. Enterprise networks are left to net. Each returns `true`, or `false` and why |
| `network.attempt`, `network.notice`, `network.dismiss()` | The join under way or failed, `{ ssid, state, needs_password }`, `state` being `connecting` or `failed`; what the last action came to, for 6 s; `dismiss` clears a failed attempt |
| `bluetooth.present`, `.powered`, `.connected`, `.device`, `.battery`, `.scanning` | The first adapter; `connected` counts devices, `device` is the first one's name |
| `bluetooth.devices()` | Paired devices first (connected first, then by name), then named ones heard nearby: `{ id, name, icon, address, paired, connected, trusted, battery, busy }`. `icon` is BlueZ's (`audio-headset`, `input-mouse`, …); `busy` is `connecting`, `disconnecting` or `pairing` |
| `bluetooth.set_powered(b)`, `scan(b)` | Turn the adapter on or off; search nearby (for a minute; `scan(false)` stops it). Each returns `true`, or `false` and why |
| `bluetooth.connect(id)`, `disconnect(id)`, `pair(id)`, `forget(id)` | Pairing trusts the device and connects it once paired; forgetting unpairs it. The outcome comes as `bluetooth.notice` |
| `bluetooth.prompt`, `bluetooth.answer(yes, text)` | callia is BlueZ's pairing agent while it runs (so the adapter is pairable then; pairing still needs an answer). A question is `{ kind, id, device, code, service, entered }`: `kind` is `confirm` (does the device show `code`?), `authorize` (may it use `service`?), `display` (type `code` on it), `pin` or `passkey` (answer with `text`) |
| `bluetooth.notice` | What the last action came to, such as `Connected to WH-CH720N` or why it failed, for 6 s |
| `notifications.present`, `.dnd`, `.unread`, `.count`, `.waiting`, `.viewing` | Whether callia owns the server's name, do not disturb, the history's unread count, cards on screen and waiting for a place, and whether the history is on screen |
| `notifications.popups()`, `.history()` | The cards on screen and the history, newest first: `{ id, app, summary, body, image, icon, desktop, urgency, actions = { { key, label } }, default, resident, time, unread, open }`. `body` is markup; `image` is a file or an image the sender gave as pixels, for `Image`; `icon` is an icon theme name (`apps.icon` finds its file); `open` is false once the sender has been told it closed, when its actions no longer run |
| `notifications.dismiss(id)`, `.dismiss_all()`, `.invoke(id, key)`, `.clear()` | Dismiss a card (it goes to the history, read) or remove a history entry; every card; run an action (`"default"` when no key) and close it unless resident; empty the history |
| `notifications.set_dnd(b)`, `.toggle_dnd()`, `.hold(b)`, `.set_viewing(b)` | Do not disturb; hold the cards' timers while the pointer is on them (letting go gives each what it had left and a second); the history is on screen (it's all read, and so is what comes meanwhile) |
| `notifications.setup { timeout, max_visible, history }` | Seconds a card stays (4; low urgency 60%, critical until dismissed), cards at once (4), history entries kept (100) |
| `polkit.request` | What polkit is asking, or `nil`: `{ action, message, icon, command, user, real_name, prompt, echo, error, info, busy, serial, waiting }`. `prompt` is there while an answer is wanted (empty for the password, before the helper has asked); `echo` says whether the answer may show; `serial` changes with each question; `waiting` counts the requests, this one included |
| `polkit.respond(text)`, `polkit.cancel()` | Answer the question (`false` when none is asked), or refuse the request |
| `notifications.open_link(url)` | Open an http, https or mailto link with `xdg-open` |
| `wallpaper.soft` | The wallpaper small and blurred as `[style] blur` says, for frosted glass: `Image { wallpaper.soft, fit = "screen" }` under a translucent tint, as the bar does (`frost` at the top of bar.lua) |
| `wallpaper.map` | For `Image`'s transition into `wallpaper.image`: the new wallpaper's edges, when each pixel is revealed (its subject first, then outward in blots shaped by noise) and its subject. The subject comes from `rembg` (or `CALLIA_REMBG`) when it's installed, with its `isnet-anime` model (`CALLIA_REMBG_MODEL` for another): every wallpaper in the picker's folders is cut out ahead, one at a time on a thread of its own at a low priority, and kept beside the thumbnails as a small grey image; until a wallpaper's is ready, or without rembg, a blot in the middle stands in for it |
| `wallpaper.image` | The wallpaper decoded (on a worker thread, so a change never holds the surfaces), for `Image`; `nil` until it's ready and in `solid` mode |
| `wallpaper.video` | Set to a video: its path, for `Image` to play over `wallpaper.image` (then its poster frame) |
| `calendar.collections` | cal and todo's store: the folders under `$XDG_DATA_HOME/calendars/` (vdirsyncer's layout, one `UID.ics` per item), `{ id, name, color, events, tasks, alarm }` each, from its `collection.conf` (`name`, `color`, `holds = events`, `tasks` or `both`, `alarm` = minutes before for items with a time and no reminder of their own) or defaults. Read when first asked, then watched: a file written from outside shows at once |
| `calendar.range(from, to)` | Instances (seconds since the epoch, as `os.time`) starting before `to` and ending after `from`: events, repeating ones expanded with their overrides in place, and tasks with a due date, by start: `{ uid, collection, color, kind, summary, start, finish, all_day, location, notes, rrule, recurring, done, due, priority, order, categories }` |
| `calendar.tasks { collection = id, done = b }` | Tasks, both filters optional, by `order` (`X-DESK-ORDER`), then due date, then title |
| `calendar.item(uid)` | One item's fields, or `nil` |
| `calendar.collection { id, name, color, holds, alarm }` | Make a collection (its folder and `collection.conf`), or change its conf; what's left out is kept. Not in bindings |
| `calendar.file(path, from, to)` | A `.ics` outside the collections, its instances as `range` gives them, read only; `nil` and why when it won't read |
| `calendar.save { ... }`, `calendar.done(uid, b)`, `calendar.delete(uid)` | Make an item (no `uid`: a new one, in `collection` or the first that holds its `kind`, else `personal` or `todo`) or change one; a field left out stays as it was, `false` clears it; returns the uid. A time keeps its form (its `TZID`'s zone, UTC); new ones are floating local, `VALUE=DATE` with `all_day`. Everything else in the file is written back as it was. Not in bindings |
| `calendar.save { uid, instance, ... }`, `calendar.exclude(uid, instance)`, `calendar.split(uid, instance)` | One occurrence of a repeating item (`instance` as `range` gives it): changed (an override with its `RECURRENCE-ID`, made from the series), gone (an `EXDATE`), or the series cut there (its file copied whole under a new uid from that occurrence on, with what's left of a `COUNT`; the old one gets an `UNTIL` before it); split returns the new uid. Not in bindings |
| `calendar.problems` | The files that can't be read, `{ path, collection, error }` each: left alone on disk, and their items not shown until they're fixed. cal and todo list them in the sidebar (`lib/guarded.lua`) |
| a file changed outside | A write (`save`, `delete`, `done`, `exclude`, `split`) to an item whose file changed on disk since it was read (a sync, an editor), or went away, is refused with an error saying so, and the files are read again. cal and todo catch it (`lib/guarded.lua`): a toast says so, with Write anyway, which applies the change to what's there now |
| reminders | An item's `alarms`: its `VALARM`s as minutes before its start (a task's due; negative is after), set by saving `alarms = { 15, 1440 }` (an absolute one or a snooze is kept). The shell sends each as a card when its time comes, through its own notification server: Open (a click: cal at that day, or todo), Snooze 10 min (written back as an alarm at a time, taken out once it's gone off) and, for a task, Done. What's been sent is a time in `$XDG_STATE_HOME/callia/reminders`: ones that came while callia wasn't running (up to a week back) go out at start, folded into one card when there's more than one. `lib/reminders.lua` is the picker cal and todo share |
| `calendar.parse(text)` | A task typed in plain words (desk's `desk_task_parse`): `{ title, due, all_day, priority, tags, spans }`, each span `{ from, to, kind }` (bytes, `kind` `when`, `priority` or `tag`) |
| `calendar.raw(uid)`, `calendar.write_raw(path, text)` | An item's file as text and its path, and putting it back: undo. Not in bindings |
| `wallpaper.list()` | The wallpapers in wall.conf's `[browser] directories` (recursive unless `recursive = false`), by name: `{ path, name, hue, neutral, width, height }`. `hue` (degrees, in 30° steps) is the colour most of the picture shares, `neutral` when it has little colour; `width` and `height` its thumbnail's size, which has its shape; all come as the worker gets to each one, once, then from the cache |
| `wallpaper.thumbnail(path [, soft])` | Its thumbnail (up to 1280×800), or with `soft` a tiny blurred one to stretch as a backdrop, or with `"tile"` a small one (up to 480×300) for a wall of many; `nil` while the worker makes it. Kept in `~/.cache/callia/wallpapers`; the 40 thumbnails and 200 tiles used last stay in memory, and those not drawn for a minute go. `wallpaper.rescan()` looks again |
| `wallpaper.info(path)` | One wallpaper's file: `{ bytes, modified, width, height }`, `modified` in seconds since 1970, `width` and `height` the picture's own from its header (PNG, JPEG, WebP; none for an SVG); `nil` when it can't be read. Read each call, for one at a time |
| `wallpaper.sample(x, y, w, h, output_w, output_h)` | The shown wallpaper under a box of an output it fills: `{ color = "#rrggbb", luma, busy }`, luma and busy (how much its lightness varies) from 0 to 1; `nil` before one is shown. The desktop's widgets take their colours from it |
| `wallpaper.path`, `.mode`, `.background`, `.owned` | The wallpaper (`nil` in `solid` mode or with none), its mode as wall.conf names it (`fill`, `fit`, `stretch`, `center`, `solid`), the background color from wall.conf, and whether callia draws it (it holds wall's lock) |
| `wallpaper.set(path [, mode])` | Change it, as `wall --set` does: saved for the next start, and the palette regenerated when wall.conf's `[colors]` is on. Returns true, or false and why |
| `brightness.present`, `.percent` | The first backlight, 0 to 100 |
| `brightness.set(p)`, `brightness.change(d)` | Set it to `p` percent, or move it by `d` percent as dwl's keys step (a percent at a time below 10%), through logind's `SetBrightness`; it never goes dark |
| `apps.search(query, { limit = 50, commands })` | The desktop's applications, and the commands on `PATH` (by default only when `query` isn't empty), matched as `run` matches; a list of `{ id, name, generic, icon, terminal, command }` and the count before `limit`. `icon` is a path from the icon theme (GTK's, then hicolor, Adwaita, breeze), or `nil` |
| `apps.launch(id)`, `apps.run("line")` | Start a result (or the application with this desktop ID, a string such as `"firefox"`), in the terminal when it asks for one, or a command line through `sh`; `true`, or `false` and why. The app gets an xdg-activation token from the last key or click (`XDG_ACTIVATION_TOKEN`, `DESKTOP_STARTUP_ID`), so it opens focused |
| `apps.refresh()` | Read the applications again if any changed (the launcher calls it on opening) |
| `apps.icon(name)` | An icon theme name's file, such as a stream's icon, or `nil` |
| `apps.for_window(app_id)` | `{ name, icon, desktop }` for a window: the application its app ID names (desktop file, `StartupWMClass`, program or name, case ignored), its desktop ID when it has one, else the icon theme's icon of that name; `nil` for nothing known |
| `apps.app(desktop)` | `{ desktop, name, generic, icon }` for the application with this desktop ID (`"org.gnome.Nautilus"`, case ignored), or `nil`; search results carry their `desktop` too |
| `audio.outputs()`, `audio.inputs()` | Every output, and every microphone (`inputs { monitors = true }` adds the outputs' monitors): `{ id, name, kind, volume, muted, default, playing, meter }`. `kind` is `speaker`, `headphones`, `headset`, `hdmi`, `bluetooth`, `usb` or `microphone` |
| `audio.streams()` | What applications play: `{ id, app, title, icon, volume, muted, output, playing, adjustable }`; `output` is the id of the output it plays on |
| `audio.recorders()` | The apps taking sound in, a microphone in use: `{ id, app, icon, input, active }`, `input` the id of what they take from. Not callia's own meters, nor anything taking a monitor's sound |
| `audio.cards()` | Sound cards: `{ id, name, profile, profiles = { { name, label, available } } }` |
| `audio.meter(id)` | The peak level of a device's `meter` now, 0 to 1 on the volume's scale, or `nil`. Reading it opens the meter (25 times a second); one not read for a second closes |
| `audio.set_level(kind, id, v)`, `set_mute(kind, id, b)`, `set_default(kind, id)` | `kind` is `"output"`, `"input"` or `"stream"` (not for `set_default`); `v` up to 1.5; `set_mute` toggles when `b` is nil |
| `audio.move_stream(id, output)`, `audio.set_profile(card, name)` | Play a stream on another output; switch a card's profile |

Under livia the compositor service reads standard protocols: the
workspaces from `ext-workspace-v1`, the windows from foreign toplevel
management, and from `livia-mode-v1` the mode, urgency and (version 6)
which workspace each window is on, which fills in each workspace's
windows. Under dwl it speaks dwl's IPC (`dwl-ipc-unstable-v2`). Components
don't see the difference. Actions are refused in bindings: call them from
handlers and timers.

### What a component can use

| Name | What it is |
|---|---|
| `theme.background`, `.foreground`, `.accent`, `.highlight`, `.muted`, `.selection_background`, `.selection_foreground`, `.border_active`, `.border_inactive`, `.urgent` | The palette, as colors |
| `theme.sans`, `theme.font`, `theme.font_size`, `theme.icon_font` | The interface font and the monospace one (both from `callia.conf`'s `[font]`), 14, `Symbols Nerd Font Mono` |
| `theme.primary`, `.on_primary`, `.primary_container`, … `.surface_container_highest`, `.outline_variant`, … | Material 3's roles for the mode, from wall's `[light]` or `[dark]` (every key there but `background` and `on_background`); made from `theme.accent` when the palette has none |
| `theme.mode`, `theme.dark` | `"dark"` or `"light"`, as `[style] mode` (and the time, for `auto`) has it now |
| `theme.light_at`, `theme.dark_at` | `"HH:MM"`: when `auto` turns light and dark today (sunrise and sunset unless `[style]` sets them) |
| `theme.glass`, `.tint`, `.blur`, `.opacity`, `.roundness`, `.danger` | `callia.conf`'s `[style]`, as `style` reads them; `danger` is the scheme's `error` unless `[style]` names one |
| `fonts.families()`, `fonts.families("mono")` | The installed font families (the monospaced ones), sorted, each once; fontconfig is asked once, so a font installed later shows after callia restarts. Settings' font picker lists them |
| `style` | The shared look, made from the Material scheme and `[style]` before the component runs (`lib/style.lua`): `style.font`, `.mono`, `.mode`, `.dark`, `.tone(t)`; the surfaces `.surface` (panels: `surface_container` at `opacity`), `.window` (an app window's, solid), `.container_lowest`, `.container_low`, `.container`, `.container_high`, with `.on_surface`, `.on_variant`, `.outline` (`outline_variant`) and `.strong_outline`; the accents in pairs, `.primary`/`.on_primary`, `.primary_container`/`.on_primary_container`, the same for `secondary` and `tertiary`, `.danger`/`.on_danger`, `.danger_container`/`.on_danger_container`, `.inverse`/`.on_inverse`, `.inverse_primary`; `.clear`, `.scrim`, `.glass_tint`; `.hover(container, content)` and `.press(...)`, Material's 8% and 12% state layers; `.glass`; `.shadow` (on the screen) and `.shadow_high` (floating); the motion: `.motion`, Material 3 Expressive's springs (`fast_spatial`, `default_spatial`, `slow_spatial` for movement, with a little bounce; `fast_effects`, `default_effects`, `slow_effects` for colour and opacity), and the names the components use, `.quick`, `.slide`, `.soft` and `.morph`; `.reduced_motion`, with which movement doesn't bounce, shapes jump and the mixer fades; `.stagger_from` and `.stagger(i, t)` for a list's items coming in one after another; `.round(r)`, a radius by `roundness`; `.hue(name)`, `{ container, on_container, accent }` for telling things apart: `primary`, `secondary`, `tertiary`, or `blue`, `amber`, `rose`, `violet`, `green` and `teal` made from a seed by the same Material scheme as the wallpaper's, so they keep their contrast in light and dark; `.type`, Material's type scale (`display_large` … `label_small`, each with an `_emphasized`, and `digits` and `digits_bold` for big narrow round numbers), each `{ size, weight, … }`; `.text(kind, t)`, a `Text` in one of them (`style.text("title_medium", { "Wi-Fi" })`); `.button(kind)`, `{ background, hovered, text }` for `"filled"`, `"tonal"`, `"danger"` or `"text"`; `.frost(radius)`, frosted glass to put first in a surface's Box that only the wallpaper is behind |
| `callia.alpha(color, a)` | The color with its alpha multiplied by `a` |
| `callia.mix(a, b, t)` | Between two colors: `t` = 0 is `a`, 1 is `b` |
| `callia.scheme(seed, dark, variant)` | Every Material role of the scheme for `seed` (as `media.seed`), by `theme`'s names: `{ primary, on_primary, primary_container, surface_container, ... }`; `dark` defaults to the mode, `variant` to `"tonal_spot"` (or `"neutral"`, `"vibrant"`, `"expressive"`, `"monochrome"`) |
| `callia.log(...)`, `print(...)` | A line on stderr with the file and line |
| `callia.version` | `"0.7.0"` |

Lua's standard libraries are all there (`os.date`, `string`, `io`, …). Each
component runs in its own Lua state, which stays alive while it's loaded, so
one can't reach another's globals.

`require "NAME"` loads a shared module: `~/.config/callia/lib/NAME.lua` when
there is one, else the one callia ships; a dot is a folder (`require
"files.store"` is `lib/files/store.lua`, an app's own modules kept together). Saving a file in `lib/` runs every
component and app again. callia ships `ui`, widgets in the shared look:

| `local ui = require "ui"` | |
|---|---|
| `ui.surface(kind, function() ... end)` | Build what's on a surface of this `kind`: widgets made inside take their colours from it, so the `on_` colours never cross. `kind`: `surface` (the default), `container_lowest` … `container_high`, `primary`, `primary_container`, `secondary`, `secondary_container`, `tertiary`, `tertiary_container`, `danger`, `danger_container`, `inverse`. A function because Lua builds a widget's children before the widget |
| `ui.colors(kind)` | The colours of a kind of surface, or the one being built on: `{ background, content, variant, outline, hover, press, nested }`, `nested` the kind a card on it takes |
| `ui.on()` | The kind of surface being built on |
| `ui.text(text, { size, color, weight, ... })` | A label in `style.font`, in the surface's content colour |
| `ui.icon(name, { size, color, fill, ... })` | A Material Symbol in the surface's content colour |
| `ui.button { "Save", kind, size, icon, on_click, id, grow }` | A pill whose corners tighten as it's pressed; `kind` is `"filled"`, `"tonal"` (default), `"outlined"`, `"text"` or `"danger"`; `size` `"small"` (32), `"medium"` (40) or `"large"` (56) |
| `ui.icon_button { icon, kind, selected, on_click, id, size, width }` | An icon button; `kind` `"standard"` (default), `"filled"`, `"tonal"`, `"outlined"`. With `selected` a toggle: round when off, a rounded square filled when on. A `width` past its size makes it a wide rounded square |
| `ui.fab { icon, label, extended, on_click, id, size }` | The floating action button: a rounded square in the primary container that unfolds its `label` on hover, or always with `extended` |
| `ui.chip { "Label", kind, selected, icon, count, on_click, on_remove, id }` | `kind` `"filter"` (default: selected fills it with a check, off is a dashed outline), `"assist"` (an outlined action) or `"input"` (a value; `on_remove` adds its ×); `count` a badge |
| `ui.switch { on, on_change, icon, id }` | `on_change(new)`; a check (or `icon`) in the thumb when on |
| `ui.checkbox { checked, on_change, id }` | |
| `ui.radio { selected, on_change, id }` | `on_change(true)` when chosen |
| `ui.slider { value, on_change, width, step, size, icon, from, to, on_from, on_to, bubble, track, handle, id }` | `value` from 0 to 1, dragged, scrolled or Left and Right: a thick track and a thin handle. `size = "large"` makes the track 40 high with `icon` inside, as a quick setting's; `track` and `handle` set the heights for a tighter one (the mixer's: 14 and 30). `from` and `to`: an icon at each end, outside the track, that steps a tenth when clicked (or calls `on_from`, `on_to`). While dragged, a bubble over the handle shows the value: `bubble(value)` for its text (a percentage by default), `false` for none |
| `ui.progress { value, ring, size, wavy, playing, speed, width, id }` | Material 3 Expressive's wavy progress, a line or with `ring` a ring; `wavy = false` straight, `playing = false` eases the wave flat, `speed` makes it travel |
| `local spinner = ui.loading { size, contained, color, background }` | Material 3 Expressive's loading indicator: a shape turning and becoming the next every 0.8 s, in a primary container circle (`contained = false`: the shape alone, in `primary`). Made at the top of a file (it has a clock, shared by a component's indicators, that moves only while one was built in the last seconds); `spinner { id, size, ... }` is the widget, anywhere |
| `ui.snackbar { text, icon, action, on_action, on_close, id }` | A snackbar: a pill on the inverse surface at the bottom of the Box it's the last child of, rising as it fades in, with an action and a close button |
| `local toasts = ui.toasts()` | One snackbar at a time for a window: `toasts.show(text, { icon, action, on_action, seconds })` (4 s, 6 with an action; a newer one takes its place), `toasts.close()`, and `toasts.view()` as the last child of a Box over the window's content |
| `ui.control_colors(kind)` | A control's `{ background, hovered, text, border }` for `kind` on the surface being built on |
| `ui.segmented { options, value, on_change, small, id }` | Expressive's connected button group: `options` as `{ { value, "Label", icon }, ... }`, the outer corners round and the inner tight, the chosen one fully round with a pill that travels to it; `small` is 32 high (40 otherwise) |
| `ui.stepper { value, min, max, step, on_change, format, width, small, id }` | A number between − and + as connected buttons; the number rolls, an end greys out at `min` or `max`; `format(value)` for what shows (`"26 px"`) |
| `ui.split_button { "Label", icon, on_click, open, items, kind, id }` | A main action joined to a chevron that opens a `ui.menu` of the others (`items`, `open` a state); the chevron turns and goes round while it's open |
| `ui.toolbar { button, button, ... }` | A pill holding a row of buttons, for a page's header |
| `ui.indicator(name, radius, colour)` | A group's selection pill: put it under the chosen item and it travels there from the last one (`travel = name`); it jumps when `[animation] travel` is off |
| `ui.roll { "12:45", id, size, weight, ... }` | Text whose changed characters roll, up as the number grows and down as it shrinks; plain text when `[animation] rolling` is off |
| `ui.fade_text(text, { id, size, raw, ... })` | Text that fades the new over the old when it changes, its width easing between them |
| `ui.motion(kind, options, card)` | How a surface opens and closes, one of a few kinds, so every surface of a kind moves alike: fills the card's `enter`, `exit`, `animate`, `origin_x` and `origin_y` (keeping what it sets; its own `animate` entries are added). `"panel"`: grows out of what opened it and back into it (`origin`, `bottom`, `side`, `inset`; out of the bar's corner with no origin). `"modal"`: scales and fades in place (`rise`). `"transient"`: in from an edge and back out (`edge`, `distance`). Menus and tooltips are the fourth kind, built in. An option can be a function, read when it opens |
| `ui.only(name)` | One surface open at a time: called as a panel or modal surface opens, it hides the others (the dashboard, mixer, Bluetooth, Wi-Fi, history, launcher, clipboard and wallpaper picker) |
| `ui.from(id)`, `ui.origin(...)`, `ui.grow_from(origin, at, leaving)` | The container transform: a panel's `enter` and `exit` growing out of the widget that opened it (`ui.from` its place by id); `{ opacity = 0 }` when `[animation] opening` is off |
| `ui.row { title, subtitle, info, leading, trailing, selected, on_click, id }` | A list row; `leading` an icon (in a circle) or a widget; `info` a tooltip on an ⓘ after the title; `selected` gives it the secondary container's pill. The title and subtitle wrap at what the row leaves them |
| `ui.section { "Title", icon, row, row, ... }` | Material 3 Expressive's grouped list: a heading (after `icon`) over rows each in a segment of its own, a little apart, round outside and tight between; `false` for no heading |
| `ui.section { "Title", ..., collapsible = true, id, open, summary }` | One that folds: the heading is a button the width of the section with a chevron that turns; folding, the rows fade out while the section closes over them, and the heading shows `summary` (a string or a function) on its right. `open` is how it starts (`true`); what the user chose is kept by `id` while callia runs |
| `ui.fold(id, open)` | Opens or folds that collapsible section: for a search result inside a folded one |
| `ui.ornament { w, h, shape, color, corner, turn, opacity, size }` | A large Material shape (`soft_burst` by default) at 8 % behind a hero tile `w` by `h`, its middle on the tile's `corner` (`bottom_right`, `top_right`, `bottom_left`, `top_left`), cut by the tile's edge (give the tile `clip`); it morphs and turns (`turn`, degrees) with the tile's state, never on its own. `ui.feature`'s tiles put their own shape there, turned and in the primary while on |
| The shell's snackbar | `shell/snackbar.lua`: one message at the foot of the focused screen, on the inverse surface, gone after 4 s (6 with an action). `callia.send("snackbar", "show", from, token, text, icon, action)` shows it; its action sends `callia.send(from, "undo", token)` back. The one asking keeps its own clock, so nothing waits on the snackbar; it keeps its message through a run again (a new palette). The history's clear (held back 6 s, the cards dismissed after) and the dock's Unpin (back to its place) use it; `callia msg snackbar show "" "" "Hello"` from the command line |
| `ui.shake(props, on)` | When `on`, `props` (a widget's table) enter from 18 px aside on a spring with little damping, swinging through their place a few times as they settle: something refused. It plays as the widget enters, so give it a new `id` for each refusal; nothing under reduced motion. Returns `props`. The polkit dialog's field after a wrong password |
| `ui.reveal(key)` | Actions shown only while the pointer is over what they act on: put `.on_hover` on the row (it hears its children too) and wrap the action in `.wrap(widget, also)`, faded out and a little smaller until then, or while `also` (a value or a function: the row chosen by keys) is true. Only the wrapped action builds on hover. `.shown()` says whether it's hovered. The history's close and the clipboard's delete |
| `ui.pair(row, row)` | In a `ui.section`, two short rows side by side, each in its own segment with half the width |
| `ui.card { kind, on_click, padding, gap, width, ... }` | A card holding its children: `kind` `"filled"` (default), `"elevated"` or `"outlined"`; `on_click` makes the whole card a button |
| `ui.stat { value, unit, label, icon, progress, wavy, kind, grow }` | A tile with a big number, its unit and a label, and a progress line for `progress` (0 to 1); `kind` the surface (`secondary_container`) |
| `ui.empty { icon, title, text, action, shape, compact, leading }` | What shows where there's nothing: an icon in a soft shape, a title, a line, an action. `compact` for a panel's: the icon plain (or `leading`, a widget such as a spinner), smaller |
| `ui.rail { items = { { value, icon, "Label", badge } }, value, on_change, top }` | Material's navigation rail: each item an icon in a pill over its label; `top` (a FAB) over them |
| `ui.nav_bar { items, value, on_change }` | The rail's items in a row along a narrow window's foot |
| `ui.sheet { title, side, width, on_close, ... }` | A side panel (`"right"` or `"left"`) over a scrim, sliding in and out; put it in a full-screen Layer while it's open |
| `ui.field { value, label, placeholder, kind, icon, trailing, supporting, error, secret, on_submit, on_change, width, focus, id }` | Material's text field: `kind` `"filled"` (default) or `"outlined"`, a `label` over what's typed, `supporting` text under it, `error` (a message) in the danger colour; `on_submit(text)` on Enter |
| `ui.search { value, placeholder, on_change, on_submit, leading, trailing, width, grow, id }` | A pill to search in, with a clear button once there's something |
| `ui.tooltip { "Text", widget, place, delay, id }` | The text in a small pill over `widget` (or on the `place` side) once the pointer has rested on it for `delay` (0.5 s); it takes nothing from the pointer or the keyboard |
| `ui.tip(text, { key, place, delay })` | A tooltip's parts for a widget of your own: `on_hover` for its `on_hover`, `popup` among its children, `hide()` from its `on_click` |
| `ui.menu { open = state, place, width, icons, { "Item", icon, on_click, trailing, danger, selected, disabled }, "-", ... }` | Material's menu, a `Popup` shown while `open.value`: put it in what opens it. `"-"` is a divider, `trailing` a shortcut's text; choosing an item closes it |
| `ui.scrim { on_click, opacity }` | The screen dimmed behind a modal panel; a click on it calls `on_click` |
| `ui.date_picker { value = { year, month, day }, on_change, first_weekday, id }` | A month of days, today ringed, `value` filled; the arrows or the wheel move the month |
| `ui.time_picker { value = { hour, minute }, on_change, twelve, step, id }` | The hour and minute in big tiles, changed by the wheel, Up and Down or the arrows; `twelve` adds AM and PM |
| `ui.nav { icon, "Label", selected, badge, on_click, id }` | A sidebar's entry, a pill when selected |
| `ui.keys { ["ctrl+q"] = f, Escape = g }` | Shortcuts, as an `on_key`; a function that returns `false` lets the key go on |

and `conf`, for ini files such as `callia.conf`:

| `local conf = require "conf"` | |
|---|---|
| `conf.get(section, key, default)` | A value from `callia.conf`, as `default`'s type (a boolean, a number or a string); `default` when it's missing or isn't one |
| `conf.parse(text)`, `conf.value(parsed, section, key, default)` | Any ini text as `{ section = { key = "value" } }`, and a value from it: with `files.read`, a file that a binding follows |
| `conf.set(path, section, key, value)` | Change one value in a file, keeping the rest and its comments; the section is made when missing |

`fileart` draws files and folders, for files and for the shell:

| `local fileart = require "fileart"` | |
|---|---|
| `fileart.info(entry)` | `{ kind, icon, hue, label }` for an entry (`{ name, dir, exec, broken }`, as `fs.list` gives): its kind from the name (`"folder"`, `"image"`, `"code"`, about 30), a Material Symbol, and a `style.hue` name; well-known folders (Downloads, Pictures, …) their own |
| `fileart.folder { size, hue, icon, open, sheets, dim }` | A folder `size` wide and 4/5 as high: its back and tab in a darker shade, two sheets peeking out, the front in the hue's container with the symbol. `open = true` lifts the sheets one after the other (hovered), `"drop"` further |
| `fileart.file { size, hue, icon, radius }` | A file's tile: the symbol on the hue's container |
| `fileart.icon { entry or info, size, open, selected }` | Whichever of the two it is; `selected` rounds a file's tile into a circle |

In an app (only; the shell never loads it) `require "fs"` reads the
filesystem: folders are read on a worker thread and kept, the last 16, each
watched with inotify, so a change reads it again there and what read it
builds again ([modules/fs.c](modules/fs.c)):

| `local fs = require "fs"` | |
|---|---|
| `fs.generation(path)` | A number that changes each time the folder is read again, or `nil` while it's first read (asking starts it). Cheap: read it to know whether to call `fs.list` |
| `fs.list(path)` | `{ path, error, generation, entries }`, or `nil` while it's read: `error` is why it can't be (`"Permission denied"`), `entries` folders first and then naturally by name, each `{ name, size, mtime, mode, dir, link, broken, hidden, exec }` (a link's size and kind are its target's) |
| `fs.thumbnail(path, size, mtime)` | An image's thumbnail as an `Image` name (`"memory:fs/N"`), at least `size` across (64, 128, 256 or 512), from the freedesktop cache or made on the worker and saved there; `nil` while it's made, `false` when it can't be. `mtime` is the file's, so a changed image gets a new one. The last 400 are kept |
| `fs.size(path)` | A folder's `{ bytes, files, folders }`, counted on a worker of its own (one that takes long gives way to the others), or `nil` while it's counted; counted again after 30 s |
| `fs.mounts()` | The mounted drives a person would open (under `/run/media`, `/media`, `/mnt`): `{ path, name, device, type }`, read again when the mounts change |
| `fs.usage(path)` | `{ total, free }` in bytes of the filesystem it's on |
| `fs.stat(path)` | `{ dir, link, broken, exec, target, size, mode, mtime, atime, ctime, owner, group }`, or `nil` and why |
| `fs.make(folder, name, kind)` | Make a `"folder"` or a `"file"`, never over something there: `"name 2"` (before the extension) and so on; its name, or `nil` and why |
| `fs.less(a, b)` | Natural order of two names |
| `fs.apps(path)` | The applications that open its type, the default first: `{ id, name }` |
| `fs.all_apps()` | Every application there is to choose from (not those hidden from lists), by name: `{ id, name }` |
| `fs.set_default(path, id)` | `id` opens files of its type from now on, in `~/.config/mimeapps.list` as other desktops read it; `true`, or `nil` and why |
| `fs.run(path)` | Start an executable in its folder, a script (a text file) in the terminal; `true`, or `nil` and why |
| `fs.open(path[, id])` | Open the file in its default application (or the first that takes its type, or `id`'s), in the terminal when it asks for one; `true`, or `nil` and why |
| `fs.mime(path)` | Its MIME type |
| `fs.home()`, `fs.parent(path)`, `fs.normal(path)` | `$HOME`; the folder a path is in; a path with `~` expanded and `.`, `..` and doubled slashes taken out (`nil` when it isn't absolute) |
| `fs.writable(folder)` | Whether what's in it may change: only what's really inside home (links resolved), the trash and the folders `~/.config/files/files.conf`'s `[safety] writable` names do, unless it runs as root. Everything below that changes something refuses the rest with why (`"/usr is protected: …"`) |
| `fs.copy(paths, folder)`, `fs.move(paths, folder)`, `fs.delete(paths)`, `fs.empty_trash()` | A job, queued behind any running ([modules/transfer.c](modules/transfer.c)): its id, or `nil` and why. One runs at a time on a worker; a copy goes to a hidden file renamed into place when whole; nothing is followed through a link or into another mounted drive; a move on one drive is a rename. `fs.delete` from the trash takes the info files too |
| `fs.jobs()` | Those not finished, the running one first: `{ id, kind, count, name, destination, current, bytes, total_bytes, items, total_items, counted, running, paused, cancelled, asking }`; `asking = { source, target, folders, several }` while a name that's taken waits for `fs.answer` |
| `fs.pause(id, paused)`, `fs.cancel(id)` | A paused job waits where it is (the next one runs meanwhile when it hadn't started); a cancelled one stops, what's done staying |
| `fs.answer(id, answer[, all])` | `"skip"`, `"both"` (the new one as `name (2)`), `"replace"` (for folders, merge) or `"cancel"`; `all` for the rest of that job |
| `fs.finished()`, `fs.take_finished()` | A number that grows as jobs finish, for `callia.on_change`; then the finished ones: `{ id, kind, destination, trash, made = { { from, to } }, failed, failed_name, why, skipped, merged, cancelled }` |
| `fs.trash(paths)`, `fs.restore(paths)` | Into the trash (the home one, so a file on another drive fails with `code = "drive"`), or back where each came from (its folder made again if it went); `moved, failed`: `{ { from, to } }` and `{ { path, why, code } }` |
| `fs.trash_folder()`, `fs.origin(path)` | The trash's `files/`; where something in it came from |
| `fs.rename(from, to)` | Never over something; `true`, or `nil`, why and a code (`"exists"`, `"drive"`, `"protected"`) |
| `fs.unmake(path)` | An empty folder or file goes (undoing New); `true`, or `nil`, why and `"not_empty"` |

### Live values

Any property, a `Text`'s text, a child, or a `Layer` setting can be a
function: a **binding**. callia calls it while building, notes what it read,
and builds the component again when any of that changes. Values that change
live in **states**:

```lua
local count = state(0)
callia.every(1, function() count.value = count.value + 1 end)

return Layer {
  Text { function() return "ticks: " .. count.value end },
}
```

| Name | What it is |
|---|---|
| `state(value)` | A cell: read and write `.value`. Bindings that read it build again when it's set |
| `callia.keep("name", value)` | A state that keeps its value when the file is saved (nil, booleans, numbers, strings) |
| `clock.format("%H:%M")` | The time, as `strftime` has it. Read in a binding, it builds again when the minute turns, or each second when the format shows seconds (`%S`, `%T`, `%s`, …) |
| `clock.time()` | Seconds since 1970; a binding that reads it builds again each second |
| `callia.every(s, f)`, `callia.after(s, f)` | Call `f` every `s` seconds, or once; each returns a handle with `:stop()` |
| `exec.poll("cmd", s)` | A state with the command's output (trailing newlines removed), run through `sh` every `s` seconds (default 5) |
| `exec.watch("cmd")` | A state with the last line a long-running command printed, such as `pactl subscribe`; started again when it quits, waiting longer each time it quits quickly (up to 30 s) |
| `exec.run("cmd")` | Start a command and forget it |
| `exec.run("cmd", function(output, status) end)` | The same, with a call when it ends: everything it printed and its exit status (128 + the signal when one killed it). For a picker's answer or whether `pkexec` was given the password |
| `files.read("~/path")` | A state with the file's text (up to 1 MiB), `nil` when it's missing; read again when it changes |

Some changes are for doing something rather than showing it, as the OSD
pops up when the volume changes:

| Name | What it is |
|---|---|
| `callia.on_change(source, f)` | `source()` runs again whenever what it read changes: a service, a state (`state`, `callia.keep`, `exec.poll`, `exec.watch`, a watched file); when its value is different, `f(now, before)` runs. Not for the first value |
| `callia.on_message(f)` | `f(word, ...)` gets what `callia msg NAME word ...` sends; an error in it is the sender's error too |
| `callia.bounds(id)` | Where the widget with this `id` is on its output, `{ x, y, width, height, output_width, output_height, area }` as last laid out, `area` being `{ x, y, width, height }`, what callia's bars leave of the output (where a surface that keeps clear of them is, as the mixer's) (on the surface the pointer is over, when there are several), or nil. Sent with a message, it lets a panel grow out of what opened it: the bar sends the volume chip's to the mixer. In a `Window`, where the window is isn't known: `x` and `y` are on the window, and the output's size 0. A Scroll's has `scroll` too, how far down it's scrolled (files' rubber band, drawn over its content) |
| `callia.show(id)` | The widget with this `id` (any widget) is scrolled into view in every `Scroll` it's in, once it's built and laid out: a search result on a page that has only just opened |
| `callia.focus(id)` | The widget with this `id` takes the keyboard's focus, with its ring, after the next build; `ui.segmented` moves it with Left and Right this way |
| `callia.quit()` | In an app: its window closes and the app ends. Settings binds it to Ctrl+Q and Ctrl+W |
| `callia.send(name, word, ...)` | Hand words to another component's `on_message`, as `callia msg` does, on the loop's next turn; a failure goes to stderr. The bar opens the mixer this way |

States, timers, commands and watched files are made at the top of the file
or in callbacks, not inside bindings, which would make a new one on every
build; doing so is an error that says so. Bindings only read: one that sets
a state is an error too. Commands run in their own process group and are
stopped when the component is saved, removed, or callia quits.

A build runs only the bindings that need it. A function among a widget's
children is a **scope**: when nothing it read has changed (states, the
services, `theme`, the clock), its widgets are copied from the last build
instead; when only something read by a scope inside it has changed, what it
returned last time is read again without calling it, and only that inner
scope runs. So a binding runs again when a state or a service it read
changes, and only then: a plain Lua variable changed in a callback shows up
when something the binding reads changes too. Keep what's shown in states.

`CALLIA_CHECK=1 callia` builds everything a second time without scopes and
says which widget came out differently: a binding that read something other
than a state or a service. `CALLIA_NO_SCOPES=1` turns scopes off.

`CALLIA_TIMING=1 callia app settings` prints, once, how long the first frame
took from start and the memory then: the proportional share of everything
mapped, and the part that's the process's own (`Pss_Anon`).

### Animation

`animate` makes properties move to new values instead of jumping:

```lua
Box {
  width = function() return open.value and 200 or 40 end,
  animate = spring {},                       -- every property
  -- or by property:
  animate = { width = spring { stiffness = 260, damping = 24 }, opacity = ease { duration = 0.2 } },
  enter = { opacity = 0, translate_y = -10 }, -- where it comes in from
  exit = { opacity = 0, scale = 0.9 },        -- where it leaves to when the Layer hides
}
```

| | |
|---|---|
| `spring { stiffness = 300, damping = 30 }` | A physical spring: follows a moving target smoothly and keeps its speed when interrupted. Less damping overshoots. Both take `delay`, seconds each move waits before it starts (a staggered list's) |
| `ease { duration = 0.25, curve = "out" }` | A fixed-length tween. `curve`: `linear`, `in`, `out`, `in-out`, `out-expo`, `out-back`, or `{ x1, y1, x2, y2 }` as CSS's `cubic-bezier`. `ease(0.4)` is short for `ease { duration = 0.4 }` |
| `true` | `spring {}` |

What animates: `width`, `height`, `opacity`, `translate_x`, `translate_y`, `shape`, `amplitude`,
`scale`, `rotation`, `radius`, `border`, `ring`, `background`, `color`,
`border_color`, `ring_color`, an Icon's `fill` and `weight`, and a Text's `weight`, `stretch` and `round` (give it a
`weight` to animate from: without one it's the font's own). A `width` or `height` from the content animates too, as the
content changes. A widget with `enter` and no `animate` eases in over 0.25 s.
A widget is followed across builds by its place in the tree, or by its `id`:
give widgets in a list an `id` so they keep their own animation when the
list changes.

`enter` plays when the widget first appears, including when the surface
opens. `exit` plays when the `Layer`'s `visible` turns false; the surface
closes when every exit has arrived. Setting it back to true while leaving
turns everything around from where it is. A widget with `exit` that a build
leaves out plays it too, in the place it was, before it goes.

`animate = { position = spring {} }` slides a widget from where it was to
where a build puts it, as rows in a filtered list close up; children of a
`List` do this by default.

`travel = "name"` is for one thing that moves between parents, as a
selection indicator does: build it inside whichever item is chosen, and
when the choice changes it travels from the old item to the new one
instead of jumping. Each edge springs on its own: the edge it moves towards
leads and the one behind follows on a softer spring, so it stretches on the
way and gathers up as it lands (Material 3 Expressive's indicators). Its
children go with its middle. `animate = { travel = spring { ... } }` sets
the leading edge's spring (stiffness 520, damping 38 by default). Only a
new place in the layout sets it travelling: an enclosing widget that slides
(`animate.position`) carries it along, and scrolling doesn't move it. One
widget of a name at a time on a surface; a name that's gone for a frame
starts afresh where it next appears.

```lua
-- In each option of a row of choices:
chosen and Box { travel = "theme:indicator", self = "stretch", radius = 16, background = style.primary } or nil,
```

## How it draws

One EGL context (OpenGL ES 3 when there is one, else 2) draws every surface.
Each widget is one quad through one shader: a rounded rectangle as a signed
distance, with its border, gradient and antialiased edge, or a texture for
text and images. Text is rendered by desk's fonts (with fontconfig's
fallback, so icons and other scripts work) into a texture per
string, at the output's scale; images are decoded by desk and mipmapped.
Shadows come from the same distance, blurred as a Gaussian would; moves,
scales, turns, slants and tilts are one projective transform on each quad,
which hit testing inverts. A shaped clip or `reveal` is tested per pixel
in the shader against the clipping widget's own frame. Surfaces follow fractional
scale through the viewporter. Frames are paced by frame callbacks: one is
drawn per vertical refresh while something animates, and nothing is drawn
while nothing changes. Between changes callia wakes only for the clock turns,
timers and commands components asked for, and every 30 s to drop textures
that are no longer drawn.

Not yet, and when they come:

- Popups (xdg_popup): the panels are overlay layers instead, which close
  on a click outside; xdg popups come when a menu needs one.
- Pasting into an `Input` (desk copies but can't paste yet), input methods
  and compose, selecting by dragging, and a blinking cursor.
- Without the compositor's cursor-shape protocol (dwl has it), the cursor
  over callia's surfaces is whatever it was.
- Hit testing uses rectangles, not rounded corners.
- The whole surface is redrawn on a change; damage tracking and a glyph
  atlas are for 0.8, when there's a measured need.
- `clip` shapes nest two deep; `opacity` applies to each widget, so
  overlapping children of a faded parent show through each other (that
  needs layers drawn offscreen).
- A surface's size comes from the build, not from where an animation is: a
  surface sized by its content takes its new size at once while the content
  animates. A bar (full width, fixed height) isn't affected.
- An image's EXIF orientation isn't applied yet.
- Notifications: sound hints are ignored, there's no activation token
  with an action (the spec's `ActivationToken`), and the history is lost
  when callia quits.
- `wall --reload` rereads wall.conf's
  background and `[colors]` but keeps the selection (wall's renderer
  applied wall.conf's path too).

## Checks on dwl

Automated, in a headless dwl and offscreen (2026-12-03): the shipped bar
draws as designed; errors are reported with the file, line and widget for a
syntax error, an unknown property, a bad color, a plain table, a wrong root,
an endless loop and a 512 MiB allocation; saving resizes the bar in place,
a broken file brings up the error panel at the top right for 5 s (redrawn
every frame for its countdown, then closed; saving another file doesn't bring
it back) and fixing it takes it away, removing a file closes its surface; clean under ASan and UBSan with two outputs.

0.2, in a headless dwl and offscreen (2026-12-03): states, `callia.keep`
across a save (a plain state starts over), timers, `exec.poll`,
`exec.watch` restarting a command that quits, and `vol --follow` through a
stand-in driving the bar's volume pill; hiding a Layer plays its exit (about
0.5 s for a default spring) and closes the surface, and showing it opens it
again; errors in timers and bindings reach the panel once each and the
component keeps its last tree; the new mistakes (a state made in a binding,
a binding setting a state, an unknown property or curve in `animate`) are
reported with the file and line or widget; shadows, rotation and scale draw
as expected; commands' processes are gone after quitting; clean under ASan
and UBSan apart from libdbus's leaks inside Mesa.

0.3, in a headless dwl with a virtual pointer (2026-12-03): hover, `hovered`
and `pressed` looks, left and right clicks, wheel scrolling and cursor shapes;
a bar on each of two outputs built for its own `screen`; the compositor
service's workspaces and layout, and clicks and scrolling on the new bar
switching dwl's workspaces; audio (through the session's PipeWire), battery,
network, Bluetooth and notify read live; clean under ASan and UBSan apart
from libdbus's leaks inside Mesa.

0.4, in a headless dwl with a virtual pointer and keyboard (2026-12-04):
`callia msg launcher toggle` opens the launcher with the keyboard; typing
filters it, Left, Right, Home, End and BackSpace edit, Down, Up, Page Down
and Up, Ctrl+N and Tab move and complete, Ctrl+U clears, Enter launches the
selected result and Shift+Enter runs the typed line; Escape, a click outside
the card and a second toggle close it, a click inside doesn't; the wheel
scrolls the results; a second callia refuses to start, a message to a missing
component or one without `on_message` fails with why, the socket is removed
on exit; the OSD shows on real volume and mute changes (through the
session's PipeWire) and not at startup; hot reload of the launcher; clean
under ASan and UBSan apart from libdbus's leaks inside Mesa.

0.5, in a headless dwl with a virtual pointer and keyboard (2026-12-04),
with two temporary null outputs on the session's PipeWire and noise played
into the default one: the sound panel opens from `callia msg mixer show` and
takes no keys until it's clicked; then 1 to 4 pick the tab, Tab and
Shift+Tab move through them, Right stops at 100%, Left lowers the default
output 5%, M mutes it, and Escape closes it and gives the keyboard back;
removing the default output while the stream plays moves it to the next
one, and the panel follows. A click on the bar with a panel open closes it
and does what it does, and the network chip swaps Bluetooth's panel for
Wi-Fi's in one click. `brightness.set` and `.change` move the real
backlight through logind, stepping a percent at a time below 10% and
stopping at 1%, and watchers see each step.

0.6 so far, in a headless dwl on a private session bus with a virtual
pointer, and offscreen (2026-12-05): `Text` wraps, stops at `max_lines`
with "…", draws `<b>`, `<i>`, `<u>`, links and entities, and a click on a
link calls `on_link` while one beside it reaches the parent's `on_click`;
the server answers `GetServerInformation` as callia; with `max_visible` at 2
the third card waits and comes when one goes; a dismissed card goes to the
history read, an expired one unread, a critical one stays; do not disturb
sends straight to the history; an action reaches `notify-send -A`;
`CloseNotification`, `-r` replacing in place (in history too), `Clear`
and `ToggleHistory` do what they say; the pointer over the cards holds
them past their time; `image-data` shows, and a malformed one (a stride
too small for its width) shows none; a 20 KB body and a flood are taken;
`notify send`, `close`, `dnd`, `history`, `clear` and `osd` work against
it; clean under ASan and UBSan apart from libdbus's leaks inside Mesa.

By hand, on the real session:

- [ ] `callia` beside bar: the shipped bar appears on every output, sharp at
      the output's scale, and windows stay below it (exclusive zone)
- [ ] Edit `~/.config/callia/bar.lua` and save: it redraws without flicker of
      the other components; change `height`: windows move to make room
- [ ] Save a mistake: the outline and the error panel appear, the last good
      version stays; fix it: both go away
- [ ] Change the wallpaper: the colors follow
- [ ] Unplug or turn off an external output, then plug it back: its surface
      goes and comes back
- [ ] Ctrl+C or `pkill callia`: the surfaces go and windows take the space back
- [ ] The bar's clock turns over on the minute, and the volume chip follows
      `vol up`, `vol down` and `vol mute`
- [ ] Everything the old bar did: workspaces (click, right-click, scroll),
      network (click opens net), Bluetooth (click opens
      blue), volume (scroll, click opens the mixer, right-click mutes),
      notifications (count, do not disturb, click for the history), clock
- [ ] With an external output: each bar shows its own output's workspaces
- [ ] Then: dwl starts callia instead of bar (`dwl -s callia`), and bar is
      retired
- [ ] Super+D opens the launcher on the focused output; search, open an
      app, run a command with Shift+Enter; Escape and a click outside close it
- [ ] The volume keys and the bar's volume chip show the OSD at the bottom,
      and notify's OSD no longer shows; brightness keys show it too
- [ ] Animations stay smooth at the output's refresh rate on the iGPU, and
      `powertop` shows callia idle between minutes

0.5, by hand with real devices (vol's and blue's open checks, in the panels):

- [ ] With a panel open, one click on another chip, a workspace or the
      clock does what it does, and the panel closes (or swaps)
- [ ] A browser tab's stream shows under Apps, moves to headphones while it
      plays, and stays there
- [ ] Switching a headset to HFP under Devices adds its mic under Input
- [ ] Headphones connect and disconnect from the Bluetooth panel; the
      battery matches the phone's; the bar's chip shows the name and battery
- [ ] Connecting headphones that are off fails with a clear line
- [ ] Pair headphones (no code), a phone (compare digits) and a keyboard
      (type the code) if there is one; each ends trusted and connected,
      and a device starting to pair opens the panel
- [ ] Cancel a pairing from the device's side; forget a device and pair it
      again
- [ ] `sudo systemctl restart bluetooth` with the panel open: it says so,
      then the list comes back; `rfkill block bluetooth`: it says blocked
- [ ] Wi-Fi: join a saved network, an open one and a new WPA2 one with its
      password; a wrong password asks again; leave and forget one

0.6, by hand (notify's checks, against callia):

The rest of this list carries over to 1.0's week of use; the automated
checks above cover each of them in the headless session.

- [x] With notify's daemon stopped and its D-Bus service file gone, callia
      takes the name: `notify send hi there` shows a card
- [ ] Helium's site notifications appear, with their icon, and a click
      brings the tab forward
- [ ] Cards slide in at the top right under the bar and the stack closes
      up as one goes; windows under the empty part of the strip take clicks
- [ ] Hovering a card holds it; leaving lets it go a second later
- [ ] A link in a body opens the browser; an action button runs
      (`notify-send -A yes=Yes -A no=No hi`)
- [ ] The bell opens the history: unread dots, then read; an entry's
      click runs its default action; the cross and a right click remove
      it; the wheel scrolls; Escape after a click closes it
- [ ] Three from one app (`notify-send -a Test` three times) group: the
      newest with two edges under it; the header or an edge opens the
      group, the chevron turns; the group's clear removes all three
- [ ] Do not disturb from the panel, the bell's right click and `notify
      dnd`: the bell crosses out, cards stop, critical ones still come; it
      survives a restart of callia
- [ ] vol's and the brightness keys' level popups don't show as cards

0.7 so far, in a headless dwl with private config, state and cache
directories (2026-12-05): with wall's renderer running callia waits, and
after `wall --stop` takes the socket within two seconds and answers `wall
--get`; `wall --set FILE --mode fit` changes it with the new one fading in
over the old, saves the selection in wall's format and writes the palette,
which the bar follows; a missing file and a file that isn't an image are
refused with wall's messages; `center` draws the image at its own size and
`solid` only the background. The picker: opens on the current
wallpaper; the first run indexes 39 wallpapers' thumbnails and hues in a few
seconds; Right slides the strips and opens the next card; typing filters by
name and a dot by colour; a click on a strip selects it and one on the
card applies it; the backdrop is the selected one blurred. The transition,
held at fixed progress: lines first over the darkened old wallpaper, then
the new one spreading from the middle in ragged blots with an inked rim.
The bar, the shipped island and three capsules alike, frosted over two
wallpapers.

0.7, by hand:

- [x] After `make -C dwl install` and a restart of dwl, the wallpaper comes
      from callia alone (`pgrep -x wall` finds nothing until Super+W)
- [x] Super+W opens the picker on the focused output: the strips slide
      as Left and Right move, the wheel moves, typing searches, Up and Down
      and the dots filter by colour, Enter or a click on the card applies it
      with the fade and the palette follows; Escape clears, then closes
- [x] The picker opens at once with 39 wallpapers and stays smooth while
      thumbnails come in
- [x] Changing between two `fill` wallpapers plays the transition smoothly
      on the iGPU: the new one's lines over the old, then ink spreading out
      from the middle, about 2.6 s; other modes fade
- [x] The bar is frosted glass: the wallpaper behind it blurred under the
      tint, lined up with the wallpaper, and it changes with the transition
- [ ] Every mode from `wall --set FILE --mode M` looks as wall drew it
      (checked headless; left for 0.8)
- [ ] An external output gets the wallpaper at its own size and scale
      (none at hand; with 0.8's several outputs)
