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
enable trustonic-daemon.service
enable fpc1511-resident.service
enable f11-fp-enroll-auth.socket
EOF
mkdir -p "$R/etc/systemd/system/getty.target.wants" "$R/etc/systemd/system/multi-user.target.wants" "$R/etc/systemd/system/sockets.target.wants"
ln -sf /usr/lib/systemd/system/serial-getty@.service \
	"$R/etc/systemd/system/getty.target.wants/serial-getty@ttyGS0.service"
ln -sf /usr/lib/systemd/system/sshd.service \
	"$R/etc/systemd/system/multi-user.target.wants/sshd.service"
ln -sf /etc/systemd/system/f11-wifi-wpa2.path \
	"$R/etc/systemd/system/multi-user.target.wants/f11-wifi-wpa2.path"
ln -sf /etc/systemd/system/trustonic-daemon.service \
	"$R/etc/systemd/system/multi-user.target.wants/trustonic-daemon.service"
ln -sf /etc/systemd/system/fpc1511-resident.service \
	"$R/etc/systemd/system/multi-user.target.wants/fpc1511-resident.service"
ln -sf /etc/systemd/system/f11-fp-enroll-auth.socket \
	"$R/etc/systemd/system/sockets.target.wants/f11-fp-enroll-auth.socket"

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

# Fingerprint (FPC1511 + Trustonic Kinibi TEE + libfprint uff + fprintd):
# configure systemd units, fprintd sandbox drop-in, and Gatekeeper HAT broker.
mkdir -p "$R/etc/systemd/system/fprintd.service.d" "$R/var/lib/trustonic-gatekeeper"
chmod 700 "$R/var/lib/trustonic-gatekeeper"
[ -e "$R/var/lib/trustonic-gatekeeper/pin" ] || printf '1298' > "$R/var/lib/trustonic-gatekeeper/pin"
chmod 600 "$R/var/lib/trustonic-gatekeeper/pin"

cat <<'EOF' > "$R/etc/systemd/system/fprintd.service.d/10-f11-uff.conf"
[Unit]
After=trustonic-daemon.service fpc1511-resident.service
Wants=trustonic-daemon.service fpc1511-resident.service

[Service]
ProtectHome=tmpfs
BindReadOnlyPaths=/run/user
BindReadOnlyPaths=-/usr/lib/modules/%v:/run/phonewave-fingerprint/tail
ReadWritePaths=-/run/phonewave-fingerprint /var/lib/phonewave-fingerprint
StateDirectory=fprint phonewave-fingerprint
DeviceAllow=/dev/mobicore-user rw
DeviceAllow=/dev/tee_fp rw
RestrictRealtime=no
EOF

cat <<'EOF' > "$R/etc/systemd/system/trustonic-daemon.service"
[Unit]
Description=Trustonic Kinibi TEE daemon
Before=fpc1511-resident.service
ConditionPathExists=/dev/mobicore-user
ConditionPathExists=/var/lib/phonewave-fingerprint/calibration/Store_1.tf

[Service]
Type=simple
StateDirectory=trustonic
ExecStart=/bin/sh -c 'exec /usr/lib/phonewave-fingerprint/trustonic-daemon /usr/lib/modules/$(uname -r)/firmware/trustonic /var/lib/trustonic /var/lib/phonewave-fingerprint/calibration/Store_1.tf'
Restart=on-failure
RestartSec=2

[Install]
WantedBy=multi-user.target
EOF

cat <<'EOF' > "$R/etc/systemd/system/fpc1511-resident.service"
[Unit]
Description=FPC1511 fingerprint session
Requires=trustonic-daemon.service
After=trustonic-daemon.service systemd-tmpfiles-setup.service
Before=fprintd.service
ConditionPathExists=/dev/mobicore-user
ConditionPathExists=/dev/tee_fp

[Service]
Type=notify
RuntimeDirectory=phonewave-fingerprint
RuntimeDirectoryMode=0700
ExecStart=/bin/sh -c 'exec /usr/lib/phonewave-fingerprint/fpc1511-worker serve /usr/lib/modules/$(uname -r)/firmware/trustonic/04010000000000000000000000000005.tlbin'
WatchdogSec=30
Restart=on-failure
RestartSec=5
TimeoutStopSec=5

[Install]
WantedBy=multi-user.target
EOF

