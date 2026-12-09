# pkg roadmap

> **Refocused (2026-12-06).** The distro and its LFS build are scrapped ([distro-roadmap.md](distro-roadmap.md), top). pkg is no longer a distro's package manager: it's how this desktop gets onto a system that already exists. On Arch it prefers Arch's mirrors, taking every dependency as an Arch package through pacman and building only this repo's own projects (1.2, below). On any other distro it digs everything up from upstream source into `/opt/desktop`, as 1.1 already does. Its `native` mode (pkg as the whole system's package manager, `--root`, the base system's recipes) goes with the distro. What's below up to 1.1 is kept as the record of how pkg got here; 1.0's open items are redefined in 1.2.

Implementation plan for `pkg`, the distro's package manager (project 24 in [PLAN.md](../PLAN.md#the-32-projects), and versions 0.3 and 0.4 of [docs/distro-roadmap.md](distro-roadmap.md)), from 0.1 to 1.0. Noted 2026-12-01, after distro 0.2. Reworked the same day: source-based, with the recipes in this repo.

`pkg` builds packages from source on the machine they're installed on, installs and removes them, keeps track of every file, and upgrades only when told to. That last part is the reason the distro exists: nothing changes on the system unless the user decides it should, and when a library changes, everything that links to it is rebuilt in the same upgrade, so nothing is left asking for a library that's gone (as page did when libmupdf moved from 28.6 to 28.7 on Arch).

## How it works

```text
this repo (a clone on each machine, /var/db/pkg/repo)
  recipes/zlib/      version, sources (an upstream URL + SHA-256), depends, build
  recipes/bar/       version, sources ("repo bar": the repo's own bar/), depends, build
  recipes/steam/     version, sources (Valve's prebuilt tarball + SHA-256), build (copies it)
  bar/, deal/, ...   the desktop's own source, as now

pkg sync             git pull: new recipes arrive only when the user asks
pkg install bar      read recipes/bar, build its dependencies first, then bar:
                       sources: upstream ones downloaded into /var/cache/pkg/sources,
                                the repo's own copied from the clone
                       build:   into a staging directory, packed into a package,
                                kept in /var/cache/pkg/packages
                       install: the package's files onto the system, recorded
```

It's the model of KISS Linux, CRUX and Gentoo's ports rather than Arch's: there's no binary repository to run, sign and host. What the system is at any moment is one commit of this repo. Not syncing means nothing changes; going back means checking out an older commit.

Building from source is the default. A recipe for something that can't sensibly be built (Steam, Helium, Spotify, NVIDIA's user-space driver, Vesktop, Tailscale) names the upstream's prebuilt archive as its source, and its `build` only copies files into place. To `pkg` that's an ordinary recipe; nothing special is needed for it.

## Starting point (2026-12-01)

The distro boots (distro 0.2), but nothing on it is a package. `lfsdev/system` built it by running the book's commands straight into `/`: there's no record of which file came from where, nothing can be removed, and nothing can be upgraded except by building over it.

What the base system has that `pkg` can use: bash and POSIX tools, tar, zstd and xz, `sha256sum`, `readelf` (binutils), `openssl`, `unshare` and `chroot` (util-linux, coreutils). What it doesn't have yet: git, and a way to download (curl). Neither is in LFS's base; both come with networking in distro 0.5. Until then the clone and the sources come in from the host, as the sources do now. The kernel config also has user namespaces off (`CONFIG_USER_NS`), which clean-root builds need (0.4).

The commands for every base package exist already, in `lfsdev/chroot/book.sh` (generated from the book) and `lfsdev/chroot/ours.sh`. About two thirds install with `make install` straight into `/`; the rest already use `DESTDIR` for their 32-bit half.

Sizes, measured 2026-12-01: every tracked file in this repo is 3.9 MB and its whole history 1.6 MB packed, so a clone stays small. The third-party sources downloaded for the base system so far are 622 MB, but they never go into the repo: they're downloaded when a package is built, into a cache `pkg clean` empties.

