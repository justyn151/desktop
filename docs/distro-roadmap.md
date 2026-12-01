# Distro roadmap

Implementation plan for our own Linux distribution ([PLAN.md](../PLAN.md#phase-8-our-own-distro-after-the-compositor), Phase 8), from 0.1 to 1.0. Noted 2026-11-30. In PLAN.md it comes after the compositor; the early versions here (a toolchain, a system that boots in a VM, the package manager) are experiments that can start now, beside the rest, because they touch nothing on the running system.

It has no name yet. `distro` is the working name below.

**Status (2026-12-01):** 0.1 and 0.2 done. The toolchain rebuilds from scratch to the same files, and the base system boots in QEMU with runit, logs in, compiles C and C++ for 64-bit and 32-bit, and reboots and powers off cleanly. The scripts are in [lfsdev/](../lfsdev/README.md). Next: 0.3, the package manager.

## What it is

An independent distribution: our own toolchain, packages, package manager and repository, not based on Arch or any other distro. It runs this desktop, Helium, Steam with Proton, the NVIDIA driver, Tailscale, Spotify with Spicetify, Vesktop, and the usual programming tools. The point is control: nothing updates unless the user decides to, for a newer feature or a security fix.

## Starting point (2026-11-30)

The host is the Arch laptop: an i7-11600H (6 cores, 12 threads), 15 GiB of RAM, 420 GiB free on an ext4 root, KVM available (`/dev/kvm`). Not installed yet: QEMU, xorriso, squashfs-tools (`mksquashfs`), btrfs-progs. `bwrap` and `unshare` are there.

The hardware the distro has to drive:

| Part | Device | Driver and firmware |
|---|---|---|
| iGPU | Intel UHD (Tiger Lake-H GT1) | `i915`, Mesa's `iris` and ANV (Vulkan) |
| dGPU | NVIDIA RTX 3050 Ti Mobile (GA107M) | NVIDIA's open kernel module (`nvidia-open` 620.73.04 on Arch now), the proprietary user-space libraries, PRIME offload |
| Wi-Fi | MediaTek MT7921 | `mt7921e`, `mediatek/WIFI_MT7961_*`, `wireless-regdb` |
| Bluetooth | The same chip | `btusb` with `btmtk`, `mediatek/BT_RAM_CODE_MT7961_*` |

What Arch carries for Steam today is a measure of the 32-bit work: 78 `lib32-*` packages are installed, from `lib32-glibc` and `lib32-mesa` to `lib32-nvidia-utils`, `lib32-llvm-libs` and `lib32-pipewire`.

### Decisions

- **runit, elogind, eudev, basu** in place of systemd (PLAN.md, decided 2026-11-30). D-Bus is the reference `dbus-daemon`.
- **glibc, GCC, x86_64**, with 32-bit libraries beside it for Steam. GCC is built with multilib (`--enable-multilib`) from the first toolchain, so the 32-bit set (0.8) needs no new compiler. 32-bit libraries go in `/usr/lib32`.
- **Built from the Multilib Linux From Scratch book, 13.1, SysVinit edition** (MLFS). LFS itself is systemd-only since 13.0 (its last SysV edition is 12.4), so MLFS's SysV edition is the guide: the same package versions as LFS 13.1, with the 32-bit (m32) steps built in. Its source list and checksums are pinned in `lfsdev/`. Beyond LFS, Void's package templates are the reference for building without systemd.
- **A `/usr`-merged layout.** `/bin`, `/sbin` and `/lib` are links into `/usr`, as on Arch, so prebuilt programs (Steam, Helium, Spotify, NVIDIA) find what they expect.
- **The package manager starts as POSIX shell.** It has to run inside the first minimal system, where shell is all there is. It's `pkg` (project 24) grown up. A C rewrite is an open question for later.
- **Recipes in this repo, builds outside it.** Recipes are small text files: `lfsdev/recipes/<name>/` in this repo, beside the bootstrap scripts, tracked by git like everything else. Sources, build roots and packages are large and live in `~/lfsdev/` (`lfs/` with `lfs/sources/`, `build/`, `logs/`, later `repo/`), not in git.
- **Versions are pinned, and changes are chosen.** Every recipe names one version and one checksum. Nothing moves until its recipe is edited.
- **A library change rebuilds what links to it.** When a library's soname changes (`libmupdf.so.28.6` to `.28.7`), the package manager finds every package that links it (from each package's `NEEDED` entries) and rebuilds them in the same upgrade. That's what keeps page's libmupdf breakage (PLAN.md, Phase 2) from happening here.
- **Testing in QEMU first, then on a USB drive.** QEMU with KVM covers everything up to the desktop. Wi-Fi, the NVIDIA GPU and suspend need the real laptop, so from 0.5 the system is installed on an external USB SSD and booted on the laptop, leaving the Arch install untouched until 1.0.

### Recipe layout

```text
lfsdev/recipes/zlib/
  version       1.3.1 1          the upstream version and the recipe's own revision
  sources       https://zlib.net/zlib-1.3.1.tar.xz
  checksums     sha256 of each source
  depends       one package per line; "make" after the name for build-only
  build         a shell script: configure, make, make DESTDIR="$1" install
```

A built package is a `.tar.zst` of its files with a manifest (name, version, the list of files, the libraries it provides and needs). Installed packages are recorded in `/var/lib/pkg/`.

---

## 0.1: The toolchain

- MLFS chapters 4 to 6: the minimal layout, the cross toolchain (binutils, GCC pass 1 with multilib, the Linux headers, glibc 64-bit and 32-bit, libstdc++), then the temporary tools cross-compiled into `$LFS`.
- `$LFS` is a plain directory, `~/lfsdev/lfs`, built as the normal user: chapters 5 and 6 need no root and no disk image. The image comes in 0.2, when the system has to boot.
- `lfsdev/toolchain` does it all with one command, in a clean environment (`env -i`, as LFS's `lfs` user), a log and a marker per step so a rerun resumes. `lfsdev/check` runs the checks below.

### Checks

- [x] `lfsdev/toolchain` runs from nothing to the temporary tools with no manual steps
- [x] The cross GCC compiles a 64-bit and a 32-bit (`-m32`) "hello world", in C and C++, and they run through `$LFS`'s own loader
- [x] A rerun from scratch (`lfsdev/toolchain --fresh`) produces the same tools (`lfsdev/check` compares the file list with the first run's)

## 0.2: A system that boots

- Install the host's tools: QEMU (`qemu-desktop`, for the window) and zstd.
- MLFS chapters 7 and 8 in a chroot (the first steps that need root): the last temporary tools, then the base system natively, about 80 packages from glibc to coreutils, util-linux, e2fsprogs and the shell, 64-bit and 32-bit. The commands are generated from the book's pages by `lfsdev/book2sh` into `lfsdev/chroot/book.sh`, with what we change from the book listed in its tables: no test suites yet, no SysV init, no udev (eudev comes in 0.5), no GRUB, Asia/Jakarta and a few UTF-8 locales.
- A backup of the system after chapter 7 (`~/lfsdev/backup/`), so chapter 8 can be built again from there (`lfsdev/system restore`).
- Our own kernel, `defconfig` plus `kvm_guest.config`, with what 0.2 needs built in (virtio, ext4, devtmpfs, the serial console): no initramfs, no modules needed to boot.
- runit 2.3.1 as PID 1: our three stages (`lfsdev/chroot/etc/runit/`), gettys on tty1, tty2 and the serial port, services in `/etc/sv` linked into `/var/service`, `poweroff` and `reboot` through `runit-init`.
- A disk image (`~/lfsdev/disk.img`, 40 GiB, sparse): the whole disk is one ext4 file system, and QEMU boots the kernel directly (`-kernel`). The bootloader and a partition table come with real hardware (0.5).

### Checks

- [x] The image boots in QEMU with KVM to a login prompt
- [x] runit restarts a killed getty; `sv status` lists the services
- [x] A clean shutdown and reboot from inside the system
- [x] GCC inside the new system builds GCC's own test program, 64-bit and 32-bit
- [x] g++ inside the new system links C++ without `-lgcc_s` (0.1's cross g++ is GCC pass 1, which only links the static libgcc, so `lfsdev/check` adds the flag)

## 0.3: The package manager

`pkg`'s own plan, in more detail and split into its own versions, is [docs/pkg-roadmap.md](pkg-roadmap.md) (pkg 0.1 to 0.4 here, pkg 0.5 is distro 0.4). Where the two differ, the pkg roadmap is the newer one: clean-root builds use `unshare` (in the base already) rather than `bwrap`, and signatures use `openssl` rather than minisign.

```text
pkg build NAME        build a recipe in a clean root into ~/lfsdev/repo/
pkg install NAME...   install packages and their dependencies
pkg remove NAME...    remove packages (refuses if something depends on them)
pkg list              installed packages and their versions
pkg files NAME        the files a package owns
pkg owner PATH        which package owns a file
```

- Builds run in a clean root (`bwrap` with only the recipe's dependencies installed), as an unprivileged user, installing into a staging directory.
- Installing checks for file conflicts with other packages before writing anything, and records the manifest.
- Every package built by hand in 0.2 gets a recipe and is rebuilt by `pkg build`. From here nothing is installed except through `pkg`.

### Checks

- [ ] The 0.2 system rebuilt entirely from recipes boots the same way
- [ ] Installing a package that would overwrite another's file stops before changing anything
- [ ] `pkg remove` of a package another one needs refuses and names it
- [ ] A recipe with a wrong checksum fails before building

## 0.4: The repository and upgrades

```text
pkg upgrade           show what would change, then upgrade after confirmation
pkg upgrade NAME      upgrade one package (and what must be rebuilt with it)
pkg rollback NAME     return a package to its previous version
pkg outdated          compare recipes against upstream (Repology), for information only
```

- A binary repository (an index and the packages) served from a directory or over HTTP, signed with an Ed25519 key (`minisign` or `signify`), checked on every download.
- Pinned: the repository only changes when a recipe's version changes and is rebuilt.
- Soname tracking: a package whose new version drops a library that others need triggers their rebuild in the same upgrade; the upgrade refuses to install half of that.
- The previous version of every package stays in the cache, so `pkg rollback` needs no download. Optionally a btrfs snapshot before each upgrade, if the root is btrfs.

### Checks

- [ ] Bumping zlib's version shows exactly zlib in `pkg upgrade`, and nothing else moves
- [ ] A library soname bump rebuilds and upgrades its dependents together; nothing is left with a missing library (checked with `ldd` over every binary)
- [ ] `pkg rollback` returns the old version and the system still boots
- [ ] A tampered package fails its signature check

## 0.5: Base system on real hardware

- **Devices and sessions:** eudev, D-Bus, elogind, basu, polkit.
- **Networking:** NetworkManager with `wpa_supplicant`, the MT7921 firmware, `wireless-regdb`, nftables, a time service (chrony or `ntpd`).
- **The kernel for this laptop:** `i915`, `mt7921e`, `btusb`/`btmtk`, NVMe, USB, the touchpad, audio (SOF for Tiger Lake), `tun`, power management. The NVIDIA module comes in 0.6.
- **Bluetooth:** BlueZ.
- Installed on an external USB SSD and booted on the laptop.

### Checks

- [ ] Boots on the laptop from the USB SSD; Arch's disk isn't touched
- [ ] Connects to Wi-Fi with `nmcli`, resolves names, keeps the time right
- [ ] Bluetooth finds and pairs the headphones (`bluetoothctl`)
- [ ] `loginctl` shows the session; suspend from the lid and resume

## 0.6: Graphics, sound and the desktop

- **Graphics:** Wayland, wayland-protocols, libdrm, Mesa (`iris`, ANV, llvmpipe, with LLVM), libinput, libxkbcommon, pixman, wlroots 0.20, XWayland, fonts, fontconfig, FreeType.
- **NVIDIA:** the open kernel module built for our kernel (rebuilt with every kernel upgrade, in the same `pkg upgrade`), the user-space libraries from NVIDIA's `.run` release, and PRIME offload (`prime-run` with the environment variables). The Intel GPU drives the desktop, NVIDIA renders games.
- **Sound:** PipeWire, WirePlumber, ALSA. Started by the compositor at login, as there are no systemd user services.
- **The desktop:** dwl (or the compositor, if it exists by then) and every app as packages: bar, run, wall, net, deal, lead, files, view, page, mark, vol, blue, notify, clip, shot, with libmupdf. `xdg-desktop-portal` and `xdg-desktop-portal-wlr`.
- A login: greetd with `login` if it exists by then, or the compositor started from the TTY.

### Checks

- [ ] dwl starts on the laptop with bar, wall and run as on Arch
- [ ] `vkcube` on Intel and with `prime-run` on NVIDIA
- [ ] Sound through the speakers and Bluetooth headphones, `vol` changes the level
- [ ] Every app's README checklist on this system

## 0.7: Programs

- **Programming:** GCC and G++, Clang and LLVM, make, CMake, Meson, Ninja, pkg-config, git, gdb, Valgrind, Python 3 with `venv` and pip.
- **Helium:** packaged from its prebuilt release.
- **Tailscale:** packaged from its static release, a runit service for `tailscaled`.
- **Vesktop:** packaged from its prebuilt release (Electron: GTK 3, NSS, ALSA), native on Wayland, screen sharing through `xdg-desktop-portal-wlr` and its audio through PipeWire.
- **Spotify:** its `.deb` unpacked into `/opt/spotify`, with GTK 3, NSS, ALSA and libcurl as dependencies; the directory writable by the user's group so **Spicetify** (packaged from its release) can patch it.

### Checks

- [ ] This repo builds with `make` in every app's directory
- [ ] A Python project in a virtual environment installs from pip and runs
- [ ] Helium plays a video with hardware decoding; file dialogs go through files
- [ ] `tailscale up` joins the tailnet and reaches another device
- [ ] Spotify plays, and `spicetify apply` survives a restart
- [ ] Vesktop logs in, joins a voice call with the microphone, and shares a window with its audio

## 0.8: 32-bit and Steam

- The 32-bit set, from the same recipes built with `-m32` into `/usr/lib32`: glibc, GCC's runtime, zlib, libdrm, Mesa and its Vulkan drivers, LLVM's libraries, the Vulkan loader, libglvnd, X11 and xcb libraries, ALSA, PipeWire's client library, D-Bus, eudev's libudev, NSS, OpenSSL, curl and their dependencies. Arch's 78 `lib32-*` packages are the checklist.
- NVIDIA's 32-bit user-space libraries.
- Steam from Valve's bootstrap tarball, with its udev rules for controllers.

### Checks

- [ ] Steam installs, logs in, and updates itself
- [ ] A native Linux game and a Proton game run on NVIDIA through PRIME
- [ ] A controller works
- [ ] Nothing in `/usr/lib32` is missing for Steam's runtime check (`steam-runtime-system-info`)

## 0.9: Installer

- A bootable ISO (squashfs root, xorriso) with the base, Wi-Fi and `net`.
- An install script: partitions (EFI and root, ext4 or btrfs), the bootloader, a user, the GPU drivers for the hardware found, the desktop.
- The ISO built by one command from the repository.

### Checks

- [ ] Installing in QEMU from the ISO, from boot to the desktop
- [ ] Installing to a second USB SSD on the laptop, connecting to Wi-Fi from the installer

## 1.0: Switch over

- Weeks as the daily system from the USB SSD: the desktop, Steam, Spotify, Vesktop, programming, Tailscale.
- Security: a list of what to watch (oss-security, the kernel, glibc, OpenSSL, Mesa, NVIDIA, Helium), and a fix shipped within days of an announcement.
- The laptop's own disk installed from the ISO, Arch removed. Its home directory carried across.
- READMEs: the distro's (installing, `pkg`, writing a recipe, the security routine). Tag `distro-1.0.0`.

## Later, not scheduled

- Stripping debug symbols from packages (decided 2026-12-01: later, once the system works well; see the pkg roadmap).
- `pkg` rewritten in C, if the shell version gets slow or hard to keep.
- Our own init in place of runit, if ever.
- Building the repository on a schedule in a container, so packages are ready before they're wanted.
- Reproducible builds.

## Open questions

- **The name.**
- **The kernel:** mainline, LTS, or both installed.
- **The bootloader:** systemd-boot (simple, works without systemd as init) or GRUB.
- **The root filesystem:** ext4, or btrfs for snapshots before upgrades.
- **How much of the bootstrap to automate** beyond 0.1's scripts.
