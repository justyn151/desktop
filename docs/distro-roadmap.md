# Distro roadmap

> **Scrapped (2026-12-06).** The distro, and the LFS build behind it (`lfsdev/`), are dropped. The focus moves to `pkg` as the way to install this desktop on a system that already exists: on Arch it takes the dependencies from Arch's mirrors and builds only this repo's projects; on any other distro it builds everything from upstream source, as pkg 1.1 already does. See [pkg-roadmap.md](pkg-roadmap.md) and, for a new machine, [arch-install-roadmap.md](arch-install-roadmap.md).
>
> What this costs: the control the distro was for (nothing updates unless the user says so) is now only as good as Arch allows. pkg narrows the gap where it matters most: it rebuilds this repo's programs when an Arch upgrade changes a library they link (the page and libmupdf break that started the distro idea), and can hold the packages they depend on.
>
> What happens to the pieces: `lfsdev/` is removed, kept at the `distro-last` tag ([restructure-roadmap.md](restructure-roadmap.md)); the base system's recipes (the toolchain, glibc, the kernel, runit, elogind and the rest only a distro needs) go with it; the recipes for the desktop's own projects and the libraries they need stay, for pkg. runit, the 32-bit work, the ISO and the installer are not continued. The rest of this document is kept as it was, as the record of what was built (0.1 to 0.4, half of 0.5) and how.

Implementation plan for our own Linux distribution ([PLAN.md](../PLAN.md#phase-8-our-own-distro-after-the-compositor), Phase 8), from 0.1 to 1.0. Noted 2026-11-30. In PLAN.md it comes after the compositor; the early versions here (a toolchain, a system that boots in a VM, the package manager) are experiments that can start now, beside the rest, because they touch nothing on the running system.

It has no name yet. `distro` is the working name below.

**Status (2026-12-03):** 0.1 to 0.4 done, 0.5 half done.
- The toolchain rebuilds from scratch to the same files, and the base system boots in QEMU with runit. The scripts were in `lfsdev/` (at the `distro-last` tag).
- Every package is built by `pkg` from `recipes/` in a clean root, and `pkg` itself is on the system; sync, upgrade and rollback work there (pkg 1.0, apart from its week of use and tag).
- 0.5 so far: the network in QEMU (curl, git, dhcpcd), and a live ISO that boots on the laptop from the Ventoy stick, with the screen, Wi-Fi, the touchpad and sound working.
- Next: the rest of 0.5, devices and sessions first (eudev, D-Bus, elogind, polkit), then NetworkManager and BlueZ. The plan is under 0.5 below.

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
- **Source-based, recipes in this repo** (decided 2026-12-01). `recipes/<name>/` at the top of this repo, for the base system and the desktop's apps alike; each machine keeps a clone and builds from it, downloading third-party sources when a package is built. Prebuilt software (Steam, Helium, NVIDIA's libraries) is a recipe whose source is the upstream archive. The bootstrap's own sources, build roots and logs live in `~/lfsdev/` (`lfs/` with `lfs/sources/`, `build/`, `logs/`), not in git. Details in [docs/pkg-roadmap.md](pkg-roadmap.md).
- **Versions are pinned, and changes are chosen.** Every recipe names one version and one checksum. Nothing moves until its recipe is edited.
- **A library change rebuilds what links to it.** When a library's soname changes (`libmupdf.so.28.6` to `.28.7`), the package manager finds every package that links it (from each package's `NEEDED` entries) and rebuilds them in the same upgrade. That's what keeps page's libmupdf breakage (PLAN.md, Phase 2) from happening here.
- **Testing in QEMU first, then on the laptop from a live ISO.** QEMU with KVM covers everything up to the desktop. Wi-Fi, the NVIDIA GPU and suspend need the real laptop. The plan was an external USB SSD; there's none, and the laptop's own SSD stays Arch's, so since 2026-12-03 the system runs live from the Ventoy stick (`lfsdev/iso`). Arch stays untouched until 1.0.

### Recipe layout

The recipe format, the package format and where everything lives on the system are in [docs/pkg-roadmap.md](pkg-roadmap.md).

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

`pkg`'s own plan, in more detail and split into its own versions, is [docs/pkg-roadmap.md](pkg-roadmap.md) (pkg 0.1 to 0.4 here, pkg 0.5 is distro 0.4). Where the two differ, the pkg roadmap is the newer one: `pkg` is source-based (packages are built on the machine from a clone of this repo, with no binary repository), and clean-root builds use `unshare` (in the base already) rather than `bwrap`.

```text
pkg build NAME        build a recipe in a clean root into ~/lfsdev/repo/
pkg install NAME...   install packages and their dependencies
pkg remove NAME...    remove packages (refuses if something depends on them)
pkg list              installed packages and their versions
pkg files NAME        the files a package owns
pkg owner PATH        which package owns a file
```

