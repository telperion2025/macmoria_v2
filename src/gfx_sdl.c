/*
 * gfx_sdl.c - the C900 tile and text screen (c9gfx.h) in an SDL2 window.
 *
 * The canvas is drawn exactly as c9gfx.c draws the C900's 1024x800
 * monochrome bitmap: the same tile art at 2x, the same 8x16 font, the
 * same positions and rules. Under it is the desktop toolbar strip,
 * which gui.c draws through the overlay calls. SDL scales the canvas
 * to the window by whole multiples, with nearest-neighbour sampling, so
 * the 1-bit art stays crisp.
 *
 * The map view grows with the window. The scale is the largest whole
 * multiple at which the classic C900 canvas fits; whatever room is left
 * at that scale shows more squares, a whole tile at a time, up to the
 * 66 x 22 that Umoria draws. A window at the classic size (or smaller)
 * is the C900 screen, pixel for pixel.
 * MACMORIA_MAP=COLSxROWS fixes the map size instead (used by the tests).
 *
 * Zooming out (gx_zoom, Ctrl/Cmd and minus) uses a smaller whole scale
 * than that, so a high-DPI screen can show the whole 66 x 22 panel with
 * smaller tiles. A window smaller than the classic canvas is scaled
 * down smoothly, since dropping rows of pixels garbles the text.
 *
 * Copyright (C) 2026 Andrew Christison; GPL-3.0-or-later, like the Umoria sources.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <SDL.h>
#include "c9gfx.h"
#include "hd2d.h"
#include "tiles.h"

extern const int mm_ntiles;
extern const unsigned char mm_tiles[];
extern const unsigned char mm_font[];
void gui_overlay(void);		/* gui.c */

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
int gx_mapw = 24, gx_maph = 19, gx_tilepx = GX_TILE_MIN;
static int laid_tile = GX_TILE_MIN;	/* the tile size the texture is for */

static unsigned char fb[GX_H_MAX][GX_W_MAX];	/* 0 or 1; GX_W x GX_H used */
static Uint32 rgba[GX_H_MAX * GX_W_MAX];
static int fixed_map;		/* MACMORIA_MAP set: don't follow the window */
static int zoom_out;		/* scale steps below the largest that fits */
static int fixed_w = 24, fixed_h = 19;	/* the squares MACMORIA_MAP asked for */

static unsigned char mapt[GX_MAPH_MAX][GX_MAPW_MAX];
/* the HD map: the squares of the map and round it (hd_margins) */
#define HD_ML	16
#define HD_MT	4
static unsigned char hdt[GX_MAPH_MAX + 8][GX_MAPW_MAX + 2 * HD_ML];
static unsigned char hdf[GX_MAPH_MAX + 8][GX_MAPW_MAX + 2 * HD_ML];
static int hover_x = -1, hover_y = -1;
#define TRAIL_MAX 256
static short trail[2 * TRAIL_MAX];
static int ntrail;
int gx_welcomed;
static int lm_w;		/* the level map's width; 0: not showing */
static struct hd_view hdv;

/* the look: the HD-2D diorama, or the C900's 1-bit screen */
static int classic;
/* while the overlay draws over the HD map: which pixels it touched */
static unsigned char touched[GX_H_MAX][GX_W_MAX];
static int marking;
static char ptext[GX_PROWS][GX_PCOLS];
static char mtext[GX_MROWS][GX_MCOLS];
static char pgtext[GX_PGROWS][GX_PGCOLS];
static int pgmode;

/* the phosphor: white like the C900 monitor, or green or amber */
static const struct { const char *name; Uint32 ink; } tints[] = {
	{ "white", 0xFFE8E8E8u }, { "green", 0xFF33FF66u },
	{ "amber", 0xFFFFB000u },
};
#define NTINTS	(int)(sizeof tints / sizeof tints[0])
static int tint;
#define INK	(classic ? tints[tint].ink : 0xFFEFE6D0u)
#define PAPER	(classic ? 0xFF000000u : 0xFF12151Fu)
#define RULE	0xFFB8955Au	/* gold rules between the parts, HD look */

/* ---------------------------------------------------------------- */
/* settings kept between games: the phosphor, the tile size and zoom */

char *mm_file();	/* sys.c */

static void load_settings(void)
{
	FILE *f = fopen(mm_file("settings"), "r");
	char k[32], v[32];
	int i;

	if (f == NULL)
		return;
	while (fscanf(f, "%31s %31s", k, v) == 2) {
		if (!strcmp(k, "tint"))
			for (i = 0; i < NTINTS; i++)
				if (!strcmp(v, tints[i].name))
					tint = i;
		if (!strcmp(k, "tile") && (atoi(v) == 32 || atoi(v) == 48 ||
		    atoi(v) == 64))
			gx_tilepx = atoi(v);
		if (!strcmp(k, "zoomout") && atoi(v) >= 0 && atoi(v) < 8)
			zoom_out = atoi(v);
		if (!strcmp(k, "look"))
			classic = !strcmp(v, "classic");
		if (!strcmp(k, "welcomed"))
			gx_welcomed = atoi(v) != 0;
	}
	fclose(f);
}

static void save_settings(void)
{
	FILE *f = fopen(mm_file("settings"), "w");

	if (f == NULL)
		return;
	fprintf(f, "tint %s\ntile %d\nzoomout %d\nlook %s\nwelcomed %d\n",
	    tints[tint].name, gx_tilepx, zoom_out, classic ? "classic" : "hd",
	    gx_welcomed);
	fclose(f);
	if (getenv("MACMORIA_TRACE"))
		fprintf(stderr, "[settings] tint %s, tile %d, zoom out %d, look %s\n",
		    tints[tint].name, gx_tilepx, zoom_out, classic ? "classic" : "hd");
}

/* the quick guide (gui.c) has been shown: not again at the next start */
void gx_welcome_seen(void)
{
	gx_welcomed = 1;
	save_settings();
}

/* switch between the HD-2D look and the classic C900 screen */
void gx_look(void)
{
	classic = !classic;
	save_settings();
	gx_present();
}

