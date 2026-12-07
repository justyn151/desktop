# lfsdev/chroot/ours.sh: chapter 8 the pkg way (pkg 0.3). Every package of the
# base system is a recipe in the repo's recipes/; this builds and installs
# them with pkg, in the book's order, over the chapter 7 system, then
# installs them all into a fresh root, /final, which becomes the disk image.
# Sourced by lfsdev/chroot/run.

# The book's chapter 8 order, with what isn't from the book: base-files
# (chapter 7's layout and accounts, and the runit configuration) first,
# runit and the kernel last
BASE=(
	base-files linux-headers man-pages iana-etc glibc zlib bzip2 xz lz4 zstd file readline
	pcre2 m4 bc flex tcl expect dejagnu ninja pkgconf binutils gmp mpfr mpc
	isl attr acl libcap libxcrypt shadow gawk gcc ncurses sed psmisc gettext
	bison grep bash libtool gdbm gperf expat inetutils less perl autoconf
	automake openssl libelf libffi sqlite mpdecimal python flit-core
	packaging wheel setuptools meson kmod coreutils diffutils findutils groff
	gzip iproute2 kbd libpipeline make patch tar texinfo vim markupsafe
	jinja2 man-db procps-ng util-linux e2fsprogs runit linux
)

# PKG_CLEAN=0: the bootstrap builds on the system itself (pkg 0.4's clean
# roots need packages to make them from, which this is making)
export PKG_REPO=/repo PKG_CACHE=/var/cache/pkg PKG_SOURCE_PATH=/sources PKG_CLEAN=0
# The system being made is the distro, whatever its os-release says
export PKG_HOST=native

# pkg packs every package with zstd, which the chapter 7 system doesn't have:
# a plain zstd binary first, replaced when the zstd package is installed
o_zstd_boot() {
	if command -v zstd > /dev/null; then return 0; fi
	unpack zstd
	make -C programs zstd
	install -vm755 programs/zstd /usr/bin/zstd
}

# Each package is built against the ones before it, and installed over the
# chapter 7 system: its temporary tools are files no package owns, hence --force
o_pkg() { /repo/pkg/pkg --force install "$1"; }

# Every package again, into an empty root: nothing of chapter 7 comes along
o_final() {
	rm -rf /final
	mkdir /final
	/repo/pkg/pkg --root /final install "${BASE[@]}"
}

# The root password, from LFSDEV_ROOTPW (asked by lfsdev/system). It can't be
# empty: shadow's login refuses root without one (PREVENT_NO_AUTH superuser).
o_password() {
	[ -n "${LFSDEV_ROOTPW:-}" ] || die "no root password given"
	echo "root:$LFSDEV_ROOTPW" | chroot /final chpasswd
}

OURS=(08-zstd-boot o_zstd_boot)
for _n in "${BASE[@]}"; do
	eval "o_pkg_${_n//[-.+]/_}() { o_pkg $_n; }"
	OURS+=("08-$_n" "o_pkg_${_n//[-.+]/_}")
done
unset _n
OURS+=(09-final o_final 09-password o_password)