### Decisions

- **Source-based, recipes in this repo.** `recipes/<name>/` at the top of the repo, one directory per package, the desktop's apps and the base system alike. `pkg` keeps a clone at `/var/db/pkg/repo` and only reads recipes from there.
- **POSIX shell, one script.** `pkg/pkg` in this repo, like the other projects. It has to run on a bare base system, where shell and the core tools are all there is. KISS Linux's package manager did the same job in about 1,000 lines of shell; `pkg` aims at that size. A C rewrite is an open question for after 1.0.
- **Recipes are the source of truth.** The base system's are generated once from `book.sh` and `ours.sh` as a starting point (0.3), then kept by hand: from then on the book is a reference, not the input.
- **The recipe format:**

  ```text
  recipes/zlib/
    version       1.3.2 1               upstream version, then the recipe's own revision
    sources       one per line:
                    https://zlib.net/fossils/zlib-1.3.2.tar.gz  <sha256>
                    repo bar            the repo's own bar/ directory (no checksum: it's in git)
                    zlib-fix.patch      a file in the recipe's directory
    depends       one package per line; "make" after a name for build-only
    build         shell script: $1 is the staging directory to install into
    post-install  optional: runs on the system after the files are in place
    etc           optional: files under /etc that are the user's to change
  ```

- **Everything installs into a staging directory.** `build` is called with the staging directory as `$1` and must install there, never into `/` (`make DESTDIR="$1" install`). Commands that change the running system rather than install files (`pwconv`, `useradd -D`, `ldconfig`, `install-info`, `localedef`'s locale archive) move to `post-install`.
- **Every build becomes a package, kept locally.** `<name>-<version>-<revision>.tar.zst` in `/var/cache/pkg/packages`: the staged files plus `.pkg/` holding the recipe's `version` and `depends`, a manifest (each file's path, type, mode and SHA-256), the shared libraries it provides (`SONAME`) and needs (`NEEDED`), from `readelf -d`, and its `post-install`. Installing is always from a package, so removal knows every file, and going back a version is a reinstall, not a rebuild.
- **Caches stay bounded.** Downloaded sources are only needed until their package is built: `pkg clean` removes those of installed packages. Of built packages, the installed version and the one before it are kept; older ones go. That's a few GB at most, tied to what's installed, not to how many recipes exist.
- **Trust comes from git and checksums.** The clone comes over HTTPS or SSH from the repo's host. Every downloaded source is checked against the SHA-256 in its recipe before it's unpacked. Signed tags (`git verify-tag`) can be required later if the repo is ever pulled from somewhere less trusted. The repo is public (2026-12-01), so any machine can clone it without a key.
- **SHA-256, not MD5.** The book's `md5sums` stays as it is for `lfsdev`'s bootstrap; recipes carry SHA-256.
- **The database** is plain files: `/var/lib/pkg/installed/<name>/` holds the package's `.pkg/` as installed.
- **File conflicts stop an install before anything is written.** A file owned by another package, or present on the system without an owner, stops it, naming both. `--force` only for the second case, while moving the 0.2 system over (0.3).
- **The user's configuration is kept.** Files listed in a recipe's `etc`: if the installed copy differs from what the package last installed, an upgrade writes the new one beside it as `<file>.new` and says so. Removing a package leaves modified ones in place.
- **One package per recipe, 32-bit half included.** The book builds most base libraries for both sizes in one go, and they stay one package. Splitting `lib32-*` packages out (as Arch does) can come later.
- **Root installs, an ordinary user builds.** From 0.4 builds run as a build user in a clean root made with `unshare` (user and mount namespaces, so no root and no `bwrap`), with only the recipe's dependencies in it. Until then (0.1 to 0.3) they run as root on the system itself, with `DESTDIR`, as `lfsdev` does now.
- **Stripping comes later.** Debug symbols stay in for now (the 0.2 image is 3.6 GB, GCC's `cc1` alone 396 MB unstripped). Decided 2026-12-01: until the system is working well, nothing is stripped; then `pkg build` does it (see Later).

### Version map

| pkg | What | distro |
|---|---|---|
| 0.1 | Recipes, building, packages | 0.3 |
| 0.2 | Installing, removing, dependencies, the database | 0.3 |
| 0.3 | The whole base system as recipes, reinstalled through `pkg` | 0.3 |
| 0.4 | Clean-root builds as an ordinary user | 0.3 |
| 0.5 | `pkg sync` and upgrades: what changed, rebuilds of what links to it, rollback | 0.4 |
| 1.0 | The desktop's apps as recipes, checks, README | 0.4 |

---

## 0.1: Recipes and building

```text
pkg build NAME...     build recipes into packages in /var/cache/pkg/packages
pkg checksum NAME     print the SHA-256 lines for a recipe's sources (for writing recipes)
```

- Find the recipe in the clone (`$PKG_REPO`, default `/var/db/pkg/repo`; for now a copy made by `lfsdev/system`).
- Sources: a URL is looked for in `/var/cache/pkg/sources` (seeded from `/sources` for now, as there's no curl), checked against its SHA-256, then unpacked; `repo <dir>` is copied from the clone; a plain file comes from the recipe's directory.
- Run `build` in a fresh build directory, with a fresh staging directory as `$1`, `set -e`, its output to a log beside the package.
- After `build`: refuse a staging directory with files outside `/usr`, `/etc`, `/var`, `/opt` and `/boot`, or with `/usr/lib64`, `/bin`, `/lib` or `/sbin` as real directories (the system's merged-`/usr` links would be overwritten). Remove `.la` files and `/usr/share/info/dir`.
- Write the manifest, the provided and needed libraries, and pack it.
- First recipes, by hand: zlib, xz, bzip2, zstd, lz4, file. Small, with 32-bit halves, and one (bzip2) with a hand-written install.

Done 2026-12-01: `pkg/pkg` and `recipes/` (zlib, bzip2, xz, lz4, zstd, file), built and checked on the host. Every file in the six packages is where the book's install put it on the 0.2 system.

### Checks

- [x] `pkg build zlib` makes a package whose manifest lists exactly what the book's install puts on the system, 64-bit and 32-bit
- [x] A source with a wrong checksum fails before anything is unpacked
- [x] A recipe that installs into `/` instead of `$1` is caught (its staging directory is empty or missing files: the build fails, naming it)
- [x] `libz.so.1` shows in zlib's provided libraries; `file`'s package needs it

## 0.2: Installing and removing

```text
pkg install NAME|FILE...   build (if there's no package for the recipe's version yet) and install
pkg remove NAME...         remove packages
pkg list                   installed packages and their versions
pkg info NAME              version, dependencies, size, provided and needed libraries
pkg files NAME             the files a package owns
pkg owner PATH             which package owns a file
pkg verify [NAME]          files changed or missing since they were installed
pkg clean                  remove downloaded sources of installed packages, and old packages
```

- `pkg install bar`: if `/var/cache/pkg/packages` has bar at its recipe's version, install that; otherwise build it first. Dependencies the same way, first, in dependency order; a cycle is an error naming it. Build-only dependencies (`make`) are needed to build but aren't installed just because the package is.
- Install: check every file for conflicts first, then unpack into a temporary directory beside the target, move files into place one by one (`mv` within one file system, so each file is replaced whole, never half-written), record the database entry last, run `post-install`.
- `--root DIR` for installing into another root, as the bootstrap in 0.3 needs.
- Remove: refuse if an installed package depends on it, naming them. Remove its files (keeping changed configuration), then empty directories it created.
- A lock (`/var/lib/pkg/lock`), so two `pkg` runs can't change the system at once.

Done 2026-12-01, tested on the host in a scratch root (`--root`): every check below, plus killing `pkg install xz` at eight points from 0.02s to 0.3s. A lock left by a killed `pkg` is taken over (its process is gone).

### Checks

- [x] `pkg install file` builds and installs zlib first, then file
- [x] Installing a package that would overwrite another's file stops before changing anything, naming both packages
- [x] `pkg remove zlib` refuses and lists what needs it
- [x] An edited `/etc` file survives an upgrade (the new one appears as `.new`) and a removal
- [x] `pkg verify` reports a file changed by hand
- [x] Killing `pkg install` halfway leaves no package half-recorded: the next run sees it as not installed and installs it again cleanly
- [x] `pkg clean` leaves the installed and previous packages, and removes the rest

## 0.3: The base system as recipes

- `lfsdev/book2sh` gains a mode that writes recipes instead of functions: one directory per book page, `make install` turned into `make DESTDIR="$1" install`, absolute paths in the install commands moved under `$1`, the 32-bit `cp -Rv DESTDIR/usr/lib32/* /usr/lib32` turned into a copy into `$1`, and the system-changing commands moved to `post-install`. Then every recipe is read and fixed by hand, and the generator retires.
- `ours.sh` becomes recipes too: runit, the configuration (`base-files`: `/etc/fstab`, `/etc/profile`, `/etc/hosts`, `/etc/runit/`, `/etc/sv/`), the kernel (`linux`).
- The bootstrap: the chapter 7 system (from `lfsdev/system restore`) runs `pkg install` over the chapter 8 recipes in book order, each installed as it's built (later packages build against earlier ones, as in the book). Then a fresh root gets every package with `pkg install --root`.
- `lfsdev/system` switches to this route, and its disk image is made from the fresh root.

Done 2026-12-01: 82 recipes (72 generated by `lfsdev/book2recipes` and fixed by hand, the six from 0.1, and `base-files`, `linux-headers`, `runit`, `linux`). Tested without root, in a user namespace: every recipe built inside the 0.2 system, and every file in the packages matches the 0.2 system apart from what the system generates and a few deliberate differences (gmp's 32-bit headers in `/usr/include/m32/gmp/`, no 32-bit `libzstd.a`). Then lfsdev's whole new chapter 8 on a copy of the after-chapter-7 backup: 54 minutes, `/final` made into an image, booted, logged in, compiled, rebooted and powered off.

Changes to pkg on the way: only the first source unpacks (the rest are copied in, `$PKG_SOURCES`); a build run as root keeps its owners; every file under `/etc` is configuration (no `etc` list in recipes); staging directories have the merged-`/usr` links during the build; post-install scripts run at the end of a run, with `/dev` and `/proc` bound in for another root.

### Checks

- [x] The image built from packages boots, logs in, compiles 64-bit and 32-bit C and C++, reboots and powers off: distro 0.2's checks, passed again
- [x] `pkg owner` names a package for every file under `/usr`, `/etc` and `/boot`, apart from what's generated on the system (the locale archive, `ld.so.cache`, the shadow files)
- [x] `pkg remove` and `pkg install` of a leaf package (`vim`) leaves the system as it was

## 0.4: Clean-root builds

- The kernel config gains `CONFIG_USER_NS` (and `CONFIG_OVERLAY_FS`, for building on top of a read-only base without copying it).
- Builds as an ordinary user: `unshare --user --map-root-user --mount`, a new root with the recipe's dependencies (and the base build tools) installed into it, the source and staging directories bound in, then `chroot` and `build`. The build sees nothing else of the system.
- A recipe that forgets a dependency now fails at build time, instead of quietly using whatever the system has.
- A `pkgbuild` user owns the build directories and the package cache.

Built 2026-12-02. How it turned out, against the plan above:
- **Dependencies:** `recipes/.build-base` lists 52 packages, generated from the book's appendix C plus the libraries each package links, and closed under what they need to run. 13 recipes outside it got `depends`.
- **No `pkgbuild` user:** a root-run build maps root to an unused ID range (524288 up) instead.
- **Overlayfs:** layers the dependencies over a shared base root, unpacked once.
- **`linux` revision 2:** enables `USER_NS` and `OVERLAY_FS`.
- **sqlite revision 2:** `--soname=legacy`. Found while deriving dependencies: without it the library had no soname, and python linked the bare `libsqlite3.so`. python is revision 2 to relink against it.

### Checks

- [x] Every base recipe builds in a clean root (2026-12-02, as the user on Arch: 79 of 82 first time; pkgconf and kmod needed meson and ninja, jinja2 flit-core, none of which the book's appendix lists)
- [x] Removing a dependency from a recipe's `depends` makes its build fail (expect without tcl: configure can't find tclConfig.sh; zlib is in the build base, so it can't be the example)
- [x] A build can't write anywhere on the system but its own directories (a test recipe: home, the repo and /sources aren't there, the network is unreachable, a write to /usr/bin lands in the throwaway overlay)
- [x] `file` no longer needs `libseccomp.so.2`: built on Arch in 0.1, it linked the host's, which the distro doesn't have (built on Arch in a clean root: gone)

## 0.5: Sync and upgrades

```text
pkg sync                git pull in the clone, then list the recipes that changed
pkg upgrade             show what would change, then rebuild and install it after confirmation
pkg upgrade NAME...     only these (and what must be rebuilt with them)
pkg rollback NAME       reinstall the previous version from the package cache
pkg outdated            recipes whose upstream has a newer version (for information only)
```

- Once git and curl are on the distro (distro 0.5), `pkg sync` pulls the clone and sources download from their URLs. Before that, both are copied in from the host.
- Pinned: an installed package changes only when its recipe's version or revision changes in the clone and the user runs `pkg upgrade`. Syncing alone changes nothing on the system.
- `pkg upgrade` lists every package whose recipe differs from what's installed, old and new version side by side, and the order it will build them in, before doing anything.
- Soname tracking: when a rebuilt package stops providing a library that installed packages need, the upgrade rebuilds those packages too, in the same run, before installing anything. If one of them fails to build, nothing is installed. A half-upgraded system with a library gone isn't possible.
- Rollback: `pkg rollback` reinstalls the previous version from the package cache, with no rebuild. For a whole-system step back, check out an older commit in the clone and `pkg upgrade` to it.
- `pkg outdated` asks Repology for the newest upstream versions; it never changes anything.

Built 2026-12-02 and tested on the host: a throwaway upstream copy of the repo, a clone of it as `PKG_REPO`, a scratch root, and two test recipes (libt, a library whose soname follows its version, and tapp, which links it). Differences from the plan above:
- `pkg outdated` asks release-monitoring.org (Fedora's Anitya), since Repology now blocks automated requests. Recipes whose names differ from Fedora's carry an `anitya` file with the project id.
- `rollback` also checks the other direction: the old version must find its own libraries.

### Checks

- [x] A sync that bumps a package's version shows exactly it in `pkg upgrade`, and nothing else moves (a test recipe, tapp: its revision went up upstream, the upgrade listed only tapp)
- [x] A soname bump (a test library at version 1, then 2) rebuilds and upgrades its dependents in the same run (libt 1 → 2: tapp was rebuilt and now needs libt.so.2; the check for missing libraries found none). `ldd` over a whole system comes with 1.0, when pkg is on the distro
- [x] A dependent that fails to build stops the whole upgrade before anything is installed (libt 2 → 3 with a tapp that doesn't build against it: libt 2 and tapp stayed as they were)
- [x] `pkg rollback` returns the old version without building (tapp 1-3 → 1-2); it refuses when the old version lacks a library others need (libt 2 → 1) or needs one that's gone (tapp's build from before the soname bump). Booting after a rollback: with 1.0, when pkg is on the distro

## 1.0

- The desktop's own apps as recipes, their source taken from the repo (`repo bar`): dwl, bar, run, wall, net, deal, lead, files, view, page, mark, vol, blue, notify, clip, shot, desk. That's `pkg`'s other job in the PLAN (a build and install tool for the desktop repo): `pkg install bar` builds bar from the clone, with its dependencies.
- A week of using it on the distro in QEMU: installing, removing, syncing, upgrading, rolling back.
- Fuzzing what comes from elsewhere: recipe files, manifests, packages (malformed lines, paths with `..`, absurd sizes). Paths in packages are checked never to leave the root.
- README: writing a recipe, every command, the files on disk. A man page. Tag `pkg-1.0.0`.

Built 2026-12-02, apart from the week of use and the tag:
- [x] **The apps as recipes:** dwl, bar, run, wall, net, deal, lead, files, view, page, mark, vol, blue, notify and shot. clip isn't in the repo yet; desk is a library the others copy in, not a package.
  - Each has `version` `git 1`: the date and hash of the last commit to it, so a commit is a new version.
  - `repo` sources copy only what git knows about, not a developer's build products.
  - shot also takes `dwl/protocols`.
  - All 15 built as packages on Arch (`PKG_CLEAN=0`); in clean roots they wait for the graphics recipes in distro 0.6.
  - Their `depends` name those recipes: wayland, libxkbcommon, freetype, fontconfig, libpng, libjpeg-turbo, libwebp, mesa, pulseaudio, mupdf, libinput, wlroots, elogind.
  - The apps ask pkg-config for `libsystemd` (sd-bus and sd-event), which elogind calls `libelogind`: 0.6 settles that.
- [x] **`pkg` as a recipe** (version 1.0.0, plain, since the VM has no git yet). `lfsdev/system image` installs it into the image, with a clone of this repo at `/var/db/pkg/repo` (origin over HTTPS) and chapter 8's packages and sources in `/var/cache/pkg`.
- [x] **Packages are checked before use.** Each of these was made by breaking a good package, and each was refused with nothing written:
  - `..` in a path, a relative path, a path below a link the package makes
  - a name that escapes or has two lines, a bad version or revision
  - an unlisted file, a missing file, a wrong SHA-256, a file swapped for a link
  - a bad mode, a bad type, a line listed twice, a short line, a malformed `needs` line
  - not zstd, a truncated package
  - under `--root`: a link in the root that leads out of it
  - Too big to unpack: checked against free space, not tried.
  - All 85 real packages from the 0.4 run pass the checks.
- [x] **Recipes are checked.** These were refused: an empty version, a URL with no file name, `..` or absolute paths in a destination or a `repo` directory, a missing or escaping dependency, a cycle, a non-executable `build`, a wrong checksum.
- [x] **README and `pkg.8`.**
- [ ] ~~**A week of using it on the distro in QEMU:**~~ Replaced (2026-12-06, the distro scrapped) by a week on Arch, in 1.2. Was: installing, removing, upgrading (`pkg upgrade` picks up the 0.4 rebuilds: sqlite, python, linux, pkgconf, kmod, jinja2), rolling back. Git is on the system since distro 0.5 (2026-12-03), so `pkg sync` works there too and the week can start.
- [ ] Tag `pkg-1.0.0` after that week.

## 1.1: On other distros

`pkg` as an installer for this repo's own projects on any other distro, since the distro may not go on. Built 2026-12-05.

The first try took the projects' dependencies from each distro's packages, through a map per distro (`recipes/.hosts/fedora`: wayland is `pkgconfig(wayland-client)` there). On Fedora page didn't build: its mupdf has no `mupdf.pc`. Keeping maps for every distro right would never end, so the same day it became:

- [x] **Everything from upstream source, into `/opt/desktop`** (`PKG_PREFIX`), from the same recipes. The distro gives only the compiler and the tools a build runs, checked on the `PATH`.
- [x] **Isolated:** pkg-config searches only the prefix, and everything links with an rpath (not a runpath, so it holds for libraries' own libraries) to `/opt/desktop/lib`. Only the C library is the system's. A package with anything outside the prefix is refused.
- [x] **Recipes for page's dependencies:** wayland, wayland-protocols, libxkbcommon, freetype, fontconfig and mupdf, installing into `${PKG_PREFIX:-/usr}`. Distro recipes whose build is the distro's (expat, libffi, pkgconf, meson, ninja, gperf) have a `build-isolated` and `depends-isolated`. The build base isn't given there.
- [x] **The projects on the PATH:** their programs, man pages, `.desktop` files and icons linked into `/usr/local`.
- [x] **Which is which:** another distro unless pkg installed the system's base-files, or `--root`. `PKG_HOST=native` or `other`; lfsdev sets `native`.
- [x] **`upgrade` and `rollback`** count the system's libraries (`ldconfig -p`: the C library) as provided.
- [x] **Run with sudo:** git reads the user's clone (`safe.directory`), `sync` pulls as the clone's owner, and without root a change stops with "takes root".
- [ ] The other apps: recipes for libpng, libjpeg-turbo, libwebp, mesa, libsystemd, libpulse, libinput and wlroots.
- [ ] On Fedora itself.

## 1.2: On Arch, from Arch's mirrors (decided 2026-12-06)

The main way pkg runs from now on. On Arch the dependencies are already packaged, tested and kept up to date by Arch; building wayland, mesa or mupdf from source there only duplicates them and fights the system's own copies. So on Arch pkg takes them from Arch's mirrors, and builds from source only what Arch can't give: this repo's projects.

**How it decides.** pkg knows it's on Arch from `/etc/os-release` (`ID=arch`, or `ID_LIKE` containing `arch`, for EndeavourOS and the like) and from `pacman` on the `PATH`. `PKG_HOST=arch` or `other` overrides it. Everything else is `other`: 1.1's route, unchanged.

**Decisions:**

- **One map, for one distro.** Each recipe that Arch also packages gets an `arch` file naming the Arch package or packages that provide it (`recipes/wayland/arch`: `wayland`; `recipes/mupdf/arch`: `libmupdf`; `recipes/wlroots/arch`: `wlroots0.20`). 1.1 dropped per-distro maps because keeping one for every distro right would never end; one map for the distro pkg mostly runs on is small (a line per dependency) and checked automatically (below).
- **pacman installs them, pkg doesn't.** `pkg install page` on Arch resolves page's dependencies; those with an `arch` file are installed with `pacman -S --needed --asdeps` (through sudo, listed first, asked once), so pacman owns them, upgrades them and removes them as it does any package. pkg never writes into `/usr` on Arch.
- **The projects build against the system.** On Arch the projects install into `/usr/local` (system-wide programs: livia, the session files, login) or `~/.local` (the rest, as now), linking the system's libraries; no rpath, no `/opt/desktop`. pkg still builds them through their recipes, packs them, keeps a manifest, and removes and rolls them back as before.
- **When Arch's doesn't fit, build it.** A recipe can say its Arch package is too old or too new for the projects (`arch` with a version range: `wlroots0.20 >=0.20 <0.21`). If the mirror's version is outside the range, or the recipe has no `arch` file and Arch has no package for it, pkg builds it from source into `/usr/local` like a project. Rare by design, and said loudly when it happens.
- **Arch's upgrades don't break the projects.** This is the problem that started the distro idea (page failing to start every time `libmupdf`'s version changed). pkg installs a pacman hook (`/etc/pacman.d/hooks/pkg.hook`, on any upgrade of a package one of its projects' manifests needs a library from): after the upgrade it rebuilds the projects whose `NEEDED` libraries changed `SONAME` or vanished, and reports. The PLAN's known issue for page is closed by this, for every project at once.
- **Holding, when wanted.** `pkg hold NAME` adds a dependency's Arch package to pacman's `IgnorePkg`, so a `pacman -Syu` skips it until `pkg unhold`. It's the distro's "nothing changes unless I say so" in its smallest useful form: for the few libraries that matter, not the whole system. Partial upgrades are Arch's known risk, so `pkg hold` says so and lists what links the held package.
- **The arch-install script uses pkg.** Its package list ([arch-install-roadmap.md](arch-install-roadmap.md)) is no longer a file of its own for the desktop's part: it's what `pkg deps --arch all` prints from the recipes' `arch` files, plus the base system's own few (networkmanager, bluez, git, the firmware). Then `pkg install desktop` (a group recipe naming every project) builds and installs the desktop.

```text
pkg deps --arch NAME|all    print the Arch packages NAME needs (for the install script and checks)
pkg install NAME...         on Arch: pacman for the dependencies, then build and install NAME
pkg hold|unhold PACKAGE     keep an Arch package at its version
pkg check-arch              every recipe's arch file names a package the mirrors have, in range
```

**Checks:**

- [ ] On the laptop, `pkg install desktop` installs nothing through pacman that isn't already there, and builds every project, matching today's hand-built installs file for file.
- [ ] On a fresh Arch in QEMU (from the install script), `pkg install desktop` alone brings up livia, callia and the apps.
- [ ] `pkg check-arch` against the mirror's current database finds every mapped package; a missing one or one out of range fails it. Run before each push that touches `recipes/`.
- [ ] The libmupdf case: page built, then `libmupdf` upgraded to a new `SONAME` (a local test package), and the pacman hook rebuilds page in the same transaction's aftermath; page starts.
- [ ] A recipe with no Arch package (made up for the test) is built from source into `/usr/local` and removed cleanly.
- [ ] `pkg hold libmupdf` keeps it through `pacman -Syu`; `pkg unhold` lets it go.
- [ ] `pkg remove page` on Arch removes page's files and leaves the pacman-owned dependencies, which `pacman -Qdtq` then lists as orphans.

**What goes, with the distro:** `PKG_HOST=native`, `--root`, the base system's recipes (leaving with lfsdev, which is removed), clean-root builds against pkg's own base (on Arch, builds run as the user against the system; on other distros, as in 1.1), and `pkg` as a recipe of itself. **1.0 is redefined:** its week of use is on Arch, not the distro in QEMU; then the tag.

## Later, not scheduled

- **Stripping, with separate debug files.** `pkg build` strips binaries and libraries (`--strip-unneeded` for libraries, `--strip-all` for programs, as LFS's stripping page does) once the system works well, and keeps the debug symbols in a separate `<name>-debug` package for when they're wanted.
- **A binary cache**, if building on every machine gets tedious: packages built once (on the laptop, or the Mac in a VM) offered to the others, signed with `openssl`'s Ed25519. Built from the same recipes, so it only saves time; it never changes what's installed.
- **Signed tags required on sync**, if the repo is ever pulled from somewhere less trusted than its own host.
- **`lib32-*` split packages**, if the 32-bit halves turn out to matter for size.
- **Rewriting `pkg` in C**, if shell gets slow or hard to keep correct.
- **Reproducible builds**: the same recipe giving the same package, byte for byte.

Ideas from Nix (nixpkgs keeps 100,000+ packages in one repo, as this repo keeps its recipes), noted 2026-12-01, for when they're needed:

- **Two-letter recipe directories** (`recipes/zl/zlib/`, as nixpkgs' `pkgs/by-name/zl/zlib/`), only once there are thousands of recipes and one flat directory gets unwieldy.
- **Cache keys from a hash of the inputs.** If the binary cache above is ever built, each package is keyed by a hash of its recipe, its sources' checksums and its dependencies' own keys, as Nix's store paths are. A cached package is then used only when it's exactly what the recipe would build here.
- **Generations.** Before each upgrade `pkg` records the list of installed packages and versions (a few KB). `pkg generations` lists them and `pkg rollback --to N` brings the whole system back to one, reinstalling from the package cache: Nix's whole-system rollback without its store. That also means keeping every package a recorded generation still needs, so `pkg clean` keeps those (or only the last few generations).

## Open questions

- Whether `post-install` scripts should also run on removal (a `pre-remove`), or whether nothing in the base needs one.
- How the kernel package handles more than one installed kernel (keeping the previous one bootable after an upgrade).