/* is the picture moving (flicker, dust), so worth drawing again? Not
 * while the player is in another app: the window may be hidden behind
 * it, and drawing the HD look costs a laptop's battery */
int gx_animating(void)
{
	Uint32 f;

	if (classic || win == NULL)
		return 0;
	f = SDL_GetWindowFlags(win);
	return !(f & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) &&
	    (f & SDL_WINDOW_INPUT_FOCUS);
}

void gx_tint(void)
{
	tint = (tint + 1) % NTINTS;
	save_settings();
	gx_present();
}

static int clamp(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* the largest whole scale at which the classic canvas fits w x h */
static int fit_scale(int w, int h)
{
	int s = 1;

	while (GX_CLASSIC_W * (s + 1) <= w && GX_CLASSIC_H * (s + 1) <= h)
		s++;
	return s;
}

/* the map size that fills w x h canvas pixels */
static void map_for(int w, int h, int *mw, int *mh)
{
	*mw = clamp((w - GX_PANEL_W) / GX_TILE, GX_MAPW_MIN, GX_MAPW_LIM);
	*mh = clamp((h - GX_LOWER_H - GX_BAR_H) / GX_TILE,
	    GX_MAPH_MIN, GX_MAPH_MAX);
}

/* use a mw x mh map; returns 0, or -1 if the texture can't be made */
static int set_map(int mw, int mh)
{
	if (tex != NULL && mw == gx_mapw && mh == gx_maph &&
	    laid_tile == gx_tilepx)
		return 0;
	gx_mapw = mw;
	gx_maph = mh;
	laid_tile = gx_tilepx;
	memset(mapt, 0, sizeof mapt);
	memset(hdt, 0, sizeof hdt);
	memset(hdf, 0, sizeof hdf);
	if (ren == NULL)
		return 0;
	if (tex)
		SDL_DestroyTexture(tex);
	tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
	    SDL_TEXTUREACCESS_STREAMING, GX_W, GX_H);
	SDL_RenderSetLogicalSize(ren, GX_W, GX_H);
	return tex == NULL ? -1 : 0;
}

/* after the window changes size: show as many squares as now fit */
static void relayout(void)
{
	int ow, oh, s, mw, mh;

	if (fixed_map || SDL_GetRendererOutputSize(ren, &ow, &oh) != 0)
		return;
	s = fit_scale(ow, oh) - zoom_out;
	if (s < 1)
		s = 1;
	map_for(ow / s, oh / s, &mw, &mh);
	if (mw == gx_mapw && mh == gx_maph && laid_tile == gx_tilepx)
		return;
	if (set_map(mw, mh) < 0) {
		/* no texture that big: stay at the C900 size from now on */
		fixed_map = 1;
		set_map(GX_MAPW_MIN, GX_MAPH_MIN);
	}
	io_repaint();
}

int gx_open(void)
{
	SDL_DisplayMode dm;
	int scale = 1, mw = GX_MAPW_MIN, mh = GX_MAPH_MIN, ew, eh;
	int room_w = 1 << 15, room_h = 1 << 15;	/* the desktop, less margins */
	const char *e = getenv("MACMORIA_MAP");

	SDL_SetMainReady();
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0)
		return -1;
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
	load_settings();
	if (SDL_GetDesktopDisplayMode(0, &dm) == 0) {
		room_w = dm.w - 64;
		room_h = dm.h - 96;
	}
	if (e != NULL && sscanf(e, "%dx%d", &ew, &eh) == 2) {
		fixed_map = 1;
		mw = fixed_w = clamp(ew, GX_MAPW_MIN, GX_MAPW_MAX);
		mh = fixed_h = clamp(eh, GX_MAPH_MIN, GX_MAPH_MAX);
	} else if (room_w < (1 << 15)) {
		/* as big a window as the desktop has room for */
		scale = fit_scale(room_w, room_h) - zoom_out;
		if (scale < 1)
			scale = 1;
		map_for(room_w / scale, room_h / scale, &mw, &mh);
	}
	gx_mapw = mw = clamp(mw, GX_MAPW_MIN, GX_MAPW_LIM);
	gx_maph = mh = clamp(mh, GX_MAPH_MIN, GX_MAPH_MAX);
	win = SDL_CreateWindow("MacMoria", SDL_WINDOWPOS_CENTERED,
	    SDL_WINDOWPOS_CENTERED, GX_W * scale, GX_H * scale,
	    SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
	if (win == NULL)
		return -1;
	ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_PRESENTVSYNC);
	if (ren == NULL)
		ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
	if (ren == NULL)
		return -1;
	SDL_RenderSetIntegerScale(ren, SDL_TRUE);
	/* no smaller than the C900 screen, where the desktop has room */
	SDL_SetWindowMinimumSize(win,
	    GX_CLASSIC_W <= room_w ? GX_CLASSIC_W : GX_CLASSIC_W / 2,
	    GX_CLASSIC_H <= room_h ? GX_CLASSIC_H : GX_CLASSIC_H / 2);
	if (set_map(mw, mh) < 0) {
		/* no texture that big (an old GPU): the C900 size, fixed */
		fixed_map = 1;
		if (set_map(GX_MAPW_MIN, GX_MAPH_MIN) < 0)
			return -1;
		SDL_SetWindowSize(win, GX_W * scale, GX_H * scale);
	}
	SDL_StartTextInput();
	gx_clrpanel();
	gx_clrmsg();
	return 0;
}

void gx_close(void)
{
	if (tex) SDL_DestroyTexture(tex);
	if (ren) SDL_DestroyRenderer(ren);
	if (win) SDL_DestroyWindow(win);
	tex = NULL; ren = NULL; win = NULL;
	SDL_Quit();
}

/* one ladder of sizes: zooming in first undoes any zoom out, then makes
 * the tiles bigger (3x, 4x art) with the text as it is; zooming out
 * first makes them smaller again, then uses a smaller whole scale for
 * everything, to show more of the map */
