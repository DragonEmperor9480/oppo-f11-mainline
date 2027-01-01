#!/usr/bin/env python3
"""Write a gzip'd newc initramfs: /init (from file), /dev, /proc, /sys, /dev/console.

    mkcpio.py <init-binary> <out.cpio.gz> [dest=src ...]

Each extra dest=src adds an executable file (e.g. bin/busybox=./busybox);
missing parent directories are created.
"""
import gzip, stat, sys


def entry(name, mode, data=b'', rdev=(0, 0), ino=[1]):
    ino[0] += 1
    hdr = '070701' + ''.join(f'{v:08x}' for v in (
        ino[0], mode, 0, 0, 1, 0, len(data), 0, 0, rdev[0], rdev[1], len(name) + 1, 0))
    out = hdr.encode() + name.encode() + b'\0'
    out += b'\0' * ((4 - len(out) % 4) % 4)
    out += data + b'\0' * ((4 - len(data) % 4) % 4)
    return out


def main():
    init = open(sys.argv[1], 'rb').read()
    if init[:4] != b'\x7fELF':
        sys.exit('init is not an ELF binary')
    parts = [
        entry('dev', stat.S_IFDIR | 0o755),
        entry('dev/console', stat.S_IFCHR | 0o600, rdev=(5, 1)),
        entry('proc', stat.S_IFDIR | 0o555),
        entry('sys', stat.S_IFDIR | 0o555),
        entry('init', stat.S_IFREG | 0o755, init),
    ]
    dirs = {'dev', 'proc', 'sys'}
    for spec in sys.argv[3:]:
        dest, src = spec.split('=', 1)
        dest = dest.strip('/')
        comps = dest.split('/')[:-1]
        for i in range(1, len(comps) + 1):
            d = '/'.join(comps[:i])
            if d not in dirs:
                dirs.add(d)
                parts.append(entry(d, stat.S_IFDIR | 0o755))
        parts.append(entry(dest, stat.S_IFREG | 0o755, open(src, 'rb').read()))
    parts.append(entry('TRAILER!!!', 0))
    cpio = b''.join(parts)
    cpio += b'\0' * ((512 - len(cpio) % 512) % 512)
    open(sys.argv[2], 'wb').write(gzip.compress(cpio, mtime=0))
    print(f'{sys.argv[2]}: cpio {len(cpio)} B, init {len(init)} B')


if __name__ == '__main__':
    main()
