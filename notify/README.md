# notify

The desktop's notification server (`org.freedesktop.Notifications`, spec 1.2)
and its volume and brightness popups. Notifications are cards
stacked in the top-right corner of the focused output, under bar, drawn on a
layer surface in the wallpaper's palette. The plan is in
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
notify -v                           print the version
```

`-t` is milliseconds: -1 (the default) lets notify choose, 0 never expires.
`-r` replaces a shown notification in place. `ICON` is a file path, a
`file://` URI or an icon name. `send` and `close` exit 1 when no server
answers within 3 seconds. `osd` doesn't wait for an answer, so it can run on
every key repeat.

## What it does

- **Cards:** the app name, the summary in bold (two lines at most) and the
  body (five lines, cut with `…`), with the icon on the left. At most five
  show, newest on top; more wait and appear as cards leave, critical ones
  first.
- **Expiry:** the sender's timeout, or 5 s (3 s for low urgency). Critical
  ones stay until dismissed. The pointer over the stack holds every timer;
  leaving gives them back what was left plus a second.
- **Mouse:** left click runs the sender's default action, or dismisses the
  card; right click dismisses all of them; middle click dismisses one. Links
  in the body (web and mail only) open with `xdg-open`. Action buttons (up to
  three) send `ActionInvoked` and close the card, unless it's resident.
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
  a level popup at the bottom centre instead of a card: an icon, a bar and
  the number, gone after 1.5 s. One with the same synchronous tag
  (`x-canonical-private-synchronous`) replaces it in place, so a held key
  shows one popup moving. The `muted` hint greys it out. vol sends one after
  every change, and dwl's brightness keys run `notify osd brightness N`.

Capabilities: `body`, `body-markup`, `body-hyperlinks`, `actions`,
`icon-static`. Hints read: `urgency`, `image-data`, `image-path`,
`desktop-entry`, `resident`, `transient`; sound hints are ignored.

## Checks

0.1:

- [x] `notify send hi there` shows a card and prints its ID
- [x] `GetServerInformation` answers through `busctl`
- [x] The first `notify send` with no daemon running starts it
- [x] `-r ID` replaces in place; `-t 0` stays
- [ ] Hovering the stack holds it; leaving lets it expire
- [x] A second daemon refuses to start and names the owner
- [ ] Helium's site notifications appear

0.2:

- [x] Bold, italic, underline and links draw
- [ ] Clicking a link opens the browser
- [x] `image-data` and `-i /path/to/a.png` show their images
- [x] Critical stays, in the urgent color
- [ ] Clicking an action button reports its key (`notify-send -A yes=Yes -A no=No`, which needs libnotify)
- [x] A malformed `image-data` shows no icon and doesn't crash

0.3 (after restarting dwl):

- [ ] Holding volume up shows one popup moving, gone 1.5 s after release
- [ ] Mute shows the muted color; unmute shows the level again
- [ ] The brightness keys show the level, including the 1% steps below 10%
- [ ] Scrolling on bar's volume module shows it too
- [x] A card and the OSD at the same time don't overlap
