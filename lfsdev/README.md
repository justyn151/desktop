# lfsdev

The bootstrap for our own distro ([docs/distro-roadmap.md](../docs/distro-roadmap.md)). It covers 0.1 so far: the cross toolchain and the temporary tools, with 32-bit support built in from the start for Steam later.

It follows the **Multilib Linux From Scratch 13.1 book, SysVinit edition** (<https://www.linuxfromscratch.org/mlfs/view/13.1-sysv/>), chapters 4 to 6. LFS itself is systemd-only since 13.0; MLFS's SysV edition has the same package versions as LFS 13.1 with the m32 steps added. The init comes later anyway (runit, in 0.2).

## Use

```sh
lfsdev/toolchain           # build; a rerun resumes after the last finished step
lfsdev/check               # the 0.1 checks
lfsdev/toolchain --fresh   # start again from nothing (downloaded sources are kept)
```

No root needed: everything happens as the normal user, inside `~/lfsdev` (set `LFSDEV_ROOT` to use another place). Nothing else on the system is touched. `LFSDEV_KEEP=1` keeps each step's build directory instead of removing it after success.

It takes about 15 SBU (the book's unit: the time binutils takes to build), about 29 minutes on this laptop, most of it the two GCC builds (8 and 10 minutes with multilib) and glibc (5), plus downloading about 250 MB the first time.

## Files

| File | What |
|---|---|
| `toolchain` | The build: chapter 4's layout, chapter 5's cross toolchain, chapter 6's temporary tools, one function per book page |
| `check` | Compiles C and C++ hello worlds, 64-bit and 32-bit, checks their loader and runs them through `$LFS`'s own; runs each temporary tool; compares `$LFS`'s file list with the first run's |
| `lib.sh` | Shared: paths, looking up pinned versions, downloading with checksums, the step runner |
| `wget-list`, `md5sums` | The book's source list and checksums, pinned. A version changes only when these are edited |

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
