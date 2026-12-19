/*
 * hdpreview.c - draw made-up scenes with the HD-2D renderer, for
 * working on the look without playing: hdpreview OUT.ppm SCENE [MS] [TILE]
 * SCENE is dungeon, town or night. Build it with
 *   cc -O2 -Isrc tools/hdpreview.c src/hd2d.c src/hd_sprites.c \
 *     src/tiledata.c -lm -lpthread
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}
#include "hd2d.h"
#include "tiles.h"

#define W 30
#define H 19
static unsigned char t[H][W], f[H][W];
#define EW 48
#define EH 26
static unsigned char et[EH][EW], ef[EH][EW];

static void fill(int x0, int y0, int x1, int y1, int tile, int fl)
{
	int x, y;
	for (y = y0; y <= y1; y++)
		for (x = x0; x <= x1; x++) { t[y][x] = tile; f[y][x] = fl; }
}

int main(int argc, char **argv)
{
	static uint32_t px[H * 64][W * 64];
	struct hd_frame fr;
	int ml, mt, mr, mb;
	struct hd_view v;
	int tile = argc > 4 ? atoi(argv[4]) : 32, x, y, n, i;
	unsigned ms = argc > 3 ? (unsigned)atoi(argv[3]) : 1234;
	const char *sc = argc > 2 ? argv[2] : "dungeon";
	FILE *o;
	double c0;

	memset(&v, 0, sizeof v);
	v.light = 2;
	v.ww = 198; v.wh = 66;
	if (!strcmp(sc, "dungeon")) {
		fill(0, 0, W - 1, H - 1, T_UNKNOWN, 0);
		/* a lit room */
		fill(2, 2, 14, 11, T_GRANITE, HD_FM | HD_PL);
		fill(3, 3, 13, 10, T_FLOOR, HD_FM | HD_PL | HD_ROOM);
		fill(9, 2, 11, 2, T_MAGMA, HD_FM | HD_PL);
		fill(2, 6, 2, 8, T_QUARTZ, HD_FM | HD_PL);
		t[2][5] = T_VEIN_TREASURE;
		/* a corridor east, dark, with a door */
		fill(14, 6, 24, 8, T_GRANITE, HD_FM);
		fill(15, 7, 23, 7, T_FLOOR_DARK, HD_FM);
		t[7][14] = T_DOOR_OPEN;
		t[7][19] = T_DOOR_CLOSED;
		fill(22, 8, 24, 16, T_GRANITE, HD_FM);
		fill(23, 7, 23, 15, T_FLOOR_DARK, HD_FM);
		t[15][23] = T_STAIRS_DOWN;
		/* things in the room */
		t[6][7] = T_PLAYER; f[6][7] |= HD_TL;
		t[4][11] = T_m_o; t[9][12] = T_m_k; t[5][4] = T_M_C;
		t[9][5] = T_POTION; t[8][9] = T_GOLD; t[4][8] = T_SWORD;
		t[10][10] = T_STAIRS_UP; t[8][4] = T_RUNE; t[10][3] = T_TRAP;
		t[3][12] = T_RUBBLE;
		fill(2, 11, 14, 11, T_GRANITE, HD_FM | HD_PL);
		fill(6, 12, 8, 16, T_GRANITE, HD_FM);
		fill(7, 11, 7, 15, T_FLOOR_DARK, HD_FM);
		t[11][7] = T_DOOR_BROKEN;
		v.wx0 = 40; v.wy0 = 20; v.depth = 5;
	} else {
		v.town = 1;
		v.night = !strcmp(sc, "night");
		v.ww = W; v.wh = H;
		fill(0, 0, W - 1, H - 1, T_FLOOR, HD_PL | HD_FM | HD_IN);
		fill(0, 0, W - 1, 0, T_PERMANENT, HD_PL | HD_FM);
		fill(0, H - 1, W - 1, H - 1, T_PERMANENT, HD_PL | HD_FM);
		fill(0, 0, 0, H - 1, T_PERMANENT, HD_PL | HD_FM);
		fill(W - 1, 0, W - 1, H - 1, T_PERMANENT, HD_PL | HD_FM);
		fill(3, 3, 9, 6, T_PERMANENT, HD_PL | HD_FM);
		t[6][6] = T_STORE_GENERAL;
		fill(14, 2, 19, 5, T_PERMANENT, HD_PL | HD_FM);
		t[5][16] = T_STORE_ARMOURY;
		fill(22, 4, 26, 7, T_PERMANENT, HD_PL | HD_FM);
		t[7][24] = T_STORE_TEMPLE;
		fill(4, 11, 10, 14, T_PERMANENT, HD_PL | HD_FM);
		t[11][7] = T_STORE_ALCHEMY;
		fill(17, 12, 23, 15, T_PERMANENT, HD_PL | HD_FM);
		t[12][20] = T_STORE_MAGIC;
		/* the road, and paths to the doors */
		for (x = 1; x < W - 1; x++) { f[9][x] |= HD_ROAD; f[10][x] |= HD_ROAD; }
		for (y = 7; y < 9; y++) f[y][6] |= HD_ROAD;
		for (y = 6; y < 9; y++) f[y][16] |= HD_ROAD;
		f[8][24] |= HD_ROAD;
		f[11][20] |= HD_ROAD;
		t[9][14] = T_PLAYER;
		t[8][11] = T_m_t; t[10][18] = T_m_p; t[7][21] = T_M_C;
		t[16][14] = T_STAIRS_DOWN;
	}
	n = argc > 5 ? atoi(argv[5]) : 1;
	hd_margins(W, H, &ml, &mt, &mr, &mb);
	memset(et, T_UNKNOWN, sizeof et);
	memset(ef, 0, sizeof ef);
	for (y = 0; y < H + mt + mb; y++)
		for (x = 0; x < W + ml + mr; x++) {
			int sx = x - ml, sy = y - mt;
			if (sx >= 0 && sy >= 0 && sx < W && sy < H) {
				et[y][x] = t[sy][sx];
				ef[y][x] = f[sy][sx];
			}
		}
	memset(&fr, 0, sizeof fr);
	fr.mapw = W; fr.maph = H; fr.tile = tile;
	fr.ml = ml; fr.mt = mt; fr.mr = mr; fr.mb = mb;
	fr.tiles = &et[0][0]; fr.flags = &ef[0][0]; fr.rowlen = EW;
	fr.hover_x = argc > 6 ? atoi(argv[6]) : -1;
	fr.hover_y = argc > 7 ? atoi(argv[7]) : -1;
	fr.ms = ms;
	hd_render(&px[0][0], W * 64, &fr, &v);
	c0 = now();
	for (i = 0; i < n; i++) {
		fr.ms = ms + i * 33;
		hd_render(&px[0][0], W * 64, &fr, &v);
	}
	fprintf(stderr, "%.1f ms a frame\n", (now() - c0) / n);
	o = fopen(argv[1], "wb");
	fprintf(o, "P6\n%d %d\n255\n", W * tile, H * tile);
	for (y = 0; y < H * tile; y++)
		for (x = 0; x < W * tile; x++) {
			uint32_t p = px[y][x];
			fputc(p >> 16 & 255, o); fputc(p >> 8 & 255, o); fputc(p & 255, o);
		}
	fclose(o);
	return 0;
}
