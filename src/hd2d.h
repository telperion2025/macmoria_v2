/*
 * hd2d.h - the HD-2D look: the map drawn as a lit diorama. Pixel-art
 * tiles and sprites with normal maps, raised walls, a flickering torch
 * with line-of-sight shadows, cast sprite shadows, sun and moon light in
 * the town, glowing minerals and runes, bloom, a tilt-shift depth of
 * field, drifting dust and embers. All drawn in software, so it works
 * the same on every system and in the headless tests.
 *
 * The renderer knows nothing of SDL or of Umoria: gfx_sdl.c hands it
 * the map's tiles and what io_desk.c says about each square.
 *
 * Copyright (C) 2026; GPL-3.0-or-later, like the Umoria sources.
 */
#ifndef HD2D_H
#define HD2D_H

#include <stdint.h>

/* what is known about a map square (io_desk.c) */
#define HD_PL		1	/* lit for good: a lit room, the town by day */
#define HD_TL		2	/* lit by the player's light just now */
#define HD_FM		4	/* remembered */
#define HD_ROOM		8	/* part of a room */
#define HD_IN		16	/* inside the level */

struct hd_view {
	int town;		/* the town level */
	int night;		/* the town at night */
	int depth;		/* dungeon level, 0 in the town */
	int wx0, wy0;		/* level square of map square 0, 0 */
	int ww, wh;		/* the level's size */
	int light;		/* the player's light radius (0: none) */
};

/* draw a mapw x maph map with tile px squares into out (ARGB, stride
 * in pixels). tiles and flags are rows of rowlen bytes. ms is the time
 * in milliseconds, which drives the flicker, the dust and the embers. */
void hd_render(uint32_t *out, int stride, int mapw, int maph, int tile,
    const unsigned char *tiles, const unsigned char *flags, int rowlen,
    const struct hd_view *v, unsigned ms);

/* the colour sprites (hd_sprites.c, made by tools/hdsprites.py) */
struct hd_palette { char c; unsigned char r, g, b, glow; };
struct hd_art { int tile; const char *rows[16]; };
extern const struct hd_palette hd_palette[];
extern const struct hd_art hd_art[];

/* the screen row (in squares, may be fractional) the view is focused
 * on, after hd_render: the player's, else the middle */
float hd_focus_row(void);

#endif
