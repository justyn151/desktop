# login roadmap

Implementation plan for `login`, the login screen (project 23 in [PLAN.md](../PLAN.md#the-32-projects)), from 0.1 to 1.0. Written 2026-12-06. PLAN had it as "a greetd greeter" and nothing more; this settles how it's built: a callia component, in livia, as greetd's greeter.

## What it is

The first thing on screen after boot: the wallpaper, the clock, the user, a password field. Enter the password and the desktop starts (livia with callia). It looks like the rest of the desktop and like the lock screen, so going from boot to lock to unlock is one look throughout.

It is not the authentication. greetd does that, through PAM, as root; login only asks for what greetd asks for and passes the answers on. A bug in login can make the screen ugly or stuck, never let someone in without the password.

## Starting point (2026-12-06)

- Today's session starts from a TTY: log in on tty1, run `livia -s callia` (or dwl). `livia.desktop` is installed into `/usr/share/wayland-sessions`.
- greetd isn't installed. It's in Arch's repositories (`greetd`), small (Rust, one daemon), and runs any program as the greeter under its own `greeter` user. Its IPC is a Unix socket with length-prefixed JSON.
- livia runs from a TTY as a full session; it has no greeter mode.
- callia draws layer surfaces, text fields and the wallpaper; it has no greetd client.
- lock (project 10) isn't written. callia's roadmap keeps it a small C program on `ext-session-lock-v1`, with the open question of drawing it as a callia component.

## Decisions

- **greetd, not our own daemon.** Authenticating with PAM, opening the logind or elogind session, dropping privileges and starting the session is the part that must be right, and greetd is 2,000 lines that already do it, on both systemd (Arch) and runit with elogind (the distro, Phase 8). login is only the greeter.
- **livia runs the greeter, in a greeter mode.** `livia --greeter CMD`: one output-filling program, no `livia.conf` keys (only the built-in VT switch and power keys), no XWayland, no title bars, no remembered places; it exits when CMD exits. No second compositor (cage) to install and keep up, and the greeter's screen is drawn by the same compositor as the desktop, so the handoff looks the same. In the distro it's the same binary.
- **callia draws it**, as `greeter.lua`, a component started with `callia greeter`: no notification server, no wallpaper service writing to wall, no `callia msg`, no apps. The greetd client is C in callia (`greetd.c`, a service only `greeter` mode loads). It reads the same style and widgets as the shell.
- **What the greeter can see.** It runs as the `greeter` user, who can't read anyone's home. What it shows from a user's desktop (the wallpaper, the palette, the style, the last session) comes from `/var/lib/login/USER/`, a folder owned by that user and readable by `greeter`, which callia writes to when the wallpaper or style changes. Nothing else crosses. The install script creates it ([arch-install-roadmap.md](arch-install-roadmap.md)).
- **Its own state** (last user, last session) is in `/var/lib/login/greeter/`, owned by `greeter`.
- **Sessions** are the `.desktop` files in `/usr/share/wayland-sessions` (livia first, dwl while it's still there, anything else installed), started through greetd's `start_session` with their `Exec`.
- **Never a dead end.** greetd's config runs a small wrapper, not the greeter directly: if the greeter exits with an error three times in a row, the wrapper runs `agreety` (greetd's text greeter) instead, so a broken callia or livia still leaves a way to log in. A TTY login on tty2 stays as well.
- **lock looks the same** but stays its own program; login doesn't decide lock's question. Whatever lock becomes, it reads the same files and style, so the two match.

## 0.1: Log in

- `livia --greeter CMD`: the greeter mode above.
- callia's `greetd` service: `create_session`, `post_auth_message_response`, `start_session`, `cancel_session`, with each auth message (`visible`, `secret`, `info`, `error`) given to the component.
- `greeter.lua`: the wallpaper (a default one shipped with login), the clock, a user field and a password field, errors shown under the field with a shake.
- One session: livia's.
- greetd's `config.toml` and the wrapper with the `agreety` fallback installed by `make install` with `PREFIX=/usr`.
- Checked in QEMU first, with a second user, wrong passwords, and greetd restarted under it.

## 0.2: Users and sessions

- The users: from `/etc/passwd`, those with a UID from 1000 and a real shell, shown as a list with the last one chosen; a field to type another name.
- Sessions from `wayland-sessions`, a choice under the password field, the last one remembered per user.
- Caps Lock shown on the password field; the keyboard layout from `/etc/vconsole.conf`'s keymap or a setting.

## 0.3: The user's look

- callia writes `/var/lib/login/USER/`: a copy of the wallpaper scaled to the largest output, the palette and the `[style]` section, when either changes. The greeter shows that user's wallpaper and colours when the user is chosen, fading between users.
- A transition into the session: the greeter fades to the wallpaper, and callia, starting in the session, fades in from the same wallpaper, so login to desktop has no black flash. callia reads a hint (`CALLIA_FROM_LOGIN=1` in the session's environment) to start with the wallpaper already shown.

## 0.4: Power and the rest of the screen

- Suspend, reboot and shut down buttons through logind's D-Bus API (allowed to the greeter's session by logind's defaults).
- Battery and Wi-Fi status in a corner, read-only (callia's `battery` and a read of NetworkManager's state).
- Several outputs: the field on the one under the pointer, the wallpaper on all.
- Accessibility basics: everything works from the keyboard alone (Tab, Return, Escape to clear), large-text setting.

## 0.5: Settings

- A Login page in Settings: whether the greeter shows the user list or asks for a name, the default session, whether the user's wallpaper is shared with the greeter (off: the greeter shows its own).
- Writes through `pkexec` only for the system-wide part (`/etc/login.conf`); the per-user part is the user's own folder.

## 1.0

- Weeks as the only way in, on Arch with systemd and in the distro's QEMU image with runit and elogind.
- Failure checks: callia crashing at the greeter (the wrapper's fallback after three), livia crashing (greetd restarts it), a session that exits at once (back to the greeter with a message), a full disk, a removed user, no wayland-sessions.
- Fuzzing the greetd IPC decoding in callia under ASan and UBSan.
- README, tag `login-1.0.0`.

## Later, not scheduled

- Fingerprint (fprintd through PAM; greetd already passes its prompts on, so the greeter only needs to show them).
- Autologin for one user, as a setting (greetd's `initial_session`).
- Drawing lock as the same component, if callia's lock question is settled that way.

## Open questions

- Whether livia's greeter mode should also be what lock uses (a lock client drawn by callia), or stay apart.
- Whether to share the wallpaper by copying (now) or by a bind mount the user's session sets up.
- How the distro (runit) starts greetd: its own `sv` service, as Void does.
