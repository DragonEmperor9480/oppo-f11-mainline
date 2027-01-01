#!/usr/bin/env python3
"""Build an lk-bootable image for OPPO F11 (MT6771) from a stock boot/recovery
image used as a template (header v2: addresses, cmdline incl. bootopt, os_version,
recovery_dtbo are kept as-is).

    mkimg.py --template backup/recovery.bin --kernel Image.gz --dtb board.dtb \
             --ramdisk initramfs.cpio.gz --out mainline-recovery.img [--partsize N]

kernel section  = Image.gz + dtb (appended, like stock Image.gz-dtb)
dtb section     = dtb wrapped in an Android DT table (magic 0xd7b7ab1e), like stock
"""
import argparse, hashlib, struct, sys

DT_TABLE_MAGIC = 0xd7b7ab1e


def pad(n, p):
    return (p - n % p) % p


def parse(img):
    if img[:8] != b'ANDROID!':
        sys.exit('template: bad magic')
    f = struct.unpack_from('<10I', img, 8)
    if f[8] != 2:
        sys.exit(f'template: header v{f[8]} unsupported')
    page = f[7]
    dtbo_size, _ = struct.unpack_from('<IQ', img, 1632)
    dtb_size, = struct.unpack_from('<I', img, 1648)
    secs, off = {}, page
    for name, size in (('kernel', f[0]), ('ramdisk', f[2]), ('second', f[4]),
                       ('dtbo', dtbo_size), ('dtb', dtb_size)):
        secs[name] = img[off:off + size]
        off += size + pad(size, page)
    return page, secs


def dt_table(dtb, page):
    hdr_size = entry_size = 32
    total = hdr_size + entry_size + len(dtb)
    hdr = struct.pack('>8I', DT_TABLE_MAGIC, total, hdr_size, entry_size, 1,
                      hdr_size, page, 0)
    entry = struct.pack('>8I', len(dtb), hdr_size + entry_size, 0, 0, 0, 0, 0, 0)
    return hdr + entry + dtb


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--template', required=True)
    ap.add_argument('--kernel', required=True, help='Image.gz')
    ap.add_argument('--dtb', required=True)
    ap.add_argument('--ramdisk', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--partsize', type=int, default=0)
    a = ap.parse_args()

    tpl = open(a.template, 'rb').read()
    page, s = parse(tpl)
    dtb = open(a.dtb, 'rb').read()
    if dtb[:4] != b'\xd0\x0d\xfe\xed':
        sys.exit('dtb: bad FDT magic')
    gz = open(a.kernel, 'rb').read()
    if gz[:2] != b'\x1f\x8b':
        sys.exit('kernel: expected gzip Image.gz')

    s['kernel'] = gz + dtb
    s['ramdisk'] = open(a.ramdisk, 'rb').read()
    s['dtb'] = dt_table(dtb, page)

    hdr = bytearray(tpl[:page])
    struct.pack_into('<I', hdr, 8, len(s['kernel']))
    struct.pack_into('<I', hdr, 16, len(s['ramdisk']))
    struct.pack_into('<I', hdr, 1648, len(s['dtb']))
    sha = hashlib.sha1()
    for n in ('kernel', 'ramdisk', 'second', 'dtbo', 'dtb'):
        sha.update(s[n])
        sha.update(struct.pack('<I', len(s[n])))
    hdr[576:608] = sha.digest().ljust(32, b'\0')

    out = bytearray(hdr)
    for n in ('kernel', 'ramdisk', 'second', 'dtbo', 'dtb'):
        if n == 'dtbo' and s['dtbo']:
            struct.pack_into('<Q', out, 1636, len(out))
        out += s[n] + b'\0' * pad(len(s[n]), page)
    if a.partsize and len(out) > a.partsize:
        sys.exit(f'image {len(out)} B exceeds partition {a.partsize} B')
    open(a.out, 'wb').write(out)
    print(f'{a.out}: {len(out)} B | kernel {len(s["kernel"])} (gz {len(gz)} + dtb {len(dtb)}) '
          f'| ramdisk {len(s["ramdisk"])} | dtb-table {len(s["dtb"])} | recovery_dtbo {len(s["dtbo"])} kept')


if __name__ == '__main__':
    main()
