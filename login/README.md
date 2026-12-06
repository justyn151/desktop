# login

The login manager: the screen after boot and after logging out. It takes
after SDDM, so the whole screen is a theme. A theme is a folder of Lua,
written the way callia's components are. The plan, 0.1 to 1.0, is in
[docs/login-roadmap.md](../docs/login-roadmap.md).

This is 0.3, styling: the shipped theme changed through its options alone
(the background, where things sit, the colours, the motion, the words),
options that apply as soon as they're saved, your wallpaper and colours on
the login screen, and a second theme, `curtain`. 0.2 brought the users,
sessions, layouts and power; 0.1 was logging in. login doesn't
authenticate anyone itself:
[greetd](https://sr.ht/~kennylevinsen/greetd/) does that, as root,
through PAM. login is the screen that asks for what greetd asks for.
Three parts make it up:

- **`livia --greeter CMD`** is livia with nothing but CMD on screen. It
  reads no `livia.conf`, so there are no bindings but VT switching. There's
  no XWayland and no title bars, and it exits as CMD does.
- **`callia greeter`** draws the theme and talks to greetd over its socket.
  It has none of the shell's services (notifications, the wallpaper,
  `callia msg`, audio, the session's buses).
- **`login-greeter`**, in this folder, is the wrapper greetd runs. If the
  login screen fails three times in a row (livia or callia crashing, not a
  wrong password), it runs greetd's text greeter, `agreety`, so there's
  always a way in.

## Install

As root, with greetd installed (`pacman -S greetd`, which also adds the
`greeter` user):

```sh
make -C livia install PREFIX=/usr
make -C callia install PREFIX=/usr
make -C login install PREFIX=/usr
systemctl enable greetd   # after trying it: see below
```

`make -C login install` installs:

- `/usr/bin/login-greeter`
- the themes in `/usr/share/login/themes/`
- `/etc/login.conf`, only when there isn't one already
- `/var/lib/login/greeter/`, owned by `greeter`, where the login screen
  remembers the last user and each user's session
- `/var/lib/login/USER/` for each user who can log in, owned by them,
  where callia shares their look (below). For a user added later, run
  `make -C login users` as root
- `/etc/greetd/config.toml`, which runs `login-greeter` as `greeter` on
  tty1. greetd's own config is kept as `config.toml.orig`, and
  `make uninstall` puts it back.

Before enabling greetd for boot, try it from a text login on tty2:
`systemctl start greetd` brings up the login screen on tty1. Keep tty2 open
until a login has worked.

The session started is a `.desktop` file from `/usr/share/wayland-sessions`
(or `/usr/local/share`). greetd runs its `Exec` through `/bin/sh` after
sourcing `/etc/profile` and `~/.profile` (not `~/.bash_profile`), so
anything the session needs on `PATH` has to be set there.

## /etc/login.conf

```ini
[login]
# The theme: a folder in /usr/share/login/themes.
theme = callia
# The session: a file's name in wayland-sessions without .desktop.
# Unset means livia if it's installed, else the first one. A user's last
# session comes first.
session = livia
# The user chosen at first. Unset means whoever logged in last.
user = alice

# The users listed: from min_uid to max_uid, with a shell one can log in
# with (not nologin or false), and not in hide_users. With
# list_users = false the theme asks for a name instead.
list_users = true
min_uid = 1000
max_uid = 60000
hide_users = guest, test

# The keyboard, as xkb has it. Several layouts can be switched between
# on the login screen.
layout = us,de
variant =
options =
# Num Lock at start: true or false. Unset leaves it as it is.
numlock = true
```

An installed `login.conf` is never replaced, so a new option you don't
add keeps its default.

Autologin isn't here yet. It's greetd's `initial_session`, in greetd's
own config, and comes with the Settings page in 0.5.

**Avatars** come from `/var/lib/AccountsService/icons/USER` (where SDDM
and GNOME keep them), else `/var/lib/login/USER/avatar.png`. A user with
neither gets their initials. The greeter user has to be able to read the
file.

**Your look on the login screen.** The login screen runs as `greeter`,
which can't read your home. So callia, in your session, copies your
wallpaper into `/var/lib/login/USER/` and writes `look.conf` there,
naming the copy and holding your palette's colours. It does this at
start and whenever the wallpaper or the palette changes. The new copy is
written first, then `look.conf` is replaced, and only then are older
copies deleted. The folder only ever holds what's in use now, and a plain
colour wallpaper leaves no picture there. A theme sees it as
`greeter.users[i].wallpaper` and `.palette`. Not wanted? Put
`share = false` under `[login]` in `~/.config/callia/callia.conf`: callia
empties the folder at once and shares nothing more. Deleting a user
doesn't remove their folder; remove it with them.

## Themes

A theme is a folder in `/usr/share/login/themes/NAME/`:

| File | What it is |
|---|---|
| `metadata.conf` | `name`, `author`, `version`, `description`, `screenshot`, and `api`, the version of the `greeter` table it needs (2 now). A theme with no `api`, or one past this login's, isn't run |
| `theme.conf` | The theme's options, `key = value`, read as `greeter.config`. Sections only group them |
| `main.lua` | The screen: returns a `Layer`, as a callia component does |
| `lib/` | The theme's own modules, for `require` |

A theme is written like a callia component, with the same widgets,
`state`, `style`, `theme`, animation, `clock` and `battery`. It also gets
the `greeter` table:

| `greeter` | What it is |
|---|---|
| `login(user, password[, session])` | Starts a login, returning `true`, or `false` and why. The password goes to greetd's first secret question, and success starts the session (callia exits, then greetd starts it). `session` is an id or a name from `sessions`; the default is login.conf's |
| `busy` | A login is under way |
| `error` | Why the last login failed (`"That password isn't right"`), or nil |
| `failures` | How many logins have failed. It goes up by one each time, so `callia.on_change` on it can shake something |
| `message` | What greetd said to show (PAM's info and error messages), or nil |
| `prompt` | A question past the password, `{ text, kind }` with `kind` `"secret"` or `"visible"` (a code, a new password), or nil |
| `answer(text)` | Answers `prompt` |
| `cancel()` | Gives up the login under way |
| `user` | login.conf's `user`, else whoever logged in last, or nil |
| `users` | The users to list, in uid order, each `{ name, real_name, avatar, session, logged_in, wallpaper, palette }`: `avatar` is a picture's path or nil, `session` the id of the one they last started, `logged_in` whether they have a session open, `wallpaper` the path of their shared wallpaper or nil, `palette` their shared colours by wall's names (`background`, `foreground`, `accent`, `urgent`, …) or nil |
| `list_users` | Whether login.conf wants the users listed, or a name asked for |
| `session`, `sessions` | The default session's id, and every session as `{ id, name }`. `login` without a session starts the user's last one, else this |
| `layouts`, `layout` | The keymap's layouts by name (`English (US)`), and the number of the one in use, from 1 |
| `set_layout(i)` | Switches to layout `i` |
| `capslock`, `numlock` | Whether each is on |
| `power` | `{ can_suspend, can_hibernate, can_reboot, can_poweroff }` as logind allows the greeter, and `suspend()`, `hibernate()`, `reboot()`, `poweroff()`. A refusal goes to `error` |
| `hostname` | The machine's name |
| `config` | The theme's options: `true`, `false` and numbers as themselves, the rest as strings. `theme.conf`, then `theme.conf.user` beside it, then `/etc/login.conf.d/THEME.conf`, each over the one before. Saving any of them runs the theme again with the new options, its `state` kept |
| `image(path)` | A picture to draw, decoded off the main thread: `{ image, soft, width, height }`, `image` for `Image`, `soft` a blurred copy, or nil while it decodes (the binding builds again when it's ready) or if it can't be. The last 8 asked for are kept |
| `images(folder)` | The pictures in a folder, by name, as paths: for a slideshow |
| `leave_after(seconds)` | Holds the session back that long (at most 3) once it's started, for the theme's way out |
| `leaving` | The session has started: play the way out now |
| `theme_error` | For the fallback theme: why the theme failed |

**The sandbox.** A theme runs as the `greeter` user, in a Lua with only the
base library, `string`, `table`, `math`, `utf8`, `coroutine`, and from `os`
only `time`, `date`, `clock` and `difftime`. There's no `io`, `debug`,
`package`, `dofile` or `loadfile`, and no `string.dump`. `load` takes text
only, never bytecode. `require` finds the theme's own `lib/NAME.lua`, then
callia's shipped `ui`, and nothing else: no paths and no C modules. callia's
`exec`, `files`, `compositor`, `apps`, `audio`, `network`,
`notifications`, `wallpaper`, `callia.send` and `callia.on_message` aren't
there. A theme can draw anything and do nothing else. callia's limits still
apply: 50 ms for each run of a theme's code, and 64 MiB of memory.

**Never a dead end.** A theme that can't be found, can't be read, needs a
newer API, fails to load, or throws or hangs later is replaced by a
fallback built into callia
([callia/greeter/fallback.lua](../callia/greeter/fallback.lua)). It's a
name and password field on a plain background, with why the theme failed
along the bottom. If the fallback fails as well, callia exits, and after
three failures the wrapper runs agreety.

The shipped theme, [themes/callia](themes/callia), has the desktop's look
(the same `style` as the shell), laid out as SDDM's usual screen:

- **Middle:** a clock and the date, then the users as a row of avatars
  with the last one to log in chosen. Click one, or use Up and Down, to
  choose another. Below them are the chosen user's password, a Caps Lock
  warning, and an error that shakes the fields.
- **Top:** the machine's name, the battery, a menu of keyboard layouts
  (when there's more than one) and a menu of sessions (when there's more
  than one). The session menu starts at the user's last.
- **Bottom right:** suspend, restart and shut down, whichever logind
  allows.

With `list_users = false` it asks for a name instead. Escape backs out of
a question past the password.

Everything else is an option in its
[theme.conf](themes/callia/theme.conf), which explains each one. Put
yours in `theme.conf.user` beside it, or in
`/etc/login.conf.d/callia.conf`, rather than in `theme.conf`, which an
update replaces. The options cover:

- **Background:** a colour, a gradient, a picture, a slideshow of a
  folder, or the chosen user's wallpaper (the default, falling back to a
  colour). It can be blurred, dimmed and tinted. Choosing another user
  crossfades to their wallpaper.
- **Layout:** the login box in the centre, on the left or on the right;
  the users as avatars, a list, or a field to type a name; and what shows
  in the middle and in each corner (`clock`, `date`, `hostname`,
  `battery`, `layout`, `session`, `power`, `greeting`).
- **Look:** the desktop's colours, the chosen user's, or four fixed ones.
  Fonts and sizes, roundness, a frosted-glass pane behind the login box,
  and the avatars' shape and size.
- **Motion:** how the screen comes in, how a user change looks, the shake,
  and the way into the session (a fade or a zoom).
- **Text:** the clock and date formats, the greeting (`Welcome back, %n`),
  and the placeholders.

A video background waits for callia's `Video` widget (callia 1.1).
Options for each output separately aren't here yet: every screen shows
the same.

The second theme, [themes/curtain](themes/curtain), is a phone's lock
screen. A big clock covers the wallpaper; a key or a click lifts it like a
curtain to show the chosen user, their password over the wallpaper
blurred, and the other users to switch to. Left alone, the curtain falls
again (`idle`, 30 seconds). Choose it with `theme = curtain` in
login.conf.

## Checks

livia's `make check` covers `--greeter`: the command's exit status (and
128 + signal when it's killed), no config written, no X display and no
title bars.

The rest was checked against a stand-in for greetd that speaks its
protocol, with livia headless, `probe input` typing and grim taking
screenshots:

- A wrong password: the error and the shake, then `cancel_session`.
- The right password: `start_session` with the session's command and
  `XDG_SESSION_TYPE`, `XDG_SESSION_DESKTOP` and `XDG_CURRENT_DESKTOP`, then
  callia and livia exit 0.
- An info message, then a second question answered.
- JSON escapes in greetd's messages.
- A theme with a syntax error, and one that loops: the fallback, showing
  why.
- A theme trying every way out of the sandbox: `io`, `os.execute`,
  `os.getenv`, `debug`, `package`, `dofile`, `loadfile`, bytecode through
  `load`, `string.dump`, `require` of `../`, of an absolute path and of
  `io`, plus `exec`, `files` and the rest. Every one was refused.
- The wrapper falling back to agreety after three failures.
- 0.2: the users from passwd with uid limits and `hide_users`. Choosing a
  user by click and by Up and Down. The session menu, with the choice sent
  to greetd. login.conf's `layout = us,de` and `numlock` reaching callia
  through livia. The Caps Lock warning. The last user and their session
  written to the state file and chosen again at the next start. Power
  buttons shown from logind's answers (not pressed). All of it under ASan
  and UBSan.
- 0.3: each option file changed while the screen was up, and the screen
  redrawn with the new options. The shared wallpaper as the background,
  the gradient, a folder as a slideshow, glass, left and right, the list
  of users, fixed colours, the zoom into the session waiting the
  `leave_time` it was given. callia in a session sharing its wallpaper:
  a new wallpaper replaced the old copy, a plain colour removed it, a
  folder without write permission was left alone, and `share = false`
  emptied the folder (`true` filled it again). curtain lifting on a
  key and a click, falling after `idle`, a wrong password, and a login.
  Under ASan and UBSan.

On the laptop, through greetd itself: logging in, the layout menu with a
real keyboard, the power buttons and a second user. Still to check there:
an avatar picture.
