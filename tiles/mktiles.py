#!/usr/bin/env python3
# Copyright (c) 2026 Andrew Christison. GPL version 3 or later, see COPYING.
"""Build the Umoria C900 tile set from the text art in art/*.txt.

usage: mktiles.py OUTDIR [--preview]

Writes OUTDIR/font.bin (ASCII 0x20-0x7E, 16 bytes per 8x16 glyph, from
GNU Unifont, GPL-2.0-or-later), OUTDIR/tiles.bin (32 bytes per 16x16 tile, rows top to bottom,
two bytes per row, most significant bit = leftmost pixel, 1 = lit),
OUTDIR/tiles.h (a #define per tile number, for the game), and with
--preview OUTDIR/tilesheet.png and OUTDIR/mockup.png (a 1024x800
mock of the game screen, as the C900 hi-res display would show it).

All tile art is original to this port.
"""
import glob, os, random, sys

HERE = os.path.dirname(os.path.abspath(__file__))

# 8x6 shop sign icons placed on the store_frame at row 5, column 4
SIGNS = {
    'store_general': ['...##...', '..#..#..', '.######.', '#.#..#.#', '#......#', '.######.'],
    'store_armoury': ['########', '#.####.#', '#.#..#.#', '.#.##.#.', '..#..#..', '...##...'],
    'store_weapons': ['......##', '.....##.', '#..##...', '.###....', '.##.....', '#..#....'],
    'store_temple':  ['...#....', '..###...', '..#.##..', '.##.##..', '..###...', '.######.'],
    'store_alchemy': ['..####..', '...##...', '..#..#..', '.#.##.#.', '.######.', '..####..'],
    'store_magic':   ['...##...', '#..##..#', '.######.', '..####..', '.##..##.', '#......#'],
    'store_black':   ['.######.', '#.#..#.#', '#.#..#.#', '.######.', '..#..#..', '..####..'],
    'store_home':    ['...##...', '..####..', '.######.', '..#..#..', '..#..#..', '..####..'],
}
STORE_ORDER = ['store_general', 'store_armoury', 'store_weapons', 'store_temple',
               'store_alchemy', 'store_magic', 'store_black', 'store_home']

def load():
    tiles = {}
    order = []
    for path in sorted(glob.glob(os.path.join(HERE, 'art', '*.txt'))):
        name, rows = None, []
        def done():
            if name is None:
                return
            if len(rows) != 16 or any(len(r) != 16 for r in rows):
                raise SystemExit(f'{path}: tile {name} is not 16x16 '
                                 f'({len(rows)} rows, widths {sorted(set(map(len, rows)))})')
            if name in tiles:
                raise SystemExit(f'{path}: duplicate tile {name}')
            tiles[name] = rows
            order.append(name)
        for ln in open(path):
            ln = ln.rstrip('\n')
            if ln.startswith('#') and not set(ln) <= set('#.'):
                continue
            if ln.startswith('@'):
                done()
                name, rows = ln[1:].strip(), []
            elif ln:
                rows.append(ln)
        done()
    frame = tiles.pop('store_frame')
    order.remove('store_frame')
    for s in STORE_ORDER:
        t = [list(r) for r in frame]
        for y, row in enumerate(SIGNS[s]):
            for x, c in enumerate(row):
                t[5 + y][4 + x] = c
        tiles[s] = [''.join(r) for r in t]
        order.append(s)
    return tiles, order

def pack(rows):
    out = bytearray()
    for r in rows:
        v = int(r.replace('#', '1').replace('.', '0'), 2)
        out += bytes([v >> 8, v & 255])
    return bytes(out)

def unifont():
    """ASCII 0x20-0x7E from GNU Unifont (GPL-2.0-or-later): 16 bytes each."""
    rows = {}
    for ln in open(os.path.join(HERE, 'art', 'unifont-ascii.hex')):
        if ln.startswith('#') or ':' not in ln:
            continue
        code, hexs = ln.strip().split(':')
        rows[int(code, 16)] = bytes.fromhex(hexs)
    missing = [c for c in range(32, 127) if c not in rows]
    if missing:
        raise SystemExit(f'unifont-ascii.hex lacks {missing}')
    return b''.join(rows[c] for c in range(32, 127))

def font8x16():
    from PIL import Image
    data = unifont()
    glyphs = {}
    for c in range(32, 127):
        im = Image.new('1', (8, 16), 0)
        for y in range(16):
            b = data[(c - 32)*16 + y]
            for x in range(8):
                if b & (0x80 >> x):
                    im.putpixel((x, y), 1)
        glyphs[chr(c)] = im
    return glyphs