void gx_zoom(int d)
{
	int ow, oh, s;

	if (ren == NULL || SDL_GetRendererOutputSize(ren, &ow, &oh) != 0)
		return;
	s = fit_scale(ow, oh);
	if (d == 0) {
		zoom_out = 0;
		gx_tilepx = GX_TILE_MIN;
	} else if (d > 0) {
		if (zoom_out > 0)
			zoom_out--;
		else if (gx_tilepx < GX_TILE_MAX)
			gx_tilepx += 16;
	} else {
		if (gx_tilepx > GX_TILE_MIN)
			gx_tilepx -= 16;
		else if (zoom_out < s - 1)
			zoom_out++;
	}
	/* a fixed map keeps its squares; only the tiles change */
	if (fixed_map && set_map(clamp(fixed_w, GX_MAPW_MIN, GX_MAPW_LIM),
	    clamp(fixed_h, GX_MAPH_MIN, GX_MAPH_MAX)) < 0) {
		gx_tilepx = GX_TILE_MIN;	/* no texture that big */
		set_map(clamp(fixed_w, GX_MAPW_MIN, GX_MAPW_LIM),
		    clamp(fixed_h, GX_MAPH_MIN, GX_MAPH_MAX));
	}
	save_settings();
	io_repaint();
	gx_present();
}

void gx_toggle_fullscreen(void)
{
	Uint32 f = SDL_GetWindowFlags(win);

	SDL_SetWindowFullscreen(win,
	    (f & SDL_WINDOW_FULLSCREEN_DESKTOP) ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
}

void gx_resize_window(int w, int h)
{
	SDL_SetWindowSize(win, w, h);
}

void gx_redraw(void) { }

void gx_tile(int x, int y, int t)
{
	if (x >= 0 && y >= 0 && x < GX_MAPW && y < GX_MAPH)
		mapt[y][x] = (unsigned char)t;
}

void gx_hdmargins(int *ml, int *mt, int *mr, int *mb)
{
	hd_margins(GX_MAPW, GX_MAPH, ml, mt, mr, mb);
	if (*ml > HD_ML) *ml = HD_ML;
	if (*mr > HD_ML) *mr = HD_ML;
	if (*mt > HD_MT) *mt = HD_MT;
	if (*mb > HD_MT) *mb = HD_MT;
}

/* square x, y of the map (x from -ml, y from -mt) for the HD look */
void gx_hdcell(int x, int y, int tile, int flags)
{
	int ml, mt, mr, mb;

	gx_hdmargins(&ml, &mt, &mr, &mb);
	x += ml;
	y += mt;
	if (x >= 0 && y >= 0 && x < GX_MAPW + ml + mr && y < GX_MAPH + mt + mb) {
		hdt[y][x] = (unsigned char)tile;
		hdf[y][x] = (unsigned char)flags;
	}
}

void gx_view(const struct hd_view *v)
{
	hdv = *v;
}

/* is the HD map showing (not a text page, the level map or the C900) */
static int hd_map(void)
{
	return !classic && !pgmode && !lm_w;
}

/* the map square under canvas pixel px, py; 0 if none */
int gx_pick(int px, int py, int *tx, int *ty)
{
	if (px < 0 || py < 0 || px >= GX_MAP_PX_W || py >= GX_MAP_PX_H)
		return 0;
	if (hd_map())
		return hd_pick(GX_MAPW, GX_MAPH, GX_TILE, px, py, tx, ty);
	*tx = px / GX_TILE;
	*ty = py / GX_TILE;
	return 1;
}

/* the canvas pixel at the middle of map square tx, ty */
void gx_cellpos(int tx, int ty, int *px, int *py)
{
	if (hd_map()) {
		hd_cellpos(GX_MAPW, GX_MAPH, GX_TILE, tx, ty, px, py);
		return;
	}
	*px = tx * GX_TILE + GX_TILE / 2;
	*py = ty * GX_TILE + GX_TILE / 2;
}

/* a dot on map square tx, ty: the way a click would walk (during
 * gui_overlay) */
void gx_trail(int tx, int ty)
{
	int x, y;

	if (hd_map()) {
		if (ntrail < TRAIL_MAX) {
			trail[2 * ntrail] = tx;
			trail[2 * ntrail + 1] = ty;
			ntrail++;
		}
		return;
	}
	x = tx * GX_TILE + GX_TILE / 2;
	y = ty * GX_TILE + GX_TILE / 2;
	gx_xor(x - 4, y - 4, 8, 8);
}

/* mark the square under the mouse (during gui_overlay) */
void gx_hover(int tx, int ty)
{
	int x = tx * GX_TILE, y = ty * GX_TILE;

	if (hd_map()) {
		hover_x = tx;
		hover_y = ty;
		return;
	}
	gx_xor(x, y, GX_TILE, 2);
	gx_xor(x, y + GX_TILE - 2, GX_TILE, 2);
	gx_xor(x, y + 2, 2, GX_TILE - 4);
	gx_xor(x + GX_TILE - 2, y + 2, 2, GX_TILE - 4);
}

#define MARK(x, y) do { if (marking && (x) < GX_MAP_PX_W && \
	(y) < GX_MAP_PX_H) touched[y][x] = 1; } while (0)

static void puttext(char *line, int cols, int col, const char *s)
{
	while (*s && col < cols)
		line[col++] = *s++;
}

void gx_panel(int row, int col, const char *s)
{
	if (row >= 0 && row < GX_PROWS)
		puttext(ptext[row], GX_PCOLS, col, s);
}

void gx_msg(int row, int col, const char *s)
{
	if (row >= 0 && row < GX_MROWS)
		puttext(mtext[row], GX_MCOLS, col, s);
}

void gx_clrpanel(void)
{
	memset(ptext, ' ', sizeof ptext);
}

void gx_clrmsg(void)
{
	memset(mtext, ' ', sizeof mtext);
}

void gx_page(int on)
{
	if (on != pgmode && on)
		memset(pgtext, ' ', sizeof pgtext);
	pgmode = on;
}

