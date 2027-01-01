#!/usr/bin/env python3
"""Read 32-bit MMIO registers through /dev/mem: peek.py ADDR [COUNT]"""
import mmap, os, struct, sys
addr = int(sys.argv[1], 0); n = int(sys.argv[2], 0) if len(sys.argv) > 2 else 1
base = addr & ~0xfff
fd = os.open('/dev/mem', os.O_RDONLY | os.O_SYNC)
m = mmap.mmap(fd, 0x2000, mmap.MAP_SHARED, mmap.PROT_READ, offset=base)
for i in range(n):
    o = addr - base + 4 * i
    print(f'{addr + 4 * i:#010x}: {struct.unpack_from("<I", m, o)[0]:#010x}')