cat <<'EOF' > "$R/etc/systemd/system/f11-fp-enroll-auth.socket"
[Unit]
Description=Trustonic Gatekeeper enrollment broker for fingerprint worker

[Socket]
ListenStream=/run/fingerprint-enroll/enroll.sock
DirectoryMode=0700
SocketUser=root
SocketGroup=root
SocketMode=0600
Accept=yes
MaxConnections=4
RemoveOnStop=yes

[Install]
WantedBy=sockets.target
EOF

cat <<'EOF' > "$R/etc/systemd/system/f11-fp-enroll-auth@.service"
[Unit]
Description=One Trustonic Gatekeeper enrollment authorization
Requires=trustonic-daemon.service
After=trustonic-daemon.service

[Service]
Type=exec
User=root
ExecStart=/usr/local/libexec/f11-fp-enroll-auth
StandardInput=socket
StandardOutput=socket
StandardError=journal
TimeoutStartSec=15
RuntimeMaxSec=15
DevicePolicy=closed
DeviceAllow=/dev/mobicore-user rw
EOF

cat <<'EOF' > "$R/usr/local/libexec/f11-fp-enroll-auth"
#!/usr/bin/env python3
import os
import struct
import subprocess
import sys

ENROLL_PATH = "/var/lib/trustonic-gatekeeper/enrollment"
PIN_PATH = "/var/lib/trustonic-gatekeeper/pin"
GK_BIN = "/usr/lib/phonewave-fingerprint/trustonic-gatekeeper-worker"

def recv_exact(fd, n):
    buf = bytearray()
    while len(buf) < n:
        chunk = os.read(fd, n - len(buf))
        if not chunk:
            raise EOFError("short read")
        buf.extend(chunk)
    return bytes(buf)

def send_reply(fd, status, hat=b""):
    rep = b"NXER1\x00\x00\x00" + struct.pack("<iI", status, 0) + hat
    os.write(fd, rep)

def main():
    req = recv_exact(0, 24)
    if req[:8] != b"NXEA1\x00\x00\x00":
        send_reply(1, -71)
        return 1
    challenge, uid, pad = struct.unpack("<QII", req[8:24])
    pin = open(PIN_PATH, "rb").read()
    if not os.path.exists(ENROLL_PATH):
        hdr = struct.pack("<8sIIQQIIII", b"NXGK1\x00\x00\x00", 1, 0, 0, 0, 0, 0, len(pin), 0)
        p = subprocess.Popen([GK_BIN], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        out, err = p.communicate(hdr + pin, timeout=15)
        if p.returncode != 0:
            sys.stderr.write(err.decode(errors="replace"))
            send_reply(1, -13)
            return 1
    raw = open(ENROLL_PATH, "rb").read()
    magic, sid, hsz = struct.unpack("<8sQI", raw[:20])
    handle = raw[20:20 + hsz]
    hdr = struct.pack("<8sIIQQIIII", b"NXGK1\x00\x00\x00", 3, 0, challenge, sid, len(handle), len(pin), 0, 0)
    p = subprocess.Popen([GK_BIN], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    out, err = p.communicate(hdr + handle + pin, timeout=15)
    if len(out) < 40:
        sys.stderr.write(err.decode(errors="replace"))
        send_reply(1, -5)
        return 1
    _, ret, svc, retry, _, _, psz, _ = struct.unpack("<8siIIIQII", out[:40])
    if ret != 0 or psz != 69 or len(out) != 40 + 69:
        sys.stderr.write(err.decode(errors="replace"))
        send_reply(1, ret if ret < 0 else -13)
        return 1
    send_reply(1, 0, out[40:])
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
EOF
chmod 700 "$R/usr/local/libexec/f11-fp-enroll-auth"

echo f11 > "$R/etc/hostname"

# systemd-repart would try to grow "the root disk" by rewriting the
# eMMC's GPT; never let it. No audit in this kernel. zram is built in
# since v56, so keep Fedora's default zram-generator setup.
for u in systemd-repart.service auditd.service audit-rules.service; do
	ln -sf /dev/null "$R/etc/systemd/system/$u"
done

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
chroot "$R" /usr/bin/authselect enable-feature with-fingerprint || true
# userdata is much larger than the image's root partition.
chroot "$R" /usr/sbin/btrfs filesystem resize max /
for m in sys proc dev var home; do umount "$R/$m"; done

date > "$MARK"