void gx_ptext(int row, int col, const char *s)
{
	if (row >= 0 && row < GX_PGROWS)
		puttext(pgtext[row], GX_PGCOLS, col, s);
}

/* ---------------------------------------------------------------- */
/* drawing on the canvas                                             */

void gx_fill(int x, int y, int w, int h, int v)
{
	int i, j;

	for (j = y; j < y + h; j++)
		if (j >= 0 && j < GX_H)
			for (i = x; i < x + w; i++)
				if (i >= 0 && i < GX_W) {
					fb[j][i] = (unsigned char)v;
					MARK(i, j);
				}
}

void gx_xor(int x, int y, int w, int h)
{
	int i, j;

	for (j = y; j < y + h; j++)
		if (j >= 0 && j < GX_H)
			for (i = x; i < x + w; i++)
				if (i >= 0 && i < GX_W) {
					fb[j][i] ^= 1;
					MARK(i, j);
				}
}

/* grey out a part of the canvas: every other pixel of it blank */
void gx_dim(int x, int y, int w, int h)
{
	int i, j;

	for (j = y; j < y + h; j++)
		if (j >= 0 && j < GX_H)
			for (i = x; i < x + w; i++)
				if (i >= 0 && i < GX_W && ((i + j) & 1) &&
				    fb[j][i] == 1) {
					fb[j][i] = 0;
					MARK(i, j);
				}
}

/* frames are drawn in the rules' colour (gold in the HD look) */
void gx_frame(int x, int y, int w, int h)
{
	gx_fill(x, y, w, 1, 2);
	gx_fill(x, y + h - 1, w, 1, 2);
	gx_fill(x, y, 1, h, 2);
	gx_fill(x + w - 1, y, 1, h, 2);
}

static void glyph(int x, int y, int ch)
{
	int c = ch & 0x7F, gy, b, v;

	if (c < 32 || c > 126)
		c = ' ';
	for (gy = 0; gy < 16; gy++) {
		v = mm_font[(c - 32) * 16 + gy];
		if (ch & GX_INVERSE)
			v ^= 0xFF;
		if (y + gy < 0 || y + gy >= GX_H)
			continue;
		for (b = 0; b < 8; b++)
			if (x + b >= 0 && x + b < GX_W) {
				fb[y + gy][x + b] = (v >> (7 - b)) & 1;
				MARK(x + b, y + gy);
			}
	}
}

void gx_text(int x, int y, const char *s, int inverse)
{
	for (; *s; s++, x += 8)
		glyph(x, y, (unsigned char)*s | (inverse ? GX_INVERSE : 0));
}

static void textrow(int x, int y, const char *t, int n)
{
	int i;

	for (i = 0; i < n; i++)
		glyph(x + 8 * i, y, (unsigned char)t[i]);
}

/* tile art t at canvas pixel x0, y0, each art pixel k x k */
static void art(int x0, int y0, int t, int k)
{
	const unsigned char *a;
	int row, bit, v, i, j;

	if ((t & 0x7F) >= mm_ntiles)
		t = 0;
	a = &mm_tiles[(t & 0x7F) * 32];
	for (row = 0; row < 16; row++) {
		v = (a[2 * row] << 8) | a[2 * row + 1];
		for (bit = 0; bit < 16; bit++) {
			unsigned char p = (v >> (15 - bit)) & 1;
			int x = x0 + k * bit, y = y0 + k * row;

			for (j = 0; j < k; j++)
				for (i = 0; i < k; i++)
					if (y + j < GX_H && x + i < GX_W)
						fb[y + j][x + i] = p;
		}
	}
}

static void tile(int tx, int ty, int t)
{
	art(tx * GX_TILE, ty * GX_TILE, t, GX_TILE / 16);	/* 2x on the C900 */
}

/* ---------------------------------------------------------------- */
/* the M map: the whole level, one square per cell                   */

static unsigned char lmt[GX_LM_H][GX_LM_W];
static int lm_h;			/* the level's size */
static char lm_title[96];
static int lm_s, lm_x0, lm_y0;		/* square size, top left */
#define LM_TOP		40		/* the title above the map */
#define LM_BOTTOM	40		/* the key to the symbols under it */

void gx_levelmap(int w, int h, const char *title)
{
	lm_w = clamp(w, 0, GX_LM_W);
	lm_h = clamp(h, 0, GX_LM_H);
	if (lm_w == 0 || lm_h == 0) {
		lm_w = lm_h = 0;
		return;
	}
	memset(lmt, T_UNKNOWN, sizeof lmt);
	snprintf(lm_title, sizeof lm_title, "%s", title ? title : "");
}

void gx_lmcell(int y, int x, int t)
{
	if (y >= 0 && x >= 0 && y < GX_LM_H && x < GX_LM_W)
		lmt[y][x] = (unsigned char)t;
}

/* the part of the level to show: what is known of it, and a little
 * round it, so one explored room isn't a speck on a big black map */
static int lm_cx, lm_cy, lm_cw, lm_ch;
#define LM_MARGIN	3
#define LM_MINW		24	/* no closer in than this many squares */
#define LM_MINH		12

static void lm_crop(void)
{
	int y, x, y0 = lm_h, y1 = -1, x0 = lm_w, x1 = -1, d;

	for (y = 0; y < lm_h; y++)
		for (x = 0; x < lm_w; x++)
			if (lmt[y][x] != T_UNKNOWN) {
				if (y < y0) y0 = y;
				if (y > y1) y1 = y;
				if (x < x0) x0 = x;
				if (x > x1) x1 = x;
			}
	if (y1 < 0) {
		y0 = x0 = 0;
		y1 = lm_h - 1;
		x1 = lm_w - 1;
	}
	y0 -= LM_MARGIN; y1 += LM_MARGIN;
	x0 -= LM_MARGIN; x1 += LM_MARGIN;
	if ((d = LM_MINW - (x1 - x0 + 1)) > 0) {
		x0 -= d / 2;
		x1 += d - d / 2;
	}
	if ((d = LM_MINH - (y1 - y0 + 1)) > 0) {
		y0 -= d / 2;
		y1 += d - d / 2;
	}
	/* slide back inside the level */
	if (x0 < 0) { x1 -= x0; x0 = 0; }
	if (y0 < 0) { y1 -= y0; y0 = 0; }
	if (x1 >= lm_w) { x0 -= x1 - lm_w + 1; x1 = lm_w - 1; }
	if (y1 >= lm_h) { y0 -= y1 - lm_h + 1; y1 = lm_h - 1; }
	lm_cx = x0 < 0 ? 0 : x0;
	lm_cy = y0 < 0 ? 0 : y0;
	lm_cw = x1 - lm_cx + 1;
	lm_ch = y1 - lm_cy + 1;
}