- Builds run in a clean root (the build base plus the recipe's dependencies, through overlayfs, in user, mount, PID and network namespaces; as root, root inside is an unused ID range outside), installing into a staging directory.
- Installing checks for file conflicts with other packages before writing anything, and records the manifest.
- Every package built by hand in 0.2 gets a recipe and is rebuilt by `pkg build`. From here nothing is installed except through `pkg`.

### Checks

- [x] The 0.2 system rebuilt entirely from recipes boots the same way (pkg 0.3, 2026-12-01: the image is every package installed into an empty root)
- [x] Installing a package that would overwrite another's file stops before changing anything (pkg 0.2)
- [x] `pkg remove` of a package another one needs refuses and names it (pkg 0.2)
- [x] A recipe with a wrong checksum fails before building (pkg 0.1, and again in pkg 1.0's recipe checks)

## 0.4: Sync and upgrades

```text
pkg sync              git pull in the clone; nothing on the system changes yet
pkg upgrade           show what would change, then rebuild and install it after confirmation
pkg upgrade NAME      only this (and what must be rebuilt with it)
pkg rollback NAME     reinstall the previous version from the local package cache
pkg outdated          compare recipes against upstream (release-monitoring.org), for information only
```

- Pinned: a package changes only when its recipe changes in the clone and the user upgrades. The repo's commit is the whole system's version.
- Soname tracking: a package whose new version drops a library that others need has them rebuilt in the same upgrade; if one fails, nothing is installed.
- Every built package stays in a local cache (the installed version and the one before), so `pkg rollback` needs no rebuild. Optionally a btrfs snapshot before each upgrade, if the root is btrfs.

### Checks

- [x] A sync that bumps a version shows exactly that package in `pkg upgrade`, and nothing else moves (pkg 0.5, with a test recipe; on the distro, the 0.4 rebuilds showed exactly linux, sqlite and python)
- [x] A library soname bump rebuilds and upgrades its dependents together; nothing is left with a missing library (checked with `ldd` over every binary): pkg 0.5 with a test library; on the distro, 2026-12-03, after the sqlite and python upgrade and with git, curl and dhcpcd installed, `ldd` over all 1,820 executables and libraries in `/usr/bin`, `/usr/sbin`, `/usr/lib`, `/usr/lib32` and `/usr/libexec` found nothing missing
- [x] `pkg rollback` returns the old version and the system still boots (2026-12-03: `pkg rollback linux` from revision 2 to 1, without building, then a normal boot of that kernel to the login prompt; on a throwaway qcow2 overlay of the VM's disk, driven over the serial console)

## 0.5: Base system on real hardware

In two steps. First the network in QEMU, because pkg needs it there too: `pkg sync` needs git, `pkg outdated` curl. Then the laptop.

**In QEMU (started 2026-12-02):**
- ca-certificates: curl's extract of Mozilla's bundle, in `/usr/share/ca-certificates`, linked from `/etc/ssl`.
- curl over OpenSSL.
- git, without Rust (optional until git 3.0) or man pages.
- dhcpcd, as a runit service that isn't enabled until linked into `/var/service`.

All four build in clean roots. Checks:
- [x] The VM gets an address from QEMU with dhcpcd, and resolves names (2026-12-03)
- [x] `pkg sync` pulls from GitHub over HTTPS, and `pkg outdated` answers (2026-12-03)

**On the laptop, from a live ISO (decided 2026-12-03):** the laptop's internal SSD stays Arch's, and there's no spare USB SSD. So the system runs live from the Ventoy stick: `lfsdev/iso` makes `~/lfsdev/distro-live.iso`, which goes onto the stick as a file. Nothing on the laptop is touched. Installing to a disk waits for the installer (0.9), which the ISO is the start of.
- **The kernel (linux revision 3):** every driver this laptop uses, built in, from what Arch loads on it:
  - i915, mt7921e, btusb with btmtk, r8169 (RTL8125), nvme
  - i2c-hid with hid-multitouch, through intel-lpss (the ELAN touchpad)
  - snd-hda-intel with the Realtek and HDMI codecs, uvcvideo, asus-nb-wmi, intel-hid
  - Plus the live ISO's needs: squashfs, iso9660, exFAT, loop, device-mapper, zstd initramfs and firmware.
- **`linux-firmware`:** only the folders this hardware loads (i915, mediatek, rtl_nic: 48 MB packed of 600). The initramfs carries the files the built-in drivers ask for before the root is mounted, and wireless-regdb.
- **Limine** boots the ISO, from UEFI or BIOS, CD or USB; with nasm and mtools to build it.
- **The ISO:**
  - Stripped (3.6 GB to 1.5 GB), as squashfs under an overlay in memory; 425 MB.
  - The initramfs finds the ISO by its label, as a device or as a `.iso` file on any partition (Ventoy's stick).
  - Root logs in by itself. Stage 1 skips fsck when `/` is an overlay.
- **Wi-Fi for now:** wpa_supplicant (WPA2/WPA3, over libnl) and dhcpcd. NetworkManager follows.

Tested in QEMU 2026-12-03: BIOS from CD, UEFI from CD (OVMF), and the ISO as a file on a disk; each boots to the automatic login, with dhcpcd getting an address and git reaching GitHub.

- [x] Boots on the laptop from the Ventoy stick; Arch's disk isn't touched (2026-12-03, after linux revision 4 gave UEFI a console)
- [ ] On the laptop: i915 on the screen, Wi-Fi (`wpa_supplicant`, then dhcpcd), Ethernet, the touchpad, sound, Bluetooth found (firmware loaded, per `dmesg`)
  - 2026-12-03: the screen, Wi-Fi (WPA2, a DHCP address, HTTPS to github.com), the touchpad (ELAN1203 through i2c-hid) and sound (the ALC256 codec) work. Bluetooth not looked at yet. Ethernet skipped: no cable to test with.
  - Under Ventoy's normal mode the firmware isn't there while the built-in drivers probe: Ventoy unpacks the initramfs itself, in userspace, after they start. mt7921e retries and gets it; `regulatory.db` and i915's DMC are asked for once. Booted from a CD or a disk, the kernel unpacks it first and nothing fails (QEMU shows none).

Left from the laptop for the check above, next time the stick is booted: Bluetooth (`hci0` in `/sys/class/bluetooth`, btmtk's firmware in `dmesg`) and whether i915 got its DMC firmware under Ventoy. Ethernet is skipped: no cable.

**Already done from the original 0.5 list:** the kernel for this laptop (every driver built in, `tun` included; the NVIDIA module comes in 0.6), the MT7921 firmware, `wireless-regdb`, `wpa_supplicant`.

**The rest of 0.5 (planned 2026-12-03, not started).** Each step's recipes build in clean roots and are checked in QEMU first, on the 0.4 disk image or the ISO; the laptop comes once, at the end, from a new ISO.

1. **eudev:** devices handled in user space. Today `/dev` is only the kernel's devtmpfs: no `/dev/disk/by-*` links, no rules, no device groups. eudev's `udevd` starts in stage 1 before the services, then `udevadm trigger` and `settle`, as Void does. It brings `libudev`, which libinput, Mesa and wlroots need in 0.6, and the groups and modes (`input`, `video`, `audio`) that let a user's session reach devices. Firmware doesn't go through it: the kernel loads that itself.
   - Checks in QEMU: `udevadm info` on the disk, `/dev/disk/by-label`, `/dev/input/*` in group `input`.
2. **D-Bus:** the reference `dbus-daemon` over expat, as a runit service, with its `messagebus` user made by `post-install` and a machine ID.
   - Check in QEMU: `dbus-send --system` lists the bus's names.
3. **Linux-PAM, then elogind:** elogind registers a session only through PAM (`pam_elogind` at login), and LFS's base has no PAM. So Linux-PAM comes first, then shadow and util-linux rebuilt against it. This is the riskiest step, since it changes how everyone logs in: a wrong PAM file locks root out. The 0.4 disk image is tested on a throwaway overlay, as with the rollback check. Then elogind as a runit service.
   - Checks in QEMU: logging in on tty1 still works, `loginctl` shows the session with its seat, `loginctl suspend` reaches the kernel.
4. **GLib:** NetworkManager, BlueZ and polkit all need it, and it's large (meson, with PCRE2 and libffi).
5. **polkit:** with duktape as its JavaScript engine (not mozjs). NetworkManager, elogind's suspend and BlueZ ask it whether a user may act.
   - Check: `pkcheck` answers for the logged-in user.
6. **NetworkManager:** with elogind for sessions, its internal DHCP client (dhcpcd stays as the simple option), and `wpa_supplicant` rebuilt with its D-Bus interface. nftables (libmnl, libnftnl) beside it, and chrony for the time. Each a runit service.
   - Checks in QEMU: `nmcli` sees the virtual card and connects, names resolve, `chronyc tracking` is synchronised.
7. **BlueZ:** `bluetoothd` as a runit service, without OBEX (file transfer) for now.
   - Check in QEMU: `bluetoothctl` starts and says there's no controller.
8. **A new ISO and the laptop:** the 0.5 checks below, from the stick. Under Ventoy, btmtk's firmware may meet the same early-load problem as i915's; if it does, Bluetooth needs a retry once the root is up (rebinding the device), or the firmware built into the kernel.

Open in this plan: whether elogind's `libelogind` is given a `libsystemd.pc` for the apps, or the apps build against basu's sd-bus (decided in 0.6, when the apps first build here).

### Checks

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
- **The bootloader:** Limine boots the live ISO (UEFI and BIOS) since 0.5; for an installed system, Limine too, systemd-boot or GRUB.
- **The root filesystem:** ext4, or btrfs for snapshots before upgrades.
- **How much of the bootstrap to automate** beyond 0.1's scripts.
