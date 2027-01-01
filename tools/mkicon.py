#!/usr/bin/env python3
# Copyright (c) 2026 Andrew Christison. GPL version 3 or later, see COPYING.
"""Draw the MacMoria app icon from the game's own tile art.

usage: mkicon.py OUT.icns [PREVIEW.png]

The icon is a small monitor showing the player facing a dragon, drawn
from tiles/art in amber phosphor, as the game shows them. Needs Pillow.
The .icns is written directly (PNG entries), so no macOS tools are
needed; the result is committed as macos/MacMoria.icns.
"""
import io, os, struct, sys
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
ART = os.path.join(HERE, '..', 'tiles', 'art')
INK = (255, 176, 0)          # the game's amber tint

def tile(name):
    for fn in sorted(os.listdir(ART)):
        if not fn.endswith('.txt'):
            continue
        rows, on = [], False
        for line in open(os.path.join(ART, fn)):
            line = line.rstrip('\n')
            if line.startswith('@'):
                if on:
                    break
                on = line[1:].strip() == name
            elif on and line and line[0] in '#.':
                rows.append(line[:16])
        if rows:
            return rows
    raise SystemExit('no tile ' + name)

def draw(size=1024):
    S = 1024
    img = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    # Apple's grid: an 824-pixel body centred on the 1024 canvas
    d.rounded_rectangle((100, 100, 924, 924), 185, fill=(58, 58, 62, 255))
    d.rounded_rectangle((112, 112, 912, 912), 175, fill=(86, 86, 92, 255))
    d.rounded_rectangle((170, 170, 854, 854), 90, fill=(8, 8, 6, 255))
    # the scene: the player facing a dragon
    scene = [['player', 'M_D']]
    px = 20
    tw = 16 * px
    w, h = tw * len(scene[0]), tw * len(scene)
    ox, oy = (S - w) // 2, (S - h) // 2 + 20
    glow = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    for r, row in enumerate(scene):
        for c, name in enumerate(row):
            t = tile(name)
            for y, bits in enumerate(t):
                for x, b in enumerate(bits):
                    if b == '#':
                        x0 = ox + c * tw + x * px
                        y0 = oy + r * tw + y * px
                        gd.rectangle((x0, y0, x0 + px - 3, y0 + px - 3),
                                     fill=INK + (255,))
    halo = glow.filter(ImageFilter.GaussianBlur(14))
    img = Image.alpha_composite(img, halo)
    img = Image.alpha_composite(img, glow)
    # faint scan lines across the screen
    sl = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    sd = ImageDraw.Draw(sl)
    for y in range(172, 852, 8):
        sd.line((172, y, 852, y), fill=(0, 0, 0, 70), width=2)
    mask = Image.new('L', (S, S), 0)
    ImageDraw.Draw(mask).rounded_rectangle((170, 170, 854, 854), 90, fill=255)
    img.paste(Image.alpha_composite(img, sl), (0, 0), mask)
    return img if size == S else img.resize((size, size), Image.LANCZOS)

def icns(img, path):
    entries = [(b'icp4', 16), (b'icp5', 32), (b'icp6', 64), (b'ic07', 128),
               (b'ic08', 256), (b'ic09', 512), (b'ic10', 1024),
               (b'ic11', 32), (b'ic12', 64), (b'ic13', 256), (b'ic14', 512)]
    body = b''
    for kind, n in entries:
        buf = io.BytesIO()
        img.resize((n, n), Image.LANCZOS).save(buf, 'PNG')
        data = buf.getvalue()
        body += kind + struct.pack('>I', len(data) + 8) + data
    with open(path, 'wb') as f:
        f.write(b'icns' + struct.pack('>I', len(body) + 8) + body)

if __name__ == '__main__':
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    big = draw()
    icns(big, sys.argv[1])
    if len(sys.argv) > 2:
        big.save(sys.argv[2])
