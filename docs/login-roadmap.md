# login roadmap

Implementation plan for `login`, the login manager (project 23 in [PLAN.md](../PLAN.md#the-32-projects)), from 0.1 to 1.0. Written 2026-12-06, and reshaped the same day to take after SDDM: a graphical login manager whose whole screen is a theme, with themes as folders you can install, switch, preview and restyle down to every pixel.

## What it is

The first thing on screen after boot, and the screen you come back to after logging out: the background, the clock, the users with their pictures, a password field, the session to start, the keyboard layout, and the power buttons. Enter the password and the desktop starts (livia with callia).

Like SDDM, the look is entirely a theme. SDDM's themes are QML with a small API (`userModel`, `sessionModel`, `sddm.login()`, `config`); login's are Lua, written the way callia's components are, with a greeter API in place of SDDM's. A theme can be the default one with a different wallpaper and font, or a different screen altogether. login ships a few, and writing one is the same skill as writing a callia component.

It is not the authentication. greetd does that, through PAM, as root; login asks for what greetd asks for and passes the answers on. A bug in a theme can make the screen ugly or stuck, never let someone in without the password.

## Starting point (2026-12-06)

- Today's session starts from a TTY: log in on tty1, run `livia -s callia` (or dwl). `livia.desktop` is installed into `/usr/share/wayland-sessions`.
- greetd isn't installed. It's in Arch's repositories (`greetd`), small, and runs any program as the greeter under its own `greeter` user. Its IPC is a Unix socket with length-prefixed JSON.
- livia runs from a TTY as a full session; it has no greeter mode.
- callia draws layer surfaces, text fields, the wallpaper and its transitions, with the shared `style` and `ui`; it has no greetd client. Video wallpapers come in callia 1.1 ([callia-roadmap.md](callia-roadmap.md)).
- lock (project 10) isn't written. callia's roadmap keeps it a small C program, with the open question of drawing it as a callia component.

## Decisions

- **greetd, not our own daemon.** SDDM is its own daemon and does PAM and sessions itself; login doesn't. Authenticating, opening the logind or elogind session, dropping privileges and starting the session is the part that must be right, and greetd already does it on Arch with systemd. login is the greeter and its themes; together with greetd it does what SDDM does.
- **livia runs the greeter, in a greeter mode.** `livia --greeter CMD`: one program filling every output, no `livia.conf` keys (only the VT switch and power keys built in), no XWayland, no title bars; it exits when CMD exits. No second compositor (cage, or SDDM's Weston/X) to install, and the greeter is drawn by the same compositor as the desktop, so the handoff looks the same.
- **callia draws it**, as `callia greeter`: a mode with no notification server, no wallpaper writing to wall, no `callia msg`, no apps. The greetd client is C in callia (`greetd.c`, loaded only in greeter mode).
- **A theme is a folder.** `/usr/share/login/themes/NAME/` for installed ones, with:

  ```text
  metadata.conf     name, author, version, description, the screenshot, the login API version it needs
  theme.conf        the theme's options and their defaults (colours, background, fonts, layout choices)
  main.lua          the screen: returns a Layer, as a callia component does
  lib/              the theme's own modules, found by require
  assets/           images, videos, fonts
  preview.png       what Settings shows in the theme chooser
  ```

  Like SDDM's `theme.conf.user`, a `theme.conf.user` beside it (or `/etc/login.conf.d/NAME.conf`) overrides options without touching the theme, so an update to a theme keeps your changes.
- **The greeter API is the only door.** A theme's Lua runs in an environment with `greeter` and callia's drawing (widgets, `style`, `ui`, animation, `clock`, `battery`, `theme` colours) and nothing else: no `exec`, no `files`, no `dbus`, no `require` outside its own folder and callia's shipped modules. It runs as the `greeter` user besides. A theme downloaded from someone else can draw anything and do nothing.

  | `greeter` | What it is |
  |---|---|
  | `greeter.users` | The users: name, real name, avatar, the last session, whether logged in already |
  | `greeter.sessions` | The sessions from `wayland-sessions`: name, comment, the default |
  | `greeter.layouts`, `greeter.layout` | Keyboard layouts and the one in use, settable |
  | `greeter.login(user, password, session)` | Starts greetd's conversation; resolves to success or an error |
  | `greeter.prompt` | For more than a password (a second factor, an expired password, fingerprint): greetd's current message, its kind, and `greeter.answer(text)` |
  | `greeter.error`, `greeter.busy` | The last failure's message, and whether a login is in progress |
  | `greeter.power` | `suspend()`, `reboot()`, `poweroff()`, `hibernate()`, each with `can_*` |
  | `greeter.capslock`, `greeter.numlock` | Their state |
  | `greeter.config` | The theme's options from `theme.conf` and its overrides |
  | `greeter.hostname`, `greeter.outputs` | For the screen's text and per-output layout |

- **The default theme is the desktop's look.** `breeze` is SDDM's default; login's default theme, `callia`, reads the same `style` as the shell, so with nothing configured the login screen looks like the desktop and the lock screen.
- **The user's own look, shared on purpose.** The greeter can't read anyone's home. A user who wants their wallpaper, colours and avatar on the login screen gets them through `/var/lib/login/USER/`, a folder they own and `greeter` can read, which callia writes when the wallpaper, palette or style changes. Themes see it as `greeter.users[i].wallpaper` and `.palette` and choose whether to use it. The install script creates the folder ([arch-install-roadmap.md](arch-install-roadmap.md)).
- **Copied, and cleaned up.** What's shared there is a plain copy, videos included: no links or bind mounts. callia writes the new copy under a new name, points `/var/lib/login/USER/` at it, then deletes the old one, so a changed wallpaper, a wallpaper set back to a colour, or sharing turned off leaves nothing behind; the folder only ever holds what's in use now. A copy still being written is never what the greeter reads. Deleting a user doesn't remove their folder yet (that's for the install script's user tools). Turned off with callia.conf's `[login] share = false`, which empties the folder.
- **The lock screen uses the same themes.** lock (project 10) stays a small C program for the part that must be certain: it holds the session lock (`ext-session-lock`) and checks the password through PAM, and if the drawing dies the screen stays locked. What's on screen is drawn by callia from the current login theme, in the same restricted environment, with `greeter.login` unlocking instead of logging in (one user, no session menu). So one theme, chosen once in Settings, styles both screens.
- **Avatars** from `/var/lib/AccountsService/icons/USER` when it exists (where SDDM and GNOME look), else `/var/lib/login/USER/avatar.png`, else the user's initials on a palette colour.
- **Never a dead end.** greetd's config runs a wrapper, not the greeter directly. A theme that fails to load or throws is replaced by the built-in fallback theme (a plain field on a plain background, embedded in callia, no options), with the error on screen for the admin. If callia or livia themselves exit with an error three times running, the wrapper runs `agreety`, greetd's text greeter. A TTY on tty2 stays as well.
- **Wayland sessions only.** `xsessions` isn't read; an X session would need an X server started by greetd's session wrapper, and nothing on this desktop needs one.
- **Config in `/etc/login.conf`** (desk's INI): the current theme, the default session and user, whether users are listed or a name is asked, the users hidden from the list (`hide_users`, `min_uid`, `max_uid`), autologin, numlock at start, the keyboard layout. login's state (last user, last session per user) is in `/var/lib/login/greeter/`.

## 0.1: Log in

Built 2026-12-06; checked against a stand-in for greetd, not yet against greetd itself. The API grew past this plan's 0.1: `greeter.prompt`, `answer` and `cancel` (every message kind needs them), `message`, `failures` (for the shake), `user`, `session`, `sessions`, `hostname`, `config` and `theme_error` (for the fallback). See [login/README.md](../login/README.md).

- Done: `livia --greeter CMD`, callia's greeter mode and its greetd service: `create_session`, `post_auth_message_response`, `start_session`, `cancel_session`, every message kind.
- Done: the theme loader: `metadata.conf`, `theme.conf`, `main.lua` in the restricted environment, `greeter.login`, `greeter.error`, `greeter.busy`.
- Done: the fallback theme, and the wrapper with `agreety` after three failures.
- Done: one theme, `callia`, as simple as it can be: background, clock, user field, password field, an error with a shake.
- Done: greetd's `config.toml` and the wrapper installed by `make install` with `PREFIX=/usr`.
- Done: logging in through greetd on the laptop (2026-12-06), which found greetd joining the session's command with spaces: callia sends Exec's words since. Left from the plan: a second user, and greetd restarted under it.

## 0.2: Users, sessions and the rest of the API

Built 2026-12-06. The layouts are livia's to set: livia-mode-v1 version 4 has `set_keyboard`, `set_layout` and `set_numlock`, honoured only by `livia --greeter`. Autologin moved to 0.5: it's greetd's `initial_session`, in greetd's config, which Settings will write.

- Done: `greeter.users` with avatars, `greeter.sessions`, `greeter.layouts`, `greeter.power`, `greeter.capslock`, `greeter.prompt` for conversations beyond one password.
- Done: the `callia` theme grows SDDM's usual screen: users as a row of avatars (the last one chosen), a session menu, a layout menu, Caps Lock warning, suspend, reboot and power off, the hostname, the battery.
- Done: `/etc/login.conf` with its options above (but autologin), last user and session remembered.
- Done: on the laptop (2026-12-07), the layout menu with a real keyboard, the power buttons and a second user. Left: an avatar from AccountsService or `/var/lib/login/USER/`.

## 0.3: Styling

Built 2026-12-07, and in use on the laptop through greetd the same day; the `greeter` table is api 2. Left for later: a video background (it needs callia 1.1's `Video`), options per output, and fonts per element beyond the clock's.

- Done: `theme.conf` options read by the theme, with overrides from `theme.conf.user` and `/etc/login.conf.d/`, reloaded when they change, as callia reloads components.
- Done: the `callia` theme made extensively configurable through options alone, so most people never write Lua:
  - **Background:** a colour, a gradient, an image, a video or GIF (callia 1.1's `Video`), a slideshow of a folder, or the chosen user's wallpaper; blur, dim and tint over it.
  - **Layout:** where the login box sits (centre, left, right, per output), the user list as avatars, a list or a name field, what shows in the corners (clock, date, hostname, battery, power, layout).
  - **Look:** the palette (the desktop's, the user's, or fixed colours), fonts and sizes per element, the corners, the glass of the login box, the avatar's shape.
  - **Motion:** the entrance animation, the switch between users (a slide, a fade, the backgrounds crossfading), the error shake, the transition out into the session.
  - **Text:** the clock and date formats, the greeting (`Welcome back, %n`), the placeholders.
- Done (0.5): themes can define their own options in `theme.conf`, which Settings shows as fields.
- Done (`curtain`): a second shipped theme, different in layout, not only colour (a full-screen clock that slides up to reveal the field, as a phone's lock screen), to prove the API is enough.

## 0.4: Test mode and writing themes

Built 2026-12-07, and `login-theme test` tried on the laptop the same day. The command is `login-theme`, not `login`: `/usr/bin/login` is util-linux's console login.

- Done (`login-theme test [THEME]`): like `sddm-greeter --test-mode`: the theme in a normal window in the running session, with fake users and sessions, where any password logs in as "success" and `fail` shows an error. Saving the theme's files reloads it in place, with callia's error overlay on a mistake.
- Done (`login-theme check THEME [-o PNG]`): loads the theme against every API call without showing it, reports errors, missing assets, unknown options, and the API version.
- Done: `docs/login-themes.md`: the folder layout, the full API, the options of the default theme, and a theme walked through from an empty folder.
- Done (`login-theme install ARCHIVE [--replace]`, through `pkexec`): unpacks a theme into `/usr/share/login/themes/`, checking it first.

## 0.5: Settings

Built 2026-12-07, to be tried on the laptop. The live preview is the theme drawn by `callia greeter --check -o` from copies of the files Apply would write, redrawn as an option changes; "Try it" opens it in test mode in a window with the same copies. A Wayland window can't sit inside a page, so test mode isn't embedded. Apply is `login-theme apply`, which asks for the password once through `pkexec`.

- A Login page in Settings: the installed themes as a grid of their previews, a live preview of the selected one (test mode inside the page), its options as fields (colours with the palette picker, fonts with the font picker, the background with files' picker), Apply.
- The system-wide part (`/etc/login.conf`, the theme's overrides) written through `pkexec`; the per-user part (sharing your wallpaper and colours, your avatar) is your own folder and needs no password.
- Hiding users, the default session, autologin (greetd's `initial_session`, in `/etc/greetd/config.toml`), numlock.

## 0.6: Into the session

- The handoff: the greeter's last frame stays on screen while the session starts; the session's callia, started with `CALLIA_FROM_LOGIN=1`, fades in from the same background, so login to desktop has no black flash. A theme can supply its own exit animation, played before the handoff.
- Several outputs: each gets the background; the login box on the one under the pointer, or where the theme puts it.
- Accessibility basics: everything works from the keyboard alone, a large-text option, the on-screen keyboard (SDDM has one) as a component themes can show.

## 1.0

- Weeks as the only way in, on the laptop and on a fresh Arch from the install script.
- Failure checks: a theme that throws, loops, or builds a huge tree (callia's instruction limit stops it, the fallback takes over); callia crashing (fallback after three); livia crashing (greetd restarts it); a session that exits at once (back to the greeter with a message); a full disk; a removed user; no sessions installed.
- Fuzzing the greetd IPC decoding, `metadata.conf` and `theme.conf` under ASan and UBSan; a theme written to try every way out of its sandbox (`os`, `io`, `load` with bytecode, `debug`, `require "../"`) and finding none.
- README, `docs/login-themes.md` complete, tag `login-1.0.0`.

## Later, not scheduled

- Fingerprint (fprintd through PAM; greetd passes its prompts on, and `greeter.prompt` shows them).
- A theme gallery: themes from a git repository listed in Settings, installed with the same check.
- Porting a few popular SDDM themes' looks (by hand, in Lua) to show what's possible.
- The lock screen drawn from these themes, when lock (project 10) is written (decided above).
