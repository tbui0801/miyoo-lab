"""Draws the front of a Miyoo Mini around a picture of its screen, with the held buttons lit up.

Positions are in millimetres from the top left of the console, measured from photos; the Mini Flip is drawn open and flat.
Each console is drawn so large that a dot of its screen stays a dot. Only Python's own library is used.
"""
import functools, math, re, struct, zlib

SIDE, TOP = 3, 11  # millimetres of clear space around the console; the shoulder buttons show in TOP
GLASS, RIM, LIT, INK = (14, 14, 17), (24, 25, 29), (255, 214, 64), (40, 32, 0)
SHOULDERS = {'L2': 0.09, 'L1': 0.245, 'POWER': 0.5, 'R1': 0.755, 'R2': 0.91}  # not on the front: shown only while held
SLANT = math.radians(-36)
WHITE = {'edge': (150, 147, 142), 'shade': (208, 204, 196), 'shell': (236, 233, 226), 'print': (134, 138, 196), 'dark': (44, 46, 52),
         'mark': (84, 87, 96), 'menu': (74, 76, 82), 'X': (40, 52, 150), 'Y': (18, 112, 78), 'B': (246, 172, 28), 'A': (206, 44, 48)}
PINK = {'edge': (158, 118, 122), 'shade': (214, 172, 176), 'shell': (241, 205, 207), 'print': (196, 146, 151), 'dark': (240, 178, 146),
        'mark': (206, 140, 108), 'menu': (240, 178, 146), 'X': (212, 128, 104), 'Y': (212, 128, 104), 'B': (212, 128, 104), 'A': (212, 128, 104)}
MINI = {'size': (65, 93.5), 'glass': (0.8, 0.9, 64.2, 49.4), 'screen': (4, 3.9, 57), 'corner': 5, 'colours': WHITE,
        'pad': (15.1, 68.3, 10.4, 3.5), 'menu': (32.4, 57.8, 2.1), 'face': {'X': (49.2, 60), 'Y': (40.6, 68.2), 'B': (49.2, 76.5), 'A': (57.8, 68.2)},
        'round': 3.9, 'pills': {'SELECT': (22.9, 87.2), 'START': (33.7, 87.2)}, 'pill': (2.5, 1.55), 'speaker': (50.3, 88.6)}
MODELS = {  # screen: left, top, width; pad: middle, half its length, half the width of an arm
    'mini': MINI,
    'mini-v4': MINI,
    'mini-plus': {'size': (78, 108), 'glass': (1.2, 1.2, 76.8, 60.6), 'screen': (3.5, 4.5, 71), 'corner': 10, 'colours': WHITE,
                  'pad': (18.5, 78.3, 11, 3.9), 'menu': (38.5, 68.8, 2.6), 'face': {'X': (58.5, 70.3), 'Y': (50, 78.7), 'B': (58.5, 87.1), 'A': (67, 78.7)},
                  'round': 4.7, 'pills': {'SELECT': (29.3, 98.3), 'START': (40.6, 98.3)}, 'pill': (2.9, 1.8), 'speaker': (60.4, 100.6)},
    'mini-flip': {'size': (66.5, 124.5), 'glass': (1.7, 2.6, 64.8, 49.8), 'screen': (4.75, 5, 57), 'corner': 4, 'colours': PINK, 'hinge': (57, 69),
                  'pad': (17, 93.5, 8.2, 2.7), 'menu': (33, 76.8, 1.7), 'face': {'X': (48.7, 86.4), 'Y': (40.8, 94), 'B': (48.7, 101.6), 'A': (56.6, 94)},
                  'round': 3.5, 'dots': {'SELECT': (26.7, 118), 'START': (38.5, 118)}, 'speaker': (32.9, 109.3), 'light': (63.4, 78.5)},
}
FONT = {'A': '01110100011000111111100011000110001', 'B': '11110100011000111110100011000111110', 'C': '01110100011000010000100001000101110',
        'E': '11111100001000011110100001000011111', 'L': '10000100001000010000100001000011111', 'M': '10001110111010110001100011000110001',
        'N': '10001110011010110011100011000110001', 'O': '01110100011000110001100011000101110', 'P': '11110100011000111110100001000010000',
        'R': '11110100011000111110101001001010001', 'S': '01111100001000001110000010000111110', 'T': '11111001000010000100001000010000100',
        'U': '10001100011000110001100011000101110', 'W': '10001100011000110001101011101110001', 'X': '10001100010101000100010101000110001',
        'Y': '10001100010101000100001000010000100', '1': '00100011000010000100001000010001110', '2': '01110100010000100110010001000011111'}


