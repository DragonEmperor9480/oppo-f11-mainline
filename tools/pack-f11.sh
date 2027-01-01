#!/bin/sh
# Package the already-built F11 kernel, DTB and local early userspace.
set -eu
cd "$(dirname "$0")/.."
version=${1:?usage: pack-f11.sh vNN}
case "$version" in v[0-9]*) ;; *) exit 2 ;; esac
case "${version#v}" in *[!0-9]*) exit 2 ;; esac
base=/run/media/shura/sata_ssd/spartan-linux
kernel=$base/linux-mt6771
boot=$base/out-oppo/arch/arm64/boot
[ "$(git -C "$kernel" branch --show-current)" = mt6771-oppo-op4883 ] || exit 1
img=mainline-boot-$version.img
[ ! -e "$img" ] || { echo "$img exists" >&2; exit 1; }
sh -n initramfs-src/boot-root.sh
clang --target=aarch64-linux-gnu -fuse-ld=lld -Os -static -nostdlib \
    -fno-stack-protector -ffreestanding -I"$kernel/tools/include/nolibc" \
    -isystem /usr/aarch64-linux-gnu/include -include nolibc.h \
    -o initramfs-root/init-$version initramfs-src/init.c
python3 tools/mkcpio.py initramfs-root/init-$version initramfs-$version.cpio.gz \
    bin/busybox=initramfs-root/bin/busybox boot-root.sh=initramfs-src/boot-root.sh \
    prepare-fedora.sh=initramfs-src/prepare-fedora.sh \
    lib/firmware/synaptics/td4330-oppo-cph1911-dsjm.img=firmware/tp/FW_TD4330_NF_DSJM_FAE.img
python3 tools/mkimg.py --template ../backup/boot.bin --kernel "$boot/Image.gz" \
    --dtb "$boot/dts/mediatek/mt6771-oppo-cph1911.dtb" \
    --ramdisk initramfs-$version.cpio.gz --out "$img" --partsize 33554432
sha256sum "$img"
