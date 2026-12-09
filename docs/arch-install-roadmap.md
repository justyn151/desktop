# Arch install script roadmap

Plan for one script that turns an empty machine into this desktop: a vanilla Arch Linux install, with only what the desktop needs on top (NetworkManager, BlueZ, git, PipeWire, the fonts, the libraries the apps link), then everything in this repository built and installed, livia as the session and login as the way in. Written 2026-12-06.

It's the way onto this desktop for a new machine. The distro that was meant to replace Arch is scrapped (2026-12-06, [distro-roadmap.md](distro-roadmap.md)); Arch is the base from now on, and the desktop part of this script is `pkg` ([pkg-roadmap.md](pkg-roadmap.md), 1.2), which takes the dependencies from Arch's mirrors and builds this repo's projects.

## What it does

```text
Boot the Arch ISO, connect to Wi-Fi (iwctl), then:

  curl -LO https://raw.githubusercontent.com/…/desktop/main/install/arch/install
  sh install
```

Questions first (disk, user, password, hostname, timezone, a few choices), a summary to confirm, then no more questions until the machine reboots into login.

Two modes:

- **`install`**: a fresh Arch install, wiping the chosen disk.
- **`install --desktop`**: on an Arch that's already installed (like the laptop today), only the desktop part: the packages, the repo, the build, the session and login. Nothing is partitioned or wiped. This is also how an existing machine is brought up to date with what the script would install now.

## Starting point (2026-12-06)

- The laptop runs Arch: UEFI, systemd-boot, ext4 on the NVMe drive with no encryption, swap on zram (`zram-generator`), an Intel CPU with Intel graphics and an NVIDIA RTX 3050 Ti (`nvidia-open`, `nvidia-prime`). That set up is what the script reproduces by default.
- The desktop's dependencies are written in each program's README and Makefile, nowhere all together.
- Each program builds with `make -C NAME`, installs with its own prefix; there's no root Makefile yet ([restructure-roadmap.md](restructure-roadmap.md), step 5).
- The session starts by hand from a TTY; login is planned ([login-roadmap.md](login-roadmap.md)).
- lfsdev (scrapped with the distro, removed; at the `distro-last` tag) has QEMU scripts (`lfsdev/vm`) with OVMF; the install script's tests take what they need from them.

## Decisions

- **A POSIX shell script**, `install/arch/install`, run from the official Arch ISO. No archinstall: its Python config format and choices change between releases, and this script only needs the one way to install. Readable top to bottom like pkg's.
- **Vanilla Arch.** Only official repositories; no AUR helper and no AUR packages. Anything from the AUR (Helium, the browser) is a printed suggestion at the end, not part of the install.
- **The package list comes from the recipes.** The desktop's dependencies are what `pkg deps --arch all` prints from the recipes' `arch` files (pkg 1.2), so the list can't drift from what the projects build against. `install/arch/packages` holds only what no recipe names: the base, hardware, network, sound, fonts and the optional groups (NVIDIA, Steam), one per line with a comment saying who needs it. `pkg check-arch` checks both against the mirror.
- **The defaults match the laptop:** UEFI only, GPT, a 1 GiB ESP at `/boot`, the rest ext4 for `/`, systemd-boot, zram for swap, no encryption. Choices asked up front: LUKS on the root (off by default), btrfs instead of ext4 (off), the NVIDIA driver (asked only when `lspci` shows an NVIDIA GPU).
- **The repo is cloned for the user**, into `~/Projects/desktop`, owned by them, so the machine can change and rebuild its own desktop from the start, as this one does. It's built and installed as that user with the prefixes each program uses (`~/.local` or `/usr/local`); what has to be system-wide (the session file, login, greetd's config, portal config) goes to `/usr/local` or `/etc` with `sudo`. The user's `~/.profile` gets `export PATH="$HOME/.local/bin:$PATH"`: greetd starts the session through `/bin/sh` after sourcing only `/etc/profile` and `~/.profile`, so without it nothing installed into `~/.local` (deal) is on the session's `PATH` (found 2026-12-07, when Super+Return and Super+E did nothing).
- **Nothing silent.** Every command the script runs is printed before it runs and logged to `/var/log/desktop-install.log` on the new system. A step that fails stops the script with what failed and how to carry on (`install --resume STEP`).
- **Answers can come from a file.** `install --answers FILE` (the same keys the questions set), for unattended runs in QEMU and for reinstalling the same machine.

## What gets installed

