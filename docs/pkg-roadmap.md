# pkg roadmap

Implementation plan for `pkg`, the distro's package manager (project 24 in [PLAN.md](../PLAN.md#the-30-projects), and versions 0.3 and 0.4 of [docs/distro-roadmap.md](distro-roadmap.md)), from 0.1 to 1.0. Noted 2026-12-01, after distro 0.2.

`pkg` builds packages from recipes, installs and removes them, keeps track of every file, and upgrades only when told to. That last part is the reason the distro exists: nothing changes on the system unless the user decides it should, and when a library changes, everything that links to it changes with it in the same upgrade, so nothing is left asking for a library that's gone (as page did when libmupdf moved from 28.6 to 28.7 on Arch).

## Starting point (2026-12-01)

The distro boots (distro 0.2), but nothing on it is a package. `lfsdev/system` built it by running the book's commands straight into `/`: there's no record of which file came from where, nothing can be removed, and nothing can be upgraded except by building over it.

What the base system has that `pkg` can use: bash and POSIX tools, tar, zstd and xz, `sha256sum`, `readelf` (binutils), `openssl`, `unshare` and `chroot` (util-linux, coreutils). What it doesn't have yet: a way to download (no curl or wget, which aren't in LFS's base; they come with networking in distro 0.5), and user namespaces (the kernel config has `CONFIG_USER_NS` off). Sources come in from the host until then, as they do now.

The commands for every package exist already, in `lfsdev/chroot/book.sh` (generated from the book) and `lfsdev/chroot/ours.sh`. About two thirds install with `make install` straight into `/`; the rest already use `DESTDIR` for their 32-bit half.

### Decisions

- **POSIX shell, one script.** `pkg/pkg` in this repo, like the other projects. It has to run on a bare base system, where shell and the core tools are all there is. KISS Linux's package manager did the same job in about 1,000 lines of shell; `pkg` aims at that size. A C rewrite is an open question for after 1.0.
- **Recipes are the source of truth.** `lfsdev/recipes/<name>/`, one directory per package, in this repo. They're generated once from `book.sh` and `ours.sh` as a starting point (0.3), then kept by hand: from then on the book is a reference, not the input.
- **The recipe format** (as in the distro roadmap):

  ```text
  lfsdev/recipes/zlib/
    version     1.3.2 1                 upstream version, then the recipe's own revision
    sources     https://zlib.net/fossils/zlib-1.3.2.tar.gz
                                        one per line; a file name alone means one in the recipe
    checksums   sha256 of each source, in the same order
    depends     one package per line; "make" after a name for build-only
    build       shell script: $1 is the staging directory to install into
    post-install  optional: runs on the target system after the files are in place
    etc         optional: files under /etc that are the user's to change (see below)
  ```

