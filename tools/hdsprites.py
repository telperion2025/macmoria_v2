#!/usr/bin/env python3
# Copyright (c) 2026 Andrew Christison. GPL version 3 or later, see COPYING.
"""Build src/hd_sprites.c from tiles/art/hd_sprites.txt: the colour
sprites of the HD-2D look. usage: hdsprites.py [--preview OUT.png]

Each sprite is 16 x 16 characters, one per pixel, '.' clear; the
letters are the palette below. Names are the tile names of tiles.h
(T_ + name). A sprite may instead be drawn at full size (up to 48 x 48,
for creatures; 32 x 32 for things), and is then used as it is.

The game draws sprites one art pixel to one of its pixels, so 16 x 16
art is first enlarged: three times for the big monsters (capital
letters, a square and a half tall) and twice for the rest, with the Scale2x/Scale3x rules,
which round off diagonals without blurring. Then each sprite is given
form: outlines are thinned to one pixel and tinted by what they
outline, and every pixel gets one of five tones of its colour, from a
light falling from the upper left on a rounded shape. The C file holds
two characters a pixel: the palette letter and the tone (0 outline,
1-5 dark to highlight). All the art is original to this project.
"""
import os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

# letter: (r, g, b, glows)
PALETTE = {
    'K': (24, 18, 28, 0), 'k': (10, 8, 12, 0), 'w': (236, 232, 218, 0),
    'g': (160, 156, 150, 0), 'G': (96, 92, 94, 0), 'd': (58, 54, 60, 0),
    'r': (196, 52, 48, 0), 'R': (122, 28, 36, 0), 'o': (232, 128, 48, 0),
    'y': (240, 206, 88, 0), 'Y': (200, 150, 40, 0), 'l': (140, 200, 90, 0),
    'n': (72, 140, 60, 0), 'N': (36, 80, 40, 0), 'c': (110, 200, 220, 0),
    'b': (70, 110, 200, 0), 'B': (40, 56, 120, 0), 'p': (150, 90, 190, 0),
    'P': (84, 46, 110, 0), 'm': (230, 130, 160, 0), 'M': (170, 80, 110, 0), 's': (238, 190, 150, 0),
    'S': (190, 128, 96, 0), 'h': (120, 74, 40, 0), 'H': (78, 46, 26, 0),
    't': (178, 132, 84, 0), 'T': (120, 84, 52, 0), 'W': (107, 68, 38, 0),
    'e': (255, 60, 40, 1), 'E': (255, 220, 90, 1), 'i': (220, 240, 255, 1),
    'f': (255, 150, 40, 2), 'F': (255, 240, 170, 3),
}

def load():
    names = {}
    for ln in open(os.path.join(ROOT, 'src', 'tiles.h')):
        m = re.match(r'#define T_(\w+)\s+(\d+)', ln)
        if m:
            names[m.group(1)] = int(m.group(2))
    sprites, name, rows, bad = [], None, [], []
    def done():
        nonlocal name
        if name is None:
            return
        if not name.startswith(('m_', 'M_')):
            name = name.upper()
        if name not in names:
            bad.append(f'{name}: no such tile')
        w = len(rows[0]) if rows else 0
        if not (len(rows) == 16 and w == 16) and not (w in (32, 48) and len(rows) in (32, 48)):
            bad.append(f'{name}: {w} x {len(rows)}')
        for i, r in enumerate(rows):
            if len(r) != w:
                bad.append(f'{name}: row {i} is {len(r)} wide: {r}')
            for c in r:
                if c != '.' and c not in PALETTE:
                    bad.append(f'{name}: row {i}: colour {c!r}')
        sprites.append((name, names.get(name, -1), rows))
    for ln in open(os.path.join(ROOT, 'tiles', 'art', 'hd_sprites.txt')):
        ln = ln.rstrip('\n')
        if ln.startswith('#') or not ln:
            continue
        if ln.startswith('@'):
            done()
            name, rows = ln[1:].strip(), []
        else:
            rows.append(ln)
    done()
    if bad:
        raise SystemExit('\n'.join(bad))
    return sprites

CREATURE = 'PLAYER'

def is_creature(name):
    return name == 'PLAYER' or name.startswith(('m_', 'M_'))

def scale2(g):
    h, w = len(g), len(g[0])
    o = [[None] * (w * 2) for _ in range(h * 2)]
    at = lambda y, x: g[y][x] if 0 <= y < h and 0 <= x < w else '.'
    for y in range(h):
        for x in range(w):
            P = g[y][x]; A = at(y - 1, x); B = at(y, x + 1); C = at(y, x - 1); D = at(y + 1, x)
            e = [P, P, P, P]
            if C == A and C != D and A != B: e[0] = A
            if A == B and A != C and B != D: e[1] = B
            if D == C and D != B and C != A: e[2] = C
            if B == D and B != A and D != C: e[3] = D
            o[2 * y][2 * x], o[2 * y][2 * x + 1] = e[0], e[1]
            o[2 * y + 1][2 * x], o[2 * y + 1][2 * x + 1] = e[2], e[3]
    return o

