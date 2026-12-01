# pkg

The distro's package manager (project 24). It's source-based: recipes live in this repo's `recipes/`, and every package is built on the machine that installs it. The plan, 0.1 to 1.0, is [docs/pkg-roadmap.md](../docs/pkg-roadmap.md).

This is **0.2: building, installing and removing.**

```text
pkg build NAME...          build recipes into packages
pkg checksum NAME          print a recipe's sources file with the SHA-256s filled in
pkg install NAME|FILE...   install, building first (dependencies too) if needed
pkg remove NAME...         remove packages nothing else needs
pkg list                   installed packages and their versions
pkg info NAME              version, dependencies, size, libraries
pkg files NAME             the files a package owns
pkg owner PATH...          which package owns a file
pkg verify [NAME...]       files changed or missing since they were installed
pkg clean                  remove cached sources of installed packages, and
                           packages that are neither installed nor the previous version

--root DIR                 act on the system in DIR instead of /
--force                    let install overwrite files no package owns
```

## A recipe

```text
recipes/zlib/
  version       1.3.2 1          upstream version, then the recipe's own revision
  sources       one per line:
                  URL SHA256 [DEST]   downloaded, or found in PKG_SOURCE_PATH, then checked
                  repo DIR [DEST]     a directory of this repo (the desktop's own bar/, ...)
                  FILE [DEST]         a file beside the recipe
  depends       optional: one package per line; "make" after a name for build-only
  build         executable: run in the unpacked source, $1 the staging directory, $2 the version
  post-install  optional: runs on the system after the files are in place (from 0.2)
  etc           optional: files under /etc that are the user's to change (from 0.2)
```

Archives unpack into the build directory with their top directory stripped, so `build` starts inside the source. Other files (patches) are copied in beside it.

`build` must install into `$1` (`make DESTDIR="$1" install`), never into `/`. To write one: put the URLs in `sources`, then `pkg checksum NAME > sources.new && mv sources.new recipes/NAME/sources`.

## What `pkg build` does

1. Checks every source's SHA-256 before unpacking any of them.
2. Runs `build` with a fresh staging directory, quietly, into a log.
3. Removes `.la` files and `/usr/share/info/dir`. Refuses a package that installs nothing (its build wrote into `/` instead), anything outside `/usr`, `/etc`, `/var`, `/opt`, `/boot` and `/lib64`, `/usr/lib64`, or file names with a newline, tab or backslash.
4. Packs `<name>-<version>-<revision>.tar.zst`, with `.pkg/` at the top holding the recipe's `version` and `depends`, and:
   - `manifest`: every path, tab-separated: type (`f`, `l`, `d`), mode, SHA-256 or link target, path
   - `provides` and `needs`: shared libraries, `64 libz.so.1` and `32 libz.so.1`, from `readelf`

## What `pkg install` does

1. For a name: if the package cache has it at the recipe's version, that's used; otherwise it's built. What it depends on comes first, in order: everything in `depends` if it has to be built, only what it needs to run if not. A cycle stops it, naming the packages. A dependency that's installed at any version is left alone: nothing upgrades unless asked for by name.
2. Checks every path before writing anything. A file another package owns stops it, naming both. A file on the system that no package owns stops it too, unless `--force`.
3. Writes the package's manifest to `pending/` and moves each file into place with one rename, so no file is ever half-written.
4. On an upgrade, removes what the old version had and the new one doesn't.
5. Records the package, then removes `pending/`, then runs `post-install` (inside the root with `chroot` when `--root` is used).

If `pkg` is killed partway, the package isn't recorded, and the next install of it overwrites its own pending files and finishes cleanly. A lock left by a killed `pkg` is taken over.

**Configuration:** files listed in a recipe's `etc` are yours once installed. If you've changed one, an upgrade puts the new version beside it as `<file>.new`, and removing the package leaves yours.

**Removing** refuses while an installed package depends on what's being removed (build-only dependencies don't count). It deletes the package's files, except changed configuration and anything another package also has, then its directories if they're empty.

## On disk

```text
/var/lib/pkg/installed/NAME/   the package's .pkg/ as installed, plus "previous": the version it replaced
/var/lib/pkg/pending/NAME      the manifest of an install in progress
/var/lib/pkg/lock/             while a pkg run changes the system
/var/cache/pkg/                sources/, build/, logs/, packages/
```

## Environment

| Variable | Default | What |
|---|---|---|
| `PKG_REPO` | the repo `pkg` is in, else `/var/db/pkg/repo` | where `recipes/` is |
| `PKG_CACHE` | `/var/cache/pkg` | `sources/`, `build/`, `logs/`, `packages/` |
| `PKG_SOURCE_PATH` | `/sources` | directories to look in before downloading, `:`-separated |
| `MAKEFLAGS` | `-j$(nproc)` | |

Building on Arch, with the sources `lfsdev` already downloaded:

```sh
PKG_CACHE=~/lfsdev/pkg PKG_SOURCE_PATH=~/lfsdev/lfs/sources pkg/pkg build zlib
```

A build on the host can link against libraries the distro doesn't have (`file` picks up Arch's libseccomp). That ends with clean-root builds in 0.4.
