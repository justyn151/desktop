# pkg

The distro's package manager (project 24). It's source-based: recipes live in this repo's `recipes/`, and every package is built on the machine that installs it. The plan, 0.1 to 1.0, is [docs/pkg-roadmap.md](../docs/pkg-roadmap.md).

This is **0.1: building.** Nothing is installed yet; that's 0.2.

```text
pkg build NAME...     build recipes into packages
pkg checksum NAME     print a recipe's sources file with the SHA-256s filled in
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
