/*
 * c9gfx.h - tile and text screen for Umoria, after the C900 hi-res
 * display: 1024 x 800, one bit per pixel. Layout:
 *   map      24 x 19 tiles of 16x16 art drawn at 2x (768 x 608 pixels)
 *   panel    30 text columns at x = 784, 30 rows of 20 pixels
 *   messages 128 text columns under the map, 9 rows of 20 pixels
 *   page     instead of the map, an 80 x 24 text page (menus, stores,
 *            the character sheet), rows 24 pixels apart
 * The desktop build adds a toolbar strip under the C900 screen
 * (see gui.c) and shows the whole canvas in an SDL2 window.
 *
 * Copyright (C) 2026 Andrew Christison; GPL-3.0-or-later, like the Umoria sources.
 */
#ifndef C9GFX_H
#define C9GFX_H

/* the map view: 24 x 19 squares on the C900, more in a bigger window
 * (gx_mapw x gx_maph, set by gfx_sdl.c from the window size). Umoria
 * draws at most a 66 x 22 panel of the dungeon, so that is the limit.
 * The tiles are the 16 x 16 art at 2x on the C900 (gx_tilepx 32); larger
 * tiles (3x, 4x) show fewer squares, but never fewer than fill the
 * C900's 768 x 608 map area, which text pages need. */
#define GX_TILE_MIN	32
#define GX_TILE_MAX	64
#define GX_MAPW_MIN	((768 + GX_TILE - 1) / GX_TILE)	/* 24 */
#define GX_MAPH_MIN	((608 + GX_TILE - 1) / GX_TILE)	/* 19 */
#define GX_MAPW_MAX	66	/* SCREEN_WIDTH */
#define GX_MAPH_MAX	22	/* SCREEN_HEIGHT */
extern int gx_mapw, gx_maph, gx_tilepx;
#define GX_MAPW		gx_mapw
#define GX_MAPH		gx_maph
#define GX_PCOLS	30
#define GX_PROWS	30
#define GX_MCOLS	128
#define GX_MROWS	9
#define GX_PGCOLS	80
#define GX_PGROWS	24
#define GX_INVERSE	0x80	/* or into a text char for inverse video */

/* the C900 screen geometry, in canvas pixels. With the classic 24 x 19
 * map this is exactly the C900's 1024 x 800; a bigger map widens and
 * heightens the canvas, and the panel and messages move along with it. */
#define GX_TILE		gx_tilepx	/* map tile size on screen: 32, 48, 64 */
#define GX_PANEL_W	256	/* the panel's strip right of the map */
#define GX_LOWER_H	192	/* the message area under the map */
#define GX_BAR_H	80	/* desktop toolbar under the C900 screen */
#define GX_MAP_PX_W	(GX_MAPW * GX_TILE)	/* 768 */
#define GX_MAP_PX_H	(GX_MAPH * GX_TILE)	/* 608 */
#define GX_W		(GX_MAP_PX_W + GX_PANEL_W)	/* 1024 */
#define GX_C900_H	(GX_MAP_PX_H + GX_LOWER_H)	/* 800 */
#define GX_H		(GX_C900_H + GX_BAR_H)
#define GX_CLASSIC_W	(24 * 32 + GX_PANEL_W)			/* 1024 */
#define GX_CLASSIC_H	(19 * 32 + GX_LOWER_H + GX_BAR_H)	/* 880 */
/* the canvas buffers: 66 squares across at 32, 22 down at 64 */
#define GX_W_MAX	(GX_MAPW_MAX * GX_TILE_MIN + GX_PANEL_W)
#define GX_H_MAX	(GX_MAPH_MAX * GX_TILE_MAX + GX_LOWER_H + GX_BAR_H)
/* the most squares across that fit those buffers at this tile size */
#define GX_MAPW_LIM	((GX_W_MAX - GX_PANEL_W) / GX_TILE < GX_MAPW_MAX ? \
			    (GX_W_MAX - GX_PANEL_W) / GX_TILE : GX_MAPW_MAX)
#define GX_PANEL_X	(GX_MAP_PX_W + 16)	/* 784 */
#define GX_PANEL_Y	8
#define GX_MSG_Y	(GX_MAP_PX_H + 12)	/* 620 */
#define GX_ROW_PITCH	20
#define GX_PG_X		64
#define GX_PG_Y		16
#define GX_PG_PITCH	24

/* the C900 interface, unchanged */
int gx_open(void);
void gx_close(void);
void gx_tile(int x, int y, int tile);
void gx_panel(int row, int col, const char *s);
void gx_msg(int row, int col, const char *s);
void gx_clrpanel(void);
void gx_clrmsg(void);
void gx_flush(void);
void gx_redraw(void);
void gx_page(int on);
void gx_ptext(int row, int col, const char *s);

/* desktop additions: drawing on the canvas, for the GUI overlay */
void gx_fill(int x, int y, int w, int h, int v);
void gx_xor(int x, int y, int w, int h);
void gx_frame(int x, int y, int w, int h);
void gx_text(int x, int y, const char *s, int inverse);
void gx_toggle_fullscreen(void);
void gx_zoom(int d);		/* +1 bigger tiles, -1 more map, 0 reset */
void gx_tint(void);		/* the next phosphor colour */
void gx_resize_window(int w, int h);	/* for the scripted tests */
void gx_present(void);
int gx_save(const char *path);	/* PGM of the canvas, for tests */

/* the M map of the whole level, drawn as pictures in place of the
 * C900 screen: one square per cell of the level (up to 198 x 66),
 * each a tile number from tiles.h. Small squares are drawn as simple
 * symbols (solid walls, a dot for floor, triangles for stairs...),
 * squares of 16 pixels or more as the tile art itself. */
#define GX_LM_W		198	/* MAX_WIDTH */
#define GX_LM_H		66	/* MAX_HEIGHT */
void gx_levelmap(int w, int h, const char *title);	/* w 0: off */
void gx_lmcell(int y, int x, int tile);
int gx_lm_cell(int px, int py, int *y, int *x);	/* canvas -> level */
int gx_lm_rect(int y, int x, int *px, int *py);	/* -> its square's size */

/* the HD-2D look (hd2d.h): what is known about each map square, and
 * where the map is in the level; F8 switches to the classic screen */
struct hd_view;
void gx_hdmargins(int *ml, int *mt, int *mr, int *mb);
void gx_hdcell(int x, int y, int tile, int flags);	/* x from -ml */
int gx_pick(int px, int py, int *tx, int *ty);	/* canvas -> map square */
void gx_cellpos(int tx, int ty, int *px, int *py);	/* its middle */
void gx_hover(int tx, int ty);		/* the square under the mouse */
void gx_trail(int tx, int ty);		/* a dot on the way a walk would go */
void gx_dim(int x, int y, int w, int h);	/* grey out: a button that's off */
extern int gx_welcomed;			/* the quick guide has been shown */
void gx_welcome_seen(void);
void gx_view(const struct hd_view *v);
void gx_stats(int chp, int mhp, int cmana, int mmana);	/* for the HD look's bars */
void gx_look(void);
int gx_animating(void);

/* io_desk.c: paint the game screen again, without showing it */
void io_repaint(void);

#endif
