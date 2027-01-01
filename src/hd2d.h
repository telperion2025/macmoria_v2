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
 * Copyright (C) 2026 Andrew Christison; GPL-3.0-or-later, like the Umoria sources.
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
#define HD_ROAD		32	/* a road or path, in the town */

struct hd_view {
	int town;		/* the town level */
	int night;		/* the town at night */
	int depth;		/* dungeon level, 0 in the town */
	int wx0, wy0;		/* level square of map square 0, 0 */
	int ww, wh;		/* the level's size */
	int light;		/* the player's light radius (0: none) */
};

/* one frame: the visible map is mapw x maph squares of tile pixels,
 * but tiles[] and flags[] hold ml, mt, mr, mb more squares round it,
 * because the tilted camera sees a little past the map's edges at the
 * top. Rows are rowlen bytes. */
struct hd_frame {
	int mapw, maph, tile;
	int ml, mt, mr, mb;
	const unsigned char *tiles, *flags;
	int rowlen;
	int hover_x, hover_y;	/* the map square under the mouse, or -1 */
	int ntrail;		/* the way a walk there would go: squares */
	const short *trail;	/* x, y pairs, map squares */
	unsigned ms;		/* the time: flicker, dust, embers */
};

/* the squares needed round a mapw x maph map */
void hd_margins(int mapw, int maph, int *ml, int *mt, int *mr, int *mb);

/* draw the map into out (ARGB, stride in pixels): mapw x tile wide */
void hd_render(uint32_t *out, int stride, const struct hd_frame *f,
    const struct hd_view *v);

/* the camera: the map square under pixel px, py of the map (0 if
 * none), and the pixel at the middle of square tx, ty */
int hd_pick(int mapw, int maph, int tile, int px, int py, int *tx, int *ty);
void hd_cellpos(int mapw, int maph, int tile, int tx, int ty, int *px, int *py);

/* the colour sprites (hd_sprites.c, made by tools/hdsprites.py) */
struct hd_palette { char c; unsigned char r, g, b, glow; };
struct hd_art { int tile, w, h; const char *px; };	/* 2 chars a pixel */
extern const struct hd_palette hd_palette[];
extern const struct hd_art hd_art[];


#endif