def scale3(g):
    h, w = len(g), len(g[0])
    o = [[None] * (w * 3) for _ in range(h * 3)]
    at = lambda y, x: g[y][x] if 0 <= y < h and 0 <= x < w else '.'
    for y in range(h):
        for x in range(w):
            A, B, C = at(y - 1, x - 1), at(y - 1, x), at(y - 1, x + 1)
            D, E, F = at(y, x - 1), at(y, x), at(y, x + 1)
            G, H, I = at(y + 1, x - 1), at(y + 1, x), at(y + 1, x + 1)
            e = [E] * 9
            if B != H and D != F:
                e[0] = D if D == B else E
                e[1] = B if (D == B and E != C) or (B == F and E != A) else E
                e[2] = F if B == F else E
                e[3] = D if (D == B and E != G) or (D == H and E != A) else E
                e[5] = F if (B == F and E != I) or (H == F and E != C) else E
                e[6] = D if D == H else E
                e[7] = H if (D == H and E != I) or (H == F and E != G) else E
                e[8] = F if H == F else E
            for k in range(9):
                o[3 * y + k // 3][3 * x + k % 3] = e[k]
    return o

DARK = set('Kk')

def form(g):
    """thin the outer outline, then give every pixel a tone"""
    h, w = len(g), len(g[0])
    at = lambda y, x: g[y][x] if 0 <= y < h and 0 <= x < w else '.'
    N4 = ((0, 1), (0, -1), (1, 0), (-1, 0))
    N8 = N4 + ((1, 1), (1, -1), (-1, 1), (-1, -1))
    # outline pixels next to the outside stay; the thick dark band the
    # enlarging leaves behind them turns into the colour they hold.
    isfill = lambda c: c != '.' and c not in DARK
    edge = [[g[y][x] in DARK and any(at(y + dy, x + dx) == '.' for dy, dx in N8)
             for x in range(w)] for y in range(h)]
    near = [[any(0 <= y + dy < h and 0 <= x + dx < w and edge[y + dy][x + dx]
                 for dy in range(-2, 3) for dx in range(-2, 3))
             for x in range(w)] for y in range(h)]
    soft = [[False] * w for _ in range(h)]
    def fillnb(gg, y, x):
        cols = [gg[y + dy][x + dx] for dy, dx in N4
                if 0 <= y + dy < h and 0 <= x + dx < w and isfill(gg[y + dy][x + dx])]
        return max(set(cols), key=cols.count) if cols else None
    for _ in range(2):
        g2 = [r[:] for r in g]
        for y in range(h):
            for x in range(w):
                if g[y][x] in DARK and not edge[y][x] and near[y][x]:
                    c = fillnb(g, y, x)
                    if c:
                        g2[y][x] = c
        g = g2
    at = lambda y, x: g[y][x] if 0 <= y < h and 0 <= x < w else '.'
    # heights: distance to the outside, and a little to the edge of
    # each patch of one colour, so parts read as separate forms
    INF = 99
    def dist(inside):
        d = [[0 if not inside(y, x) else INF for x in range(w)] for y in range(h)]
        for _ in range(2):
            for y in range(h):
                for x in range(w):
                    if d[y][x]:
                        d[y][x] = min(d[y][x], (d[y - 1][x] if y else 0) + 1, (d[y][x - 1] if x else 0) + 1)
            for y in range(h - 1, -1, -1):
                for x in range(w - 1, -1, -1):
                    if d[y][x]:
                        d[y][x] = min(d[y][x], (d[y + 1][x] if y < h - 1 else 0) + 1,
                                      (d[y][x + 1] if x < w - 1 else 0) + 1)
        return d
    sil = dist(lambda y, x: g[y][x] != '.')
    pat = [[0] * w for _ in range(h)]
    for y in range(h):
        for x in range(w):
            c = g[y][x]
            if c == '.' or c in DARK:
                continue
            m = INF
            for r in range(1, 4):
                if any(at(y + dy * r, x + dx * r) != c for dy, dx in N4):
                    m = r; break
            pat[y][x] = min(m, 4)
    H = [[min(sil[y][x], 7) * 0.6 + pat[y][x] * 0.8 if g[y][x] != '.' else 0
          for x in range(w)] for y in range(h)]
    hh = lambda y, x: H[y][x] if 0 <= y < h and 0 <= x < w else 0
    lx, ly, lz = -0.55, -0.65, 0.52
    out = []
    for y in range(h):
        row = []
        for x in range(w):
            c = g[y][x]
            if c == '.':
                row.append('..'); continue
            if c in DARK and any(at(y + dy, x + dx) == '.' for dy, dx in N8):
                # the outline takes the colour of what it holds
                cols = [at(y + dy, x + dx) for dy, dx in N8]
                cols = [k for k in cols if k != '.' and k not in DARK]
                row.append((max(set(cols), key=cols.count) if cols else c) + '0'); continue
            if c in DARK:
                row.append(c + '3'); continue
            nx = (hh(y, x - 1) - hh(y, x + 1)) * 0.5
            ny = (hh(y - 1, x) - hh(y + 1, x)) * 0.5
            l = (nx * nx + ny * ny + 1) ** 0.5
            d = (-nx * lx - ny * ly + lz) / l      # normal (-nx,-ny,1) . light
            # light at the top, dark at the bottom of the whole figure
            d += 0.12 * (1 - 2 * y / h)
            # a bright rim where the upper left edge meets the outside
            rim = sil[y][x] == 1 and (at(y - 1, x) in '.Kk' or at(y, x - 1) in '.Kk') and d > 0.45
            t = 5 if rim or d > 0.92 else 4 if d > 0.68 else 3 if d > 0.38 else 2 if d > 0.12 else 1
            if soft[y][x]:
                t = 1
            row.append(c + str(t))
        out.append(''.join(row))
    return out

def build(sprites):
    res = []
    for name, t, rows in sprites:
        g = [list(r) for r in rows]
        if len(rows) == 16:
            # big monsters (the capitals) three times, the rest twice
            g = scale3(g) if name.startswith('M_') else scale2(g)
        res.append((name, t, form(g)))
    return res

TONES = {'0': 0.42, '1': 0.62, '2': 0.80, '3': 1.0, '4': 1.15, '5': 1.32}

def tone_rgb(c, k):
    r, g, b, _ = PALETTE[c]
    f = TONES[k]
    if k == '0':    # outline: dark, toward a deep violet
        return (int(r * 0.30 + 14), int(g * 0.26 + 10), int(b * 0.32 + 22))
    if f < 1:       # shadows go cool
        return (int(r * f * 0.94), int(g * f * 0.97), min(255, int(b * f * 1.08 + 6)))
    if k == '5':    # highlights go warm
        return (min(255, int(r * f + 18)), min(255, int(g * f + 14)), min(255, int(b * f + 4)))
    return tuple(min(255, int(v * f)) for v in (r, g, b))

def write_c(built):
    out = ['/* generated by tools/hdsprites.py from tiles/art/hd_sprites.txt:',
           ' * the HD-2D look\'s colour sprites, original artwork. Two',
           ' * characters a pixel: the palette letter, then the tone, 0 for',
           ' * an outline and 1 to 5 from dark to bright (see hd2d.c) */',
           '#include "hd2d.h"', '',
           'const struct hd_palette hd_palette[] = {']
    for k, (r, g, b, glow) in sorted(PALETTE.items()):
        out.append(f"\t{{ '{k}', {r}, {g}, {b}, {glow} }},")
    out += ['\t{ 0, 0, 0, 0, 0 }', '};', '']
    for n, (name, t, rows) in enumerate(built):
        out.append(f'static const char a{n}[] =\t/* {name} */')
        for r in rows:
            out.append(f'\t"{r}"')
        out[-1] += ';'
    out += ['', 'const struct hd_art hd_art[] = {']
    for n, (name, t, rows) in enumerate(built):
        out.append(f'\t{{ {t}, {len(rows[0]) // 2}, {len(rows)}, a{n} }},\t/* {name} */')
    out += ['\t{ -1, 0, 0, 0 }', '};', '']
    open(os.path.join(ROOT, 'src', 'hd_sprites.c'), 'w').write('\n'.join(out))

def preview(built, path):
    from PIL import Image, ImageDraw
    s, cols, cw, chh = 3, 10, 48 * 3 + 8, 48 * 3 + 20
    rows = (len(built) + cols - 1) // cols
    im = Image.new('RGB', (cols * cw, rows * chh), (60, 64, 72))
    d = ImageDraw.Draw(im)
    for n, (name, t, art) in enumerate(built):
        h, w = len(art), len(art[0]) // 2
        ox = (n % cols) * cw + 4 + (48 - w) * s // 2
        oy = (n // cols) * chh + 4 + (48 - h) * s
        for y, r in enumerate(art):
            for x in range(w):
                c, k = r[2 * x], r[2 * x + 1]
                if c != '.':
                    d.rectangle([ox + x * s, oy + y * s, ox + x * s + s - 1, oy + y * s + s - 1],
                                fill=tone_rgb(c, k))
        d.text(((n % cols) * cw + 4, (n // cols) * chh + 48 * s + 6), name, fill=(220, 220, 220))
    im.save(path)

if __name__ == '__main__':
    sp = build(load())
    write_c(sp)
    if len(sys.argv) > 2 and sys.argv[1] == '--preview':
        preview(sp, sys.argv[2])
    print(f'{len(sp)} sprites')