- **Everything installs into a staging directory.** `build` is called with the staging directory as `$1` and must install there, never into `/` (`make DESTDIR="$1" install`). Commands that change the running system rather than install files (`pwconv`, `useradd -D`, `ldconfig`, `install-info`, `localedef`'s locale archive) move to `post-install`, which runs on the target after its files are in place.
- **SHA-256, not MD5.** The book's `md5sums` stays as it is for `lfsdev`'s bootstrap; recipes carry SHA-256.
- **A package** is `<name>-<version>-<revision>.tar.zst`: the staged files plus `.pkg/` at the top holding the recipe's `version` and `depends`, a manifest (each file's path, type, mode and SHA-256), the shared libraries it provides (`SONAME`) and the ones it needs (`NEEDED`), from `readelf -d` over every ELF file, and its `post-install` if any.
- **The database** is plain files: `/var/lib/pkg/installed/<name>/` holds the package's `.pkg/` as installed. `pkg owner` and the conflict check read the manifests; nothing else is needed.
- **File conflicts stop an install before anything is written.** A file owned by another package, or present on the system without an owner, stops it, naming both. `--force` only for the second case, while moving the 0.2 system over (0.3).
- **The user's configuration is kept.** Files listed in a recipe's `etc`: if the installed copy differs from what the package last installed (its SHA-256 in the old manifest), an upgrade writes the new one beside it as `<file>.new` and says so. Removing a package leaves modified ones in place.
- **One package per recipe, 32-bit half included.** The book builds most base libraries for both sizes in one go, and they stay one package. Splitting `lib32-*` packages out (as Arch does) can come later if the size matters.
- **Root installs, an ordinary user builds.** From 0.4 builds run as a build user in a clean root made with `unshare` (user and mount namespaces, so no root and no `bwrap` needed), with only the recipe's dependencies in it. Until then (0.1 to 0.3) they run as root on the system itself, with `DESTDIR`, the same as `lfsdev` does now.
- **Stripping comes later.** Debug symbols stay in for now (the 0.2 image is 3.6 GB, GCC's `cc1` alone 396 MB unstripped). Decided 2026-12-01: until the system is working well, nothing is stripped; then `pkg build` does it (see Later).

### Version map

| pkg | What | distro |
|---|---|---|
| 0.1 | Recipes, building, packages | 0.3 |
| 0.2 | Installing, removing, the database | 0.3 |
| 0.3 | The whole base system as recipes, reinstalled through `pkg` | 0.3 |
| 0.4 | Clean-root builds as an ordinary user | 0.3 |
| 0.5 | Repository, signatures, upgrades, rollback, soname rebuilds | 0.4 |
| 1.0 | Checks, README, the desktop's apps as recipes | 0.4 |

---

## 0.1: Recipes and building

```text
pkg build NAME...     build recipes into packages in $PKG_REPO (default /var/cache/pkg/repo)
pkg checksum NAME     fill in a recipe's checksums from its sources (for writing recipes)
```

- Read a recipe, find each source (in the recipe directory, then `$PKG_SOURCES`, default `/sources`), check its SHA-256, unpack it into a fresh build directory.
- Run `build` with a fresh staging directory as `$1`, `set -e`, its output to a log beside the package.
- After `build`: refuse a staging directory with files outside `/usr`, `/etc`, `/var`, `/opt` and `/boot`, or with `/usr/lib64`, `/bin`, `/lib` or `/sbin` as real directories (the system's merged-`/usr` links would be overwritten). Remove `.la` files and `/usr/share/info/dir`.
- Write the manifest, the provided and needed libraries, and pack it.
- First recipes, by hand: zlib, xz, bzip2, zstd, lz4, file. Small, with 32-bit halves, and one (bzip2) with a hand-written install.

### Checks

- [ ] `pkg build zlib` makes a package whose manifest lists exactly what the book's install puts on the system, 64-bit and 32-bit
- [ ] A wrong checksum fails before anything is unpacked
- [ ] A recipe that installs into `/` instead of `$1` is caught (its staging directory is empty or missing files: the build fails, naming it)
- [ ] `libz.so.1` shows in zlib's provided libraries; `file`'s package needs it

## 0.2: Installing and removing

```text
pkg install FILE|NAME...   install packages (a file, or a name found in $PKG_REPO)
pkg remove NAME...         remove packages
pkg list                   installed packages and their versions
pkg info NAME              version, dependencies, size, provided and needed libraries
pkg files NAME             the files a package owns
pkg owner PATH             which package owns a file
pkg verify [NAME]          files changed or missing since they were installed
```

- Install: check every file for conflicts first, then unpack into a temporary directory beside the target, move files into place one by one (`mv` within one file system, so each file is replaced whole, never half-written), record the database entry last, run `post-install`.
- `--root DIR` for installing into another root, as the bootstrap in 0.3 needs.
- Dependencies: installing a package installs what it depends on first, from `$PKG_REPO`, in dependency order; a cycle is an error naming it.
- Remove: refuse if an installed package depends on it, naming them. Remove its files (keeping changed configuration), then empty directories it created.
- A lock (`/var/lib/pkg/lock`), so two `pkg` runs can't change the system at once.

### Checks

- [ ] Installing a package that would overwrite another's file stops before changing anything, naming both packages
- [ ] `pkg remove zlib` refuses and lists what needs it
- [ ] An edited `/etc` file survives an upgrade (the new one appears as `.new`) and a removal
- [ ] `pkg verify` reports a file changed by hand
- [ ] Killing `pkg install` halfway leaves no package half-recorded: the next run sees it as not installed and installs it again cleanly

## 0.3: The base system as recipes

- `lfsdev/book2sh` gains a mode that writes recipes instead of functions: one directory per book page, `make install` turned into `make DESTDIR="$1" install`, absolute paths in the install commands moved under `$1`, the 32-bit `cp -Rv DESTDIR/usr/lib32/* /usr/lib32` turned into a copy into `$1`, and the system-changing commands moved to `post-install`. Then every recipe is read and fixed by hand, and the generator retires.
- `ours.sh` becomes recipes too: runit, the configuration (`base-files`: `/etc/fstab`, `/etc/profile`, `/etc/hosts`, `/etc/runit/`, `/etc/sv/`), the kernel (`linux`).
- The bootstrap: the chapter 7 system (from `lfsdev/system restore`) builds every chapter 8 recipe in book order, installing each as it goes (later packages build against earlier ones, as in the book). Then a fresh root gets them all with `pkg install --root`.
- `lfsdev/system` switches to this route, and its disk image is made from the fresh root.

### Checks

- [ ] The image built from packages boots, logs in, compiles 64-bit and 32-bit C and C++, reboots and powers off: distro 0.2's checks, passed again
- [ ] `pkg owner` names a package for every file under `/usr`, `/etc` and `/boot`, apart from what's generated on the system (the locale archive, `ld.so.cache`, the shadow files)
- [ ] `pkg remove` and `pkg install` of a leaf package (`vim`) leaves the system as it was

## 0.4: Clean-root builds

- The kernel config gains `CONFIG_USER_NS` (and `CONFIG_OVERLAY_FS`, for building on top of a read-only base without copying it).
- `pkg build` as an ordinary user: `unshare --user --map-root-user --mount`, a new root with the recipe's dependencies (and the base build tools) installed into it, the source and staging directories bound in, then `chroot` and `build`. The build sees nothing else of the system.
- A recipe that forgets a dependency now fails at build time, instead of quietly using whatever the system has.
- A `pkgbuild` user owns the build directories and the repository.

### Checks

- [ ] Every base recipe builds in a clean root as `pkgbuild`
- [ ] Removing `zlib` from a recipe's `depends` that needs it makes its build fail
- [ ] A build can't write anywhere on the system but its own directories

## 0.5: Repository and upgrades

```text
pkg upgrade             show what would change, then upgrade after confirmation
pkg upgrade NAME...     upgrade these (and what must be rebuilt with them)
pkg rollback NAME       return a package to its previous version
pkg outdated            recipes whose upstream has a newer version (for information only)
pkg keygen | sign       the repository's signing key and signatures
```

- The repository: the packages and an index (name, version, revision, SHA-256, dependencies, provided and needed libraries), served from a directory, later over HTTP once curl is in (distro 0.5).
- Signatures: Ed25519 with `openssl` (already in the base, so no new dependency): the index is signed, and it holds every package's SHA-256. A download that fails either check is refused.
- Pinned: the repository only changes when a recipe's version or revision changes and it's rebuilt. `pkg upgrade` compares the installed versions with the index, and nothing moves on its own.
- Soname tracking: when an upgraded package stops providing a library that installed packages need, the upgrade includes their rebuilt versions from the repository, or refuses, naming what's missing. A half-upgraded system with a library gone isn't possible.
- Rollback: the previous version of each upgraded package stays in `/var/cache/pkg/old/`, so `pkg rollback` needs no download.
- `pkg outdated` asks Repology for the newest versions; it never changes anything.

### Checks

- [ ] Bumping zlib's version shows exactly zlib in `pkg upgrade`, and nothing else moves
- [ ] A soname bump (a test library at version 1, then 2) upgrades its dependents in the same run; after it, `ldd` finds every library of every program
- [ ] `pkg rollback` returns the old version and the system still boots
- [ ] A package or index changed by one byte fails its check

## 1.0

- The desktop's own apps as recipes, built from this repo: dwl, bar, run, wall, net, deal, lead, files, view, page, mark, vol, blue, notify, clip, shot, desk. That's `pkg`'s other job in the PLAN (a build and install tool for the desktop repo).
- A week of using it on the distro in QEMU: installing, removing, upgrading, rolling back.
- Fuzzing what comes from elsewhere: recipe files, manifests, the index (malformed lines, paths with `..`, absurd sizes). Paths in packages are checked never to leave the root.
- README: writing a recipe, every command, the files on disk. A man page. Tag `pkg-1.0.0`.

## Later, not scheduled

- **Stripping, with separate debug files.** `pkg build` strips binaries and libraries (`--strip-unneeded` for libraries, `--strip-all` for programs, as LFS's stripping page does) once the system works well, and keeps the debug symbols in a separate `<name>-debug` package for when they're wanted.
- **`lib32-*` split packages**, if the 32-bit halves turn out to matter for size.
- **Rewriting `pkg` in C**, if shell gets slow or hard to keep correct.
- **Building the repository on a schedule**, in a container, so packages are ready before they're wanted.
- **Reproducible builds**: the same recipe giving the same package, byte for byte.

## Open questions

- Whether `post-install` scripts should also run on removal (a `pre-remove`), or whether nothing in the base needs one.
- How the kernel package handles more than one installed kernel (keeping the previous one bootable after an upgrade).
- The repository's layout on the host: one directory per version of the distro, or one rolling directory.
