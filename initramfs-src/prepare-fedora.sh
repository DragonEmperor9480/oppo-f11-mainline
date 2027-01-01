#!/bin/busybox sh
# One-time fixups that let the official Fedora KDE Mobile aarch64 root
# boot on the OPPO F11. Called by /boot-root.sh with the root mounted at $1.
# Everything here runs once; /etc/f11-prepared marks it done.
set -x
R=${1:?usage: prepare-fedora.sh <root>}
MARK=$R/etc/f11-prepared
[ -e "$MARK" ] && exit 0

# The phone has no /boot or /boot/efi partitions; their fstab entries
# would send systemd to emergency mode.
sed -i -E '/^[^#].*[[:space:]]\/boot(\/efi)?[[:space:]]/s/^/#f11# /' "$R/etc/fstab"

# Login on the USB serial gadget (PC: /dev/ttyACM0). Fedora's first boot
# runs "preset all", which drops links no preset asks for: add a preset.
mkdir -p "$R/etc/systemd/system-preset"
echo 'enable serial-getty@.service ttyGS0' > "$R/etc/systemd/system-preset/00-f11.preset"
mkdir -p "$R/etc/systemd/system/getty.target.wants"
ln -sf /usr/lib/systemd/system/serial-getty@.service \
	"$R/etc/systemd/system/getty.target.wants/serial-getty@ttyGS0.service"

echo f11 > "$R/etc/hostname"

# systemd-repart would try to grow "the root disk" by rewriting the
# eMMC's GPT; never let it. No audit or zram in this kernel.
for u in systemd-repart.service auditd.service audit-rules.service; do
	ln -sf /dev/null "$R/etc/systemd/system/$u"
done
: > "$R/etc/systemd/zram-generator.conf"

# The first-boot wizards need a touchscreen, which does not work yet:
# create the user here and mask them.
for u in plasma-setup.service initial-setup.service initial-setup-graphical.service; do
	ln -sf /dev/null "$R/etc/systemd/system/$u"
done

# The kernel has no SELinux; keep the config consistent with that.
sed -i 's/^SELINUX=enforcing/SELINUX=permissive/' "$R/etc/selinux/config"

# The display (mediatek-drm, card1) has no render node; name the GPU's
# render node first so KWin advertises it and Wayland clients render on
# panfrost instead of llvmpipe.
mkdir -p "$R/etc/environment.d"
echo 'KWIN_DRM_DEVICES=/dev/dri/renderD128:/dev/dri/card1' > "$R/etc/environment.d/90-f11-kwin.conf"

# /home and /var are separate btrfs subvolumes: mount them so useradd
# writes into the real ones.
dev=$(awk -v r="$R" '$2 == r {print $1; exit}' /proc/mounts)
mount -t btrfs -o subvol=home "$dev" "$R/home"
mount -t btrfs -o subvol=var "$dev" "$R/var"
for m in dev proc sys; do mount --bind "/$m" "$R/$m"; done
chroot "$R" /usr/sbin/useradd -m -G wheel -c "OPPO F11" f11
echo 'f11:f11' | chroot "$R" /usr/sbin/chpasswd
# userdata is much larger than the image's root partition.
chroot "$R" /usr/sbin/btrfs filesystem resize max /
for m in sys proc dev var home; do umount "$R/$m"; done

date > "$MARK"
