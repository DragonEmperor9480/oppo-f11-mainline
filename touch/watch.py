#!/usr/bin/env python3
"""Sample registers for SECS seconds and print every distinct value seen.
watch.py SECS ADDR [ADDR ...]"""
import mmap, os, struct, sys, time
secs = float(sys.argv[1]); addrs = [int(a, 0) for a in sys.argv[2:]]
fd = os.open('/dev/mem', os.O_RDONLY | os.O_SYNC)
maps = {}
for a in addrs:
    b = a & ~0xfff
    if b not in maps:
        maps[b] = mmap.mmap(fd, 0x1000, mmap.MAP_SHARED, mmap.PROT_READ, offset=b)
seen = {a: {} for a in addrs}
end = time.time() + secs
while time.time() < end:
    for a in addrs:
        v = struct.unpack_from('<I', maps[a & ~0xfff], a & 0xfff)[0]
        seen[a][v] = seen[a].get(v, 0) + 1
for a in addrs:
    print(f'{a:#010x}:', ', '.join(f'{v:#010x}x{c}' for v, c in seen[a].items()))
