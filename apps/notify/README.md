# notify

The command line for the desktop's notifications. The server is
[callia](../../callia/README.md) since its 0.6: it owns
`org.freedesktop.Notifications` and draws the cards and the history panel.
notify sends to it as any application would, and drives its do not disturb
and history through `org.desk.Notify`. The daemon notify used to be, with
its config, is gone. The plan was in
[docs/notify-roadmap.md](../../docs/notify-roadmap.md).

## Build and install

```sh
make
make install PREFIX=~/.local
```

Needs libsystemd (sd-bus). An older notify installed a D-Bus service file
that starts its daemon; remove it with the daemon gone:

```sh
rm ~/.local/share/dbus-1/services/org.freedesktop.Notifications.service
pkill -x notify
```

## Usage

```text
notify send [-a APP] [-i ICON] [-u low|normal|critical] [-t MS] [-r ID] SUMMARY [BODY]
                                    send one notification and print its ID
notify close ID                     close one
notify osd KIND PERCENT [--muted]   a level popup: volume, microphone,
                                    brightness, or an icon name
notify dnd [on|off|toggle]          do not disturb; prints the state
notify history                      open or close the history panel
notify clear                        empty the history
notify -v                           print the version
```

`-t` is milliseconds: -1 (the default) lets callia choose, 0 never expires.
`-r` replaces a notification in place. `ICON` is a file path, a `file://`
URI or an icon name. Every command exits 1 when no server answers within
3 seconds. `osd` doesn't wait for an answer, so it can run on every key
repeat; callia takes it and leaves it to its OSD, which shows volume and
brightness changes from its own services.

## Checks

- [x] `send`, `send -r`, `close`, `osd`, `dnd`, `dnd on`, `dnd toggle`,
      `history` and `clear` against callia on a private session bus
- [x] With no bus: one line saying so and exit 1
- [x] With no command: says callia is the server, prints the usage, exit 2
