# Writing login themes

login's screen is a theme: a folder of Lua that callia runs as the login
screen. This is how to write one: a theme from an empty folder, then the
folder's files, everything a theme can use, the shipped theme's options,
and how to try, check and install a theme. How login itself works and is
installed is in [login/README.md](../login/README.md).

A theme is written like one of callia's components, with the same
widgets, `state`, `style`, animation and services. If you've written a
component, most of this is the `greeter` table and the sandbox.
callia's widgets are in [callia/README.md](../callia/README.md#writing-components).

## A theme from an empty folder

Make a folder anywhere, `~/hello`, with two files. `metadata.conf` says
what the theme is and which version of the `greeter` table it needs:

```ini
name = hello
author = you
version = 0.1.0
description = A clock, a name and a password
api = 2
```

`main.lua` returns the screen, a `Layer` covering the output:

```lua
local user = state(greeter.user or "")
local password = state("")

local function login()
  greeter.login(user.value, password.value)
  password.value = ""
end

-- A text field on a rounded background.
local function field(id, value, placeholder, secret, submit, focus)
  return Row {
    width = 280, height = 44, padding = { 0, 18 }, align = "center",
    radius = 22, background = "#ffffff1a",
    Input {
      id = id, grow = 1, size = 16, font = style.font, color = "#ffffff",
      placeholder = placeholder, placeholder_color = "#ffffff88",
      value = function() return value.value end,
      on_change = function(text) value.value = text end,
      secret = secret, focus = focus, on_submit = submit,
    },
  }
end

return Layer {
  layer = "overlay", anchor = "fill", output = "focused",
  keyboard = "exclusive", namespace = "login",
  background = "#20242c",

  Box { -- A Box centres what's in it; the Layer stretches it over the screen.
    Column {
      align = "center", gap = 14,
      Text { function() return clock.format("%H:%M") end,
        size = 72, font = style.font, bold = true, color = "#ffffff" },
      field("user", user, "User", false, function() callia.focus("password") end, user.value == ""),
      field("password", password, "Password", true, login, user.value ~= ""),
      Text { function() return greeter.error or "" end, font = style.font, color = "#ff8a80" },
    },
  },
}
```

Try it in a window of your session:

```sh
login-theme test ~/hello
```

It runs as it would at the login screen, with made-up users and a
pretend login. The password `fail` fails, `otp` asks a second question,
and any other password pretends to log in. Nobody is logged in for real
and nothing is written. Save `main.lua` and the window shows the change;
a mistake shows in callia's error panel over the last version that
worked. Closing the window ends the test.

Then check it in every state it can be in:

```sh
login-theme check ~/hello -o ~/hello/preview.png
```

This runs the theme offscreen once for each state: the usual screen, a
wrong password, a second question, a message, logging in, going into
the session, and `list_users = false`. It reports what fails in any of
them, pictures that can't be read, and options set that `theme.conf`
doesn't have. The usual screen is drawn into `preview.png`.

`hello` has a bug that `check` doesn't catch: `greeter.prompt` never
shows, so a second question (an expired password, a one-time code)
would leave the user stuck. Every theme should show `greeter.prompt` and
answer it with `greeter.answer`; see the shipped themes. Then make an
archive of the folder and install it:

```sh
tar -czf hello.tar.gz -C ~ hello
login-theme install hello.tar.gz
```

`install` checks the theme first and won't install one with problems. It
asks for your password (through `pkexec`) to put the theme in
`/usr/share/login/themes/`. Choose it with `theme = hello` in
`/etc/login.conf`.

## The folder

`/usr/share/login/themes/NAME/`, for an installed one:

| File | What it is |
|---|---|
| `metadata.conf` | `name`, `author`, `version`, `description`, `screenshot` (a picture of it, `preview.png`), and `api`: the version of the `greeter` table it needs. This login's is 2. A theme with no `api`, or one past this login's, isn't run |
| `main.lua` | The screen: returns a `Layer` |
| `theme.conf` | Its options, `key = value`, read as `greeter.config`. `[sections]` only group them. Give every option a comment and a default: people change themes through these |
| `lib/NAME.lua` | Its own modules, for `require("NAME")` |
| `assets/` | Pictures and the like: `Image { greeter.directory .. "/assets/logo.png" }` |

Settings' Login screen page makes a field of each option, from
`theme.conf` alone:

- The title is the key (`clock_size` is "Clock size"), and the comment
  right above it is the explanation. Keys straight under another (no blank
  line, no comment between) share that comment, which is shown once.
- `true` or `false` gives a switch, and a number gives a number field.
- A key ending in `font` gets the font picker. One ending in `color`, or
  named `tint`, or ending in `_from` or `_to`, gets the palette's colours
  and a hex field.