class Canvas:
    def __init__(self, w, h):
        self.w, self.h, self.rows = w, h, [bytearray(w * 4) for _ in range(h)]

    def dot(self, x, y, c, a):  # a: how much of the dot is covered, 0 to 1
        if a <= 0 or not (0 <= x < self.w and 0 <= y < self.h):
            return
        r, i = self.rows[y], x * 4
        under = r[i + 3] / 255
        full = a + under * (1 - a)
        for k in range(3):
            r[i + k] = round((c[k] * a + r[i + k] * under * (1 - a)) / full)
        r[i + 3] = round(full * 255)

    def shape(self, box, distance, c, a=1.0):
        """Fills where distance(x, y), in dots from the outline, is negative."""
        for y in range(math.floor(box[1]) - 1, math.ceil(box[3]) + 1):
            for x in range(math.floor(box[0]) - 1, math.ceil(box[2]) + 1):
                self.dot(x, y, c, a * min(1, max(0, 0.5 - distance(x + 0.5, y + 0.5))))

    def slab(self, x0, y0, x1, y1, radii, c):
        """A big rectangle with its own radius at each corner: top left, top right, bottom left, bottom right."""
        most = max(radii) + 1
        for y in range(math.floor(y0), math.ceil(y1)):
            low = y + 0.5 > (y0 + y1) / 2
            left, right = radii[2 if low else 0], radii[3 if low else 1]
            def out(x):
                r = left if x < (x0 + x1) / 2 else right
                dx, dy = max(x0 + r - x, x - x1 + r), max(y0 + r - y - 0.5, y + 0.5 - y1 + r)
                return math.hypot(max(dx, 0), max(dy, 0)) + min(max(dx, dy), 0) - r
            a, b = math.ceil(x0 + most), math.floor(x1 - most)
            edge = min(1, max(0, 0.5 - out((x0 + x1) / 2)))
            if edge == 1:
                self.rows[y][a * 4:b * 4] = bytes((*c, 255)) * (b - a)
            else:
                for x in range(a, b):
                    self.dot(x, y, c, edge)
            for x in [*range(math.floor(x0) - 1, a), *range(b, math.ceil(x1) + 1)]:
                self.dot(x, y, c, min(1, max(0, 0.5 - out(x + 0.5))))

    def disc(self, x, y, r, c, a=1.0):
        self.shape((x - r, y - r, x + r, y + r), lambda px, py: math.hypot(px - x, py - y) - r, c, a)

    def pill(self, x, y, half, r, angle, c, a=1.0):
        ux, uy, n = math.cos(angle), math.sin(angle), half + r
        def d(px, py):
            t = max(-half, min(half, (px - x) * ux + (py - y) * uy))
            return math.hypot(px - x - t * ux, py - y - t * uy) - r
        self.shape((x - n, y - n, x + n, y + n), d, c, a)

    def box(self, x0, y0, x1, y1, r, c, a=1.0):
        def d(px, py):
            dx, dy = max(x0 + r - px, px - x1 + r), max(y0 + r - py, py - y1 + r)
            return math.hypot(max(dx, 0), max(dy, 0)) + min(max(dx, dy), 0) - r
        self.shape((x0, y0, x1, y1), d, c, a)

    def text(self, s, x, y, size, c, angle=0.0):
        """Centred on x, y; size is the side of one dot of the letters."""
        w, ux, uy = len(s) * 6 - 1, math.cos(angle), math.sin(angle)
        n = math.hypot(w, 7) * size / 2 + 1
        for py in range(math.floor(y - n), math.ceil(y + n)):
            for px in range(math.floor(x - n), math.ceil(x + n)):
                hit = 0
                for k in range(9):
                    dx, dy = px + (k % 3 + 0.5) / 3 - x, py + (k // 3 + 0.5) / 3 - y
                    gx, gy = math.floor((dx * ux + dy * uy) / size + w / 2), math.floor((dy * ux - dx * uy) / size + 3.5)
                    if 0 <= gx < w and 0 <= gy < 7 and gx % 6 < 5:
                        hit += FONT[s[gx // 6]][gy * 5 + gx % 6] == '1'
                self.dot(px, py, c, hit / 9)


def scale(model, w):
    """Dots a millimetre, for a screen w dots wide."""
    return w / MODELS[model]['screen'][2]


def corner(model, w):
    """Where the screen's top left dot is in the drawing."""
    x, y, _ = MODELS[model]['screen']
    return round((x + SIDE) * scale(model, w)), round((y + TOP) * scale(model, w))


@functools.lru_cache(maxsize=32)
def console(model, w, held):
    """The console without its picture, for a screen w dots wide; held is a frozenset of button names."""
    m, mm = MODELS[model], scale(model, w)
    (width, height), col, dot = m['size'], m['colours'], mm / 9  # dot: a dot of the letters, before its size
    c = Canvas(round((width + 2 * SIDE) * mm), round((height + TOP + SIDE) * mm))
    X, Y = (lambda v: (v + SIDE) * mm), (lambda v: (v + TOP) * mm)
    for b, x in SHOULDERS.items():
        if b in held:
            x, half = x * width, 2.2 + 1.1 * len(b)
            c.box(X(x - half), Y(-9), X(x + half), Y(4), 1.6 * mm, LIT)
            c.text(b, X(x), Y(-4.6), 4 * dot, INK)

    def shell(y0, y1, radii):
        for i, n in ((0, 'edge'), (0.3, 'shade'), (0.9, 'shell')):
            c.slab(X(i), Y(y0 + i), X(width - i), Y(y1 - i), [max(r - i, 0.3) * mm for r in radii], col[n])
    if 'hinge' in m:  # the lid, the lower half, and the hinge over both
        a, b = m['hinge']
        shell(0, a + 1, (4, 4, 2, 2))
        shell(b - 3, height, (1, 1, m['corner'], m['corner']))
        for x0, x1 in ((0, 9), (9, width - 9), (width - 9, width)):
            c.box(X(x0), Y(a), X(x1), Y(b), 1.8 * mm, col['edge'])
            c.box(X(x0 + 0.3), Y(a + 0.3), X(x1 - 0.3), Y(b - 0.3), 1.5 * mm, col['shade'])
            c.box(X(x0 + 0.3), Y(a + 1.6), X(x1 - 0.3), Y(b - 3.6), 1.5 * mm, col['shell'])
        for x in (14.3, width - 14.3):  # the lid's rubber feet
            c.disc(X(x), Y(53.6), 1.4 * mm, col['shade'])
        x, y, *_ = m['pad']
        c.disc(X(x), Y(y), 12 * mm, col['shade'], 0.45)
        c.disc(X(48.7), Y(94), 14 * mm, col['shade'], 0.45)
        x, y = m['light']
        c.box(X(x - 0.6), Y(y - 1.6), X(x + 0.6), Y(y + 1.6), 0.5 * mm, (70, 220, 90))
    else:
        shell(0, height, (3, 3, 3, m['corner']))
    x0, y0, x1, y1 = m['glass']
    c.slab(X(x0), Y(y0), X(x1), Y(y1), [2.2 * mm, 2.2 * mm, 0.8 * mm, 0.8 * mm], GLASS)

    # the D-pad: a cross, with the held arm lit
    px, py, long, arm = m['pad']
    px, py = X(px), Y(py)
    rim = RIM if col is WHITE else col['edge']
    for grow, k in ((0.5, col['shade']), (0, rim), (-0.5, col['dark'])):
        l, n = (long + grow) * mm, (arm + grow) * mm
        c.box(px - l, py - n, px + l, py + n, 0.9 * mm, k)
        c.box(px - n, py - l, px + n, py + l, 0.9 * mm, k)
    if col is WHITE:
        c.disc(px, py, arm * 0.62 * mm, RIM, 0.5)
    at, near, far = (long + arm - 0.7) / 2 * mm, (long - arm - 0.7) / 2 * mm, (arm - 0.6) * mm
    for b, (dx, dy) in {'UP': (0, -1), 'DOWN': (0, 1), 'LEFT': (-1, 0), 'RIGHT': (1, 0)}.items():
        ax, ay = px + dx * at, py + dy * at
        if b in held:
            hx, hy = (near, far) if dx else (far, near)
            c.box(ax - hx, ay - hy, ax + hx, ay + hy, 0.8 * mm, LIT)
        c.pill(ax, ay, 1.1 * mm, 0.32 * mm, 0 if dx else math.pi / 2, INK if b in held else col['mark'])

    r = m['round']
    for b, (x, y) in m['face'].items():
        x, y, k = X(x), Y(y), col[b]
        if b in held:
            c.disc(x, y, (r + 1.3) * mm, LIT, 0.45)
            c.disc(x, y, (r + 0.6) * mm, LIT)
        c.disc(x, y, r * mm, tuple(v // 3 for v in k) if col is WHITE else col['edge'])
        c.disc(x, y, (r - 0.5) * mm, tuple(v + (255 - v) // 3 for v in k) if b in held else k)
        if col is WHITE:  # the letter is under the button
            c.disc(x - r * 0.23 * mm, y - r * 0.28 * mm, r * 0.32 * mm, (255, 255, 255), 0.16)
            c.text(b, x, y + (r + 1.9) * mm, 2.2 * dot, col['print'])
        else:  # on it
            c.text(b, x, y, 3.6 * dot, INK if b in held else (255, 240, 234))

    def dot_button(b, x, y, r):
        if b in held:
            c.disc(x, y, (r + 1.4) * mm, LIT, 0.45)
            c.disc(x, y, (r + 0.7) * mm, LIT)
        c.disc(x, y, r * mm, rim)
        c.disc(x, y, (r - 0.4) * mm, LIT if b in held else col['menu'])
    x, y, r = m['menu']
    dot_button('MENU', X(x), Y(y), r)
    if col is not WHITE:
        c.text('MENU', X(x), Y(y + 4.2), 1.5 * dot, col['print'])
    for b, (x, y) in m.get('dots', {}).items():
        dot_button(b, X(x), Y(y), 1.8)
        c.text(b, X(x + (-8.6 if b == 'SELECT' else 7.8)), Y(y + 0.8), 1.7 * dot, col['print'])
    for b, (x, y) in m.get('pills', {}).items():
        x, y, (half, r) = X(x), Y(y), m['pill']
        if b in held:
            c.pill(x, y, half * mm, (r + 1.3) * mm, SLANT, LIT, 0.45)
            c.pill(x, y, half * mm, (r + 0.7) * mm, SLANT, LIT)
        c.pill(x, y, half * mm, r * mm, SLANT, RIM)
        c.pill(x, y, half * mm, (r - 0.4) * mm, SLANT, LIT if b in held else col['dark'])
        c.text(b, x + 2.6 * mm, y + (r + 1.7) * mm, 1.7 * dot, col['print'], SLANT)

    x, y = m['speaker']
    if 'hinge' in m:
        for dx, dy in ((-3.4, 0), (0, 0), (3.4, 0), (-1.7, -1.6), (1.7, -1.6), (-1.7, 1.6), (1.7, 1.6), (0, -3.2), (0, 3.2)):
            c.disc(X(x + dx), Y(y + dy), 0.35 * mm, (96, 64, 68))
    else:
        for i in range(5):
            c.pill(X(x + i * 2.1), Y(y - i * 0.9), 2.2 * mm, 0.42 * mm, math.radians(52), (92, 90, 88))
    return c


def stretch(w, h, rgb, W, H):
    """The picture at another size, smoothly, as the Miyoo stretches a 640x480 picture over a 752x560 screen."""
    def steps(n, N):
        for i in range(N):
            p = min(max((i + 0.5) * n / N - 0.5, 0), n - 1)
            a = min(int(p), n - 2)
            yield a, round((p - a) * 256)
    across = [(a * 3 + k, f) for a, f in steps(w, W) for k in range(3)]
    @functools.lru_cache(maxsize=2)
    def row(y):
        r = rgb[y * w * 3:(y + 1) * w * 3]
        return [r[i] * (256 - f) + r[i + 3] * f for i, f in across]
    out = bytearray()
    for a, f in steps(h, H):
        out += bytes([(p * (256 - f) + q * f + 32768) >> 16 for p, q in zip(row(a), row(a + 1))])
    return bytes(out)


def framed(model, panel, w, h, rgb, held=()):
    """The PNG file (bytes) of the console showing a picture, given as its RGB bytes. panel: the size of the console's screen."""
    if (w, h) != tuple(panel):
        if (w, h) != (640, 480):
            raise ValueError('the picture is %dx%d, and this screen %dx%d' % (w, h, *panel))
        rgb, (w, h) = stretch(w, h, rgb, *panel), panel
    c = console(model, w, frozenset(held))
    x, y = corner(model, w)
    out = []
    for n, r in enumerate(c.rows):
        if y <= n < y + h:
            line = bytearray(b'\xff' * (w * 4))
            for k in range(3):
                line[k::4] = rgb[(n - y) * w * 3 + k:(n - y + 1) * w * 3:3]
            r = r[:x * 4] + line + r[(x + w) * 4:]
        out.append(b'\0' + bytes(r))
    chunk = lambda t, b: struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', c.w, c.h, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(b''.join(out), 6)) + chunk(b'IEND', b''))


def read_ppm(path):
    d = open(path, 'rb').read()
    m = re.match(rb'P6\n(\d+) (\d+)\n255\n', d)
    return int(m[1]), int(m[2]), d[m.end():]


def read_png(path):
    """Width, height and RGB bytes of an ordinary 8-bit RGB or RGBA PNG."""
    d, i, z, kind = open(path, 'rb').read(), 8, b'', None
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
        raise ValueError('not an 8-bit RGB PNG')
    b, raw, out = 3 if kind == 2 else 4, zlib.decompress(z), bytearray()
    up = bytearray(w * b)
    for y in range(h):
        f, r = raw[y * (w * b + 1)], bytearray(raw[y * (w * b + 1) + 1:(y + 1) * (w * b + 1)])
        if f:
            for k in range(w * b):
                l, u, ul = (r[k - b] if k >= b else 0), up[k], (up[k - b] if k >= b else 0)
                if f == 4:
                    p = l + u - ul
                    v = min((abs(p - l), 0, l), (abs(p - u), 1, u), (abs(p - ul), 2, ul))[2]
                else:
                    v = (l, u, (l + u) // 2)[f - 1]
                r[k] = (r[k] + v) & 255
        up = r
        if b == 4:
            r = bytearray(v for k in range(0, w * 4, 4) for v in r[k:k + 3])
        out += r
    return w, h, bytes(out)