def preview(tiles, order, out):
    from PIL import Image, ImageDraw
    glyphs = font8x16()
    def text(im, x, y, s, inv=False):
        for i, ch in enumerate(s):
            g = glyphs.get(ch, glyphs['?'])
            if inv:
                im.paste(1, (x + 8*i, y, x + 8*i + 8, y + 16))
                im.paste(0, (x + 8*i, y), mask=g)
            else:
                im.paste(1, (x + 8*i, y), mask=g)
    def tile(im, name, x, y, scale=2):
        for ty, row in enumerate(tiles[name]):
            for tx, c in enumerate(row):
                if c == '#':
                    im.paste(1, (x + tx*scale, y + ty*scale,
                                 x + tx*scale + scale, y + ty*scale + scale))
    # tile sheet: 8 per row, 32x32 cells with a 12-char label
    cols, cw, ch = 8, 128, 56
    rows = (len(order) + cols - 1) // cols
    sheet = Image.new('1', (cols*cw, rows*ch + 24), 0)
    text(sheet, 8, 4, f'Umoria C900 tile set: {len(order)} original 16x16 tiles, shown at 2x')
    for i, name in enumerate(order):
        x, y = (i % cols)*cw, (i // cols)*ch + 24
        tile(sheet, name, x + 48, y + 2)
        text(sheet, x + 4 + max(0, (15 - len(name[:15]))*4), y + 36, name[:15])
    sheet.convert('L').save(os.path.join(out, 'tilesheet.png'))

    # mock game screen, 1024x800: 24x19 map at 32 px, panel, messages
    W, H = 1024, 800
    im = Image.new('1', (W, H), 0)
    MW, MH = 24, 19
    r = random.Random(900)
    grid = [['granite']*MW for _ in range(MH)]
    def room(x0, y0, x1, y1, lit=True):
        for y in range(y0, y1+1):
            for x in range(x0, x1+1):
                grid[y][x] = 'floor' if lit else 'floor_dark'
    room(2, 2, 10, 8)
    room(14, 3, 21, 9)
    room(4, 12, 19, 16, lit=False)
    for x in range(10, 15):
        grid[5][x] = 'floor_dark'
    for y in range(8, 13):
        grid[y][7] = 'floor_dark'
    for y in range(9, 13):
        grid[y][17] = 'floor_dark'
    grid[5][11] = 'door_open'
    grid[10][7] = 'door_closed'
    grid[11][17] = 'door_broken'
    for x in range(MW):
        for y in range(MH):
            if grid[y][x] == 'granite':
                v = r.random()
                if v < .08: grid[y][x] = 'magma'
                elif v < .13: grid[y][x] = 'quartz'
    grid[1][13] = 'vein_treasure'
    things = {(5, 4): 'player', (8, 3): 'm_o', (9, 6): 'm_k', (19, 5): 'M_T',
              (16, 7): 'potion', (20, 8): 'stairs_down', (3, 7): 'scroll',
              (17, 4): 'sword', (12, 14): 'm_r', (6, 15): 'chest', (15, 13): 'rubble',
              (9, 14): 'trap', (18, 15): 'gold', (3, 3): 'stairs_up', (13, 5): 'm_b',
              (21, 3): 'm_j', (10, 13): 'm_w'}
    # as in the game, only walls next to explored floor are known
    open_ = lambda c: c.startswith(('floor', 'door'))
    def known(x, y):
        if open_(grid[y][x]):
            return True
        return any(0 <= x+dx < MW and 0 <= y+dy < MH and open_(grid[y+dy][x+dx])
                   for dx in (-1, 0, 1) for dy in (-1, 0, 1))
    for y in range(MH):
        for x in range(MW):
            if known(x, y) or (x, y) in things:
                tile(im, things.get((x, y), grid[y][x]), x*32, y*32)
    # panel at x 784..1023, 15 px border
    px = 24*32 + 16
    im.paste(1, (24*32 + 4, 0, 24*32 + 6, 19*32))
    lines = [('Tirwen', True), ('Human Ranger', False), ('Swordsman', False), ('', False),
             ('LEV      12', False), ('EXP    2340', False), ('MANA  14/20', False),
             ('HP    61/88', False), ('AC        24', False), ('GOLD   1206', False), ('', False),
             ('STR   18/40', False), ('INT      12', False), ('WIS      10', False),
             ('DEX      17', False), ('CON      16', False), ('CHR       9', False), ('', False),
             ('Depth 450 ft', False), ('', False), ('Wielding', True), (' Long Sword', False),
             (' (2d5) (+3,+4)', False), ('Wearing', True), (' Soft Leather', False),
             (' Armour [8,+2]', False), (' Leather Shield', False)]
    for i, (s, inv) in enumerate(lines):
        text(im, px, 8 + 22*i, s, inv)
    # message log under the map
    im.paste(1, (0, 19*32 + 4, W, 19*32 + 6))
    msgs = ['You have no more Flasks of Oil.',
            'The Cave Orc misses you.  The Cave Orc hits you.',
            'You hit the Cave Orc.  You have slain the Cave Orc.',
            'You see a Large Kobold.  It is unhurt.',
            'You feel something roll beneath your feet.',
            '-more-']
    for i, s in enumerate(msgs):
        text(im, 8, 19*32 + 14 + 22*i, s, inv=(s == '-more-'))
    im.convert('L').save(os.path.join(out, 'mockup.png'))

def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    tiles, order = load()
    with open(os.path.join(out, 'tiles.bin'), 'wb') as f:
        for n in order:
            f.write(pack(tiles[n]))
    with open(os.path.join(out, 'tiles.h'), 'w') as f:
        f.write('/* generated by tools/umoria/mktiles.py: tile numbers in tiles.bin */\n')
        for i, n in enumerate(order):
            f.write(f'#define T_{n.upper() if not n.startswith(("m_", "M_")) else n}\t{i}\n')
        f.write(f'#define T_COUNT\t{len(order)}\n')
        # monster symbol -> tile, for the front end (128 entries)
        idx = {n: i for i, n in enumerate(order)}
        tab = []
        for c in range(128):
            ch = chr(c)
            n = ('m_' + ch) if ch.islower() else ('M_' + ch) if ch.isupper() else \
                {',': 'm_mushroom', '$': 'm_coins', '@': 'player'}.get(ch)
            tab.append(idx.get(n, idx['misc']))
        f.write('#define T_MONTAB { \\\n')
        for i in range(0, 128, 16):
            f.write('\t' + ', '.join(str(v) for v in tab[i:i+16]) +
                    (', \\\n' if i < 112 else ' }\n'))
    with open(os.path.join(out, 'font.bin'), 'wb') as f:
        f.write(unifont())
    print(f'{len(order)} tiles, {32*len(order)} bytes; font.bin 1520 bytes')
    if '--preview' in sys.argv:
        preview(tiles, order, out)

if __name__ == '__main__':
    main()
