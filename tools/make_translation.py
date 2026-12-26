#!/usr/bin/env python3
"""Make translation.bps for a translation mod: the difference between the
Japanese ROM and a translated one.

    python tools/make_translation.py JAPANESE.sfc TRANSLATED.smc OUT.bps

512-byte copier headers are skipped. BPS carries the checksums of both ROMs,
so the game refuses the patch if anything does not match.
"""
import sys, zlib


def rom(path):
    d = open(path, 'rb').read()
    return d[512:] if len(d) % 1024 == 512 else d


def number(n):
    out = bytearray()
    while True:
        x = n & 0x7F
        n >>= 7
        if n == 0:
            out.append(x | 0x80)
            return bytes(out)
        out.append(x)
        n -= 1


def bps(src, dst):
    out = bytearray(b'BPS1' + number(len(src)) + number(len(dst)) + number(0))
    same = lambda i: i < len(src) and src[i] == dst[i]
    i, n = 0, len(dst)
    while i < n:
        j = i
        if same(i):
            while j < n and same(j):
                j += 1
            out += number((j - i - 1) << 2)                     # SourceRead
        elif i and dst[i] == dst[i - 1]:
            while j < n and dst[j] == dst[i] and not same(j):
                j += 1
            out += number((j - i - 1) << 2 | 3)                 # TargetCopy, a run
            d = i - 1 - bps.rel
            out += number(abs(d) << 1 | (d < 0))
            bps.rel = i - 1 + (j - i)
        else:
            while j < n and not same(j) and not (j > i and j + 3 < n and dst[j - 1] == dst[j] == dst[j + 1] == dst[j + 2] == dst[j + 3]):
                j += 1
            out += number((j - i - 1) << 2 | 1) + dst[i:j]      # TargetRead
        i = j
    for d in (src, dst):
        out += zlib.crc32(d).to_bytes(4, 'little')
    return bytes(out + zlib.crc32(out).to_bytes(4, 'little'))


bps.rel = 0

if __name__ == '__main__':
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    a, b = rom(sys.argv[1]), rom(sys.argv[2])
    p = bps(a, b)
    open(sys.argv[3], 'wb').write(p)
    print(f'{sys.argv[3]}: {len(p)} bytes')
