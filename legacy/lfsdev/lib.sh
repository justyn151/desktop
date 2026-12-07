# lfsdev/lib.sh: shared by the lfsdev scripts. Sourced, not run.
#
# Layout (LFSDEV_ROOT, default ~/lfsdev):
#   lfs/            the new system's root ($LFS); lfs/tools holds the cross toolchain
#   lfs/sources/    downloaded sources, checked against md5sums
#   build/          scratch directories, one per step, removed after success
#   logs/           one log per step
#   state/          a marker per finished step, so a rerun resumes

LFSDEV_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
LFSDEV_ROOT=${LFSDEV_ROOT:-$HOME/lfsdev}
LFS=$LFSDEV_ROOT/lfs
SRC=${SRC:-$LFS/sources}
BUILD=$LFSDEV_ROOT/build
LOGS=$LFSDEV_ROOT/logs
STATE=$LFSDEV_ROOT/state

LFS_TGT=x86_64-lfs-linux-gnu
LFS_TGT32=i686-lfs-linux-gnu

say() { printf '\033[1m==> %s\033[0m\n' "$*"; }
die() { printf '\033[1;31merror:\033[0m %s\n' "$*" >&2; exit 1; }

# The pinned source file for a package name: "gcc" -> gcc-16.2.0.tar.xz
src() {
	local f
	f=$(sed 's#.*/##' "$LFSDEV_DIR/wget-list" | grep -m1 -E "^$1-[0-9][^/]*\.tar\.(xz|gz|bz2)$")
	[ -n "$f" ] || die "no source for '$1' in wget-list"
	printf '%s\n' "$f"
}

# The version part of a package's source: "gcc" -> 16.2.0
ver() {
	local f
	f=$(src "$1")
	f=${f#"$1"-}
	printf '%s\n' "${f%.tar.*}"
}

# A pinned non-tarball file (a patch) by a regex: "glibc-.*-upstream_fixes-1\.patch"
pinned() {
	local f
	f=$(sed 's#.*/##' "$LFSDEV_DIR/wget-list" | grep -m1 -E "^$1$")
	[ -n "$f" ] || die "no file matching '$1' in wget-list"
	printf '%s\n' "$f"
}

# Download files (by name) into $SRC unless present and correct.
fetch() {
	local name url sum
	mkdir -p "$SRC"
	for name in "$@"; do
		url=$(grep -m1 -E "/$name$" "$LFSDEV_DIR/wget-list")
		sum=$(awk -v n="$name" '$2 == n { print $1 }' "$LFSDEV_DIR/md5sums")
		[ -n "$url" ] || die "$name is not in wget-list"
		[ -n "$sum" ] || die "$name has no checksum in md5sums"
		if [ -f "$SRC/$name" ] && [ "$(md5sum < "$SRC/$name" | cut -d' ' -f1)" = "$sum" ]; then
			continue
		fi
		say "fetch $name"
		curl -fL --retry 3 -o "$SRC/$name.part" "$url" || die "download failed: $url"
		[ "$(md5sum < "$SRC/$name.part" | cut -d' ' -f1)" = "$sum" ] ||
			die "checksum mismatch for $name"
		mv "$SRC/$name.part" "$SRC/$name"
	done
}

# Unpack a package's source into the current directory and cd into it.
unpack() {
	unpack_file "$(src "$1")"
}

# The same for a source file named in full: unpack_file gcc-16.2.0.tar.xz
unpack_file() {
	local top
	# sed, not head: head would close the pipe early and fail it under pipefail
	top=$(tar -tf "$SRC/$1" | sed -n '1s#/.*##p')
	tar -xf "$SRC/$1"
	cd "$top"
}

# Run a step once: step NAME FUNCTION. Its output goes to logs/NAME.log;
# a finished step leaves state/NAME and is skipped on the next run.
step() {
	local name=$1 fn=$2 t0 t1
	if [ -e "$STATE/$name" ]; then
		say "$name: done before, skipped"
		return 0
	fi
	say "$name"
	rm -rf "${BUILD:?}/$name"
	mkdir -p "$BUILD/$name" "$LOGS" "$STATE"
	t0=$(date +%s)
	# Not inside "if": bash ignores set -e in a condition, even in a subshell.
	set +e
	(
		cd "$BUILD/$name"
		# No -u: the book's commands use variables that may be unset
		set -eo pipefail
		"$fn"
	) > "$LOGS/$name.log" 2>&1
	local rc=$?
	set -e
	if [ "$rc" -ne 0 ]; then
		tail -n 30 "$LOGS/$name.log" >&2
		die "$name failed; full log in $LOGS/$name.log"
	fi
	t1=$(date +%s)
	printf '%s\n' "$((t1 - t0))" > "$STATE/$name"
	printf '    %ss\n' "$((t1 - t0))"
	[ -n "${LFSDEV_KEEP:-}" ] || rm -rf "${BUILD:?}/$name"
}
