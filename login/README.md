# login

The login manager: the screen after boot and after logging out. It takes
after SDDM, so the whole screen is a theme. A theme is a folder of Lua,
written the way callia's components are. The plan, 0.1 to 1.0, is in
[docs/login-roadmap.md](../docs/login-roadmap.md).

This is 0.1, logging in. login doesn't authenticate anyone itself:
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
# Unset means livia if it's installed, else the first one.
session = livia
# The user name filled in, so only the password is asked.
user = alice
```

## Themes

A theme is a folder in `/usr/share/login/themes/NAME/`:

| File | What it is |
|---|---|
| `metadata.conf` | `name`, `author`, `version`, `description`, `screenshot`, and `api`, the version of the `greeter` table it needs (1 now). A theme with no `api`, or one past this login's, isn't run |
| `theme.conf` | The theme's options, `key = value`, read as `greeter.config` |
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
| `user` | login.conf's `user`, or nil |
| `session`, `sessions` | The default session's id, and every session as `{ id, name }` |
| `hostname` | The machine's name |
| `config` | `theme.conf`'s options: `true`, `false` and numbers as themselves, the rest as strings |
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
(the same `style` as the shell): a clock, the date, the user and password
fields, and an error that shakes the fields. Escape backs out of a question
past the password. Its options are `clock_format` and `date_format`.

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

Still to check on real hardware (0.1's last step): greetd itself, in QEMU
first, with a second user, wrong passwords, a theme with a syntax error,
and greetd restarted under it.