/* the size and place of the squares for the canvas as it is now: as
 * big as fit, and whole multiples of the art from 16 pixels up */
static void lm_layout(void)
{
	int s;

	lm_crop();
	s = (GX_W - 16) / lm_cw;
	if ((GX_C900_H - LM_TOP - LM_BOTTOM) / lm_ch < s)
		s = (GX_C900_H - LM_TOP - LM_BOTTOM) / lm_ch;
	if (s >= 16)
		s = s / 16 * 16;
	if (s > 64)
		s = 64;
	if (s < 2)
		s = 2;
	lm_s = s;
	lm_x0 = (GX_W - s * lm_cw) / 2 - lm_cx * s;
	lm_y0 = LM_TOP + (GX_C900_H - LM_TOP - LM_BOTTOM - s * lm_ch) / 2 -
	    lm_cy * s;
}

int gx_lm_cell(int px, int py, int *y, int *x)
{
	if (lm_w == 0)
		return 0;
	lm_layout();
	if (px < lm_x0 + lm_cx * lm_s || py < lm_y0 + lm_cy * lm_s)
		return 0;
	*x = (px - lm_x0) / lm_s;
	*y = (py - lm_y0) / lm_s;
	return *x < lm_cx + lm_cw && *y < lm_cy + lm_ch;
}

int gx_lm_rect(int y, int x, int *px, int *py)
{
	if (lm_w == 0)
		return 0;
	lm_layout();
	*px = lm_x0 + x * lm_s;
	*py = lm_y0 + y * lm_s;
	return lm_s;
}

/* the shop numbers, 3 x 5 */
static const unsigned char digits[8][5] = {
	{ 2, 6, 2, 2, 7 }, { 6, 1, 2, 4, 7 }, { 6, 1, 2, 1, 6 },
	{ 5, 5, 7, 1, 1 }, { 7, 4, 6, 1, 6 }, { 3, 4, 6, 5, 2 },
	{ 7, 1, 2, 2, 2 }, { 2, 5, 2, 5, 2 },
};

/* a filled triangle in the s x s square at x, y: point up or down */
static void triangle(int x, int y, int s, int up)
{
	int m = s > 6 ? s / 6 : 0, h = s - 2 * m, r = (s - 1) / 2 - m, j, w;

	for (j = 0; j < h; j++) {
		w = h > 1 ? (up ? j : h - 1 - j) * r / (h - 1) : 0;
		gx_fill(x + (s - 1) / 2 - w, y + m + j, 2 * w + 1, 1, 1);
	}
}

/* a diamond, outline or filled, of radius r about cx, cy */
static void diamond(int cx, int cy, int r, int filled)
{
	int j, w;

	for (j = -r; j <= r; j++) {
		w = r - (j < 0 ? -j : j);
		if (filled)
			gx_fill(cx - w, cy + j, 2 * w + 1, 1, 1);
		else {
			gx_fill(cx - w, cy + j, 1, 1, 1);
			gx_fill(cx + w, cy + j, 1, 1, 1);
		}
	}
}

/* a filled disc of radius r about cx, cy */
static void disc(int cx, int cy, int r)
{
	int j, w;

	for (j = -r; j <= r; j++) {
		for (w = r; w > 0 && w * w + j * j > r * r + r; w--)
			;
		gx_fill(cx - w, cy + j, 2 * w + 1, 1, 1);
	}
}

