#!/usr/bin/env python3
"""Rebuild a boot image made by mkimg.py with a new DTB and/or ramdisk,
reusing everything else (kernel Image.gz, header). Lets the phone rebuild
its own boot image when only small parts change.

    swapimg.py IN.img OUT.img [--dtb NEW.dtb] [--ramdisk NEW.cpio.gz]
"""
import argparse, hashlib, struct, sys

DT_TABLE_MAGIC = 0xd7b7ab1e


def pad(n, p):
    return (p - n % p) % p


def parse(img):
    if img[:8] != b'ANDROID!':
        sys.exit('bad magic')
    f = struct.unpack_from('<10I', img, 8)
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
    hdr = struct.pack('>8I', DT_TABLE_MAGIC, 64 + len(dtb), 32, 32, 1, 32, page, 0)
    return hdr + struct.pack('>8I', len(dtb), 64, 0, 0, 0, 0, 0, 0) + dtb


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('inp')
    ap.add_argument('out')
    ap.add_argument('--dtb')
    ap.add_argument('--ramdisk')
    a = ap.parse_args()

    img = open(a.inp, 'rb').read()
    page, s = parse(img)
    old_dtb = s['dtb'][64:]
    if not s['kernel'].endswith(old_dtb):
        sys.exit('kernel section does not end with the image DTB (not made by mkimg.py?)')
    gz = s['kernel'][:len(s['kernel']) - len(old_dtb)]
    dtb = open(a.dtb, 'rb').read() if a.dtb else old_dtb
    if dtb[:4] != b'\xd0\x0d\xfe\xed':
        sys.exit('dtb: bad FDT magic')
    s['kernel'] = gz + dtb
    s['dtb'] = dt_table(dtb, page)
    if a.ramdisk:
        s['ramdisk'] = open(a.ramdisk, 'rb').read()

    hdr = bytearray(img[:page])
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
    open(a.out, 'wb').write(out)
    print(f'{a.out}: {len(out)} B, dtb {len(dtb)} B, ramdisk {len(s["ramdisk"])} B')


if __name__ == '__main__':
    main()