| Group | Packages | Why |
|---|---|---|
| Base | `base`, `linux`, `linux-firmware`, `intel-ucode` or `amd-ucode`, `sudo`, `base-devel`, `git`, `man-db` | A booting system that can build the desktop |
| Network | `networkmanager` | Wi-Fi and wired; callia's Wi-Fi panel speaks to it |
| Bluetooth | `bluez`, `bluez-utils` | callia's Bluetooth panel speaks to BlueZ |
| Sound | `pipewire`, `pipewire-pulse`, `pipewire-alsa`, `wireplumber`, `rtkit` | callia's audio service and mixer (libpulse through pipewire-pulse); `wpctl` for the volume keys |
| Session | `greetd`, `polkit`, `xdg-desktop-portal`, `xdg-desktop-portal-wlr`, `xorg-xwayland`, `xdg-user-dirs`, `shared-mime-info`, `zram-generator` | login, screen sharing, X11 apps, files' MIME types and folders |
| Build | `wlroots0.20`, `wayland`, `wayland-protocols`, `libinput`, `libxkbcommon`, `pixman`, `libdrm`, `mesa`, `xcb-util-wm`, `freetype2`, `fontconfig`, `libpng`, `libjpeg-turbo`, `libwebp`, `libmupdf`, `libpulse`, `lua54`, `libarchive`, `ffmpeg` | The C libraries the apps, callia and livia link (FFmpeg for callia 1.1's video wallpapers) |
| Fonts | `noto-fonts`, `noto-fonts-cjk`, `otf-libertinus`, `ttf-nerd-fonts-symbols-mono` | The desktop's sans, mono, serif and icon glyphs |
| Video decoding | `libva`, `intel-media-driver` (Intel), `nvidia-vaapi-driver` (NVIDIA, if found) | VA-API for video wallpapers on the GPU |
| NVIDIA (if found) | `nvidia-open`, `nvidia-utils`, `nvidia-prime` | The discrete GPU, offloaded with `prime-run` |
| Steam (asked) | `steam`, `steam-devices`, with `[multilib]` enabled | Games |

The list is a starting point; the recipes' `arch` files and `install/arch/packages` are the truth, and `pkg check-arch` keeps them so.

## 0.1: The base system

- Checks before anything: booted in UEFI mode, on the Arch ISO, online, the clock synced.
- The questions: disk (listed with size and model), user name and password, root password or none (sudo only), hostname, timezone (guessed from the ISO's geolocation, shown to confirm), keyboard layout, locale (`en_US.UTF-8`, and `id_ID.UTF-8` offered).
- A summary with the disk in large letters and "type the disk's name to wipe it".
- Partitioning with `sfdisk`, formatting, mounting, `pacstrap` of the base group, `genfstab`.
- In `arch-chroot`: timezone, locale, hostname, the user in `wheel` with sudo, systemd-boot with the microcode, zram, `NetworkManager` enabled, `systemd-timesyncd` enabled.
- Tested in QEMU (OVMF, a blank 40 GB disk), with an answers file, start to a TTY login.

Done when an empty QEMU disk becomes a booting Arch with Wi-Fi tools and the user, unattended.

## 0.2: Hardware and the system services

- Bluetooth (`bluetooth.service`), sound for the user (PipeWire's user units are on by default), rtkit.
- GPU: Mesa always; with an NVIDIA card, the driver, `nvidia-drm.modeset=1`, the early KMS modules for both GPUs, and PRIME offload, as the laptop has them.
- Firmware sanity: Wi-Fi up after reboot on the laptop's MediaTek card.
- LUKS and btrfs options, each tested in QEMU.

## 0.3: The desktop

- The rest of `install/arch/packages`.
- As the user: clone the repo, then `pkg install desktop`: pacman installs the recipes' Arch dependencies, pkg builds and installs every project and puts its pacman hook in place, so Arch's upgrades rebuild what they'd break.
- `xdg-user-dirs-update`, `mimeapps.list` defaults (files for folders, view for images, page for PDFs and documents), the portal config livia uses (`livia-portals.conf`, installed by files).
- `livia.desktop` into `/usr/share/wayland-sessions`.
- `make check` run where there is one; a failure stops the install with the log.
- First boot to a TTY, `livia -s callia` from it.

## 0.4: login

- greetd installed and enabled, its config pointing at login's wrapper (`livia --greeter callia greeter`, with the `agreety` fallback), `/var/lib/login/USER/` created for the user. Depends on login 0.1.
- Until login exists, the script sets greetd up with `agreety` and the livia session, so the install still ends at a login prompt that starts the desktop.
- Reboot into login, log in, the desktop.

## 0.5: `--desktop` and updates

- `install --desktop` on an existing Arch: checks it's Arch, installs the missing packages, clones or pulls the repo, builds, installs, sets up greetd only if no display manager is enabled (it asks before replacing one).
- Running it again is safe: nothing already done is done again, configs a user has changed are left alone (and listed).
- Run on the laptop itself as its first real use, in place of the hand setup.

## 1.0

- A fresh install on real hardware other than the laptop, start to desktop.
- A reinstall of the laptop itself from its answers file, once its home is backed up, the whole way to the desktop with Wi-Fi, Bluetooth, sound, NVIDIA and Steam working.
- `shellcheck` clean; every step's failure path checked in QEMU (no network halfway, a full disk, a wrong password typed twice).
- README in `install/arch/`, linked from the root README; tag `arch-install-1.0.0`.

## Later, not scheduled

- Restoring the user's own settings and dotfiles from a backup as part of the install.
- A custom ISO with the script and the repo on it, for installing without network on the first boot.
- Secure Boot (sbctl), if wanted.

## Open questions

- Whether the repo should be cloned over HTTPS (works without keys) and switched to SSH later, or SSH from the start with a key made during the install.
- Whether `base-devel` stays installed after the build, or only what the desktop needs at run time (it stays: the desktop rebuilds itself).
- Whether to pin package versions (an Arch Linux Archive date) so an install is the same every time, which is what the distro was for.