/* tile t as a symbol in the s x s square at x, y */
static void symbol(int x, int y, int s, int t)
{
	int c = s / 2, r = (s - 1) / 2, d, i, b = s >= 10 ? 2 : 1;

	if (r < 1)
		r = 1;
	switch (t) {
	case T_UNKNOWN:
		break;
	case T_GRANITE: case T_PERMANENT: case T_MAGMA: case T_QUARTZ:
		gx_fill(x, y, s, s, 1);
		break;
	case T_VEIN_TREASURE:	/* a wall with something in it */
		gx_fill(x, y, s, s, 1);
		if (s >= 5)
			gx_fill(x + c - s / 6 - 0, y + c - s / 6, s / 3 | 1,
			    s / 3 | 1, 0);
		break;
	case T_FLOOR:		/* lit: a dot */
		d = s >= 16 ? s / 8 : s >= 8 ? 2 : 1;
		gx_fill(x + (s - d) / 2, y + (s - d) / 2, d, d, 1);
		break;
	case T_FLOOR_DARK:	/* remembered, not lit: a fainter dot */
		if (s >= 4)
			gx_fill(x + s / 2, y + s / 2, 1, 1, 1);
		break;
	case T_RUBBLE:
		gx_fill(x + s / 4, y + s / 4, 1, 1, 1);
		gx_fill(x + 3 * s / 4, y + s / 3, 1, 1, 1);
		gx_fill(x + s / 3, y + 3 * s / 4, 1, 1, 1);
		break;
	case T_DOOR_CLOSED:	/* a box */
		gx_fill(x, y, s, s, 1);
		if (s >= 5)
			gx_fill(x + b, y + b, s - 2 * b, s - 2 * b, 0);
		if (s >= 7)
			gx_fill(x + s - 2 * b - 1, y + c, 1, 1, 1);
		break;
	case T_DOOR_OPEN: case T_DOOR_BROKEN:	/* the frame, no door */
		gx_fill(x, y, b, s, 1);
		gx_fill(x + s - b, y, b, s, 1);
		break;
	case T_STAIRS_UP:
		triangle(x, y, s, 1);
		break;
	case T_STAIRS_DOWN:
		triangle(x, y, s, 0);
		break;
	case T_TRAP: case T_RUNE:	/* a cross */
		for (i = s / 5; i < s - s / 5; i++) {
			gx_fill(x + i, y + i, 1, 1, 1);
			gx_fill(x + s - 1 - i, y + i, 1, 1, 1);
		}
		break;
	case T_PLAYER:		/* a solid square in a ring */
		gx_fill(x, y, s, s, 1);
		gx_fill(x - 3, y - 3, s + 6, 1, 1);
		gx_fill(x - 3, y + s + 2, s + 6, 1, 1);
		gx_fill(x - 3, y - 3, 1, s + 6, 1);
		gx_fill(x + s + 2, y - 3, 1, s + 6, 1);
		break;
	default:
		if (t >= T_STORE_GENERAL && t <= T_STORE_HOME) {
			/* a solid block with the shop's number cut out */
			const unsigned char *g = digits[t - T_STORE_GENERAL];
			int k = s >= 14 ? 2 : 1, gx, gy;

			gx_fill(x, y, s, s, 1);
			if (s < 7)
				break;
			for (gy = 0; gy < 5; gy++)
				for (gx = 0; gx < 3; gx++)
					if ((g[gy] >> (2 - gx)) & 1)
						gx_fill(x + (s - 3 * k) / 2 + gx * k,
						    y + (s - 5 * k) / 2 + gy * k,
						    k, k, 0);
		} else if (t >= T_m_a && t < T_FLOOR)
			disc(x + c, y + c, s >= 6 ? (s - 2) / 2 : r);	/* a monster */
		else if (s >= 5)
			diamond(x + c, y + c, (s - 2) / 2, 0);	/* an item */
		else
			gx_fill(x + c, y + c, 1, 1, 1);
		break;
	}
}

/* the key under the map, for the symbols */
static void lm_key(int y)
{
	static const struct { int t; const char *what; } k[] = {
		{ T_PLAYER, "you" }, { T_STAIRS_UP, "up" },
		{ T_STAIRS_DOWN, "down" }, { T_DOOR_CLOSED, "door" },
		{ T_DOOR_OPEN, "open door" }, { T_m_o, "monster" },
		{ T_POTION, "item" }, { T_TRAP, "trap" },
		{ T_GRANITE, "wall" }, { T_FLOOR, "floor" },
	};
	int n = (int)(sizeof k / sizeof k[0]), i, w = 0, x, s = 12;

	for (i = 0; i < n; i++)
		w += s + 8 + 8 * (int)strlen(k[i].what) + 24;
	x = (GX_W - w) / 2;
	for (i = 0; i < n; i++) {
		symbol(x, y + 2, s, k[i].t);
		x += s + 8;
		textrow(x, y, k[i].what, (int)strlen(k[i].what));
		x += 8 * (int)strlen(k[i].what) + 24;
	}
}

static void levelmap(void)
{
	int y, x, n = (int)strlen(lm_title), s, t;

	lm_layout();
	s = lm_s;
	textrow((GX_W - 8 * n) / 2, (LM_TOP - 16) / 2, lm_title, n);
	gx_frame(lm_x0 + lm_cx * s - 5, lm_y0 + lm_cy * s - 5,
	    s * lm_cw + 10, s * lm_ch + 10);
	for (y = lm_cy; y < lm_cy + lm_ch; y++)
		for (x = lm_cx; x < lm_cx + lm_cw; x++) {
			t = lmt[y][x];
			if (t == T_PLAYER)
				continue;	/* last, over its neighbours */
			/* plain floor as a dot even beside the art,
			 * so the walls and what lies about stand out */
			if (s >= 16 && t != T_FLOOR && t != T_FLOOR_DARK)
				art(lm_x0 + x * s, lm_y0 + y * s, t, s / 16);
			else
				symbol(lm_x0 + x * s, lm_y0 + y * s, s, t);
		}
	for (y = lm_cy; y < lm_cy + lm_ch; y++)
		for (x = lm_cx; x < lm_cx + lm_cw; x++)
			if (lmt[y][x] == T_PLAYER) {
				int px = lm_x0 + x * s, py = lm_y0 + y * s;

				if (s >= 16) {
					art(px, py, T_PLAYER, s / 16);
					gx_frame(px - 3, py - 3, s + 6, s + 6);
					gx_frame(px - 4, py - 4, s + 8, s + 8);
				} else {
					gx_fill(px - 4, py - 4, s + 8, s + 8, 0);
					symbol(px, py, s, T_PLAYER);
				}
			}
	if (s < 16)
		lm_key(GX_C900_H - LM_BOTTOM + (LM_BOTTOM - 16) / 2);
}

/* the C900 screen, as c9gfx.c's band() draws it */
static void c900(void)
{
	int r, x, y;

	for (r = 0; r < GX_H; r++)
		memset(fb[r], 0, GX_W);
	if (lm_w) {
		levelmap();
		return;
	}
	if (pgmode) {
		for (r = 0; r < GX_PGROWS; r++)
			textrow(GX_PG_X, GX_PG_Y + r * GX_PG_PITCH,
			    pgtext[r], GX_PGCOLS);
	} else if (classic) {
		for (y = 0; y < GX_MAPH; y++)
			for (x = 0; x < GX_MAPW; x++)
				tile(x, y, mapt[y][x]);
	}
	gx_fill(GX_MAP_PX_W + 4, 0, 2, GX_MAP_PX_H, 2);	/* panel rule */
	for (r = 0; r < GX_PROWS; r++)
		if (GX_PANEL_Y + r * GX_ROW_PITCH + 16 <= GX_MAP_PX_H)
			textrow(GX_PANEL_X, GX_PANEL_Y + r * GX_ROW_PITCH,
			    ptext[r], GX_PCOLS);
	gx_fill(0, GX_MAP_PX_H + 4, GX_W, 2, 2);	/* message rule */
	for (r = 0; r < GX_MROWS; r++)
		textrow(classic ? 0 : 12, GX_MSG_Y + r * GX_ROW_PITCH, mtext[r],
		    GX_MCOLS);
}

