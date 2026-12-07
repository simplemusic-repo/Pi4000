#!/usr/bin/env python3
"""Make an exFAT tree look as macOS writes it: every contiguous file and
directory gets NoFatChain, and its FAT entries are cleared (exFAT leaves
them undefined then). macify.py IMAGE PART_LBA"""
import struct, sys

img = open(sys.argv[1], 'r+b')
P = int(sys.argv[2]) * 512

def rd(off, n):
    img.seek(off); return bytearray(img.read(n))
def wr(off, b):
    img.seek(off); img.write(b)

vbr = rd(P, 512)
fat_off = struct.unpack_from('<I', vbr, 80)[0]
heap = struct.unpack_from('<I', vbr, 88)[0]
root = struct.unpack_from('<I', vbr, 96)[0]
bps = 1 << vbr[108]; spc = 1 << vbr[109]
cb = bps * spc

def coff(c): return P + (heap + (c - 2) * spc) * bps
def fat(c): return struct.unpack_from('<I', rd(P + fat_off * bps + 4 * c, 4))[0]
def setfat(c, v): wr(P + fat_off * bps + 4 * c, struct.pack('<I', v))

def chain(first, contig, size):
    if contig:
        return list(range(first, first + max(1, (size + cb - 1) // cb)))
    out, c = [], first
    while 2 <= c < 0xFFFFFFF7 and len(out) < 1 << 20:
        out.append(c); c = fat(c)
    return out

def setsum(b):
    s = 0
    for i, x in enumerate(b):
        if i in (2, 3): continue
        s = ((s >> 1) | ((s & 1) << 15)) + x & 0xffff
    return s

stats = [0, 0]
def walk(first, contig, size, isroot=False):
    clus = chain(first, contig, size)
    data = bytearray()
    for c in clus: data += rd(coff(c), cb)
    sets = []
    i = 0
    while i < len(data):
        t = data[i]
        if t == 0: break
        if t == 0x85:
            n = data[i + 1]
            sets.append((i, n))
            i += 32 * (n + 1); continue
        i += 32
    for (i, n) in sets:
        st = i + 32
        flags = data[st + 1]
        first2 = struct.unpack_from('<I', data, st + 20)[0]
        size2 = struct.unpack_from('<Q', data, st + 24)[0]
        attr = struct.unpack_from('<H', data, i + 4)[0]
        if first2 >= 2:
            ch = chain(first2, flags & 2, size2)
            if attr & 0x10: walk(first2, flags & 2, size2)
            if not flags & 2 and ch == list(range(ch[0], ch[0] + len(ch))):
                data[st + 1] = flags | 2
                for c in ch: setfat(c, 0)
                stats[1 if attr & 0x10 else 0] += 1
        struct.pack_into('<H', data, i + 2, setsum(data[i:i + 32 * (n + 1)]))
    for k, c in enumerate(clus): wr(coff(c), data[k * cb:(k + 1) * cb])

walk(root, 0, 0, True)
print("macify: %d files, %d directories now NoFatChain" % tuple(stats))