- A key ending in `image` or `picture` gets files' picker. The picture is
  copied into the user's folder in `/var/lib/login`, because the greeter
  can't read anyone's home. A key ending in `folder` picks a folder.
- When the comment lists words as `a, b or c` (anything in brackets is
  skipped) and the default is one of them, the key is a choice: three or
  fewer as buttons, more as a menu.
- Anything else is a text field.
- Each `[section]` is a card titled after it. Keys before any section are
  in one called "Options".

Options can be set without touching the theme. `theme.conf.user` beside
`theme.conf`, then `/etc/login.conf.d/NAME.conf`, each win over the one
before. Saving any of them runs `main.lua` again with the new options,
its `state` kept, so the screen changes while it's up. An update to the
theme replaces `theme.conf` but never those two.

## The greeter table

| `greeter` | What it is |
|---|---|
| `login(user, password[, session])` | Starts a login, returning `true`, or `false` and why. The password goes to greetd's first secret question, and success starts the session (callia exits, then greetd starts it). `session` is an id or a name from `sessions`; the default is the user's last session, else login.conf's |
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
| `session`, `sessions` | The default session's id, and every session as `{ id, name }` |
| `layouts`, `layout` | The keymap's layouts by name (`English (US)`), and the number of the one in use, from 1 |
| `set_layout(i)` | Switches to layout `i` |
| `capslock`, `numlock` | Whether each is on |
| `power` | `{ can_suspend, can_hibernate, can_reboot, can_poweroff }` as logind allows the greeter, and `suspend()`, `hibernate()`, `reboot()`, `poweroff()`. A refusal goes to `error` |
| `hostname` | The machine's name |
| `config` | The theme's options: `true`, `false` and numbers as themselves, the rest as strings |
| `image(path)` | A picture to draw, decoded off the main thread: `{ image, soft, width, height }`, `image` for `Image`, `soft` a blurred copy, or nil while it decodes (the binding builds again when it's ready) or if it can't be. The last 8 asked for are kept. Use it for big pictures (wallpapers); `Image { path }` is fine for small ones |
| `images(folder)` | The pictures in a folder, by name, as paths: for a slideshow |
| `leave_after(seconds)` | Holds the session back that long (at most 3) once it's started, for the theme's way out. Call it once, at the top |
| `leaving` | The session has started: play the way out now |
| `directory` | The theme's folder, for its own pictures |
| `theme_error` | For the fallback theme: why the theme failed |

Everything else a component has is there too, except what the sandbox
takes away: widgets, `state`, `callia.on_change`, `callia.after`,
`callia.every`, `callia.focus`, `callia.mix` and `callia.alpha`,
`clock`, `battery`, `style` and `theme`. `style` and `theme` are callia's
own defaults: the greeter user has no palette of its own. A user's
colours are `greeter.users[i].palette`, when they share them.

## The sandbox

A theme runs as the `greeter` user, in a Lua with only the base library,
`string`, `table`, `math`, `utf8`, `coroutine`, and from `os` only
`time`, `date`, `clock` and `difftime`. There's no `io`, `debug`,
`package`, `dofile` or `loadfile`, and no `string.dump`. `load` takes
text only, never bytecode. `require` finds the theme's own
`lib/NAME.lua`, then callia's shipped `ui`, and nothing else. callia's
`exec`, `files`, `compositor`, `apps`, `audio`, `network`,
`notifications`, `wallpaper`, `callia.send` and `callia.on_message`
aren't there. A theme can draw anything and do nothing else. Each run of
a theme's code may take 50 ms, and a theme may use 64 MiB.

A theme that can't be found, can't be read, needs a newer API, fails to
load, or throws or hangs later is replaced by a fallback built into
callia: a name and password on a plain background, with why the theme
failed along the bottom. Nobody is locked out by a theme. `login-theme
test` shows the error instead, to fix and save.

## Things that catch people out

- **A `nil` child ends the list.** `Column { a, cond and b or nil, c }`
  loses `c` when `cond` is false: Lua stops counting a table's items at
  the first nil. Use a binding, `function() if cond then return b end
  end`, which may return nothing.
- **Bindings, not values.** `Text { greeter.error }` is read once, when
  the file runs. `Text { function() return greeter.error end }` follows
  it. The same goes for anything that changes: the chosen user, the time.
- **The Layer's children lie over each other**, each stretched to fill
  it. Put the background first and the rest in one `Column` over it, in a
  `Box` to centre it. A full-screen child takes the clicks meant for
  what's under it.
- **`Spacer` grows.** For a fixed gap, `Box { height = 24 }`.
- **`Input` keeps Left and Right** (and Home, End, Backspace). Move
  between users with Up and Down, or the mouse.
- **`state` lives at the top of the file.** A `state()` made inside a
  binding is new each build.
- **Show `greeter.prompt` and `greeter.message`.** Without them, a
  one-time code or an expired password leaves the user stuck.
- **The way out.** `greeter.leave_after(0.4)` once at the top, then fade
  something out while `greeter.leaving`. Without it the session starts at
  once.

## The callia theme's options

The shipped theme, [login/themes/callia](../login/themes/callia), is set
through these. Each is explained in its
[theme.conf](../login/themes/callia/theme.conf). Put yours in
`theme.conf.user` or `/etc/login.conf.d/callia.conf`.

| Option | Values | Default |
|---|---|---|
| `background` | `color`, `gradient`, `image`, `folder`, `user` (the chosen user's wallpaper) | `user` |
| `background_fallback` | What shows when the user shares no wallpaper: `color`, `gradient`, `image`, `folder` | `color` |
| `color` | The background colour | the palette's |
| `gradient_from`, `gradient_to`, `gradient_angle` | Two colours and degrees (0 left to right, 90 top to bottom) | the palette's, 120 |
| `image`, `folder`, `interval` | A picture; a folder of them and the seconds each shows | , `/usr/share/backgrounds`, 60 |
| `blur`, `dim`, `tint`, `tint_amount` | Over a picture: blurred, darkened (0 to 1), tinted with a colour by an amount | `false`, 0.25, none, 0 |
| `position` | Where the login box sits: `center`, `left`, `right` | `center` |
| `users` | `avatars`, `list`, `name` (a field) | `avatars` |
| `middle`, `top_left`, `top_right`, `bottom_left`, `bottom_right` | What shows there, in order: `clock`, `date`, `hostname`, `battery`, `layout`, `session`, `power`, `greeting`; `none` for nothing | `clock, date`; `hostname`; `battery, layout, session`; none; `power` |
| `palette` | `desktop` (callia's), `user` (the chosen user's), `fixed` | `user` |
| `accent_color` | The `fixed` palette's seed: every colour is Material 3's scheme grown from it, as the desktop's is | |
| `mode` | `dark` or `light`: the scheme's | `dark` |
| `font`, `clock_font`, `clock_size`, `date_size`, `text_size` | Fonts (fontconfig names) and sizes in pixels | the desktop's sans, 88, 20, 15 |
| `roundness` | 0 square, 1 the desktop's, 2 rounder | 1 |
| `glass` | The login box on frosted glass | `false` |
| `avatar_shape`, `avatar_size` | `circle`, `rounded`, `square`, `cookie` (initials in Material's cookie; a picture stays round); pixels | `circle`, 96 |
| `entrance` | `rise`, `fade`, `scale`, `none` | `rise` |
| `switch` | Choosing another user: `fade`, `slide`, `none` | `fade` |
| `shake` | The fields shaking at a wrong password | `true` |
| `leave`, `leave_time` | Into the session: `fade`, `zoom`, `none`; seconds, at most 3 | `fade`, 0.4 |
| `clock_format`, `date_format` | strftime's codes | `%H:%M`, `%A, %d %B` |
| `greeting` | `%n` the user's name, `%u` their login | `Welcome back, %n` |
| `user_placeholder`, `password_placeholder` | The fields' hints | `User`, `Password` |

The second shipped theme, [login/themes/curtain](../login/themes/curtain),
is a phone's lock screen in about 200 lines: a small example of a theme
laid out its own way. Its options are `clock_format`, `date_format`,
`idle` (seconds before the curtain falls again), `image` and `dim`.

## login-theme

| Command | What it does |
|---|---|
| `login-theme test [THEME]` | The theme in a window of the session, with made-up users (you, Alice and Robin), every power button, and a pretend login. Saving its Lua or options runs it again. THEME is a folder or an installed theme's name; the default is login.conf's |
| `login-theme check THEME [-o PNG]` | Runs it offscreen in each state and reports what's wrong, and the `api` it names. Exits 1 when there's a problem. `-o` draws the usual screen |
| `login-theme install ARCHIVE [--replace]` | Unpacks a `.tar.*` (as you, never as root), refuses links, devices and a theme that fails `check`, then puts it in `/usr/share/login/themes/` in one move, through `pkexec`. The archive holds one folder with a `metadata.conf`, or the theme's files at its top (then named after the archive). An installed theme of the same name stays unless `--replace` |
| `login-theme list` | The installed themes and their descriptions |
| `login-theme apply DIR [--autologin USER SESSION \| --no-autologin] [--user-folder USER]` | What Settings' Apply runs. DIR's `login.conf` and `login.conf.d/*.conf` go to `/etc`, checked first (plain text, no links, a theme's name). The autologin is written into greetd's `[initial_session]`, and a user's folder in `/var/lib/login` is made. It asks for the password itself, through `pkexec`, when it can't write those |

It's `login-theme` and not `login` because `/usr/bin/login` is
util-linux's console login.

`callia greeter --test` and `callia greeter --check` are what it runs,
for scripts.
