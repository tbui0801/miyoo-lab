#!/usr/bin/env python3
"""png2tga.py picture.png ... : makes picture.tga beside each, which the kit reads (d2_load). 8-bit RGB or RGBA PNGs."""
import os, struct, sys, zlib


def read(path):
    d, i, z = open(path, 'rb').read(), 8, b''
    if d[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG')
    while i < len(d):
        n, t = struct.unpack('>I4s', d[i:i + 8])
        if t == b'IHDR':
            w, h, depth, kind, _, _, lace = struct.unpack('>IIBBBBB', d[i + 8:i + 21])
        elif t == b'IDAT':
            z += d[i + 8:i + 8 + n]
        i += 12 + n
    if depth != 8 or kind not in (2, 6) or lace:
        raise ValueError('save it as an ordinary RGB or RGBA PNG, 8 bits a channel')
    b, raw, up, rows = 3 if kind == 2 else 4, zlib.decompress(z), bytearray(w * (3 if kind == 2 else 4)), []
    for y in range(h):
        at = y * (w * b + 1)
        f, r = raw[at], bytearray(raw[at + 1:at + 1 + w * b])
        for k in range(w * b if f else 0):
            l, u, ul = (r[k - b] if k >= b else 0), up[k], (up[k - b] if k >= b else 0)
            p = l + u - ul
            r[k] = (r[k] + (l, u, (l + u) // 2, min((abs(p - l), 0, l), (abs(p - u), 1, u), (abs(p - ul), 2, ul))[2])[f - 1]) & 255
        rows.append(r)
        up = r
    return w, h, b, rows


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    for p in sys.argv[1:]:
        try:
            w, h, b, rows = read(p)
        except (OSError, ValueError) as e:
            sys.exit('%s: %s' % (p, e))
        out = bytearray(struct.pack('<BBBHHBHHHHBB', 0, 0, 2, 0, 0, 0, 0, 0, w, h, 32, 40))
        for r in rows:
            for x in range(0, w * b, b):
                out += bytes((r[x + 2], r[x + 1], r[x], r[x + 3] if b == 4 else 255))
        to = os.path.splitext(p)[0] + '.tga'
        open(to, 'wb').write(out)
        print(to)


main()
