#!/bin/busybox sh
# PID 1: boot the single system on userdata. f11.shell stops before
# mounting, f11.rootshell (legacy f11.fedorashell) stops after mounting.
# From USB rescue, touch /tmp/continue-boot to resume a mounted system.

msg() { echo "<6>F11-INIT: $*" > /dev/kmsg; }
rescue() {
	msg "$*: staying in the initramfs (USB serial shell)"
	exec /init shell
}

# Block device of a GPT partition by its name, e.g. "userdata"
part_by_name() {
	for u in /sys/class/block/*/uevent; do
		grep -qx "PARTNAME=$1" "$u" || continue
		u=${u%/uevent}
		echo "/dev/${u##*/}"
		return 0
	done
	return 1
}


if [ "$1" != continue ]; then
	# Allow up to ten seconds for eMMC.
	for i in $(seq 40); do
		root=$(part_by_name userdata) && break
		sleep 0.25
	done
	[ -n "$root" ] || rescue "no userdata partition"
	msg "userdata is $root"
	mkdir -p /newroot
	mount -t btrfs -o subvol=root "$root" /newroot ||
		mount -t ext4 -o ro "$root" /newroot ||
		rescue "cannot mount userdata as Btrfs subvol=root or ext4"
fi

init=/usr/lib/systemd/systemd
# Recheck the actual mount on resume. Never apply Fedora setup to Denial.
if grep -q ' /newroot btrfs ' /proc/mounts; then
	[ -f /newroot/etc/fedora-release ] || rescue "unrecognized Btrfs root"
	if [ "$1" != continue ]; then
		/prepare-fedora.sh /newroot > /newroot/root/f11-prepare.log 2>&1 ||
			msg "prepare-fedora.sh failed, see /root/f11-prepare.log"
	fi
elif grep -q ' /newroot ext4 ' /proc/mounts; then
	[ -f /newroot/usr/lib/phonewave-system/root ] || rescue "unrecognized ext4 root"
	# Denial remounts read-write and grows the filesystem via fstab.
else
	rescue "no supported root mounted at /newroot"
fi
[ -x "/newroot$init" ] || rescue "missing $init"
if [ "$1" != continue ]; then
	grep -qwE 'f11[.](root|fedora)shell' /proc/cmdline && rescue "requested by cmdline"
	[ -e /newroot/etc/f11-rescue ] && rescue "/etc/f11-rescue exists"
fi

msg "switching to $init on userdata"
umount /tmp 2>/dev/null
for m in dev proc sys; do
	mount --move "/$m" "/newroot/$m"
done
exec /bin/busybox switch_root /newroot "$init"