/* the whole canvas, in rgba[]: the C900 screen and the GUI, with the HD
 * map under them */
static void chrome(void);

static void frame(void)
{
	int i, j, hd = hd_map();
	Uint32 ink = INK, paper = PAPER, rule = classic ? INK : RULE;

	c900();
	if (hd) {
		for (j = 0; j < GX_MAP_PX_H; j++)
			memset(touched[j], 0, GX_MAP_PX_W);
		marking = 1;
	}
	hover_x = hover_y = -1;
	ntrail = 0;
	gui_overlay();
	marking = 0;
	if (hd) {
		struct hd_frame fr;

		memset(&fr, 0, sizeof fr);
		fr.mapw = GX_MAPW;
		fr.maph = GX_MAPH;
		fr.tile = GX_TILE;
		gx_hdmargins(&fr.ml, &fr.mt, &fr.mr, &fr.mb);
		fr.tiles = &hdt[0][0];
		fr.flags = &hdf[0][0];
		fr.rowlen = GX_MAPW_MAX + 2 * HD_ML;
		fr.hover_x = hover_x;
		fr.hover_y = hover_y;
		fr.ntrail = ntrail;
		fr.trail = trail;
		fr.ms = getenv("MACMORIA_SCRIPT") ? 1500 : SDL_GetTicks();
		hd_render(rgba, GX_W, &fr, &hdv);
	}
	for (j = 0; j < GX_H; j++)
		for (i = 0; i < GX_W; i++) {
			Uint32 *p = &rgba[j * GX_W + i];
			int v = fb[j][i];

			if (hd && i < GX_MAP_PX_W && j < GX_MAP_PX_H) {
				/* the GUI over the map: its marks on a dimmed map */
				if (!touched[j][i])
					continue;
				if (v)
					*p = v == 2 ? rule : ink;
				else	/* a panel: the map dimmed under it */
					*p = 0xFF000000u + ((*p >> 2) & 0x3F3F3Fu) +
					    ((paper >> 1) & 0x7F7F7Fu);
				continue;
			}
			if (v == 0 && !classic) {
				/* a soft vertical gradient behind the text */
				int k = 10 * j / GX_H;
				*p = paper + (Uint32)((k << 16) | (k << 8) | (k + k / 2));
			} else
				*p = v == 0 ? paper : v == 2 ? rule : ink;
		}
	if (!classic && !lm_w && !pgmode)
		chrome();
}

/* ---------------------------------------------------------------- */
/* the HD look's windows: dark glass in a gold frame, text with a
 * shadow, and bars for hit points and mana                           */

static int st_chp, st_mhp, st_cmana, st_mmana;

void gx_stats(int chp, int mhp, int cmana, int mmana)
{
	st_chp = chp; st_mhp = mhp; st_cmana = cmana; st_mmana = mmana;
}

static Uint32 rgb(int r, int g, int b)
{
	r = clamp(r, 0, 255); g = clamp(g, 0, 255); b = clamp(b, 0, 255);
	return 0xFF000000u | (Uint32)r << 16 | (Uint32)g << 8 | (Uint32)b;
}

static Uint32 blend(Uint32 p, int r, int g, int b, int a)	/* a: 0..256 */
{
	int pr = p >> 16 & 255, pg = p >> 8 & 255, pb = p & 255;

	return rgb(pr + ((r - pr) * a >> 8), pg + ((g - pg) * a >> 8),
	    pb + ((b - pb) * a >> 8));
}

struct win { int x0, y0, x1, y1; };

/* the window's glass at pixel i, j: a deep blue, lighter at the top,
 * with a faint diagonal sheen */
static Uint32 glass(const struct win *w, int i, int j)
{
	int h = w->y1 - w->y0 + 1, k = (j - w->y0) * 256 / (h > 0 ? h : 1);
	int sheen = ((i - w->x0) + (j - w->y0) * 2) % 320;
	int r = 30 - k * 16 / 256, g = 36 - k * 20 / 256, b = 62 - k * 30 / 256;

	sheen = sheen < 90 ? (sheen < 45 ? sheen : 90 - sheen) / 9 : 0;
	return rgb(r + sheen, g + sheen, b + sheen + sheen / 2);
}

/* is pixel i, j part of window w's frame? 0 no, 1 the bright outer
 * line, 2 the dark gap, 3 the thin inner line, 4 a corner ornament */
static int frame_px(const struct win *w, int i, int j)
{
	int dx = i - w->x0 < w->x1 - i ? i - w->x0 : w->x1 - i;
	int dy = j - w->y0 < w->y1 - j ? j - w->y0 : w->y1 - j;
	int d = dx < dy ? dx : dy;

	/* corner ornaments: a gold lozenge and a bracket */
	if (dx < 14 && dy < 14) {
		if (abs(dx - 5) + abs(dy - 5) <= 3)
			return 4;
		if ((dx == 3 || dy == 3) && dx < 13 && dy < 13 && d >= 3)
			return 3;
	}
	if (d == 0) return 1;
	if (d == 1) return 2;
	if (d == 3) return 3;
	return 0;
}

