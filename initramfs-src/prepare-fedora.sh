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
cat <<'EOF' > "$R/etc/systemd/system-preset/00-f11.preset"
enable serial-getty@.service ttyGS0
enable sshd.service
enable f11-consys.service
enable mtk-ccci-fsd.service
enable f11-wifi-wpa2.path
EOF
mkdir -p "$R/etc/systemd/system/getty.target.wants" "$R/etc/systemd/system/multi-user.target.wants"
ln -sf /usr/lib/systemd/system/serial-getty@.service \
	"$R/etc/systemd/system/getty.target.wants/serial-getty@ttyGS0.service"
ln -sf /usr/lib/systemd/system/sshd.service \
	"$R/etc/systemd/system/multi-user.target.wants/sshd.service"
ln -sf /etc/systemd/system/f11-wifi-wpa2.path \
	"$R/etc/systemd/system/multi-user.target.wants/f11-wifi-wpa2.path"

# plasma-nm writes key-mgmt=sae for mixed WPA2/WPA3 APs even though wlan_drv_gen3
# does not support SAE. Auto-convert new SAE profiles to WPA2-PSK (pmf=1).
mkdir -p "$R/usr/local/libexec" "$R/etc/systemd/system"
cat <<'EOF' > "$R/usr/local/libexec/f11-wifi-wpa2-fix"
#!/bin/sh
for f in /etc/NetworkManager/system-connections/*.nmconnection; do
    [ -f "$f" ] || continue
    grep -q "^key-mgmt=sae$" "$f" || continue
    uuid=$(awk -F= "/^uuid=/{print \$2; exit}" "$f")
    [ -n "$uuid" ] || continue
    logger -t f11-wifi-wpa2 "Converting SAE profile $uuid to wpa-psk for wlan_drv_gen3"
    nmcli connection modify uuid "$uuid" wifi-sec.key-mgmt wpa-psk wifi-sec.pmf 1 || continue
    state=$(nmcli -g GENERAL.STATE connection show uuid "$uuid" 2>/dev/null || true)
    case "$state" in
        activating*) nmcli connection up uuid "$uuid" || true ;;
    esac
done
EOF
chmod 755 "$R/usr/local/libexec/f11-wifi-wpa2-fix"

cat <<'EOF' > "$R/etc/systemd/system/f11-wifi-wpa2.path"
[Unit]
Description=Watch NetworkManager connections for unsupported WPA3-SAE on MT6631

[Path]
PathChanged=/etc/NetworkManager/system-connections

[Install]
WantedBy=multi-user.target
EOF

cat <<'EOF' > "$R/etc/systemd/system/f11-wifi-wpa2.service"
[Unit]
Description=Fallback WPA3-SAE Wi-Fi profiles to WPA2-PSK on MT6631
After=NetworkManager.service

[Service]
Type=oneshot
ExecStart=/usr/local/libexec/f11-wifi-wpa2-fix
EOF

# Fedora's 85-nm-unmanaged.rules marks DEVTYPE=gadget interfaces unmanaged.
# Force usb0 managed and configure static 172.16.42.1/24 for USB SSH.
mkdir -p "$R/etc/udev/rules.d" "$R/etc/NetworkManager/conf.d" "$R/etc/NetworkManager/system-connections"
echo 'SUBSYSTEM=="net", KERNEL=="usb0", ENV{NM_UNMANAGED}="0"' \
	> "$R/etc/udev/rules.d/86-f11-usb-managed.rules"
printf '[device-f11-usb]\nmatch-device=interface-name:usb0\nmanaged=1\n' \
	> "$R/etc/NetworkManager/conf.d/10-f11-usb-managed.conf"
cat <<'EOF' > "$R/etc/NetworkManager/system-connections/f11-usb.nmconnection"
[connection]
id=f11-usb
uuid=9f5d7a10-2e3b-4c5d-8e6f-112233445566
type=ethernet
interface-name=usb0
autoconnect=true

[ethernet]

[ipv4]
address1=172.16.42.1/24
method=manual

[ipv6]
method=link-local
EOF
chmod 600 "$R/etc/NetworkManager/system-connections/f11-usb.nmconnection"

# ALSA truncates CardDriver in /proc/asound/cards to 15 chars ("mt6771_mt6358_t"),
# so ucm.conf looks under conf.d/mt6771_mt6358_t/ instead of mt6771_mt6358_tfa9890/.
mkdir -p "$R/usr/share/alsa/ucm2/conf.d"
ln -sfn mt6771_mt6358_tfa9890 "$R/usr/share/alsa/ucm2/conf.d/mt6771_mt6358_t"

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
