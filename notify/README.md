# notify

The desktop's notification server (`org.freedesktop.Notifications`, spec 1.2)
and its volume and brightness popups. Notifications are cards
stacked in a corner of the focused output (top-right by default, under bar),
drawn on a layer surface in the wallpaper's palette, and kept in a history
panel afterwards. The plan is in
[docs/notify-roadmap.md](../docs/notify-roadmap.md).

## Build and install

```sh
make
make install PREFIX=~/.local   # the binary and the D-Bus service that starts it
```

Needs wayland-client, wlr-protocols, freetype2, fontconfig, libpng, libjpeg
and libsystemd (sd-bus). No daemon needs starting by hand: the first
notification starts it through D-Bus activation, with the environment dwl
hands to D-Bus at startup. Only one server can own the name, so remove or
stop mako, dunst or similar first.

## Usage

```text
notify                              run the daemon (what D-Bus starts)
notify send [-a APP] [-i ICON] [-u low|normal|critical] [-t MS] [-r ID] SUMMARY [BODY]
                                    send one notification and print its ID
notify close ID                     close one
notify osd KIND PERCENT [--muted]   the level popup: volume, microphone,
                                    brightness, or an icon name
notify dnd [on|off|toggle]          do not disturb; prints the state
notify history                      open or close the history panel
notify clear                        empty the history
notify -v                           print the version
```

`-t` is milliseconds: -1 (the default) lets notify choose, 0 never expires.
`-r` replaces a shown notification in place. `ICON` is a file path, a
`file://` URI or an icon name. `send` and `close` exit 1 when no server
answers within 3 seconds. `osd` doesn't wait for an answer, so it can run on
every key repeat. `dnd`, `history` and `clear` start the daemon if it isn't
running.

## Config

`~/.config/notify/notify.conf`, written with the defaults on the first run
and read again whenever it changes (no restart). Comments go on their own
lines.

| Section | Keys |
| --- | --- |
| `[popup]` | `enabled` (`false` keeps only the OSD; other notifications are closed on arrival, not kept), `corner` (`top-left`, `top-right`, `bottom-left`, `bottom-right`), `width` (200–1200), `margin` (0–500), `gap` (0–100), `max_visible` (1–20), `timeout` (500–600000 ms; low urgency gets 60%), `max_body_lines` (1–20) |
| `[osd]` | `position` (`top`, `center`, `bottom`), `width` (150–1000), `timeout` (300–10000 ms) |
| `[font]` | `family` (a fontconfig name), `size` (6–48) |
| `[history]` | `size` (0–1000; 0 keeps none) |

Sizes are logical pixels. Bad values are reported on stderr with their line
and the default is kept. Colors come from the palette.

## What it does

- **Cards:** the app name and the time it arrived, the summary in bold (two
  lines at most) and the body (`max_body_lines`, cut with `…`), with the icon
  on the left. At most `max_visible` show, newest nearest the corner; more
  wait and appear as cards leave, critical ones first.
- **Expiry:** the sender's timeout, or `timeout` (60% of it for low urgency). Critical
  ones stay until dismissed. The pointer over the stack holds every timer;
  leaving gives them back what was left plus a second.
- **Mouse:** left click runs the sender's default action, or dismisses the
  card; right click dismisses all of them; middle click dismisses one. Links
  in the body (web and mail only) open with `xdg-open`. Action buttons (up to
  three) send `ActionInvoked` and close the card, unless it's resident.
- **History:** cards that expire (or never got shown in a flood) go to
  history unread, still open to their sender, so their actions keep working
  from the panel. Dismissed ones go there read, with their actions gone.
  `notify history` (or a click on bar's `Notif`) opens the panel down the
  stack's side: newest first, the wheel scrolls, a click runs the default
  action or a button and removes the entry, middle or right click removes
  it. Its header has Do not disturb, Clear and ×; Escape closes it once it
  has been clicked, and so does clicking another window. History is in
  memory only: a restart clears it.
- **Do not disturb:** non-critical notifications go straight to history with
  no card; critical ones and the OSD still show. Kept across restarts in
  `~/.local/state/notify/state`.
- **Markup:** `<b>`, `<i>`, `<u>`, `<a href>`, `<br>` and entities. Other
  tags are dropped with their text kept.
- **Icons:** the `image-data` hint, then `image-path`, then the icon
  argument. Files are PNG or JPEG. There's no icon theme, so names map to
  Nerd Font glyphs (`dialog-warning`, `audio-volume-*`, `bluetooth`,
  `battery-*`, `network-*` and so on); other names draw the app's first
  letter.
- **Urgency:** low has a dim border, critical the palette's urgent color.
- **Colors** come from wall's palette and follow it live.
- **The OSD:** a notification with the `value` hint (a percent) is drawn as
  a level popup (bottom centre by default) instead of a card: an icon, a bar and
  the number, gone after `[osd] timeout`. One with the same synchronous tag
  (`x-canonical-private-synchronous`) replaces it in place, so a held key
  shows one popup moving. The `muted` hint greys it out. vol sends one after
  every change, and dwl's brightness keys run `notify osd brightness N`.
  While caliv runs with its OSD (`caliv msg osd` succeeds), notify takes
  these notifications as before but leaves the popup to caliv, which shows
  the same changes itself.

Capabilities: `body`, `body-markup`, `body-hyperlinks`, `actions`,
`icon-static`, `persistence`. Hints read: `urgency`, `image-data`, `image-path`,
`desktop-entry`, `resident`, `transient`; sound hints are ignored.

notify also exports `org.desk.Notify` at `/org/desk/Notify` on the same
name: properties `Unread` (u) and `Dnd` (b), both signalled on change, and
methods `SetDnd(b) → b`, `ToggleDnd() → b`, `ToggleHistory() → b` and
`Clear()`. bar's `[notify]` module and the commands above use it.

## Checks

0.1:

- [x] `notify send hi there` shows a card and prints its ID
- [x] `GetServerInformation` answers through `busctl`
- [x] The first `notify send` with no daemon running starts it
- [x] `-r ID` replaces in place; `-t 0` stays
- [x] Hovering the stack holds it; leaving lets it expire
- [x] A second daemon refuses to start and names the owner
- [ ] Helium's site notifications appear

0.2:

- [x] Bold, italic, underline and links draw
- [x] Clicking a link opens the browser
- [x] `image-data` and `-i /path/to/a.png` show their images
- [x] Critical stays, in the urgent color
- [x] Clicking an action button reports its key (`notify-send -A yes=Yes -A no=No`, which needs libnotify)
- [x] A malformed `image-data` shows no icon and doesn't crash

0.3 (after restarting dwl):

- [x] Holding volume up shows one popup moving, gone 1.5 s after release
- [x] Mute shows the muted color; unmute shows the level again
- [x] The brightness keys show the level, including the 1% steps below 10%
- [x] Scrolling on bar's volume module shows it too
- [x] A card and the OSD at the same time don't overlap

0.4:

- [x] Changing `corner`, `width` and the font in the config moves the next popups without a restart
- [x] DND on: `notify send` shows nothing and the count goes up; critical and the OSD still show
- [x] The panel lists history newest first; Clear, close, replace and trimming send the right `NotificationClosed`
- [ ] Clicking an entry with a default action invokes it; the header buttons; Escape after clicking the panel; the wheel
- [x] bar's `Notif` follows the count and DND live
