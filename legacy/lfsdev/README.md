# lfsdev

The bootstrap for our own distro ([docs/distro-roadmap.md](../docs/distro-roadmap.md)). It covers 0.1, the cross toolchain and the temporary tools with 32-bit support built in from the start for Steam later, 0.2, a base system that boots in QEMU with runit as init, and since pkg 0.3 that base system built as packages: chapter 8 is `pkg install` of each recipe in `recipes/`, and the disk image is every package installed into an empty root.

It follows the **Multilib Linux From Scratch 13.1 book, SysVinit edition** (<https://www.linuxfromscratch.org/mlfs/view/13.1-sysv/>), chapters 4 to 8. LFS itself is systemd-only since 13.0; MLFS's SysV edition has the same package versions as LFS 13.1 with the m32 steps added. The init comes later anyway (runit, in 0.2).

## Use

```sh
lfsdev/toolchain           # build; a rerun resumes after the last finished step
lfsdev/check               # the 0.1 checks
lfsdev/toolchain --fresh   # start again from nothing (downloaded sources are kept)
```

No root needed: everything happens as the normal user, inside `~/lfsdev` (set `LFSDEV_ROOT` to use another place). Nothing else on the system is touched. `LFSDEV_KEEP=1` keeps each step's build directory instead of removing it after success.

It takes about 15 SBU (the book's unit: the time binutils takes to build), about 29 minutes on this laptop, most of it the two GCC builds (8 and 10 minutes with multilib) and glibc (5), plus downloading about 250 MB the first time.

## 0.2: the system

```sh
sudo pacman -S qemu-desktop zstd   # once
sudo lfsdev/system                 # chapter 7, chapter 8 through pkg, the final root, the disk image
lfsdev/vm                          # boot it: a window, and the serial console in the terminal
lfsdev/vm --serial                 # or only the terminal (Ctrl+A then X quits QEMU)
```

`lfsdev/system` asks for the new system's root password first (it can't be empty: shadow's `login` refuses root without one), then builds for a while: chapter 8 is 82 packages, about 55 minutes on 12 cores, GCC, glibc, Python and the kernel the longest.

Since pkg 0.3 chapter 8 goes through `pkg` (`chroot/ours.sh`): a plain `zstd` binary first (pkg packs with it, and chapter 7 has none), then `pkg install --force` of each recipe in the book's order, each built against the ones before it and installed over the chapter 7 system. Then every package again into `/final`, an empty root, with the root password set there. The disk image is `/final`: nothing of chapter 7's temporary tools comes along, and every file in it belongs to a package except what the system generates (the shadow files, the locale archive, `ld.so.cache`, the login records). Like the toolchain it resumes after the last finished step. Logs are inside the new system, in `~/lfsdev/lfs/var/lib/lfsdev/logs/`.

Since pkg 1.0 the image also has `pkg` itself (`/usr/bin/pkg`, `man pkg`). It also has a clone of this repo at `/var/db/pkg/repo`, where `pkg` looks for recipes, and chapter 8's packages and sources in `/var/cache/pkg`, so installs and rollbacks in the VM don't rebuild. The clone is of this repo's last commit, not uncommitted changes.

From 0.2 on `~/lfsdev/lfs` belongs to root, as the book has it. So `lfsdev/toolchain --fresh` as the user can't clear it any more: `sudo rm -rf ~/lfsdev/lfs ~/lfsdev/state ~/lfsdev/backup` first to start over from nothing.

| Command | What |
|---|---|
| `sudo lfsdev/system` | Everything, resuming |
| `sudo lfsdev/system shell` | A root shell inside the chroot |
| `sudo lfsdev/system restore` | Back to the state right after chapter 7, to build chapter 8 again |
| `sudo lfsdev/system image` | Rebuild `~/lfsdev/disk.img` from `~/lfsdev/lfs/final` (changes made inside the VM are lost) |
| `lfsdev/iso` | The live ISO, `~/lfsdev/distro-live.iso` (distro 0.5): every package from `~/lfsdev/pkgtest`, stripped, as squashfs, with an initramfs and Limine. No sudo; about 2 minutes |

## Files

| File | What |
|---|---|
| `toolchain` | The build: chapter 4's layout, chapter 5's cross toolchain, chapter 6's temporary tools, one function per book page |
| `check` | Compiles C and C++ hello worlds, 64-bit and 32-bit, checks their loader and runs them through `$LFS`'s own; runs each temporary tool; compares `$LFS`'s file list with the first run's |
| `lib.sh` | Shared: paths, looking up pinned versions, downloading with checksums, the step runner |
| `system` | 0.2, as root: the chroot (MLFS 7.3 and 7.4), chapters 7 and 8, the backup after chapter 7, the disk image from `/final` |
| `vm` | Boots the image in QEMU with KVM, the kernel passed directly (`-kernel`), so no bootloader yet |
| `book2sh` | Generates `chroot/book.sh` from the book's pages. Everything we change from the book is in its tables at the top |
| `chroot/book.sh` | MLFS chapters 7 and 8 as one function per page, generated, not edited by hand. Only chapter 7's are run now |
| `book2recipes` | Wrote the recipes in `recipes/` from `chroot/book.sh`'s chapter 8, once (pkg 0.3). The recipes have been fixed by hand since and are the source of truth; this is kept to show where they came from |
| `chroot/ours.sh` | Chapter 8 through pkg: the package list in order, the bootstrap zstd, `/final`, the root password |
| `chroot/run` | Runs inside the chroot: `run ch7` or `run ch8` |
| `wget-list`, `md5sums` | The book's source list and checksums, pinned, plus ours at the end (runit). A version changes only when these are edited |

## Layout in `~/lfsdev`

```text
lfs/            the new system's root ($LFS)
lfs/tools/      the cross toolchain
lfs/sources/    downloaded sources
build/          one scratch directory per step, removed after success
logs/           one log per step
state/          a marker per finished step (holding its time in seconds)
manifest        $LFS's file list from the first full run, the baseline for check
```

## How it differs from the book

- `$LFS` is `~/lfsdev/lfs`, a directory owned by the user, not a mounted partition owned by an `lfs` user. The clean environment the book gets from that user's `.bashrc` comes from `env -i` and the same variables instead.
- Sources are unpacked in `build/`, not in `$LFS/sources`.
- Version numbers in commands (`--with-glibc-version`, the libstdc++ include path, doc directories, the glibc patch) come from `wget-list`, not typed in.
- Binutils pass 2's `sed` on line 6031 of `ltmain.sh` checks the line is still the one the book means before editing it.
- The book's glibc sanity checks are kept as assertions: the build stops if the 64-bit or 32-bit loader path is wrong.

In 0.2 (`book2sh`'s tables):

- No test suites. They roughly double the build; they can be turned back on per package later.
- No SysV init, boot scripts or logger: runit, with our own stages. No udev: devtmpfs is enough to boot in QEMU, and eudev comes in 0.5. No GRUB: QEMU boots the kernel directly.
- Locales: C, en_US, en_GB and id_ID, all UTF-8. Time zone Asia/Jakarta. groff's paper size A4.
- libffi is built for any x86-64 CPU, not the build machine's (`--with-gcc-arch=x86-64`), as packages must run on other machines.
- `ln -sv` becomes `ln -sfnv`, so a step that failed halfway can run again from its start.

## The live ISO

`lfsdev/iso` makes `~/lfsdev/distro-live.iso`, for a Ventoy stick (copy it there as a file) or a CD. It runs as the user in a user namespace, where the system's files keep their owners. It installs every package into an empty root, building what's missing into `~/lfsdev/pkgtest` first. Then it strips the copy and packs it as squashfs. `live/init` is the initramfs's script: it finds the ISO by its label (`DISTRO_LIVE`), as a device or as a `.iso` file on any partition. Then it puts a writable layer in memory over the squashfs and starts runit. Root logs in by itself on tty1 and the serial port.

To try it in QEMU: `qemu-system-x86_64 -enable-kvm -m 4G -cdrom ~/lfsdev/distro-live.iso`. Add `-drive if=pflash,format=raw,file=<a copy of /usr/share/edk2/x64/OVMF.4m.fd>` for UEFI.