static void hp_bar(int x, int y, int w, int h, int cur, int max, int mana)
{
	int i, j, fill;

	if (max <= 0)
		return;
	if (cur < 0) cur = 0;
	if (cur > max) cur = max;
	fill = (w - 2) * cur / max;
	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++) {
			Uint32 *p = &rgba[(y + j) * GX_W + x + i];
			int edge = i == 0 || j == 0 || i == w - 1 || j == h - 1;
			if (edge) {
				*p = (i == 0 || i == w - 1) && (j == 0 || j == h - 1) ?
				    rgb(110, 88, 48) : rgb(201, 165, 94);
			} else if (i - 1 < fill) {
				/* the fill: a gradient, a bright top line */
				int t = j * 256 / h, r, g, b;
				float f = (float)cur / max;
				if (mana) { r = 70; g = 120; b = 235; }
				else if (f > 0.5f) { r = 92; g = 200; b = 96; }
				else if (f > 0.25f) { r = 225; g = 190; b = 70; }
				else { r = 220; g = 70; b = 60; }
				r = r * (300 - t) / 256; g = g * (300 - t) / 256; b = b * (300 - t) / 256;
				if (j == 1) { r += 70; g += 70; b += 70; }
				*p = rgb(r, g, b);
			} else
				*p = rgb(12, 14, 24);
		}
}

static void chrome(void)
{
	struct win wins[3];
	int n = 0, i, j, k, r;

	/* the side panel, the messages, and the toolbar */
	wins[n].x0 = GX_MAP_PX_W + 3; wins[n].y0 = 2;
	wins[n].x1 = GX_W - 3; wins[n].y1 = GX_MAP_PX_H - 1; n++;
	wins[n].x0 = 2; wins[n].y0 = GX_MAP_PX_H + 3;
	wins[n].x1 = GX_W - 3; wins[n].y1 = GX_C900_H - 2; n++;
	for (j = 0; j < GX_H; j++)
		for (i = 0; i < GX_W; i++) {
			Uint32 *p = &rgba[j * GX_W + i];
			struct win *w = NULL;
			int v = fb[j][i], f;

			if (i < GX_MAP_PX_W && j < GX_MAP_PX_H)
				continue;
			/* the old rules between the parts give way to frames */
			if (v == 2 && ((i >= GX_MAP_PX_W + 4 && i < GX_MAP_PX_W + 6 &&
			    j < GX_MAP_PX_H) || (j >= GX_MAP_PX_H + 4 && j < GX_MAP_PX_H + 6)))
				v = 0;
			for (k = 0; k < n; k++)
				if (i >= wins[k].x0 && i <= wins[k].x1 &&
				    j >= wins[k].y0 && j <= wins[k].y1)
					w = &wins[k];
			if (w == NULL) {
				/* round the windows, and the toolbar's floor */
				int t = j >= GX_C900_H ? (j - GX_C900_H) * 10 / GX_BAR_H : 0;
				Uint32 bg = rgb(9 + t, 10 + t, 17 + t);
				*p = v == 1 ? INK : v == 2 ? RULE : bg;
				continue;
			}
			f = frame_px(w, i, j);
			if (f == 1 || f == 4) { *p = rgb(217, 184, 106); continue; }
			if (f == 2) { *p = rgb(20, 18, 22); continue; }
			if (v == 1) { *p = INK; continue; }
			if (v == 2) { *p = RULE; continue; }
			*p = glass(w, i, j);
			if (f == 3) *p = blend(*p, 150, 122, 70, 200);
			/* the text's shadow */
			if (i > 0 && j > 0 && fb[j - 1][i - 1] == 1)
				*p = blend(*p, 0, 0, 0, 150);
			else if (j > 1 && fb[j - 2][i] == 1 && fb[j - 1][i] != 1)
				*p = blend(*p, 0, 0, 0, 60);
		}
	/* bars beside hit points and mana */
	for (r = 0; r < GX_PROWS; r++) {
		int y = GX_PANEL_Y + r * GX_ROW_PITCH, x = GX_PANEL_X + 8 * 14;
		int w = GX_W - 16 - x;
		if (y + 16 > GX_MAP_PX_H || w < 24)
			continue;
		if (!strncmp(ptext[r], "CHP ", 4))
			hp_bar(x, y + 3, w, 10, st_chp, st_mhp, 0);
		else if (!strncmp(ptext[r], "MANA", 4) && st_mmana > 0)
			hp_bar(x, y + 3, w, 10, st_cmana, st_mmana, 1);
	}
}

void gx_present(void)
{
	int ow, oh;

	if (ren == NULL)
		return;
	relayout();
	if (tex == NULL)
		return;
	/* whole multiples when the window is big enough, else fit it,
	 * smoothly: nearest-neighbour shrinking drops rows of the font */
	if (SDL_GetRendererOutputSize(ren, &ow, &oh) == 0) {
		int fits = ow >= GX_W && oh >= GX_H;

		SDL_RenderSetIntegerScale(ren, fits ? SDL_TRUE : SDL_FALSE);
		SDL_SetTextureScaleMode(tex,
		    fits ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
	}
	frame();
	SDL_UpdateTexture(tex, NULL, rgba, GX_W * 4);
	SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
	SDL_RenderClear(ren);
	SDL_RenderCopy(ren, tex, NULL, NULL);
	SDL_RenderPresent(ren);
}

void gx_flush(void)
{
	gx_present();
}

/* the canvas as a PGM picture, for the scripted tests (gui.c) */
int gx_save(const char *path)
{
	FILE *f = fopen(path, "wb");
	int i, j;

	if (f == NULL)
		return -1;
	frame();
	if (strlen(path) > 4 && !strcmp(path + strlen(path) - 4, ".ppm")) {
		fprintf(f, "P6\n%d %d\n255\n", GX_W, GX_H);
		for (j = 0; j < GX_H; j++)
			for (i = 0; i < GX_W; i++) {
				Uint32 p = rgba[j * GX_W + i];
				fputc(p >> 16 & 255, f);
				fputc(p >> 8 & 255, f);
				fputc(p & 255, f);
			}
	} else {
		fprintf(f, "P5\n%d %d\n255\n", GX_W, GX_H);
		for (j = 0; j < GX_H; j++)
			for (i = 0; i < GX_W; i++) {
				Uint32 p = rgba[j * GX_W + i];
				fputc(((p >> 16 & 255) * 77 + (p >> 8 & 255) * 150 +
				    (p & 255) * 29) >> 8, f);
			}
	}
	fclose(f);
	return 0;
}
