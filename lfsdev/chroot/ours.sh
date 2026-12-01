# lfsdev/chroot/ours.sh: the steps that aren't the book's. They take the
# place of MLFS chapters 9 and 10 (SysV boot scripts, udev, the bootloader):
# runit as init, the system's configuration files, and a kernel for QEMU.
# Sourced by lfsdev/chroot/run.

# --- runit ----------------------------------------------------------------

o_runit() {
	unpack runit          # unpacks admin/runit-<version>
	cd "runit-$(ver runit)"
	package/compile
	install -vm755 command/{chpst,runsv,runsvchdir,runsvdir,sv,svlogd,utmpset} /usr/bin
	install -vm755 command/{runit,runit-init} /usr/sbin
	ln -sfnv runit-init /usr/sbin/init
	install -vDm644 man/*.8 -t /usr/share/man/man8
	install -vDm644 doc/*.html -t "/usr/share/doc/runit-$(ver runit)"
}

# --- configuration (in place of MLFS chapter 9 and 10.2) -------------------

o_config() {
	# runit's three stages and Ctrl+Alt+Del
	mkdir -pv /etc/runit /etc/sv /var/service
	install -vm755 /lfsdev/chroot/etc/runit/{1,2,3,ctrlaltdel} /etc/runit/
	# runit-init flips these to halt or reboot; / may be read-only, so they live in /run
	ln -sfnv /run/runit/stopit /etc/runit/stopit
	ln -sfnv /run/runit/reboot /etc/runit/reboot

	# Logins: two consoles, and the serial port QEMU's -nographic uses.
	# setsid: runsv holds the session, and agetty can only make the tty its
	# controlling terminal as a session leader. Without one, login can't
	# open /dev/tty to ask for the password and fails every login.
	local tty
	for tty in tty1 tty2 ttyS0; do
		mkdir -pv "/etc/sv/agetty-$tty"
		case $tty in
		ttyS*) printf '#!/bin/sh\nexec setsid agetty -L 115200 %s vt100\n' "$tty" ;;
		tty1)  printf '#!/bin/sh\nexec setsid agetty --noclear %s 38400 linux\n' "$tty" ;;
		*)     printf '#!/bin/sh\nexec setsid agetty %s 38400 linux\n' "$tty" ;;
		esac > "/etc/sv/agetty-$tty/run"
		printf '#!/bin/sh\nexec utmpset -w %s\n' "$tty" > "/etc/sv/agetty-$tty/finish"
		# On stop, hang up the whole session first: a shell logged in there
		# ignores runsv's TERM but exits on HUP. Exit 1 so runsv sends TERM too.
		mkdir -pv "/etc/sv/agetty-$tty/control"
		printf '#!/bin/sh\npkill -HUP -s "$(cat supervise/pid)" 2>/dev/null\nexit 1\n' \
			> "/etc/sv/agetty-$tty/control/t"
		chmod 755 "/etc/sv/agetty-$tty"/{run,finish,control/t}
		ln -sfnv "/etc/sv/agetty-$tty" /var/service/
	done

	# halt, poweroff, reboot through runit
	printf '#!/bin/sh\nexec runit-init 0\n' > /usr/sbin/poweroff
	printf '#!/bin/sh\nexec runit-init 6\n' > /usr/sbin/reboot
	chmod 755 /usr/sbin/{poweroff,reboot}
	ln -sfnv poweroff /usr/sbin/halt

	echo distro > /etc/hostname
	cat > /etc/hosts << "EOF"
127.0.0.1 localhost
127.0.1.1 distro
::1       localhost ip6-localhost ip6-loopback
EOF

	# 0.2 boots in QEMU: the whole virtio disk is the root file system
	cat > /etc/fstab << "EOF"
# file system  mount-point  type  options   dump  fsck order
/dev/vda       /            ext4  defaults  1     1
EOF

	cat > /etc/profile << "EOF"
for i in $(locale); do
  unset ${i%=*}
done

if [[ "$TERM" = linux ]]; then
  export LANG=C.UTF-8
else
  export LANG=en_US.UTF-8
fi
EOF

	cat > /etc/inputrc << "EOF"
set horizontal-scroll-mode Off
set meta-flag On
set input-meta On
set convert-meta Off
set output-meta On
set bell-style none
"\eOd": backward-word
"\eOc": forward-word
"\e[1~": beginning-of-line
"\e[4~": end-of-line
"\e[5~": beginning-of-history
"\e[6~": end-of-history
"\e[3~": delete-char
"\e[2~": quoted-insert
"\eOH": beginning-of-line
"\eOF": end-of-line
"\e[H": beginning-of-line
"\e[F": end-of-line
EOF

	cat > /etc/shells << "EOF"
/bin/sh
/bin/bash
EOF
}

# The root password, from LFSDEV_ROOTPW (asked by lfsdev/system). It can't be
# empty: shadow's login refuses root without one (PREVENT_NO_AUTH superuser).
o_password() {
	[ -n "${LFSDEV_ROOTPW:-}" ] || die "no root password given"
	echo "root:$LFSDEV_ROOTPW" | chpasswd
}

# --- the kernel (in place of MLFS 10.3), for QEMU in 0.2 -------------------

o_kernel() {
	local v
	v=$(ver linux)
	unpack linux
	make mrproper
	make defconfig
	make kvm_guest.config
	# Everything 0.2 needs built in, so no initramfs and no udev are needed
	scripts/config --enable DEVTMPFS --enable DEVTMPFS_MOUNT \
	               --enable EXT4_FS --enable VIRTIO_BLK --enable VIRTIO_NET \
	               --enable VIRTIO_PCI --enable VIRTIO_CONSOLE \
	               --enable SERIAL_8250 --enable SERIAL_8250_CONSOLE \
	               --enable CGROUPS --enable PSI
	make olddefconfig
	make
	make modules_install
	cp -v arch/x86/boot/bzImage "/boot/vmlinuz-$v"
	cp -v System.map "/boot/System.map-$v"
	cp -v .config "/boot/config-$v"
	ln -sfnv "vmlinuz-$v" /boot/vmlinuz
}

OURS=(
	09-runit    o_runit
	09-config   o_config
	09-password o_password
	10-kernel   o_kernel
)
