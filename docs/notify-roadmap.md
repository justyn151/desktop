# notify roadmap

Implementation plan for notify, the notification daemon and the desktop's popups (project 11 in [PLAN.md](../PLAN.md#the-30-projects)), from 0.1 to 1.0. It was pulled forward on 2026-11-29, ahead of `lock`, because the volume and brightness keys have no feedback without it. 0.1 to 0.3 are built and installed (2026-11-29); their hands-on checks are pending.

## Starting point (2026-11-29)

There is no notification server on the system. No daemon owns `org.freedesktop.Notifications`; mako, dunst and swaync aren't installed, and neither is libnotify, so there's no `notify-send` either. Apps that notify (Helium, anything using libnotify or GNotification) get an error from the bus and drop the notification.

The keys work without feedback. dwl's volume keys run `vol up/down/mute`, and bar's `Vol 30%` changes. dwl's brightness keys change the backlight through logind's `SetBrightness` (`backlight()` in `dwl/dwl.c`) and nothing shows at all.

notify is one `notify.c` and one `notify.h` on desk, like the other apps.

### Decisions

- **One daemon draws every popup.** Notifications, the volume level and the brightness level all go through notify, so there's one place that knows the corner, the palette and do-not-disturb. Decided for volume in the sound roadmap (vol 0.2 was skipped for this), and brightness follows.
- **The OSD is a notification, not a second protocol.** vol and dwl send an ordinary `Notify` call with the `value` and `x-canonical-private-synchronous` hints, which is how other volume OSDs already talk to mako and dunst. notify draws those as the level popup instead of a card. Anything that speaks the spec can drive it, and a test is one `busctl` line.
- **sd-bus, not libdbus or GDBus.** bar, blue, net and files' portal already use libsystemd's sd-bus, and its vtables make the four methods short. No new library.
- **Layer shell, overlay layer, no keyboard focus.** Popups float above windows (fullscreen ones included) and never take focus. The pointer works on them: click, hover, scroll.
- **One surface for the stack, one for the OSD.** The cards are drawn into a single surface anchored top-right, sized to the stack, with the input region set to the cards so the gaps between them pass clicks through. The OSD is its own surface anchored bottom-centre, since it has a different place and lifetime. Each surface is created with no output, so dwl puts it on the focused output, and destroyed when it empties, so the next popup lands wherever focus is then.
- **One `poll` loop, no threads.** The bus fd, the Wayland fd, one timerfd for the next expiry and the palette watch. Nothing notify does is slow; images are small and decoded on arrival.
- **Started by D-Bus activation, and by dwl.** `org.freedesktop.Notifications.service` in `~/.local/share/dbus-1/services` (as files' portal does) starts it on first use. dwl already runs `dbus-update-activation-environment` at startup, so the activated daemon gets `WAYLAND_DISPLAY`. If the first notification arrives before dwl has exported the environment, notify fails to connect to Wayland and exits; the next call starts it again.
- **A small command mode beside the daemon.** `notify` is also the sender, so scripts, vol and dwl need neither libnotify nor a shell-quoted `busctl` line. It makes the same `Notify` call any app would.

### What already exists

| Piece | Where | notify uses it for |
|---|---|---|
| shm buffer pool, `desk_shm_open` | desk (`-DDESK_WAYLAND`) | Every frame (0.1) |
| Fonts with Nerd Font fallback, text width, fitting, canvas fill and blit | desk (`-DDESK_FONT`) | App name, summary, body (0.1); glyph icons (0.2) |
| Palette load and watch | desk | Colors that follow the wallpaper (0.1, live) |
| INI config, config paths, `desk_write_default` | desk | `notify.conf` (0.4) |
| Image decoding (PNG, JPEG, optional GIF and WebP) | desk (`-DDESK_IMAGE`) | `image-path` icons (0.2) |
| A glyph's ink bounds (`desk_char_ink`) | desk | Centering icon glyphs (0.2, 0.3) |
| Detached launching (`desk_spawn`) | desk (`-DDESK_APPS`) | Opening `<a href>` links (0.2) |
| Layer-shell setup (anchor, margins, exclusive zone, keyboard interactivity) | bar, run and wall, each its own copy | Both surfaces (0.1) |
| sd-bus object vtables, signals, name requests | bar, blue, net, `files/portal.c` | The daemon (0.1); notify's own interface (0.4) |
| `.service` file installed by `make install` | `files/portal.c` | Activation (0.1) |
| `dbus-update-activation-environment` at startup | dwl | Activation finds the display (0.1) |
| The brightness level after a change | `backlight()` in dwl | The brightness OSD (0.3) |
| `vol --follow` and the default sink's level | vol | The volume OSD (0.3) |

### What desk gains

Only when a second app really shares it (desk's rule). notify is the fourth app with layer-shell surfaces, so this is the moment for that part of Phase 3 step 4:

| Piece | Now in | Shared with |
|---|---|---|
| Layer-shell surface setup and configure handling (`desk_layer_open`) | bar, run, wall | notify first; bar, run and wall move onto it as Phase 3 step 4, each checked against its README |
| A pointer on a layer surface (enter, motion, buttons, axis, cursor shape) | files, view, page on xdg-shell windows | notify. Probably already general enough; move it only if notify would copy it |

notify uses the layer-shell piece from 0.1. Moving bar, run and wall onto it isn't part of notify's roadmap; it waits for their own turn so a notify release never changes the bar.

---

## 0.1: The daemon and plain popups

### Command line

```text
notify                              run the daemon (what the .service starts)
notify send [-a APP] [-u low|normal|critical] [-t MS] [-r ID] SUMMARY [BODY]
                                    send one notification, print its ID
notify close ID                     close one
notify -v                           print the version
```

`notify send` exits 1 if no server answers within a second. The daemon exits 1 if another server already owns the name, with a message saying which.

### Work

- Own `org.freedesktop.Notifications` on the session bus and export `/org/freedesktop/Notifications` with:
  - `Notify(susssasa{sv}i) → u`: app name, `replaces_id`, icon, summary, body, actions, hints, expiry.
  - `CloseNotification(u)`, emitting `NotificationClosed` with reason 3.
  - `GetCapabilities() → as`: `body` only in 0.1. Each later release adds what it draws (`body-markup`, `body-hyperlinks`, `icon-static`, `actions`, `persistence`), and nothing is listed before it works.
  - `GetServerInformation() → ssss`: `notify`, `desktop`, the version, spec `1.2`.
  - `NotificationClosed(uu)`: 1 expired, 2 dismissed, 3 closed by call, 4 undefined (the daemon shutting down).
- IDs start at 1, never 0, and never repeat while the daemon runs. `replaces_id` of a live notification updates it in place and keeps its ID and position; of a gone one, it's treated as new with a new ID (as the spec says).
- Cards stacked top-right with a margin, newest on top: app name small and dim, the summary in the foreground color, the body below it wrapped to the card's width, clipped to five lines with an ellipsis. Markup in the body is stripped to its text in 0.1 (the tags are drawn in 0.2), so `<b>` never shows literally.
- Expiry: the app's timeout, or 5 s for `-1`, or never for `0`. One timerfd is armed for the nearest expiry. The pointer over the stack pauses every card's timer, and leaving restarts them with a second added.
- Left click dismisses a card (reason 2). Right click dismisses all of them.
- Colors from the palette (`background`, `foreground`, `selection_background` for the border), reloaded live when wall writes a new one.
- At most five cards show. Further ones wait in order and appear as cards leave. A flood is bounded: past 256 waiting, the oldest waiting ones are closed with reason 4.
- Every string from the bus is checked as UTF-8 (invalid bytes become U+FFFD) and capped (summary 1 KiB, body 16 KiB, app name 256 bytes) before anything else reads it.
- `make install` puts the binary in `~/.local/bin` and `org.freedesktop.Notifications.service` in `~/.local/share/dbus-1/services`.

### As built

0.1 and 0.2 were built together, so the body's markup was drawn from the start rather than stripped first.

- **desk gained `-DDESK_LAYER`** (`desk_layer_open`, `desk_layer_set_size`): a layer surface is a `DeskWindow` without an xdg_surface, so the buffers, fractional scale, frame pacing and commit are the windows' code. bar, run and wall are untouched.
- **The stack** is one overlay surface anchored top-right with a 12-pixel margin and exclusive zone 0, so it sits under bar rather than over it. Its height follows the cards: `draw` lays them out at the current scale and asks for the new size before committing, and the configure that answers draws again. The input region is the cards, so the gaps pass clicks through. When the last card goes the surface is destroyed; the next one opens on whatever output dwl has focused then, starting at the last surface's scale so its first frame is already sharp. If the compositor closes the surface (its output went away), it's reopened.
- **Layout** is in buffer pixels with the fonts opened at size × scale, laid out again on every draw (a few cards; the glyph cache makes it cheap). Lines break at the last space that fits, or between characters for a long word. The summary gets two lines and the body five; the last one is rebroken with room for `…` when text is left over. Newlines in the body are kept.
- **Order:** at most five show, newest on top. Further ones wait in arrival order, critical ones first, and appear as cards leave; their timers start when they show. Past 256 waiting, the oldest waiting are closed with reason 4. On a flood of 300 the daemon stayed responsive and 42 were dropped that way.
- **Timers:** one timerfd armed for the nearest deadline. Entering the stack pauses every timer; leaving restarts each with what was left plus a second.
- **Clicks** happen on release over what was pressed. Left click invokes `default` when the sender offered it, otherwise dismisses; right click dismisses every shown card; middle click dismisses one.
- **The border** is the palette's `border_active` (not `selection_background` as planned): it's the window border color, which is what the card edge is. The palette is reloaded live when wall writes a new one; without one, built-in dark colors.
- **Strings** are capped (app 256 bytes, summary 1 KiB, body 16 KiB) on a character boundary, with control characters turned into spaces. sd-bus already rejects invalid UTF-8.
- **`notify send`** also takes `-i ICON`. It waits 3 seconds, not one, since activation starts the daemon inside that call. It sets the `urgency` hint as a byte, as libnotify does.
- **Shutdown** (SIGTERM, SIGINT, SIGHUP) closes every notification with reason 4. Losing the compositor or the bus exits 1; activation starts it again on the next notification.
- `make install` puts the binary in `$(BINDIR)` and the service in `$(DATADIR)/dbus-1/services`; installed here with `PREFIX=~/.local`.
- Checked live on dwl with an ASan and UBSan build: every method, both kinds of icon, the markup cases, replacing, waiting and promotion, expiry, the flood and shutdown, with nothing reported. LeakSanitizer can't run in the sandbox it was tested from, so leaks are unchecked.

### Checks

- [x] `notify send hi there` shows a card on the focused output and prints its ID
- [x] `busctl --user call org.freedesktop.Notifications /org/freedesktop/Notifications org.freedesktop.Notifications GetServerInformation` answers
- [x] With the daemon not running, the first `notify send` starts it through activation
- [x] `-r ID` replaces the text in place; a timeout of 0 stays until clicked
- [ ] Hovering the stack holds it; leaving lets it expire
- [x] A second `notify` daemon refuses to start and says why
- [ ] Helium's site notifications appear (a test page calling `new Notification(...)`)

## 0.2: Richer popups

- **Markup.** The subset the spec allows: `<b>`, `<i>`, `<u>`, `<a href="...">`, `<br>` and the five entities. Unknown tags are dropped and their text kept; unbalanced ones close at the end of the body. Bold and italic use desk's font faces, underline is a line under the run. Advertises `body-markup` and `body-hyperlinks`.
- **Links.** A click on a link opens it with `xdg-open` through `desk_spawn`, for `http:`, `https:` and `mailto:` only (the same rule as page), and doesn't dismiss the card.
- **Icons.** In the spec's order of precedence: the `image-data` hint (`(iiibiiay)`, width, height, rowstride, alpha, bits, channels, bytes, converted to premultiplied ARGB and scaled down to 48 logical pixels, checked against its own sizes before any byte is read); then `image-path` or the icon argument as a `file://` URI or absolute path, decoded by desk's image layer; then a named icon, mapped to a Nerd Font glyph by a small table (`dialog-information`, `dialog-warning`, `dialog-error`, `audio-volume-*`, `display-brightness`, `bluetooth`, `network-*`, `battery-*`), falling back to the app's first letter. There's no icon theme on the system, as in files. Advertises `icon-static`.
- **Urgency.** Low: the dim border, shorter default timeout (3 s). Normal: as 0.1. Critical: the palette's urgent color for the border and the summary, and no expiry unless the app gave one; it stays until dismissed.
- **Actions.** Up to three as buttons under the body, in the order sent. A click emits `ActionInvoked(id, key)` and then closes the card with reason 2 (unless the `resident` hint is set). The `default` action isn't a button: a left click on the card invokes it instead of only dismissing. Advertises `actions`. Before `ActionInvoked`, emit `ActivationToken` only if dwl's xdg-activation can make one for us; otherwise leave it out (focus stealing prevention isn't something dwl does yet).
- **Hints read:** `urgency`, `category`, `desktop-entry` (its `Name` for the app name when the app sent none, and its `Icon` when there's no other icon), `transient`, `resident`, `image-data`, `image-path`. `sound-file`, `sound-name` and `suppress-sound` are accepted and ignored: notify makes no sound.

### As built

- **Markup** also takes `<strong>`, `<em>` and `&nbsp;`, and numeric entities. `<img>` and other tags are dropped with their text kept. A `<` that doesn't start a tag (`a < b`) and an `&` that isn't an entity stay as text. A link whose target isn't web or mail is drawn as plain text, not as a link that does nothing.
- **Icons:** `image-data` (and the older `image_data` and `icon_data`) is refused past 2048 pixels a side or when its sizes don't add up. Decoded icons are kept at most 256 pixels and scaled to the 48-pixel box per draw scale, averaging when shrinking and bilinear when growing. A named icon not in the glyph table, such as an app's own (`firefox`), draws the app's first letter on a tile in the selection colors.
- **`desktop-entry`** gives the app name when the sender sent none. Its `Icon` isn't used: desk's desktop entries don't read it, and named icons only map to glyphs anyway.
- **Buttons** share the card's width, up to three, and highlight under the pointer. The pointer turns into a hand over links and buttons.
- **`ActivationToken`** isn't sent: dwl doesn't do focus stealing prevention, so there's no token worth asking for.
- **Capabilities:** `body`, `body-markup`, `body-hyperlinks`, `actions`, `icon-static`.

### Checks

- [x] Markup draws its styles (`notify send` with `<b>`, `<i>`, an `<a href>` link and entities); libnotify isn't installed, so `notify-send` itself is untested
- [ ] A link click opens the browser
- [x] An `image-data` icon (sent with `busctl`) and `-i /usr/share/pixmaps/archlinux-logo.png` both show the image; Helium's own still to see
- [x] `-u critical` stays and uses the urgent color
- [ ] `notify-send -A yes=Yes -A no=No` returns the clicked key on stdout (the buttons draw; clicking them is untested)
- [x] A malformed `image-data` (rowstride too small, bytes too short) shows no icon and doesn't crash

## 0.3: The OSD (volume and brightness)

The level popup planned as vol 0.2, moved here.

- **The trigger.** A `Notify` call with an `int:value` hint (0 to 100, larger values clamped) is drawn as the OSD instead of a card. With `x-canonical-private-synchronous` (or `synchronous`) set to a tag, a newer one with the same tag replaces the shown one in place and restarts its timer, so a held key never stacks.
- **The look.** Bottom centre of the focused output, an icon glyph on the left, a bar for the level and the percent on the right, about 300 logical pixels wide. It disappears 1.5 s after the last change. Muted (the `muted` hint, or the `audio-volume-muted` icon) draws the bar and icon in bar's muted color. No pointer input: the surface's input region is empty.
- **Command mode:** `notify osd volume N [--muted]` and `notify osd brightness N` send exactly that call with the tags `volume` and `brightness`, so callers don't build hints.
- **Volume.** vol sends the OSD after each change it makes (`up`, `down`, `set`, `mute`), which covers the keys and bar's scroll and middle click, since both run vol. Changes from other tools (another mixer, a headset's buttons) don't show; if that's missed in use, a `vol --follow --osd` watcher can be added later, started by dwl. Decided here, closing the question the sound roadmap left open. vol talks to the bus itself through sd-bus rather than spawning `notify`, so a held key isn't a process per repeat.
- **Brightness.** dwl's `backlight()` already knows the value it set; after `SetBrightness` it spawns `notify osd brightness N` (dwl spawns for this already, through `busctl`).
- **Do-not-disturb doesn't hide the OSD** (0.4): it's feedback for a key you pressed, not an interruption.

### As built

- **The slot.** One OSD at a time, kept apart from the cards: it gets an ID, answers `CloseNotification` and sends `NotificationClosed` like any notification, but never waits and never takes a card's place. The same tag, or a `replaces_id` of its ID, updates it in place with the same ID and restarts its 1.5 s (or the sender's timeout). Another tag takes the slot over and the old one is closed with reason 4. Tags come from `x-canonical-private-synchronous`, `synchronous`, `private-synchronous` or `x-dunst-stack-tag`.
- **The surface** is a second layer surface (`notify-osd`), overlay, anchored to the bottom with a 120-pixel margin, 300×56, with an empty input region. Like the stack, it's destroyed when it hides, so the next one opens on the focused output.
- **The look:** a glyph from the icon name (speaker with 0–2 waves, microphone, sun), the bar in the accent color over a faint track, and the percent on the right. Values above 100 (vol allows 150) fill the bar and show their number. Muted (the `muted` hint, or an icon name containing `muted`) draws icon, bar and number in the muted color with the dim border.
- **`notify osd KIND PERCENT [--muted]`** sends without waiting for a reply, so a held key never waits on the bus: 40 sends took 42 ms in all. `volume`, `microphone` and `brightness` pick their icons; any other kind is used as the icon name. It also sets `transient`, so 0.4's history will skip it.
- **vol 0.5** sends the same call itself through sd-bus after the server confirms a change (`up`, `down`, `set`, `mute`), with the level it set and the mute state, tagged `volume`, or `microphone` with `-s`. `-q` changes without the popup. Without a server the call is just lost.
- **dwl's `backlight()`** spawns `notify osd brightness N` after `SetBrightness`, N being the new level in percent (at least 1).
- Checked live with an ASan and UBSan build: `vol set` at the current level, `notify osd` for each kind and muted, 40 sends in a row (one ID throughout), the slot passing from brightness to volume (reason 4), expiry (reason 1), and a card at the same time. Nothing reported. The keys themselves need dwl restarted.

### Checks

- [ ] Holding volume up shows one popup moving smoothly, gone 1.5 s after release
- [ ] Mute shows the muted color; unmute shows the level again
- [ ] The brightness keys show the level, including the 1% steps below 10%
- [ ] Bar's scroll on the volume module shows the OSD too
- [x] Notifications and the OSD at the same time don't overlap (the OSD takes no clicks)

## 0.4: Config, do-not-disturb, history and the bar

### Config

`~/.config/notify/notify.conf`, written with defaults on first run by `desk_write_default`, reloaded when it changes:

```ini
[popup]
corner = top-right        # top-left, top-right, bottom-left, bottom-right
width = 360
margin = 12
gap = 8
max_visible = 5
timeout = 5000            # ms for -1; low gets 60% of it
max_body_lines = 5

[osd]
position = bottom         # top, center, bottom
width = 300
timeout = 1500

[font]
family = sans-serif
size = 13

[history]
size = 100
```

Colors stay the palette's; `desktop.conf`'s `[font]` and `[theme]` apply under notify's own, as for every app.

### Do-not-disturb

While on, normal and low notifications go straight to history without a card; critical ones still show, and so does the OSD. `notify dnd on|off|toggle` and the bar's click switch it. It's kept across restarts in `$XDG_STATE_HOME/notify/state`.

### History

- The last `size` notifications that closed for any reason other than `CloseNotification` (the app taking one back means it's no longer true), plus everything that arrived during DND, newest first, in memory. Advertises `persistence`.
- **Where it shows: a panel drawn by notify itself**, a layer surface under bar on the right, toggled by `notify history`. This settles the open question in PLAN.md: notify owns the data, so drawing it there avoids a second copy in bar or a window of its own. Each entry is a card as it was (actions included, while the sender is still on the bus); a click invokes the default action, the panel's Clear empties it. Escape or a click outside closes it; for that the panel takes keyboard focus (on-demand interactivity) while open.
- Not written to disk: notifications can hold private text, and a reboot clearing them is the safer default. Revisit if it's missed.

### notify's own interface, and bar

- notify exports `/org/desk/Notify` with interface `org.desk.Notify`: properties `Unread` (u) and `Dnd` (b), with `PropertiesChanged`, and methods `SetDnd(b)`, `ToggleHistory()`, `Clear()`. The command mode uses it.
- Unread counts what went to history unseen (during DND, or expired without a click); opening the panel resets it.
- A `[notify]` bar module subscribes over sd-bus (bar already has the bus open): a bell glyph, the count when non-zero, a crossed bell during DND. Click runs `notify history`, middle click `notify dnd toggle`. When notify isn't running, the module shows nothing.

### As built

- **Config** as above, with no inline comments (desk's INI reader takes only whole-line comments, so the sample has them on their own lines). Ranges: width 200–1200, margin 0–500, gap 0–100, max_visible 1–20, timeout 500–600000, max_body_lines 1–20, osd width 150–1000, osd timeout 300–10000, font size 6–48, history size 0–1000. A bad value or unknown key is reported on stderr with its line and the default kept. A second `DeskWatch` reloads it: new fonts if `[font]` changed, every surface reopened in its new place, history trimmed. The small and icon fonts scale with `size` (11 and 30 at 13). Bottom corners stack newest at the bottom, nearest the corner. `desktop.conf` doesn't exist in desk yet, so only notify's own file applies.
- **Cards show the time** they arrived (`%H:%M`, muted, right of the app name); the app line is always there now.
- **DND** as planned; `notify dnd` with no argument prints the state, and every form prints the result.
- **History and persistence.** With `persistence` advertised, a notification isn't closed to its sender when its card goes: expired ones (and waiting ones dropped by a flood) move to history unread with no signal, and their actions still work from the panel. A dismissed card is closed (2), loses its actions and is kept as read. An invoked one is closed (2) and gone. `CloseNotification` closes (3) and removes it from either place. Trimming past `size`, `size = 0` and `transient` close (1) whatever wasn't closed yet; Clear closes (2); shutdown closes (4). A `replaces_id` naming a history entry that's still open brings it back under the same ID. This differs from the plan's "closed for any reason other than CloseNotification": that one still holds, invoked ones are gone too since they were acted on.
- **The panel** is a layer surface on the top layer (not under bar: bar is also top, and a full-height column beside it reads fine), on the stack's side, full height minus the margins, `width + 24` wide. Header: Notifications, Do not disturb (filled when on), Clear, ×. Entries newest first, the wheel scrolls. Left click runs the default action or a button (only if not yet closed) and removes the entry; middle or right click removes it; links open. Layer shell is bound at version 4 for on-demand keyboard focus: dwl gives it focus when clicked, after which Escape closes it, and so does focus moving to another window. Opening it marks everything read; arrivals while it's open are read.
- **`org.desk.Notify`** also has `ToggleDnd() → b`; `SetDnd` and `ToggleHistory` return the new state.
- **bar's `[notify]`** is text like the other modules (bar has one font and no fallback, so no bell glyph): `Notif`, `Notif 3`, `Notif DND 3`, dimmed in `dnd_color` (the palette's muted) during DND. Keys: `enabled`, `custom_text`, `dnd_color`, `click` (`notify history`), `middle_click` (`notify dnd toggle`). It reads the properties with auto-start off, so bar never starts notify; it's left of the volume module.

### Checks

- [x] Changing `corner` and `width` in the config moves the next popups without a restart (bottom-left, width 300, font 15 and a top OSD checked live; a bad key reported with its line)
- [x] DND on: `notify send` shows nothing, the count goes up, critical still shows, the OSD still shows
- [x] The history panel lists them newest first (screenshot); Clear, CloseNotification, replace-from-history, trimming and shutdown send the right NotificationClosed (dbus-monitor); clean under ASan and UBSan
- [ ] By hand: clicking an entry with a default action invokes it; the header buttons; Escape after clicking the panel; the wheel
- [x] Bar's module follows the count and DND live (a second bar instance), and shows nothing without the daemon

## 1.0

- **Checks on real senders:** Helium (site notifications, its download notices), `notify-send` with every option (`-a`, `-u`, `-t`, `-i`, `-c`, `-h`, `-r`, `-A`, `-w`, `-p`), `gdbus` and `busctl` calls, many at once (a loop of 1000), a sender that crashes after sending one with actions, outputs coming and going (unplugging the monitor with a card and the OSD shown), dwl restarting under the daemon (notify reconnects, or exits and is activated again).
- **Senders in this desktop**, now that there's a server: blue ("Headphones connected, 80% battery", low battery), shot (saved, with the file as the image; its `--delay`), files (a long copy finished), page (a file that failed to reload). Each goes in that app's own roadmap; notify only has to be ready.
- **Fuzzing** the inputs that come from other processes: the markup parser, the `image-data` decoder, the hints dictionary, and `notify.conf`, each with a libFuzzer harness under ASan and UBSan.
- A week as the only notification server, with the OSD on the keys.
- README with the command line, the config, the capabilities and the checks; tag `notify-1.0.0`.

## Later, not scheduled

- **Fading in and out** belongs to dwl's compositor effects: step 2 fades windows on map and unmap, and extending it to layer surfaces gives notify's cards and OSD the same for free. The blur behind them is step 6. notify itself stays still.
- **The lock screen.** How `lock` shows or hides notifications is lock's question. The likely answer: notify learns of the lock through the session-lock protocol or logind's `LockedHint`, and while locked shows only a count, with the text kept until unlock.
- **Reminders** for `todo` and `cal`, once those exist, as ordinary notifications they send.
- **Grouping** cards from the same app when more than `max_visible` arrive at once, if floods turn out to be common in use.
