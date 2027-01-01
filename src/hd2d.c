/*
 * hd2d.c - the HD-2D look (see hd2d.h).
 *
 * A small deferred renderer in software. Each frame:
 *
 *  1. G-buffer. Every map square becomes geometry: floors, wall blocks
 *     (a top face in the square and a front face that hangs over the
 *     square to the south), props and upright sprites. Each screen
 *     pixel records its albedo, normal (from the pixel art's height
 *     map), position in the level, material and occlusion. This is
 *     only redone when the map changes.
 *  2. Light. A warm torch on the player with line-of-sight shadows and
 *     shadows cast by every sprite; cool light in lit rooms; sun or
 *     moonlight with cast shadows in the town; glowing magma, runes,
 *     gold, stairs and shop windows; specular highlights on wet stone.
 *  3. Particles: dust in the light, embers from the torch and magma.
 *  4. Post: bloom, tilt-shift depth of field with a little haze, filmic
 *     tone mapping, colour grading, vignette.
 *
 * All terrain art is generated here from code; the sprites are drawn
 * by hand for this project (tiles/art/hd_sprites.txt), shaded by
 * tools/hdsprites.py and given normals here. Nothing is taken from any
 * other game.
 *
 * Copyright (C) 2026 Andrew Christison; GPL-3.0-or-later, like the Umoria sources.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "hd2d.h"
#include "tiles.h"

extern const int mm_ntiles;
extern const unsigned char mm_tiles[];

#define AP	16		/* art pixels across a square */
#define MAXW	80		/* the map and the squares round it */
#define MAXH	26
#define G	32		/* G-buffer pixels across a square */

enum { K_VOID, K_FLOOR, K_TOP, K_FRONT, K_SPRITE };
/* animated glow, per pixel */
enum { A_NONE, A_TWINKLE, A_PULSE, A_MAGMA, A_WINDOW, A_FLAME };

/* ---------------------------------------------------------------- */
/* running a job over the rows on every core                         */

#define NTHREADS 8
struct job { void (*fn)(int, int); int y0, y1; };

static void *run_job(void *p)
{
	struct job *j = p;

	j->fn(j->y0, j->y1);
	return NULL;
}

static void par_rows(void (*fn)(int, int), int rows)
{
	pthread_t th[NTHREADS];
	struct job jb[NTHREADS];
	int n = NTHREADS, i, started[NTHREADS];

	if (rows < 64) {
		fn(0, rows);
		return;
	}
	for (i = 0; i < n; i++) {
		jb[i].fn = fn;
		jb[i].y0 = rows * i / n;
		jb[i].y1 = rows * (i + 1) / n;
		started[i] = i > 0 && pthread_create(&th[i], NULL, run_job, &jb[i]) == 0;
		if (i > 0 && !started[i])
			fn(jb[i].y0, jb[i].y1);
	}
	fn(jb[0].y0, jb[0].y1);
	for (i = 1; i < n; i++)
		if (started[i])
			pthread_join(th[i], NULL);
}

/* ---------------------------------------------------------------- */
/* small maths                                                       */

static inline float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static inline float smooth(float a, float b, float x)
{
	float t = clampf((x - a) / (b - a), 0, 1);

	return t * t * (3 - 2 * t);
}

static inline float mixf(float a, float b, float t)
{
	return a + (b - a) * t;
}

static inline uint32_t hsh(int x, int y, int z)
{
	uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u +
	    (uint32_t)z * 2246822519u + 0x9E3779B9u;

	h = (h ^ (h >> 13)) * 1274126177u;
	h ^= h >> 16;
	h *= 2654435761u;
	return h ^ (h >> 15);
}

static inline float hf(int x, int y, int z)
{
	return (float)(hsh(x, y, z) & 0xFFFFFF) / 16777215.0f;
}

static float vnoise(float x, float y, int s)
{
	int xi = (int)floorf(x), yi = (int)floorf(y);
	float fx = x - xi, fy = y - yi, a, b, c, d;

	fx = fx * fx * (3 - 2 * fx);
	fy = fy * fy * (3 - 2 * fy);
	a = hf(xi, yi, s);
	b = hf(xi + 1, yi, s);
	c = hf(xi, yi + 1, s);
	d = hf(xi + 1, yi + 1, s);
	return mixf(mixf(a, b, fx), mixf(c, d, fx), fy);
}

static float fbm(float x, float y, int s)
{
	return vnoise(x, y, s) * 0.55f + vnoise(x * 2.1f, y * 2.1f, s + 1) * 0.3f +
	    vnoise(x * 4.3f, y * 4.3f, s + 2) * 0.15f;
}

/* sRGB <-> linear */
static float lin_lut[256];
static unsigned char srgb_lut[4096];

static void init_luts(void)
{
	int i;

	for (i = 0; i < 256; i++) {
		float c = i / 255.0f;
		lin_lut[i] = c <= 0.04045f ? c / 12.92f :
		    powf((c + 0.055f) / 1.055f, 2.4f);
	}
	for (i = 0; i < 4096; i++) {
		float c = i / 4095.0f;
		c = c <= 0.0031308f ? c * 12.92f :
		    1.055f * powf(c, 1 / 2.4f) - 0.055f;
		srgb_lut[i] = (unsigned char)clampf(c * 255 + 0.5f, 0, 255);
	}
}

/* ---------------------------------------------------------------- */
/* the frame's buffers                                               */

static int bw, bh, bcap;		/* pixels */
static float *hdr;			/* rgb, linear light */
static float *wp;			/* x, y, z in squares */
static float *lu;			/* where to look light up: x, y */
static unsigned char *alb;		/* rgb, sRGB */
static unsigned char *emi;		/* rgb, emitted, x 1/64 */
static signed char *nrm;		/* xyz, x 1/127 */
static unsigned char *knd, *aob, *spc, *anm;
static unsigned char *occ;		/* 1 + the row of a tree in front */
static float *blurA, *blurB, *blm1, *blm2;
static float *lbase, *ltorch;		/* baked light, rgb */
/* sprite shadows, one value per art pixel: 1 lit, 0 dark */
static float *shT, *shS, *shTmp;
static int aw, ah;			/* art pixels: map squares x 16 */

static void *grow(void *p, size_t n)
{
	void *q = realloc(p, n);

	if (q == NULL)
		abort();
	return q;
}

static void ensure(int w, int h)
{
	size_t n = (size_t)w * h;

	bw = w;
	bh = h;
	if ((int)n > bcap) {
		bcap = (int)n;
		hdr = grow(hdr, n * 3 * sizeof(float));
		wp = grow(wp, n * 3 * sizeof(float));
		lu = grow(lu, n * 2 * sizeof(float));
		alb = grow(alb, n * 3);
		emi = grow(emi, n * 3);
		nrm = grow(nrm, n * 3);
		knd = grow(knd, n);
		aob = grow(aob, n);
		spc = grow(spc, n);
		anm = grow(anm, n);
		occ = grow(occ, n);
		lbase = grow(lbase, n * 3 * sizeof(float));
		ltorch = grow(ltorch, n * 3 * sizeof(float));
	}
}

/* the output: the map as the camera sees it, and the post buffers */
static int ow, oh, TO;			/* pixels, and the output's square */
static float *ho;			/* rgb, linear light */

static void ensure_out(int w, int h)
{
	static int cap;
	size_t n = (size_t)w * h;

	ow = w;
	oh = h;
	if ((int)n > cap) {
		cap = (int)n;
		ho = grow(ho, n * 3 * sizeof(float));
		blurA = grow(blurA, n * 3 * sizeof(float));
		blurB = grow(blurB, n * 3 * sizeof(float));
		blm1 = grow(blm1, n * 3 * sizeof(float));
		blm2 = grow(blm2, n * 3 * sizeof(float));
	}
}

static void ensure_art(int w, int h)
{
	static int cap;
	size_t n = (size_t)w * h;

	aw = w;
	ah = h;
	if ((int)n > cap) {
		cap = (int)n;
		shT = grow(shT, n * sizeof(float));
		shS = grow(shS, n * sizeof(float));
		shTmp = grow(shTmp, n * sizeof(float));
	}
}

/* ---------------------------------------------------------------- */
/* the map                                                           */

static int MW, MH, T, KS;		/* squares, square px, px per art px */
static unsigned char ct[MAXH][MAXW], cf[MAXH][MAXW];
static float chgt[MAXH][MAXW];		/* block height, 0 for none */
static unsigned char sconce[MAXH][MAXW];	/* a sconce on its front */
static unsigned char banner[MAXH][MAXW];	/* a banner on its front, 1 + colour */
static void place_sconces(void);
static struct hd_view V;
static int plx = -1, ply = -1;		/* the player's square */
/* the town's buildings: which one each square is part of, and its
 * bounds in map squares */
static int bld[MAXH][MAXW], nbld;
static int bx0[MAXW * MAXH], by0[MAXW * MAXH], bx1[MAXW * MAXH], by1[MAXW * MAXH];
static float focus_row;

#define CT_FOREST 200			/* the woods round the town */

static int is_sprite(int t)
{
	return t >= 0 && t < T_FLOOR;
}

static int is_block(int t)
{
	switch (t) {
	case T_GRANITE: case T_MAGMA: case T_QUARTZ: case T_VEIN_TREASURE:
	case T_PERMANENT: case T_DOOR_CLOSED: case T_RUBBLE:
		return 1;
	}
	return t >= T_STORE_GENERAL && t <= T_STORE_HOME;
}

static int blk(int x, int y)
{
	if (x < 0 || y < 0 || x >= MW || y >= MH)
		return 0;
	return chgt[y][x] > 0;
}

static int known(int x, int y)
{
	if (x < 0 || y < 0 || x >= MW || y >= MH)
		return 0;
	return ct[y][x] != T_UNKNOWN;
}

/* a permanent wall in the town: the town wall at the level's edge, or
 * part of a shop */
static int town_edge(int x, int y)
{
	int wx = x + V.wx0, wy = y + V.wy0;

	return wx <= 0 || wy <= 0 || wx >= V.ww - 1 || wy >= V.wh - 1;
}

static int is_house(int x, int y)
{
	int t = ct[y][x];

	return V.town && ((t == T_PERMANENT && !town_edge(x, y)) ||
	    (t >= T_STORE_GENERAL && t <= T_STORE_HOME));
}

/* find the town's buildings, and make them a storey high */
static void label_buildings(void)
{
	static int qx[MAXW * MAXH], qy[MAXW * MAXH];
	int x, y;

	memset(bld, 0, sizeof bld);
	nbld = 0;
	if (!V.town)
		return;
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++) {
			int h = 0, t = 0, b;
			if (bld[y][x] || !is_house(x, y)) continue;
			b = ++nbld;
			bx0[b - 1] = bx1[b - 1] = x;
			by0[b - 1] = by1[b - 1] = y;
			bld[y][x] = b;
			qx[t] = x; qy[t++] = y;
			while (h < t) {
				int cx = qx[h], cy = qy[h++], d;
				static const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
				if (cx < bx0[b - 1]) bx0[b - 1] = cx;
				if (cx > bx1[b - 1]) bx1[b - 1] = cx;
				if (cy < by0[b - 1]) by0[b - 1] = cy;
				if (cy > by1[b - 1]) by1[b - 1] = cy;
				for (d = 0; d < 4; d++) {
					int nx = cx + dx[d], ny = cy + dy[d];
					if (nx < 0 || ny < 0 || nx >= MW || ny >= MH) continue;
					if (bld[ny][nx] || !is_house(nx, ny)) continue;
					bld[ny][nx] = b;
					qx[t] = nx; qy[t++] = ny;
				}
			}
		}
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++)
			if (bld[y][x])
				chgt[y][x] = 1.0f;
}

/* the 8 x 6 sign on a shop's tile: is pixel i, j set? */
static int sign_px(int t, int i, int j)
{
	const unsigned char *a = &mm_tiles[t * 32];
	int r = 5 + j, c = 4 + i;

	return (((a[2 * r] << 8) | a[2 * r + 1]) >> (15 - c)) & 1;
}

/* ---------------------------------------------------------------- */
/* materials: pixel art from code                                    */

enum {
	M_FLOOR, M_GRASS, M_ROCK, M_BRICK, M_MAGMA, M_QUARTZ, M_VEIN,
	M_PERM, M_PERM_FRONT, M_TWALL, M_TWALL_FRONT, M_ROOF, M_HOUSE,
	M_SHOP, M_DOOR_TOP, M_DOOR, M_RUBBLE, M_COBBLE, M_FOREST, M_VOID
};

struct texel {
	float r, g, b;		/* albedo, sRGB 0..1 */
	float er, eg, eb;	/* emitted light, linear */
	float h;		/* height 0..1, for the normal */
	float s;		/* specular strength */
	int a;			/* animation */
};

static void col(struct texel *o, float r, float g, float b)
{
	o->r = r; o->g = g; o->b = b;
}

static void shade(struct texel *o, float m)
{
	o->r *= m; o->g *= m; o->b *= m;
}

/* the colour of a shop's roof, one per building */
static void roof_colour(int wx, int wy, float *c)
{
	static const float pal[6][3] = {
		{ .60f, .26f, .17f }, { .30f, .37f, .52f }, { .36f, .44f, .27f },
		{ .50f, .33f, .21f }, { .55f, .23f, .28f }, { .38f, .31f, .43f },
	};
	int x = wx - V.wx0, y = wy - V.wy0, b = 0, i;

	if (x >= 0 && y >= 0 && x < MW && y < MH && bld[y][x] > 0)
		b = bld[y][x];
	i = b ? (int)(hsh(bx0[b - 1] + V.wx0, by0[b - 1] + V.wy0, 77) % 6) : 0;

	c[0] = pal[i][0]; c[1] = pal[i][1]; c[2] = pal[i][2];
}

/*
 * The texel of material m at art pixel ax, ay. For floors and tops
 * these are level-wide art coordinates (square x 16 + pixel), so the
 * patterns run on across squares; for front faces ay is the row down
 * the face and fy the square's row, for variety.
 */
static void tex(int m, int ax, int ay, int fy, struct texel *o)
{
	float n, t;
	int lx, ly, row, off, sx;

	o->er = o->eg = o->eb = 0;
	o->s = 0.08f;
	o->a = A_NONE;
	switch (m) {
	case M_FLOOR: {		/* worn, irregular flagstones */
		int cx0 = (int)floorf(ax / 10.0f), cy0 = (int)floorf(ay / 8.0f), i, j;
		int bx = 0, by = 0;
		float bd = 1e9f, d2 = 1e9f, px = ax + 0.5f, py = ay + 0.5f, e;
		for (j = -1; j <= 1; j++)
			for (i = -1; i <= 1; i++) {
				float fx = (cx0 + i) * 10 + 2 + hf(cx0 + i, cy0 + j, 1) * 6;
				float fyy = (cy0 + j) * 8 + 2 + hf(cx0 + i, cy0 + j, 2) * 4;
				float d = (px - fx) * (px - fx) * 0.64f + (py - fyy) * (py - fyy);
				if (d < bd) { d2 = bd; bd = d; bx = cx0 + i; by = cy0 + j; }
				else if (d < d2) d2 = d;
			}
		e = sqrtf(d2) - sqrtf(bd);	/* how far from the joint */
		n = fbm(ax * 0.3f, ay * 0.3f, 3);
		if (e < 0.75f) {
			col(o, .21f, .19f, .17f);
			if (hf(bx, by, 5) < 0.25f && n > 0.45f)
				col(o, .17f, .26f, .12f);	/* moss */
			o->h = 0.05f;
			o->s = 0.35f;
			break;
		}
		t = 0.86f + 0.22f * hf(bx, by, 3);
		col(o, .44f, .41f, .37f);
		if (hf(bx, by, 4) < 0.3f)
			col(o, .41f, .40f, .39f);
		else if (hf(bx, by, 4) > 0.82f)
			col(o, .47f, .41f, .34f);
		shade(o, t * (0.84f + 0.26f * n) *
		    (0.82f + 0.28f * vnoise(ax * 0.04f, ay * 0.04f, 6)));
		o->h = 0.55f + 0.25f * n + 0.2f * clampf(e / 3, 0, 1);
		if (e < 1.8f) shade(o, 0.9f);		/* worn edges */
		if (hf(ax, ay, 8) < 0.03f) shade(o, 1.25f);	/* grit */
		/* damp patches shine in the torchlight */
		o->s = 0.12f + 0.55f * smooth(0.55f, 0.7f, vnoise(ax * 0.05f + 5, ay * 0.05f, 7));
		break;
	}
	case M_GRASS:
		n = fbm(ax * 0.08f, ay * 0.08f, 21);
		col(o, mixf(.24f, .44f, n), mixf(.40f, .48f, n), mixf(.14f, .20f, n));
		t = hf(ax, ay, 22);
		shade(o, 0.78f + 0.4f * t);
		o->h = 0.3f + 0.6f * t;
		if (((ax + ay * 3) % 5 == 0) && t > 0.6f) {	/* blades */
			shade(o, 1.18f);
			o->h = 1;
		}
		t = hf(ax >> 1, ay >> 1, 23);
		if (t < 0.012f) {			/* flowers */
			int k = (int)(hsh(ax >> 1, ay >> 1, 24) % 3);
			if (k == 0) col(o, .95f, .92f, .80f);
			if (k == 1) col(o, .95f, .78f, .25f);
			if (k == 2) col(o, .85f, .45f, .60f);
			o->h = 1;
		}
		/* worn earth in places */
		if (fbm(ax * 0.03f + 9, ay * 0.03f, 25) > 0.74f) {
			col(o, .42f, .34f, .24f);
			shade(o, 0.85f + 0.3f * hf(ax, ay, 26));
			o->h = 0.4f * hf(ax, ay, 27);
		}
		o->s = 0.03f;
		break;
	case M_ROCK:		/* the rough top of solid rock */
		n = fbm(ax * 0.22f, ay * 0.22f, 31);
		col(o, .27f, .25f, .24f);
		shade(o, 0.62f + 0.6f * n);
		o->h = n;
		if (hf(ax, ay, 32) < 0.04f)
			shade(o, 1.35f);
		break;
	case M_BRICK:		/* hewn stone courses */
		row = ay >> 2;
		off = ((row + fy) & 1) ? 4 : 0;
		sx = (ax + off) >> 3;
		lx = (ax + off) & 7;
		ly = ay & 3;
		n = fbm(ax * 0.4f, (ay + fy * 16) * 0.4f, 33);
		if (lx == 0 || ly == 3) {
			col(o, .10f, .09f, .09f);
			o->h = 0;
			break;
		}
		col(o, .40f, .36f, .33f);
		if (hf(sx, row + fy * 8, 34) < 0.3f)
			col(o, .36f, .36f, .38f);
		shade(o, (0.75f + 0.35f * hf(sx, row + fy * 8, 35)) * (0.85f + 0.3f * n));
		o->h = 0.7f + 0.3f * n - (ly == 0 ? 0.25f : 0) - (lx == 1 ? 0.2f : 0);
		o->s = 0.15f;
		break;
	case M_MAGMA:		/* basalt with glowing seams */
		n = fbm(ax * 0.25f, (ay + fy * 16) * 0.25f, 41);
		col(o, .17f, .13f, .13f);
		shade(o, 0.6f + 0.7f * n);
		o->h = n;
		t = fabsf(vnoise(ax * 0.09f + 3, (ay + fy * 16) * 0.09f, 42) - 0.5f) +
		    0.04f * (vnoise(ax * 0.5f, (ay + fy * 16) * 0.5f, 43) - 0.5f);
		if (t < 0.06f) {
			float g = 1 - t / 0.06f;
			g *= g;
			col(o, mixf(.2f, .9f, g), mixf(.12f, .4f, g), .1f);
			o->er = 2.6f * g; o->eg = 0.75f * g; o->eb = 0.12f * g;
			o->h = 0.1f;
			o->a = A_MAGMA;
		}
		o->s = 0.25f;
		break;
	case M_QUARTZ: {	/* pale crystal facets */
		int cx0 = ax / 5, cy0 = (ay + fy * 16) / 5, i, j, bx = 0, by = 0;
		float bd = 99, d2 = 99, px = ax, py = ay + fy * 16;
		for (j = -1; j <= 1; j++)
			for (i = -1; i <= 1; i++) {
				float fx = (cx0 + i) * 5 + hf(cx0 + i, cy0 + j, 51) * 5;
				float fyy = (cy0 + j) * 5 + hf(cx0 + i, cy0 + j, 52) * 5;
				float d = (px - fx) * (px - fx) + (py - fyy) * (py - fyy);
				if (d < bd) { d2 = bd; bd = d; bx = cx0 + i; by = cy0 + j; }
				else if (d < d2) d2 = d;
			}
		col(o, .70f, .68f, .76f);
		shade(o, 0.7f + 0.4f * hf(bx, by, 53));
		o->h = 1 - sqrtf(bd) * 0.25f;
		if (sqrtf(d2) - sqrtf(bd) < 0.8f) {
			shade(o, 0.6f);
			o->h = 0;
		}
		if (hf(ax, ay + fy * 16, 54) < 0.02f) {
			o->er = o->eg = o->eb = 1.6f;
			o->a = A_TWINKLE;
		}
		o->s = 0.6f;
		break;
	}
	case M_VEIN:		/* rock with nuggets of gold */
		tex(M_ROCK, ax, ay + fy * 16, 0, o);
		n = vnoise(ax * 0.5f, (ay + fy * 16) * 0.5f, 61);
		if (n > 0.72f) {
			col(o, .95f, .74f, .26f);
			shade(o, 0.7f + (n - 0.72f) * 1.5f);
			o->h = 1;
			o->s = 0.9f;
			if (hf(ax, ay + fy * 16, 62) < 0.15f) {
				o->er = 0.9f; o->eg = 0.65f; o->eb = 0.2f;
				o->a = A_TWINKLE;
			}
		}
		break;
	case M_PERM:		/* the level's edge: dark slate */
	case M_PERM_FRONT:
		ly = ay & 7;
		lx = (ax + (((ay >> 3) + fy) & 1) * 8) & 15;
		col(o, .20f, .22f, .27f);
		shade(o, 0.8f + 0.4f * fbm(ax * 0.3f, (ay + fy * 16) * 0.3f, 71));
		o->h = 0.8f;
		if (ly == 0 || lx == 0) {
			col(o, .07f, .07f, .09f);
			o->h = 0;
		} else if ((lx == 2 || lx == 13) && (ly == 2 || ly == 5)) {
			col(o, .55f, .55f, .58f);	/* rivets */
			o->h = 1;
			o->s = 0.8f;
		}
		break;
	case M_TWALL:		/* the town wall's capstones, mossy */
		n = fbm(ax * 0.2f, ay * 0.2f, 81);
		col(o, .50f, .49f, .45f);
		shade(o, 0.75f + 0.4f * n);
		o->h = 0.6f + 0.4f * n;
		if ((ax & 7) == 0) { shade(o, 0.5f); o->h = 0.2f; }
		if (fbm(ax * 0.12f, ay * 0.12f, 82) > 0.58f) {
			col(o, .28f, .42f, .18f);
			shade(o, 0.8f + 0.4f * hf(ax, ay, 83));
		}
		break;
	case M_TWALL_FRONT: {	/* fieldstones */
		int cx0 = ax / 6, cy0 = (ay + fy * 16) / 5, i, j, bx = 0, by = 0;
		float bd = 99, d2 = 99, px = ax, py = ay + fy * 16;
		for (j = -1; j <= 1; j++)
			for (i = -1; i <= 1; i++) {
				float fx = (cx0 + i) * 6 + 1 + hf(cx0 + i, cy0 + j, 84) * 4;
				float fyy = (cy0 + j) * 5 + 1 + hf(cx0 + i, cy0 + j, 85) * 3;
				float d = (px - fx) * (px - fx) * 0.7f + (py - fyy) * (py - fyy);
				if (d < bd) { d2 = bd; bd = d; bx = cx0 + i; by = cy0 + j; }
				else if (d < d2) d2 = d;
			}
		col(o, .48f, .46f, .42f);
		if (hf(bx, by, 86) < 0.3f) col(o, .44f, .42f, .44f);
		shade(o, 0.7f + 0.4f * hf(bx, by, 87));
		o->h = 1 - sqrtf(bd) * 0.22f;
		if (sqrtf(d2) - sqrtf(bd) < 0.9f) {
			col(o, .12f, .11f, .10f);
			o->h = 0;
		}
		break;
	}
	case M_ROOF: {		/* overlapping shingles */
		float c[3];
		row = ay >> 2;
		off = (row & 1) * 3;
		lx = (ax + off) % 6;
		ly = ay & 3;
		roof_colour(ax >> 4, ay >> 4, c);
		col(o, c[0], c[1], c[2]);
		shade(o, (0.82f + 0.26f * hf((ax + off) / 6, row, 91)) *
		    (0.9f + 0.2f * vnoise(ax * 0.08f, ay * 0.08f, 92)));
		o->h = 0.3f + 0.22f * ly;
		if (lx == 0) { shade(o, 0.7f); o->h -= 0.25f; }
		if (ly == 0) shade(o, 0.78f);
		if (ly == 3) shade(o, 1.1f);
		o->s = 0.2f;
		break;
	}
	case M_HOUSE:		/* timber frame and plaster */
	case M_SHOP:
		lx = ax & 15;
		n = fbm(ax * 0.3f, (ay + fy * 16) * 0.3f, 101);
		col(o, .86f, .80f, .66f);
		shade(o, 0.85f + 0.2f * n);
		o->h = 0.6f + 0.2f * n;
		if (ay >= 13) {				/* stone footing */
			col(o, .46f, .44f, .40f);
			shade(o, 0.8f + 0.3f * hf((ax + (ay & 1) * 2) >> 2, ay, 102));
			o->h = ((ax + (ay & 1) * 2) & 3) == 0 || ay == 13 ? 0.2f : 0.8f;
			break;
		}
		if (m == M_SHOP && lx >= 5 && lx <= 10 && ay >= 6) {	/* door */
			if (ay == 6 && (lx == 5 || lx == 10))
				break;
			col(o, .40f, .24f, .12f);
			shade(o, (lx & 1) ? 0.85f : 1.0f);
			o->h = (lx == 5 || lx == 10 || ay == 6) ? 1 : 0.5f;
			if (lx == 9 && ay == 10) { col(o, .9f, .75f, .3f); o->s = 0.9f; o->h = 1; }
			break;
		}
		if (lx == 0 || lx == 15 || ay <= 1 || ay == 12) {	/* beams */
			col(o, .30f, .19f, .11f);
			shade(o, 0.85f + 0.3f * hf(ax, ay, 103));
			o->h = 1;
			if (ay <= 1) shade(o, 0.6f);	/* under the eaves */
			break;
		}
		if (m == M_HOUSE && (lx == 3 || lx == 12) && ay >= 2 && ay <= 11) {
			col(o, .30f, .19f, .11f);	/* braces */
			o->h = 1;
			break;
		}
		if (((m == M_HOUSE && lx >= 5 && lx <= 10) ||
		    (m == M_SHOP && (lx >= 1 && lx <= 3 || lx >= 12 && lx <= 14))) &&
		    ay >= 4 && ay <= 9) {		/* windows */
			int cross = (m == M_HOUSE && (lx == 7 || lx == 8)) || ay == 6 ||
			    ay == 4 || ay == 9 || (m == M_SHOP && (lx == 1 || lx == 14));
			if (cross) {
				col(o, .30f, .19f, .11f);
				o->h = 1;
				break;
			}
			col(o, .12f, .14f, .18f);
			o->h = 0.1f;
			o->s = 0.9f;
			if (V.night && (m == M_SHOP || hf(ax >> 4, fy, 104) < 0.7f)) {
				col(o, .9f, .7f, .4f);
				o->er = 2.4f; o->eg = 1.4f; o->eb = 0.55f;
				o->a = A_WINDOW;
			}
		}
		break;
	case M_DOOR_TOP:	/* a door seen from above: its top edge */
		col(o, .44f, .29f, .16f);
		shade(o, 0.8f + 0.3f * hf(ax / 3, ay >> 2, 111));
		o->h = ((ax % 3) == 0) ? 0.3f : 0.8f;
		if ((ay & 15) == 0 || (ay & 15) == 15) { col(o, .30f, .29f, .30f); o->h = 1; o->s = 0.7f; }
		break;
	case M_DOOR:		/* planks and iron bands */
		lx = ax & 15;
		col(o, .46f, .30f, .17f);
		shade(o, 0.8f + 0.3f * hf(lx / 3, fy, 112));
		o->h = (lx % 3 == 0) ? 0.2f : 0.75f;
		if (lx == 0 || lx == 15) { col(o, .26f, .24f, .24f); o->h = 1; }
		if (ay == 1 || ay == 6) {
			col(o, .30f, .30f, .33f);
			o->h = 1;
			o->s = 0.7f;
		}
		if (lx == 11 && ay == 4) { col(o, .85f, .7f, .3f); o->h = 1; o->s = 1; }
		break;
	case M_RUBBLE: {	/* a heap of broken rock */
		int cx0 = ax / 4, cy0 = (ay + fy * 16) / 4, i, j, bx = 0, by = 0;
		float bd = 99, px = ax, py = ay + fy * 16;
		for (j = -1; j <= 1; j++)
			for (i = -1; i <= 1; i++) {
				float fx = (cx0 + i) * 4 + hf(cx0 + i, cy0 + j, 121) * 4;
				float fyy = (cy0 + j) * 4 + hf(cx0 + i, cy0 + j, 122) * 4;
				float d = (px - fx) * (px - fx) + (py - fyy) * (py - fyy);
				if (d < bd) { bd = d; bx = cx0 + i; by = cy0 + j; }
			}
		col(o, .40f, .37f, .33f);
		shade(o, 0.6f + 0.5f * hf(bx, by, 123));
		o->h = clampf(1 - bd * 0.12f, 0, 1);
		break;
	}
	case M_COBBLE: {	/* rounded cobbles, set in sand */
		int cx0 = (int)floorf(ax / 5.0f), cy0 = (int)floorf(ay / 4.0f), i, j;
		int bx = 0, by = 0;
		float bd = 1e9f, d2 = 1e9f, px = ax + 0.5f, py = ay + 0.5f, e;
		for (j = -1; j <= 1; j++)
			for (i = -1; i <= 1; i++) {
				float fx = (cx0 + i) * 5 + 1 + hf(cx0 + i, cy0 + j, 211) * 3;
				float fyy = (cy0 + j) * 4 + 1 + hf(cx0 + i, cy0 + j, 212) * 2;
				float d = (px - fx) * (px - fx) * 0.7f + (py - fyy) * (py - fyy);
				if (d < bd) { d2 = bd; bd = d; bx = cx0 + i; by = cy0 + j; }
				else if (d < d2) d2 = d;
			}
		e = sqrtf(d2) - sqrtf(bd);
		if (e < 0.6f) {
			col(o, .36f, .31f, .24f);	/* sand between */
			shade(o, 0.8f + 0.3f * hf(ax, ay, 213));
			o->h = 0;
			o->s = 0.05f;
			break;
		}
		t = hf(bx, by, 214);
		col(o, .52f, .48f, .43f);
		if (t < 0.25f) col(o, .47f, .45f, .44f);
		else if (t > 0.8f) col(o, .56f, .47f, .38f);
		shade(o, 0.8f + 0.3f * hf(bx, by, 215));
		o->h = clampf(e / 2.2f, 0, 1);
		if (e > 1.6f && hf(ax, ay, 216) < 0.25f) shade(o, 1.08f);
		/* worn smooth: they shine */
		o->s = 0.25f;
		break;
	}
	case M_FOREST: {	/* moss, needles and fallen leaves */
		n = fbm(ax * 0.07f, ay * 0.07f, 221);
		col(o, mixf(.16f, .26f, n), mixf(.24f, .32f, n), mixf(.10f, .12f, n));
		t = hf(ax, ay, 222);
		shade(o, 0.7f + 0.45f * t);
		o->h = 0.2f + 0.6f * t;
		t = hf(ax >> 1, ay >> 1, 223);
		if (t < 0.06f) {			/* fallen leaves */
			int k = (int)(hsh(ax >> 1, ay >> 1, 224) % 3);
			if (k == 0) col(o, .55f, .32f, .12f);
			if (k == 1) col(o, .62f, .48f, .18f);
			if (k == 2) col(o, .40f, .22f, .12f);
			o->h = 0.8f;
		} else if (t > 0.985f) {		/* a small fern */
			col(o, .30f, .46f, .18f);
			o->h = 1;
		}
		o->s = 0.04f;
		break;
	}
	default:
		col(o, 0, 0, 0);
		o->h = 0;
	}
}

/* ---------------------------------------------------------------- */
/* writing the G-buffer                                              */

static inline void gput(int px, int py, const struct texel *t, float nx,
    float ny, float nz, int kind, float wx, float wy, float wz, float lx,
    float ly, float ao)
{
	size_t i;
	float l;

	if (px < 0 || py < 0 || px >= bw || py >= bh)
		return;
	i = (size_t)py * bw + px;
	alb[3 * i] = (unsigned char)clampf(t->r * 255, 0, 255);
	alb[3 * i + 1] = (unsigned char)clampf(t->g * 255, 0, 255);
	alb[3 * i + 2] = (unsigned char)clampf(t->b * 255, 0, 255);
	emi[3 * i] = (unsigned char)clampf(t->er * 64, 0, 255);
	emi[3 * i + 1] = (unsigned char)clampf(t->eg * 64, 0, 255);
	emi[3 * i + 2] = (unsigned char)clampf(t->eb * 64, 0, 255);
	l = 1 / sqrtf(nx * nx + ny * ny + nz * nz + 1e-9f);
	nrm[3 * i] = (signed char)(nx * l * 127);
	nrm[3 * i + 1] = (signed char)(ny * l * 127);
	nrm[3 * i + 2] = (signed char)(nz * l * 127);
	knd[i] = (unsigned char)kind;
	wp[3 * i] = wx;
	wp[3 * i + 1] = wy;
	wp[3 * i + 2] = wz;
	lu[2 * i] = lx;
	lu[2 * i + 1] = ly;
	aob[i] = (unsigned char)clampf(ao * 255, 0, 255);
	spc[i] = (unsigned char)clampf(t->s * 255, 0, 255);
	anm[i] = (unsigned char)t->a;
}

/* the floor-like material for square x, y */
static int floor_mat(void)
{
	return V.town ? M_GRASS : M_FLOOR;
}

/* a road or path in the town, or a shop's door at the end of one */
static int is_road(int x, int y)
{
	int t;

	if (x < 0 || y < 0 || x >= MW || y >= MH)
		return 0;
	t = ct[y][x];
	if (t >= T_STORE_GENERAL && t <= T_STORE_HOME)
		return 1;
	return V.town && (cf[y][x] & HD_ROAD) && !blk(x, y);
}

/* a flower bed along the foot of a house's front */
static int flower_bed(int x, int y)
{
	return V.town && y >= 2 && bld[y - 2][x] && !blk(x, y - 1) &&
	    !blk(x, y) && !is_road(x, y) && !is_road(x, y - 1) &&
	    ct[y][x] != CT_FOREST;
}

/* the light ambient occlusion makes near walls, for floor pixel u, v
 * (0..1 across the square) of square x, y */
static float floor_ao(int x, int y, float u, float v)
{
	float a = 1, hn = blk(x, y - 1) ? chgt[y - 1][x] : 0, d;

#define AOF(d)	(1 - 0.6f * (1 - smooth(0, 0.42f, (d))))
	if (blk(x - 1, y)) a *= AOF(u);
	if (blk(x + 1, y)) a *= AOF(1 - u);
	if (hn > 0) a *= AOF(v - hn);
	if (blk(x, y + 1)) a *= 0.75f + 0.25f * smooth(0, 0.3f, 1 - v);
	if (blk(x - 1, y - 1) && !blk(x - 1, y) && hn == 0) {
		d = sqrtf(u * u + v * v);
		a *= AOF(d);
	}
	if (blk(x + 1, y - 1) && !blk(x + 1, y) && hn == 0) {
		d = sqrtf((1 - u) * (1 - u) + v * v);
		a *= AOF(d);
	}
#undef AOF
	return a;
}

/* the floor of square x, y, with a decal for stairs, traps and so on */
static void draw_floor(int x, int y, int t)
{
	int i, j, si, sj, m0 = floor_mat(), m;
	int ax0 = (x + V.wx0) * AP, ay0 = (y + V.wy0) * AP;
	int road = is_road(x, y), bed = flower_bed(x, y);
	int rn = is_road(x, y - 1), rs = is_road(x, y + 1), rw = is_road(x - 1, y),
	    re = is_road(x + 1, y);
	struct texel a, b, c;

	if (t == CT_FOREST)
		m0 = M_FOREST;
	for (j = 0; j < AP; j++)
		for (i = 0; i < AP; i++) {
			float h, hx, hy;
			int ax = ax0 + i, ay = ay0 + j;

			m = m0;
			if (road) {
				/* cobbles, with a ragged edge into the grass */
				float e = 99, rag = 1.2f + 2.6f * vnoise(ax * 0.35f, ay * 0.35f, 217);
				if (!rn) e = fminf(e, j + 0.5f);
				if (!rs) e = fminf(e, AP - j - 0.5f);
				if (!rw) e = fminf(e, i + 0.5f);
				if (!re) e = fminf(e, AP - i - 0.5f);
				if (e > rag)
					m = M_COBBLE;
			}
			tex(m, ax, ay, 0, &a);
			tex(m, ax + 1, ay, 0, &b);
			tex(m, ax, ay + 1, 0, &c);
			h = a.h; hx = b.h; hy = c.h;
			if (road && m != M_COBBLE && hf(ax, ay, 218) < 0.5f) {
				/* trodden earth at the road's edge */
				col(&a, .40f, .32f, .22f);
				shade(&a, 0.85f + 0.3f * hf(ax, ay, 219));
				h = hx = hy = 0.3f;
			}
			if (bed && j < 6) {
				/* dark earth, flowers, a kerb of small stones */
				int fk = (int)(hsh((ax + 1) / 3, ay / 3, 231) % 7);
				float fl = hf(ax, ay, 232);
				col(&a, .22f, .15f, .10f);
				shade(&a, 0.8f + 0.4f * fl);
				h = 0.3f; hx = hy = 0.3f;
				if (j == 5) {
					col(&a, .55f, .52f, .47f);
					shade(&a, 0.85f + 0.3f * hf(ax / 2, 0, 233));
					h = 0.8f; hy = 0.3f; hx = (ax & 1) ? 0.5f : 0.8f;
				} else if (fl < 0.55f) {
					col(&a, .20f, .40f, .14f);	/* leaves */
					shade(&a, 0.8f + 0.5f * fl);
					h = 0.6f + fl * 0.6f;
					hx = 0.6f; hy = 0.5f;
					if (((ax + 1) % 3 == 1) && (ay % 3 == 1) && fk < 5) {
						static const float fc[5][3] = {
							{ .92f, .22f, .20f }, { .98f, .82f, .25f },
							{ .95f, .93f, .88f }, { .70f, .40f, .90f },
							{ .98f, .55f, .70f } };
						col(&a, fc[fk][0], fc[fk][1], fc[fk][2]);
						h = 1.2f;
						a.s = 0.3f;
					}
				}
			}
			/* decals */
			if (t == T_STAIRS_DOWN && i >= 2 && i <= 13 && j >= 2 && j <= 13) {
				int step = (j - 2) / 3;
				float d = 1 - 0.2f * step;
				col(&a, .42f * d, .40f * d, .38f * d);
				if ((j - 2) % 3 == 0) shade(&a, 1.25f);
				if (i == 2 || i == 13) { col(&a, .25f, .23f, .22f); }
				h = 0.6f - 0.15f * step - ((j - 2) % 3 == 0 ? 0 : 0.05f);
				hx = h; hy = 0.6f - 0.15f * ((j - 1) / 3);
				a.s = 0.1f;
				if (step == 3) {
					col(&a, .04f, .05f, .08f);
					a.er = 0.05f; a.eg = 0.12f; a.eb = 0.35f;
					a.a = A_PULSE;
				}
			} else if (t == T_STAIRS_UP && i >= 2 && i <= 13 && j >= 1 && j <= 14) {
				int step = 4 - (j - 1) / 3;
				col(&a, .56f, .53f, .48f);
				shade(&a, 0.85f + 0.08f * step + 0.15f * hf(ax, ay, 9));
				if ((j - 1) % 3 == 0) shade(&a, 1.2f);
				if (i == 2 || i == 13) col(&a, .3f, .28f, .26f);
				h = 0.2f + 0.16f * step;
				hx = h;
				hy = 0.2f + 0.16f * (4 - j / 3);
			} else if (t == T_TRAP && i >= 3 && i <= 12 && j >= 3 && j <= 12) {
				col(&a, .45f, .46f, .50f);
				a.s = 0.8f;
				h = hx = hy = 0.8f;
				if ((i & 1) && (j & 1)) { col(&a, .08f, .08f, .09f); h = 0.2f; }
				if (i == 3 || i == 12 || j == 3 || j == 12) { col(&a, .3f, .3f, .32f); h = 1; }
			} else if (t == T_RUNE) {
				float dx = i - 7.5f, dy = j - 7.5f, r = sqrtf(dx * dx + dy * dy);
				if ((r > 4.8f && r < 6.0f) || (fabsf(dx) < 0.6f && r < 4.5f) ||
				    (fabsf(dy + dx * 0.6f) < 0.7f && r < 4.5f)) {
					col(&a, .7f, .5f, .95f);
					a.er = 1.1f; a.eg = 0.4f; a.eb = 1.9f;
					a.a = A_PULSE;
				}
			} else if (t == T_DOOR_OPEN || t == T_DOOR_BROKEN) {
				if (t == T_DOOR_OPEN && (i <= 1 || i >= 14)) {
					col(&a, .30f, .20f, .12f);
					h = hx = hy = 1;
				} else if (j >= 6 && j <= 9) {
					col(&a, .40f, .27f, .15f);
					shade(&a, 0.8f + 0.3f * hf(i / 3, 0, 131));
					h = 0.8f;
				}
				if (t == T_DOOR_BROKEN && hf(ax, ay, 132) < 0.12f) {
					col(&a, .45f, .30f, .17f);
					h = 1;
				}
			} else if (t == T_FLOOR_DARK && !V.town) {
				shade(&a, 0.92f);
			}
			if (!V.town && (t == T_FLOOR || t == T_FLOOR_DARK)) {
				int wx = x + V.wx0, wy = y + V.wy0;
				uint32_t hc = hsh(wx, wy, 251);
				if (hc % 13 == 0) {
					/* a puddle that holds the light */
					float cx = 4 + (hc >> 8 & 7), cy = 6 + (hc >> 12 & 3);
					float dx = (i + 0.5f - cx) / 4.5f, dy = (j + 0.5f - cy) / 2.6f;
					float d = dx * dx + dy * dy + 0.5f * (vnoise(ax * 0.4f, ay * 0.4f, 252) - 0.5f);
					if (d < 1) {
						/* still water: the stone under it, darker, and
						 * a sheen of the sky-light on the far side */
						shade(&a, 0.6f);
						a.b *= 1.12f;
						if (dy < -0.35f && d > 0.45f) {
							col(&a, .36f, .40f, .46f);
						}
						h = hx = hy = 0.5f;
						a.s = 1.0f;
					}
				} else if (hc % 9 == 4) {
					/* old bones */
					int bx = 3 + (hc >> 8 & 7), by = 5 + (hc >> 12 & 3);
					int di = i - bx, dj = j - by;
					if (di >= 0 && di <= 2 && dj >= 0 && dj <= 2 && !(di == 1 && dj == 1 && 0)) {
						col(&a, .78f, .74f, .64f);	/* a skull */
						if (dj == 1 && di != 1) col(&a, .12f, .10f, .09f);
						if (dj == 2 && di == 1) col(&a, .55f, .50f, .42f);
						h = 1; hx = di == 2 ? 0.6f : 1; hy = dj == 2 ? 0.6f : 1;
					} else if ((dj == 4 && di >= -2 && di <= 3) ||
					    (di - dj == -4 && di >= 4 && di <= 7) ||
					    ((di == -3 || di == 4) && (dj == 3 || dj == 5))) {
						col(&a, .70f, .66f, .56f);	/* and the rest */
						h = 0.9f; hx = 0.9f; hy = 0.5f;
					}
				}
				/* grit and pebbles where the floor meets the walls */
				if (floor_ao(x, y, (i + 0.5f) / AP, (j + 0.5f) / AP) < 0.75f &&
				    hf(ax, ay, 253) < 0.07f) {
					col(&a, .38f, .35f, .32f);
					shade(&a, 0.8f + 0.5f * hf(ax, ay, 254));
					h = 1; hx = 0.4f; hy = 0.4f;
				}
			}
			for (sj = 0; sj < KS; sj++)
				for (si = 0; si < KS; si++) {
					int px = x * T + i * KS + si, py = y * T + j * KS + sj;
					float wx = (px + 0.5f) / T, wy = (py + 0.5f) / T;

					gput(px, py, &a, (h - hx) * 2.2f, (h - hy) * 2.2f, 1,
					    K_FLOOR, wx, wy, 0, wx, wy,
					    floor_ao(x, y, wx - x, wy - y));
				}
		}
}

/* the materials of a block's top and front */
static void block_mats(int x, int y, int t, int *top, int *front)
{
	switch (t) {
	case T_MAGMA:		*top = *front = M_MAGMA; return;
	case T_QUARTZ:		*top = *front = M_QUARTZ; return;
	case T_VEIN_TREASURE:	*top = *front = M_VEIN; return;
	case T_DOOR_CLOSED:	*top = M_DOOR_TOP; *front = M_DOOR; return;
	case T_RUBBLE:		*top = *front = M_RUBBLE; return;
	case T_PERMANENT:
		if (V.town) {
			if (town_edge(x, y)) { *top = M_TWALL; *front = M_TWALL_FRONT; }
			else { *top = M_ROOF; *front = M_HOUSE; }
		} else {
			*top = M_PERM; *front = M_PERM_FRONT;
		}
		return;
	}
	if (t >= T_STORE_GENERAL && t <= T_STORE_HOME) {
		*top = M_ROOF;
		*front = M_SHOP;
		return;
	}
	(void)x; (void)y;
	*top = M_ROCK;
	*front = M_BRICK;
}

/* a block's top face, filling its square */
static void draw_top(int x, int y, int t)
{
	int i, j, si, sj, top, front;
	int ax0 = (x + V.wx0) * AP, ay0 = (y + V.wy0) * AP;
	float H = chgt[y][x];
	int ow = !blk(x - 1, y), oe = !blk(x + 1, y), on = !blk(x, y - 1),
	    os = !blk(x, y + 1);
	struct texel a, b, c;
	float hh[AP + 1][AP + 1];

	block_mats(x, y, t, &top, &front);
	/* heights with rounded edges where the block meets open ground */
	for (j = 0; j <= AP; j++)
		for (i = 0; i <= AP; i++) {
			float e = 9;
			tex(top, ax0 + i, ay0 + j, 0, &a);
			if (ow) e = fminf(e, (float)i);
			if (oe) e = fminf(e, (float)(AP - 1 - i));
			if (on) e = fminf(e, (float)j);
			if (os) e = fminf(e, (float)(AP - 1 - j));
			hh[j][i] = a.h * 0.6f - 0.9f * clampf(1 - e / 2.0f, 0, 1);
		}
	(void)b; (void)c;
	for (j = 0; j < AP; j++)
		for (i = 0; i < AP; i++) {
			float nx = (hh[j][i] - hh[j][i + 1]) * 2.2f;
			float ny = (hh[j][i] - hh[j + 1][i]) * 2.2f;
			float edge = 9;

			tex(top, ax0 + i, ay0 + j, 0, &a);
			if (ow) edge = fminf(edge, (float)i);
			if (oe) edge = fminf(edge, (float)(AP - 1 - i));
			if (on) edge = fminf(edge, (float)j);
			if (os) edge = fminf(edge, (float)(AP - 1 - j));
			if (edge < 1)
				shade(&a, 1.1f);	/* worn, lit lips */
			if (top == M_ROOF && bld[y][x]) {
				/* a pitched roof, its ridge running east-west */
				int b = bld[y][x] - 1;
				float v = (y - by0[b] + (j + 0.5f) / AP) /
				    (by1[b] - by0[b] + 1);
				float rv = fabsf(v - 0.5f);
				if (rv < 0.5f / (by1[b] - by0[b] + 1) / AP + 0.001f) {
					shade(&a, 0.7f);	/* ridge cap */
					ny = 0; nx = 0;
				} else {
					ny += v < 0.5f ? -0.75f : 0.65f;
					shade(&a, v < 0.5f ? 0.92f : 1.0f);
				}
				if (edge < 1)
					col(&a, .25f, .17f, .11f);	/* eaves */
			}
			if (t >= T_STORE_GENERAL && t <= T_STORE_HOME &&
			    i >= 2 && i <= 13 && j >= 4 && j <= 12) {
				/* the shop's sign, a board on the roof */
				nx = ny = 0;
				col(&a, .42f, .28f, .15f);
				if (i == 2 || i == 13 || j == 4 || j == 12)
					col(&a, .25f, .16f, .09f);
				else if (i >= 4 && i <= 11 && j >= 5 && j <= 10 &&
				    sign_px(t, i - 4, j - 5)) {
					col(&a, .98f, .82f, .40f);
					a.s = 0.9f;
					if (V.night) {
						a.er = 0.8f; a.eg = 0.55f; a.eb = 0.15f;
						a.a = A_WINDOW;
					}
				}
			}
			for (sj = 0; sj < KS; sj++)
				for (si = 0; si < KS; si++) {
					int px = x * T + i * KS + si, py = y * T + j * KS + sj;
					float wx = (px + 0.5f) / T, wy = (py + 0.5f) / T;

					gput(px, py, &a, nx, ny, 1, K_TOP, wx, wy, H,
					    wx, wy, 1);
				}
		}
}

/* a block's front face, hanging into the square to the south */
static void draw_front(int x, int y, int t)
{
	int i, j, si, sj, top, front, fh;
	int ax0 = (x + V.wx0) * AP, fy = y + V.wy0;
	float H = chgt[y][x];
	int ow = !blk(x - 1, y), oe = !blk(x + 1, y);
	struct texel a, b, c;

	if (y + 1 < MH && blk(x, y + 1))
		return;			/* hidden by the block in front */
	block_mats(x, y, t, &top, &front);
	fh = (int)(H * AP + 0.5f);
	for (j = 0; j < fh; j++)
		for (i = 0; i < AP; i++) {
			float hx, hy, h, nx, nz, ao;

			tex(front, ax0 + i, j, fy, &a);
			tex(front, ax0 + i + 1, j, fy, &b);
			tex(front, ax0 + i, j + 1, fy, &c);
			h = a.h; hx = b.h; hy = c.h;
			/* rounded top lip and sides */
			if (j == 0) h -= 0.5f;
			if (ow && i == 0) h -= 0.5f;
			if (oe && i == AP - 1) { hx = h; h -= 0.5f; }
			nx = (h - hx) * 2.0f;
			nz = (hy - h) * 2.0f;
			if (j == 0) nz += 0.9f;
			if (ow && i == 0) nx -= 0.7f;
			if (oe && i == AP - 1) nx += 0.7f;
			ao = 0.45f + 0.55f * smooth(0, 0.6f, (float)(fh - j) / AP);
			if (front == M_BRICK) {
				float st = vnoise((ax0 + i) * 0.45f, fy * 3.1f, 241);
				if (j >= fh - 2) {
					/* a plinth of bigger stones */
					col(&a, .30f, .27f, .25f);
					shade(&a, 0.8f + 0.35f * hf((ax0 + i + 3) / 6, fy, 242));
					if ((ax0 + i + 3) % 6 == 0) shade(&a, 0.5f);
					if (j == fh - 2) { nz += 0.7f; shade(&a, 1.15f); }
				} else if (st > 0.72f && hf(ax0 + i, j, 243) < 0.85f) {
					/* damp running down */
					shade(&a, 0.72f);
					a.r *= 0.9f;
					a.s = 0.75f;
					if (j > fh - 6 && st > 0.8f) {
						col(&a, .17f, .24f, .12f);	/* moss */
						a.s = 0.1f;
					}
				}
				/* cobwebs in the corners of rooms */
				if (j < 7 && (y + 1 < MH) && (cf[y + 1][x] & HD_ROOM) &&
				    hsh(x + V.wx0, y + V.wy0, 244) % 3 == 0) {
					int ci = -1;
					if (blk(x - 1, y + 1) && i < 8) ci = i;
					else if (blk(x + 1, y + 1) && i >= 8) ci = AP - 1 - i;
					if (ci >= 0) {
						float r = sqrtf((float)(ci * ci + j * j)), an = atan2f((float)j, (float)ci);
						float sp = fmodf(an + 0.05f, 0.39f);
						if (r < 7.5f && (sp < 0.1f || fabsf(r - 2.5f) < 0.35f ||
						    fabsf(r - 4.6f) < 0.35f || fabsf(r - 6.6f) < 0.35f)) {
							a.r = mixf(a.r, .62f, 0.7f);
							a.g = mixf(a.g, .62f, 0.7f);
							a.b = mixf(a.b, .64f, 0.7f);
							nx = 0; nz = 0.4f;
							a.s = 0.3f;
						}
					}
				}
			}
			if (banner[y][x] && i >= 3 && i <= 12 && j >= 0 && j <= 11) {
				static const float bc[4][3] = {
					{ .46f, .07f, .08f }, { .10f, .15f, .42f },
					{ .10f, .30f, .14f }, { .32f, .10f, .38f } };
				const float *c3 = bc[banner[y][x] - 1];
				int bi = i - 3;
				if (j == 0) {
					col(&a, .16f, .15f, .16f);	/* the rod */
					a.s = 0.7f; nz = 0.8f; nx = 0;
					if (bi == 0 || bi == 9) shade(&a, 1.4f);
				} else if (bi >= 1 && bi <= 8 &&
				    !(j >= 10 && (bi == 4 || bi == 5)) && !(j == 11 && (bi == 3 || bi == 6))) {
					col(&a, c3[0], c3[1], c3[2]);
					nx = sinf(bi * 1.7f + 0.6f) * 0.45f;
					nz = 0.1f;
					shade(&a, 0.85f + 0.3f * (nx + 0.45f));
					if (bi == 1 || bi == 8 || j == 1) {
						col(&a, .78f, .62f, .25f);	/* gold trim */
						a.s = 0.6f;
					}
					{	/* the emblem: a gold sun */
						float ex = bi - 4.5f, ey = j - 5.5f;
						if (fabsf(ex) + fabsf(ey) < 2.6f && (fabsf(ex) + fabsf(ey) > 1.4f || (bi + j) % 2)) {
							col(&a, .90f, .74f, .30f);
							a.s = 0.7f;
						}
					}
					ao = 0.85f;
				}
			}
			if (sconce[y][x] && i >= 5 && i <= 10) {
				/* an iron sconce with a flame */
				int fj = j - (fh - 10);
				if (fj >= 0 && fj <= 3 && i >= 6 && i <= 9) {
					int core = fj >= 1 && fj <= 2 && (i == 7 || i == 8);
					if (!(fj == 0 && (i == 6 || i == 9))) {
						col(&a, 1, .7f, .3f);
						a.er = core ? 4.5f : 3.0f;
						a.eg = core ? 3.6f : 1.4f;
						a.eb = core ? 1.6f : 0.3f;
						a.a = A_FLAME;
						nx = 0; nz = 0;
					}
				} else if (fj == 4) {
					col(&a, .22f, .21f, .22f);
					a.s = 0.8f; nz = 0.8f;
				} else if (fj >= 5 && fj <= 7 && (i == 7 || i == 8)) {
					col(&a, .18f, .17f, .18f);
					a.s = 0.6f;
				}
			}
			for (sj = 0; sj < KS; sj++)
				for (si = 0; si < KS; si++) {
					int px = x * T + i * KS + si;
					int py = (y + 1) * T + j * KS + sj;
					float wx = (px + 0.5f) / T;
					float wz = H - (j * KS + sj + 0.5f) / T;

					if (py >= bh)
						continue;
					gput(px, py, &a, nx, 1, nz, K_FRONT, wx,
					    (float)(y + 1), wz, wx, y + 1.05f, ao);
				}
		}
}

/* ---------------------------------------------------------------- */
/* sprites                                                           */

#define SM	48		/* the largest sprite, art px */
struct sprite {
	unsigned char r[SM][SM], g[SM][SM], b[SM][SM], a[SM][SM];
	signed char nx[SM][SM], ny[SM][SM];
	unsigned char e[SM][SM];	/* glows */
	int w, h;			/* its size */
	int foot;			/* lowest opaque row */
};
static struct sprite spr[T_FLOOR];

/* the main colour of a tile's sprite */
static void base_colour(int t, float *c)
{
	static const float items[30][3] = {
		{ .80f, .20f, .35f }, { .90f, .84f, .66f }, { .95f, .78f, .30f },
		{ .95f, .78f, .30f }, { .55f, .38f, .22f }, { .55f, .60f, .75f },
		{ .95f, .70f, .30f }, { .55f, .36f, .20f }, { .55f, .42f, .28f },
		{ .70f, .72f, .78f }, { .65f, .55f, .40f }, { .72f, .74f, .80f },
		{ .45f, .30f, .20f }, { .55f, .40f, .28f }, { .35f, .45f, .60f },
		{ .82f, .84f, .90f }, { .60f, .58f, .58f }, { .70f, .70f, .74f },
		{ .62f, .44f, .26f }, { .75f, .70f, .62f }, { .55f, .55f, .60f },
		{ .62f, .60f, .58f }, { .72f, .52f, .30f }, { .90f, .55f, .20f },
		{ .30f, .40f, .85f }, { .85f, .75f, .40f }, { 1.0f, .82f, .30f },
		{ .40f, .85f, .95f }, { .70f, .65f, .60f }, { .70f, .62f, .52f },
	};
	/* a..z (the classes Umoria uses), then the mushroom and coins */
	static const char *lc = "abcdefghijklmnopqrstwyz";
	static const float lower[23][3] = {
		{ .62f, .28f, .18f }, { .45f, .38f, .55f }, { .85f, .55f, .20f },
		{ .30f, .70f, .35f }, { .92f, .88f, .80f }, { .80f, .62f, .35f },
		{ .62f, .62f, .58f }, { .76f, .52f, .36f }, { .62f, .82f, .40f },
		{ .92f, .88f, .45f }, { .45f, .60f, .28f }, { .80f, .74f, .66f },
		{ .40f, .70f, .50f }, { .25f, .60f, .60f }, { .40f, .52f, .24f },
		{ .30f, .45f, .78f }, { .58f, .44f, .30f }, { .58f, .50f, .44f },
		{ .90f, .88f, .80f }, { .70f, .50f, .35f }, { .85f, .55f, .62f },
		{ .82f, .72f, .30f }, { .52f, .60f, .46f },
	};
	static const char *uc = "ABCDEFGHJKLMOPQRSTUVWXYZ";
	static const float upper[24][3] = {
		{ .80f, .68f, .40f }, { .55f, .48f, .40f }, { .62f, .48f, .30f },
		{ .78f, .22f, .18f }, { .45f, .75f, .92f }, { .45f, .60f, .28f },
		{ .80f, .85f, .95f }, { .62f, .38f, .58f }, { .38f, .62f, .30f },
		{ .28f, .40f, .58f }, { .62f, .48f, .82f }, { .82f, .76f, .58f },
		{ .58f, .50f, .30f }, { .68f, .45f, .30f }, { .80f, .35f, .80f },
		{ .32f, .60f, .40f }, { .30f, .28f, .36f }, { .38f, .52f, .38f },
		{ .62f, .22f, .22f }, { .50f, .14f, .22f }, { .58f, .58f, .72f },
		{ .58f, .54f, .46f }, { .90f, .94f, .98f }, { .42f, .68f, .76f },
	};
	int i;

	c[0] = c[1] = c[2] = 0.75f;
	if (t < 30) {
		memcpy(c, items[t], sizeof items[t]);
	} else if (t >= T_m_a && t <= T_m_z) {
		i = t - T_m_a;
		if (i < (int)strlen(lc))
			memcpy(c, lower[i], sizeof lower[i]);
	} else if (t == T_m_mushroom) {
		c[0] = .80f; c[1] = .35f; c[2] = .55f;
	} else if (t == T_m_coins) {
		c[0] = .95f; c[1] = .78f; c[2] = .30f;
	} else if (t >= T_M_A && t <= T_M_Z) {
		i = t - T_M_A;
		if (i < (int)strlen(uc))
			memcpy(c, upper[i], sizeof upper[i]);
	}
}

/* fill a sprite's normals from its silhouette: a soft pillow, so the
 * flat art reads as a rounded figure under the light */
static void sprite_normals(struct sprite *s)
{
	float d[SM][SM];
	int i, j, it, W = s->w, H = s->h, n = W > 16 ? 7 : 4;
	float k = W > 16 ? 26 : 40;

	for (j = 0; j < H; j++)
		for (i = 0; i < W; i++)
			d[j][i] = s->a[j][i] ? 99 : 0;
	for (it = 0; it < n; it++)
		for (j = 0; j < H; j++)
			for (i = 0; i < W; i++) {
				float m = d[j][i];
				if (m == 0) continue;
				m = fminf(m, (i > 0 ? d[j][i - 1] : 0) + 1);
				m = fminf(m, (i < W - 1 ? d[j][i + 1] : 0) + 1);
				m = fminf(m, (j > 0 ? d[j - 1][i] : 0) + 1);
				m = fminf(m, (j < H - 1 ? d[j + 1][i] : 0) + 1);
				d[j][i] = m;
			}
	for (j = 0; j < H; j++)
		for (i = 0; i < W; i++) {
			float l = i > 0 ? d[j][i - 1] : 0, r = i < W - 1 ? d[j][i + 1] : 0;
			float u = j > 0 ? d[j - 1][i] : 0, w = j < H - 1 ? d[j + 1][i] : 0;
			s->nx[j][i] = (signed char)clampf((l - r) * k, -127, 127);
			s->ny[j][i] = (signed char)clampf((u - w) * k, -127, 127);
		}
	s->foot = 0;
	for (j = 0; j < H; j++)
		for (i = 0; i < W; i++)
			if (s->a[j][i])
				s->foot = j;
}

/* colour a 1-bit tile: its lines in the class colour, the shapes they
 * enclose filled darker, and a dark outline round the whole figure */
static void colourise(int t, struct sprite *s)
{
	const unsigned char *a = &mm_tiles[t * 32];
	unsigned char on[AP][AP], out[AP][AP];
	int i, j, ch, qx[AP * AP], qy[AP * AP], qh = 0, qt = 0;
	float c[3];

	base_colour(t, c);
	for (j = 0; j < AP; j++)
		for (i = 0; i < AP; i++) {
			on[j][i] = (((a[2 * j] << 8) | a[2 * j + 1]) >> (15 - i)) & 1;
			out[j][i] = 0;
		}
	/* outside: reached from the edge through dark pixels */
	for (j = 0; j < AP; j++)
		for (i = 0; i < AP; i++)
			if ((i == 0 || j == 0 || i == AP - 1 || j == AP - 1) && !on[j][i]) {
				out[j][i] = 1;
				qx[qt] = i; qy[qt++] = j;
			}
	while (qh < qt) {
		int x = qx[qh], y = qy[qh++], d;
		static const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
		for (d = 0; d < 4; d++) {
			int nx = x + dx[d], ny = y + dy[d];
			if (nx < 0 || ny < 0 || nx >= AP || ny >= AP) continue;
			if (on[ny][nx] || out[ny][nx]) continue;
			out[ny][nx] = 1;
			qx[qt] = nx; qy[qt++] = ny;
		}
	}
	memset(s, 0, sizeof *s);
	s->w = s->h = AP;
	for (j = 0; j < AP; j++)
		for (i = 0; i < AP; i++) {
			float m = 0;
			if (on[j][i]) {
				m = 1.0f - 0.18f * j / AP;	/* lit from above */
				ch = 1;
			} else if (!out[j][i]) {
				m = 0.55f - 0.15f * j / AP;
				ch = 1;
			} else {
				int x, y, near = 0;
				for (y = j - 1; y <= j + 1; y++)
					for (x = i - 1; x <= i + 1; x++)
						if (x >= 0 && y >= 0 && x < AP && y < AP &&
						    (on[y][x] || !out[y][x]))
							near = 1;
				if (!near) continue;
				s->r[j][i] = (unsigned char)(c[0] * 255 * 0.18f);
				s->g[j][i] = (unsigned char)(c[1] * 255 * 0.15f);
				s->b[j][i] = (unsigned char)(c[2] * 255 * 0.2f + 8);
				s->a[j][i] = 255;
				continue;
			}
			s->r[j][i] = (unsigned char)clampf(c[0] * m * 255, 0, 255);
			s->g[j][i] = (unsigned char)clampf(c[1] * m * 255, 0, 255);
			s->b[j][i] = (unsigned char)clampf(c[2] * m * 255, 0, 255);
			s->a[j][i] = 255;
			(void)ch;
		}
	/* things that glow a little */
	if (t == T_GEM || t == T_POTION || t == T_LIGHT || t == T_M_E ||
	    t == T_m_e || t == T_GOLD || t == T_m_coins)
		for (j = 0; j < AP; j++)
			for (i = 0; i < AP; i++)
				if (on[j][i])
					s->e[j][i] = 1;
	sprite_normals(s);
}

/* a pixel of the drawn sprites: palette colour c in tone k (see
 * tools/hdsprites.py, which must agree) */
static void tone_rgb(const struct hd_palette *p, int k, unsigned char *o)
{
	static const float f[6] = { 0.42f, 0.62f, 0.80f, 1.0f, 1.15f, 1.32f };
	float r = p->r, g = p->g, b = p->b, m = f[k];

	if (k == 0) {			/* outline: dark, toward violet */
		r = r * 0.30f + 14; g = g * 0.26f + 10; b = b * 0.32f + 22;
	} else if (m < 1) {		/* shadows go cool */
		r *= m * 0.94f; g *= m * 0.97f; b = b * m * 1.08f + 6;
	} else if (k == 5) {		/* highlights warm */
		r = r * m + 18; g = g * m + 14; b = b * m + 4;
	} else {
		r *= m; g *= m; b *= m;
	}
	o[0] = (unsigned char)clampf(r, 0, 255);
	o[1] = (unsigned char)clampf(g, 0, 255);
	o[2] = (unsigned char)clampf(b, 0, 255);
}

/* a drawn sprite from hd_sprites.c */
static void from_art(const struct hd_art *art, struct sprite *s)
{
	int i, j, k;
	int twinkle = art->tile == T_GEM || art->tile == T_POTION ||
	    art->tile == T_GOLD || art->tile == T_m_coins ||
	    art->tile == T_RING || art->tile == T_AMULET;

	memset(s, 0, sizeof *s);
	s->w = art->w < SM ? art->w : SM;
	s->h = art->h < SM ? art->h : SM;
	for (j = 0; j < s->h; j++)
		for (i = 0; i < s->w; i++) {
			const char *q = art->px + 2 * ((size_t)j * art->w + i);
			int ch = q[0], tn = q[1] - '0';
			unsigned char c[3];
			if (ch == '.' || ch == 0) continue;
			for (k = 0; hd_palette[k].c && hd_palette[k].c != ch; k++)
				;
			if (!hd_palette[k].c) continue;
			if (tn < 0 || tn > 5) tn = 3;
			tone_rgb(&hd_palette[k], tn, c);
			s->r[j][i] = c[0];
			s->g[j][i] = c[1];
			s->b[j][i] = c[2];
			s->a[j][i] = 255;
			if (tn == 0) continue;
			switch (hd_palette[k].glow) {
			case 1: s->e[j][i] = 5; break;	/* eyes */
			case 2: s->e[j][i] = 3; break;	/* flame */
			case 3: s->e[j][i] = 4; break;	/* its core */
			default:
				if (twinkle && strchr("wcyrY", ch))
					s->e[j][i] = 1;
			}
		}
	sprite_normals(s);
}

static void init_sprites(void)
{
	int t, k;

	for (t = 0; t < T_FLOOR && t < mm_ntiles; t++)
		colourise(t, &spr[t]);
	for (k = 0; hd_art[k].tile >= 0; k++)
		if (hd_art[k].tile < T_FLOOR)
			from_art(&hd_art[k], &spr[hd_art[k].tile]);
}

/* screen pixels per sprite art pixel: creatures stand a square and a
 * half tall, things on the floor are drawn at the tiles' scale */
static int sprite_px(int t)
{
	int want = t < T_PLAYER ? AP * KS : AP * KS * 3 / 2, w = spr[t].w;

	return w > 0 && want / w > 0 ? want / w : 1;
}

/* the top left of a sprite, in screen pixels */
static void sprite_origin(int x, int y, int t, int *sx, int *sy)
{
	int sp = sprite_px(t);

	*sx = x * T + T / 2 - spr[t].w * sp / 2;
	*sy = (y + 1) * T - (t < T_PLAYER ? 3 : 2) * KS - (spr[t].foot + 1) * sp;
}

/* the soft dark patch under a sprite's feet */
static void contact_shadow(int x, int y, int t)
{
	float cx = (x + 0.5f) * T, cy = (y + 0.86f) * T;
	float rx = T * (t < T_PLAYER ? 0.30f : 0.36f), ry = T * 0.13f;
	int px, py;

	for (py = (int)(cy - ry); py <= (int)(cy + ry); py++)
		for (px = (int)(cx - rx); px <= (int)(cx + rx); px++) {
			float dx = (px - cx) / rx, dy = (py - cy) / ry, r = dx * dx + dy * dy;
			size_t i;
			if (r >= 1 || px < 0 || py < 0 || px >= bw || py >= bh) continue;
			i = (size_t)py * bw + px;
			if (knd[i] != K_FLOOR) continue;
			aob[i] = (unsigned char)(aob[i] * (1 - 0.6f * (1 - r)));
		}
}


/* ---------------------------------------------------------------- */
/* props: the woods round the town, and its lamp posts               */

#define MAXTREE 600
static struct tree {
	int x, y;		/* the square it grows in */
	float cx, by;		/* trunk and foot, in squares */
	float r, trunk;		/* canopy radius, trunk height: art px */
	int kind;		/* 0 broadleaf, 1 pine, 2 bush */
	float col[3];
	int seed;
} trees[MAXTREE];
static int ntree;

#define MAXLAMP 16
static struct lamp { int x, y; float lx, ly; } lamps[MAXLAMP];
static int nlamp;

static void plan_props(void)
{
	static const float leaf[5][3] = {
		{ .17f, .34f, .13f }, { .22f, .40f, .15f }, { .14f, .29f, .14f },
		{ .27f, .41f, .14f }, { .33f, .36f, .12f },
	};
	int x, y;

	ntree = nlamp = 0;
	if (!V.town)
		return;
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++) {
			int wx = x + V.wx0, wy = y + V.wy0, k;
			float u = hf(wx, wy, 301);
			struct tree *t;
			if (ct[y][x] != CT_FOREST || ntree >= MAXTREE)
				continue;
			t = &trees[ntree];
			t->x = x; t->y = y;
			t->seed = (int)(hsh(wx, wy, 302) & 0xFFFF);
			t->cx = x + 0.5f + (hf(wx, wy, 303) - 0.5f) * 0.5f;
			t->by = y + 0.62f + hf(wx, wy, 304) * 0.3f;
			if (u < 0.5f) {
				t->kind = 0;
				t->r = 9.5f + 4 * hf(wx, wy, 305);
				t->trunk = 7 + 5 * hf(wx, wy, 306);
			} else if (u < 0.78f) {
				t->kind = 1;
				t->r = 8 + 3 * hf(wx, wy, 305);
				t->trunk = 4;
			} else if (u < 0.93f) {
				t->kind = 2;
				t->r = 5 + 2.5f * hf(wx, wy, 305);
				t->trunk = 0;
			} else
				continue;
			k = (int)(hsh(wx, wy, 307) % 5);
			t->col[0] = leaf[k][0]; t->col[1] = leaf[k][1]; t->col[2] = leaf[k][2];
			if (t->kind == 1) {
				t->col[0] = .11f; t->col[1] = .24f; t->col[2] = .17f;
			}
			ntree++;
		}
	/* lamp posts along the main road, every so often */
	for (y = 0; y < MH; y++)
		for (x = 1; x + 1 < MW; x++) {
			int wx = x + V.wx0, side;
			if (nlamp >= MAXLAMP) break;
			if (blk(x, y) || is_road(x, y) || ct[y][x] == CT_FOREST ||
			    ct[y][x] == T_UNKNOWN || !(cf[y][x] & HD_IN))
				continue;
			if (is_road(x - 1, y + 1) && is_road(x, y + 1) &&
			    is_road(x + 1, y + 1) && wx % 12 == 4)
				side = 1;		/* north of the road */
			else if (is_road(x - 1, y - 1) && is_road(x, y - 1) &&
			    is_road(x + 1, y - 1) && wx % 12 == 10)
				side = -1;		/* south of it */
			else
				continue;
			lamps[nlamp].x = x;
			lamps[nlamp].y = y;
			lamps[nlamp].lx = x + 0.5f;
			lamps[nlamp].ly = side > 0 ? y + 0.88f : y + 0.3f;
			nlamp++;
		}
}

/* put one art pixel of an upright prop into the G-buffer */
static void prop_px(float axf, float ayf, int row, const struct texel *a,
    float nx, float ny, float nz, float footy, float footpy, float ao)
{
	int si, sj;

	for (sj = 0; sj < KS; sj++)
		for (si = 0; si < KS; si++) {
			int px = (int)(axf * KS) + si, py = (int)(ayf * KS) + sj;
			float wx = (px + 0.5f) / T, wz = (footpy - py) / T;
			if (px < 0 || py < 0 || px >= bw || py >= bh)
				continue;
			gput(px, py, a, nx, ny, nz, K_SPRITE, wx, footy,
			    wz > 0 ? wz : 0, wx, footy - 0.3f, ao);
			occ[(size_t)py * bw + px] = (unsigned char)(row + 1);
		}
}

static void draw_tree(const struct tree *t)
{
	struct texel a;
	float fx = t->cx * AP, fy = t->by * AP;	/* the foot, in art px */
	float footpy = t->by * T, r = t->r;
	int i, j, k, ncl = 0;
	float clx[9], cly[9], clr[9];

	memset(&a, 0, sizeof a);
	if (t->kind != 1) {
		/* the canopy: clumps round a centre, the lowest in front */
		float ccy = fy - t->trunk - r * 0.8f;
		int n = t->kind == 2 ? 5 : 8;
		for (k = 0; k < n; k++) {
			float an = k * 6.2832f / (n - 1) + hf(t->seed, k, 311) * 0.8f;
			float d = k == n - 1 ? 0 : r * (0.42f + 0.15f * hf(t->seed, k, 312));
			clx[ncl] = fx + cosf(an) * d * 1.1f;
			cly[ncl] = ccy + sinf(an) * d * 0.8f;
			clr[ncl] = r * (k == n - 1 ? 0.72f : 0.5f + 0.15f * hf(t->seed, k, 313));
			ncl++;
		}
		/* sort by height, so lower clumps are drawn last */
		for (i = 0; i < ncl; i++)
			for (j = i + 1; j < ncl; j++)
				if (cly[j] < cly[i]) {
					float q;
					q = clx[i]; clx[i] = clx[j]; clx[j] = q;
					q = cly[i]; cly[i] = cly[j]; cly[j] = q;
					q = clr[i]; clr[i] = clr[j]; clr[j] = q;
				}
	}
	/* the trunk */
	if (t->trunk > 0) {
		float tw = 1.6f + r * 0.08f;
		for (j = (int)(fy - t->trunk - r * 0.6f); j <= (int)fy; j++)
			for (i = (int)(fx - tw - 2); i <= (int)(fx + tw + 2); i++) {
				float dx = i + 0.5f - fx, w = tw;
				if (j >= (int)fy - 1) w += 1.2f;	/* roots */
				if (fabsf(dx) > w) continue;
				col(&a, .30f, .21f, .14f);
				shade(&a, 0.75f + 0.4f * hf(i - (int)fx, j / 3, t->seed + 321));
				if (hf(i, j, 322) < 0.12f) shade(&a, 0.7f);
				prop_px((float)i, (float)j, t->y, &a, dx / w * 0.9f, 0.6f, 0,
				    t->by, footpy, 0.55f);
			}
	}
	if (t->kind == 1) {
		/* a pine: tiers of drooping boughs */
		int tiers = 4, top = (int)(fy - t->trunk - r * 3.0f);
		float th = (fy - t->trunk - top) / tiers;
		for (k = 0; k < tiers; k++) {
			float ty0 = top + k * th * 0.78f, ty1 = top + (k + 1) * th + 1.5f;
			float hw = r * (0.45f + 0.55f * (k + 1) / tiers);
			for (j = (int)ty0; j <= (int)ty1 + 2; j++)
				for (i = (int)(fx - hw - 1); i <= (int)(fx + hw + 1); i++) {
					float dx = i + 0.5f - fx, v = (j + 0.5f - ty0) / (ty1 - ty0);
					float w = hw * v, droop = (1 - fabsf(dx) / hw) * 1.8f;
					float nz, nx, sh;
					if (v < 0 || fabsf(dx) > w + (hf(i, j, t->seed + 331) - 0.5f) * 1.4f)
						continue;
					if (j + 0.5f > ty1 - droop + (hf(i, 0, t->seed + 332)) * 1.5f)
						continue;
					a.r = t->col[0]; a.g = t->col[1]; a.b = t->col[2];
					sh = 0.75f + 0.45f * hf(i, j, t->seed + 333);
					if (((i + j * 2) & 3) == 0) sh *= 1.15f;	/* needles */
					shade(&a, sh);
					a.s = 0.05f;
					nx = dx / (hw + 0.5f) * 0.9f;
					nz = 0.8f - v * 0.9f;
					prop_px((float)i, (float)j, t->y, &a, nx, 0.55f, nz,
					    t->by, footpy, 0.45f + 0.55f * v);
				}
		}
		return;
	}
	/* the clumps of leaves */
	{
		int x0 = (int)(fx - r * 1.6f), x1 = (int)(fx + r * 1.6f);
		int y0 = (int)(fy - t->trunk - r * 2.2f), y1 = (int)(fy - t->trunk + r * 0.4f);
		for (j = y0; j <= y1; j++)
			for (i = x0; i <= x1; i++) {
				int best = -1;
				float u = 0, v = 0, sh, s, n;
				for (k = 0; k < ncl; k++) {
					float du = (i + 0.5f - clx[k]) / clr[k];
					float dv = (j + 0.5f - cly[k]) / clr[k];
					float rr = du * du + dv * dv;
					float edge = 1 - 0.28f * hf(i, j, t->seed + 341);
					if (rr < edge) { best = k; u = du; v = dv; }
				}
				if (best < 0) continue;
				s = sqrtf(clampf(1 - u * u - v * v, 0, 1));
				n = vnoise((i + t->seed) * 0.55f, j * 0.55f, 342);
				a.r = t->col[0]; a.g = t->col[1]; a.b = t->col[2];
				sh = 0.68f + 0.55f * n;
				/* little leaf shapes catch the light up top */
				if (v < -0.2f && hf(i, j, t->seed + 343) < 0.18f)
					sh *= 1.3f;
				if (hf(i, j, t->seed + 344) < 0.06f)
					sh *= 0.65f;
				shade(&a, sh);
				a.s = 0.06f;
				prop_px((float)i, (float)j, t->y, &a,
				    u + (n - 0.5f) * 0.5f, 0.35f + s,
				    -v * 0.9f + (n - 0.5f) * 0.4f, t->by, footpy,
				    (0.5f + 0.5f * smooth(-1, 0.4f, -v)) *
				    (0.75f + 0.25f * (float)best / ncl));
			}
	}
}

/* a lamp post: an iron post and a glass lantern */
static void draw_lamp(const struct lamp *l)
{
	struct texel a;
	float fx = l->lx * AP, fy = l->ly * AP, footpy = l->ly * T;
	int i, j;

	memset(&a, 0, sizeof a);
	for (j = (int)fy - 26; j <= (int)fy; j++)
		for (i = (int)fx - 4; i <= (int)fx + 3; i++) {
			int dj = (int)fy - j, di = i - (int)fx;
			float nx = 0, nz = 0, ao = 0.8f;
			if (dj <= 1 && di >= -2 && di <= 1) {		/* the foot */
				col(&a, .16f, .16f, .17f); nz = 0.5f;
			} else if (dj > 1 && dj < 19 && (di == -1 || di == 0)) {
				col(&a, .14f, .14f, .16f);			/* the post */
				nx = di == -1 ? -0.5f : 0.5f;
				a.s = 0.5f;
			} else if (dj == 19 && di >= -2 && di <= 1) {
				col(&a, .14f, .14f, .16f); nz = 0.6f; a.s = 0.5f;
			} else if (dj >= 20 && dj <= 24 && di >= -2 && di <= 1) {
				/* the lantern */
				int core = dj >= 21 && dj <= 23 && (di == -1 || di == 0);
				if (di == -2 || di == 1) {
					col(&a, .13f, .13f, .15f); nx = di < 0 ? -0.5f : 0.5f;
				} else {
					col(&a, .95f, .80f, .45f);
					a.s = 0.9f;
					if (V.night) {
						a.er = core ? 5.0f : 3.2f;
						a.eg = core ? 3.8f : 1.9f;
						a.eb = core ? 1.6f : 0.6f;
						a.a = A_FLAME;
					} else
						col(&a, .55f, .55f, .50f);
				}
			} else if (dj == 25 && di >= -3 && di <= 2) {
				col(&a, .12f, .12f, .14f); nz = 0.9f; a.s = 0.4f;	/* cap */
			} else if (dj == 26 && di >= -1 && di <= 0) {
				col(&a, .12f, .12f, .14f); nz = 0.9f;
			} else
				continue;
			prop_px((float)i, (float)j, l->y, &a, nx, 1, nz, l->ly, footpy, ao);
			a.er = a.eg = a.eb = 0; a.a = A_NONE; a.s = 0.08f;
		}
}

/* the props whose foot is in row y, back to front */
static void draw_props(int y)
{
	int k;

	for (k = 0; k < ntree; k++)
		if (trees[k].y == y)
			draw_tree(&trees[k]);
	for (k = 0; k < nlamp; k++)
		if (lamps[k].y == y)
			draw_lamp(&lamps[k]);
}

/* the shadows the trees cast on the ground, along the sun's rays */
static void tree_shadows(float *buf, float lx, float ly, float lz)
{
	int k, i, j;

	for (k = 0; k < ntree; k++) {
		const struct tree *t = &trees[k];
		float zc = (t->trunk + t->r * (t->kind == 1 ? 1.4f : 0.9f)) / AP;
		float rad = t->r / AP * (t->kind == 1 ? 0.8f : 1.05f);
		float sx = t->cx - lx * zc / lz, sy = t->by - ly * zc / lz;
		int ax0 = (int)((sx - rad * 1.6f) * AP), ax1 = (int)((sx + rad * 1.6f) * AP);
		int ay0 = (int)((sy - rad * 1.2f) * AP), ay1 = (int)((sy + rad * 1.2f) * AP);
		for (j = ay0; j <= ay1; j++)
			for (i = ax0; i <= ax1; i++) {
				float dx = ((i + 0.5f) / AP - sx) / (rad * 1.35f);
				float dy = ((j + 0.5f) / AP - sy) / rad;
				float d = dx * dx + dy * dy, m;
				if (i < 0 || j < 0 || i >= aw || j >= ah || d >= 1) continue;
				m = 1 - 0.62f * smooth(1, 0.55f, d) *
				    (0.8f + 0.2f * hf(i / 2, j / 2, 351));
				buf[j * aw + i] *= m;
			}
		/* the trunk's shadow */
		if (t->trunk > 0)
			for (j = 0; j < 24; j++) {
				float s = j / 24.0f * (t->trunk + t->r * 0.5f) / AP;
				int ax = (int)((t->cx - lx * s / lz) * AP);
				int ay = (int)((t->by - ly * s / lz) * AP);
				if (ax < 0 || ay < 0 || ax >= aw || ay >= ah) continue;
				buf[ay * aw + ax] *= 0.5f;
			}
	}
}

/* ---------------------------------------------------------------- */
/* light                                                             */

static float amb[MAXH + 2][MAXW + 2][3];	/* ambient, by square */
static float glw[MAXH + 2][MAXW + 2][3];	/* glow from nearby things */
static float vis[MAXH + 2][MAXW + 2];		/* the torch can see it */
static int has_torch;
static float tlx, tly, tlz;			/* the torch, in squares */
/* flames that light the scene: the player's torch (first, if carried)
 * and sconces on the walls of lit rooms */
#define MAXFIRE 24
static struct fire {
	float x, y, z, power, reach;
	int embers;
	float vis[MAXH + 2][MAXW + 2];		/* which squares it sees */
} fire[MAXFIRE];
static int nfire;
static float sunx, suny, sunz;			/* towards the sun / moon */
static float sunc[3];
static int has_sun;

/* can a flame in square fx, fy see square x, y? */
static int sees(int fx, int fy, int x, int y)
{
	float x0 = fx + 0.5f, y0 = fy + 0.5f, x1 = x + 0.5f, y1 = y + 0.5f;
	int plx = fx, ply = fy;
	float dx = x1 - x0, dy = y1 - y0, d = sqrtf(dx * dx + dy * dy), s;
	int n, k;

	if (d < 0.01f)
		return 1;
	n = (int)(d * 4) + 1;
	for (k = 1; k < n; k++) {
		int cx, cy;
		s = (float)k / n;
		cx = (int)floorf(x0 + dx * s);
		cy = (int)floorf(y0 + dy * s);
		if ((cx != x || cy != y) && (cx != plx || cy != ply) && blk(cx, cy) &&
		    ct[cy][cx] != T_RUBBLE)
			return 0;
	}
	return 1;
}

static void add_glow(int x, int y, float r, float g, float b, float rad)
{
	int i, j, R = (int)ceilf(rad);

	for (j = y - R; j <= y + R; j++)
		for (i = x - R; i <= x + R; i++) {
			float d, f;
			if (i < 0 || j < 0 || i >= MW || j >= MH) continue;
			d = sqrtf((float)((i - x) * (i - x) + (j - y) * (j - y)));
			if (d > rad) continue;
			if (blk(i, j) && (i != x || j != y) && d > 1.1f) continue;
			f = 1 / (1 + d * d * 1.5f) * (1 - d / (rad + 0.01f));
			glw[j + 1][i + 1][0] += r * f;
			glw[j + 1][i + 1][1] += g * f;
			glw[j + 1][i + 1][2] += b * f;
		}
}

static void add_fire(int cx, int cy, float x, float y, float z, float power,
    float reach)
{
	struct fire *f = &fire[nfire++];
	int i, j, r = (int)reach;

	f->x = x; f->y = y; f->z = z;
	f->power = power;
	f->reach = reach;
	f->embers = 1;
	memset(f->vis, 0, sizeof f->vis);
	for (j = 0; j < MH; j++)
		for (i = 0; i < MW; i++)
			if (known(i, j) && abs(i - cx) <= r && abs(j - cy) <= r)
				f->vis[j + 1][i + 1] = (float)sees(cx, cy, i, j);
}

/* wall sconces: on the walls of lit rooms in the dungeon, now and then */
static void place_sconces(void)
{
	int x, y;

	memset(sconce, 0, sizeof sconce);
	memset(banner, 0, sizeof banner);
	if (V.town)
		return;
	for (y = 0; y + 1 < MH; y++)
		for (x = 0; x < MW; x++) {
			int t = ct[y][x];
			if (t != T_GRANITE || blk(x, y + 1) || !known(x, y + 1) ||
			    !(cf[y + 1][x] & HD_PL))
				continue;
			if (hsh(x + V.wx0, y + V.wy0, 191) % 5 != 0)
				continue;
			if ((x > 0 && sconce[y][x - 1]) || (x > 1 && sconce[y][x - 2]) ||
			    (x > 2 && sconce[y][x - 3]))
				continue;
			sconce[y][x] = 1;
		}
	/* banners between them, on the walls of rooms */
	for (y = 0; y + 1 < MH; y++)
		for (x = 1; x + 1 < MW; x++) {
			int t = ct[y][x], k;
			if (t != T_GRANITE || blk(x, y + 1) || !known(x, y + 1) ||
			    !(cf[y + 1][x] & HD_ROOM) || sconce[y][x])
				continue;
			if (hsh(x + V.wx0, y + V.wy0, 192) % 6 != 2)
				continue;
			for (k = -2; k <= 2; k++)
				if (x + k >= 0 && x + k < MW && k != 0 &&
				    (banner[y][x + k] || (abs(k) < 2 && sconce[y][x + k])))
					break;
			if (k <= 2)
				continue;
			banner[y][x] = 1 + (int)(hsh(V.wx0 / 7, V.wy0 / 7 + y / 9, 193) % 4);
		}
}

static void setup_light(void)
{
	int x, y, i;

	memset(amb, 0, sizeof amb);
	memset(glw, 0, sizeof glw);
	memset(vis, 0, sizeof vis);
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++) {
			float *a = amb[y + 1][x + 1];
			int f = cf[y][x], t = ct[y][x];
			if (t == T_UNKNOWN)
				continue;
			if (V.town) {
				if (V.night) { a[0] = .055f; a[1] = .07f; a[2] = .13f; }
				else { a[0] = .24f; a[1] = .29f; a[2] = .40f; }
			} else if (f & HD_PL) {
				a[0] = .15f; a[1] = .16f; a[2] = .22f;
			} else if (f & HD_TL) {
				a[0] = .045f; a[1] = .045f; a[2] = .06f;
			} else {
				a[0] = .042f; a[1] = .048f; a[2] = .085f;
			}
			/* glowing things light what is round them */
			switch (t) {
			case T_MAGMA: add_glow(x, y, .30f, .08f, .015f, 1.6f); break;
			case T_RUNE: add_glow(x, y, .25f, .08f, .45f, 2.2f); break;
			case T_STAIRS_DOWN: add_glow(x, y, .02f, .05f, .14f, 1.6f); break;
			case T_VEIN_TREASURE: add_glow(x, y, .10f, .07f, .02f, 1.3f); break;
			case T_GEM: case T_POTION: add_glow(x, y, .06f, .05f, .07f, 1.2f); break;
			}
			if (V.town && V.night && t >= T_STORE_GENERAL && t <= T_STORE_HOME) {
				int ox = 0, oy = 1;
				if (blk(x, y + 1)) {
					if (!blk(x, y - 1)) oy = -1;
					else if (!blk(x - 1, y)) { ox = -1; oy = 0; }
					else if (!blk(x + 1, y)) { ox = 1; oy = 0; }
				}
				add_glow(x + ox, y + oy, 1.1f, .6f, .22f, 3.2f);
			}
		}
	/* blocks take the light of the open squares round them */
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++) {
			int dx, dy;
			if (!blk(x, y)) continue;
			for (dy = -1; dy <= 1; dy++)
				for (dx = -1; dx <= 1; dx++) {
					float *n = amb[y + 1 + dy][x + 1 + dx];
					for (i = 0; i < 3; i++)
						if (n[i] > amb[y + 1][x + 1][i] &&
						    !blk(x + dx, y + dy))
							amb[y + 1][x + 1][i] = n[i];
				}
		}
	/* the torch, then the sconces */
	nfire = 0;
	has_torch = plx >= 0 && V.light > 0;
	if (has_torch) {
		tlx = plx + 0.78f;
		tly = ply + 0.62f;
		tlz = 0.82f;
		add_fire(plx, ply, tlx, tly, tlz, 3.4f, 7.5f);
		memcpy(vis, fire[0].vis, sizeof vis);
	}
	for (y = 0; y < MH && nfire < MAXFIRE; y++)
		for (x = 0; x < MW && nfire < MAXFIRE; x++)
			if (sconce[y][x])
				add_fire(x, y + 1, x + 0.5f, y + 1.12f, 0.55f, 2.6f, 6.5f);
	/* the town's lamps, at night */
	if (V.town && V.night)
		for (i = 0; i < nlamp && nfire < MAXFIRE; i++) {
			add_fire(lamps[i].x, lamps[i].y, lamps[i].lx, lamps[i].ly + 0.02f,
			    1.4f, 3.0f, 7.0f);
			fire[nfire - 1].embers = 0;
		}
	/* the sun by day, the moon by night, low in the west-south-west */
	has_sun = V.town;
	sunx = -0.62f; suny = 0.30f; sunz = 0.72f;
	{
		float l = sqrtf(sunx * sunx + suny * suny + sunz * sunz);
		sunx /= l; suny /= l; sunz /= l;
	}
	if (V.night) { sunc[0] = .16f; sunc[1] = .21f; sunc[2] = .38f; }
	else { sunc[0] = 1.85f; sunc[1] = 1.58f; sunc[2] = 1.18f; }
}

/* bilinear look-up in a by-square grid at a point in squares */
static inline void grid3(float g[MAXH + 2][MAXW + 2][3], float x, float y, float *o)
{
	float fx = x - 0.5f + 1, fy = y - 0.5f + 1, tx, ty;
	int ix, iy;

	fx = clampf(fx, 0, MW + 0.999f);
	fy = clampf(fy, 0, MH + 0.999f);
	ix = (int)fx; iy = (int)fy;
	tx = fx - ix; ty = fy - iy;
	if (ix > MW) ix = MW;
	if (iy > MH) iy = MH;
	{
		float *a = g[iy][ix], *b = g[iy][ix + 1], *c = g[iy + 1][ix], *d = g[iy + 1][ix + 1];
		int k;
		for (k = 0; k < 3; k++)
			o[k] = mixf(mixf(a[k], b[k], tx), mixf(c[k], d[k], tx), ty);
	}
}

static inline float grid1(float g[MAXH + 2][MAXW + 2], float x, float y)
{
	float fx = x - 0.5f + 1, fy = y - 0.5f + 1, tx, ty;
	int ix, iy;

	fx = clampf(fx, 0, MW + 0.999f);
	fy = clampf(fy, 0, MH + 0.999f);
	ix = (int)fx; iy = (int)fy;
	tx = fx - ix; ty = fy - iy;
	if (ix > MW) ix = MW;
	if (iy > MH) iy = MH;
	return mixf(mixf(g[iy][ix], g[iy][ix + 1], tx),
	    mixf(g[iy + 1][ix], g[iy + 1][ix + 1], tx), ty);
}

/* is a floor point in the shadow of a block, towards the sun? */
static float sun_shadow(float x, float y, float z)
{
	float s;

	for (s = 0.06f; s < 1.6f; s += 0.06f) {
		float px = x + sunx * s / sunz * sunz, py = y + suny * s / sunz * sunz;
		float pz = z + sunz * s;
		int cx, cy;
		px = x + sunx * s;
		py = y + suny * s;
		cx = (int)floorf(px);
		cy = (int)floorf(py - chgt[(int)clampf(py, 0, MH - 1)][(int)clampf(px, 0, MW - 1)] * 0);
		if (cx < 0 || cy < 0 || cx >= MW || cy >= MH)
			return 1;
		if (pz > 0.8f)
			return 1;
		if (chgt[cy][cx] > pz)
			return 0;
	}
	return 1;
}

/* cast sprite shadows into an art-resolution buffer, from a point
 * light (pl) or along a direction */
static void cast_shadows(float *buf, int point, float lx, float ly, float lz,
    float strength)
{
	int x, y, i, j, k;

	for (k = 0; k < aw * ah; k++)
		buf[k] = 1;
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++) {
			int t = ct[y][x];
			struct sprite *s;
			float fx, fy;
			if (!is_sprite(t)) continue;
			if (point && t == T_PLAYER) {
				/* the torch is in the player's hand: a short shadow
				 * behind and to the left */
			}
			s = &spr[t];
			fy = y + 0.82f;
			fx = (float)sprite_px(t) / T;
			for (j = 0; j < s->h; j++)
				for (i = 0; i < s->w; i++) {
					float z, px, py, sx, sy, f, dx, dy;
					int ax, ay;
					if (!s->a[j][i] || s->e[j][i] >= 3) continue;
					z = (s->foot + 1 - j) * fx;
					px = x + 0.5f + (i + 0.5f - s->w / 2) * fx;
					py = fy;
					if (point) {
						if (z >= lz * 0.92f) z = lz * 0.92f;
						f = lz / (lz - z);
						dx = (px - lx) * f; dy = (py - ly) * f;
						sx = lx + dx; sy = ly + dy;
						if ((sx - px) * (sx - px) + (sy - py) * (sy - py) > 6)
							continue;
					} else {
						sx = px - lx * z / lz;
						sy = py - ly * z / lz;
					}
					ax = (int)(sx * AP);
					ay = (int)(sy * AP);
					if (ax < 0 || ay < 0 || ax >= aw || ay >= ah) continue;
					buf[ay * aw + ax] = 1 - strength;
					if (ax + 1 < aw) buf[ay * aw + ax + 1] = 1 - strength;
				}
		}
	/* soften */
	for (k = 0; k < 2; k++) {
		for (j = 0; j < ah; j++)
			for (i = 0; i < aw; i++) {
				float s = buf[j * aw + i] * 2;
				s += i > 0 ? buf[j * aw + i - 1] : 1;
				s += i < aw - 1 ? buf[j * aw + i + 1] : 1;
				shTmp[j * aw + i] = s / 4;
			}
		for (j = 0; j < ah; j++)
			for (i = 0; i < aw; i++) {
				float s = shTmp[j * aw + i] * 2;
				s += j > 0 ? shTmp[(j - 1) * aw + i] : 1;
				s += j < ah - 1 ? shTmp[(j + 1) * aw + i] : 1;
				buf[j * aw + i] = s / 4;
			}
	}
}

static inline float shadow_at(const float *buf, float x, float y)
{
	int ax = (int)(x * AP), ay = (int)(y * AP);

	if (ax < 0 || ay < 0 || ax >= aw || ay >= ah)
		return 1;
	return buf[ay * aw + ax];
}

/* ---------------------------------------------------------------- */
/* building the G-buffer, when the map changes                       */

static void bake_light(void);
static uint32_t last_key;
static int gb_valid;

static uint32_t map_key(void)
{
	uint32_t h = 2166136261u;
	int x, y;

#define MIX(v)	(h = (h ^ (uint32_t)(v)) * 16777619u)
	MIX(MW); MIX(MH); MIX(T); MIX(V.town); MIX(V.night); MIX(V.wx0);
	MIX(V.wy0); MIX(V.light);
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++) {
			MIX(ct[y][x]);
			MIX(cf[y][x]);
		}
#undef MIX
	return h;
}

static void build(void)
{
	int x, y;

	memset(knd, K_VOID, (size_t)bw * bh);
	memset(emi, 0, (size_t)bw * bh * 3);
	memset(occ, 0, (size_t)bw * bh);
	plan_props();
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++) {
			int t = ct[y][x];
			if (t == T_UNKNOWN) continue;
			if (blk(x, y))
				draw_top(x, y, t);
			else
				draw_floor(x, y, is_sprite(t) ? T_FLOOR : t);
		}
	for (y = 0; y < MH; y++) {
		for (x = 0; x < MW; x++)
			if (y > 0 && blk(x, y - 1))
				draw_front(x, y - 1, ct[y - 1][x]);
		for (x = 0; x < MW; x++)
			if (is_sprite(ct[y][x]))
				contact_shadow(x, y, ct[y][x]);
		draw_props(y);
	}
	for (x = 0; x < MW; x++)
		if (blk(x, MH - 1))
			draw_front(x, MH - 1, ct[MH - 1][x]);
	setup_light();
	if (has_torch)
		cast_shadows(shT, 1, tlx, tly, tlz, 0.75f);
	if (has_sun) {
		cast_shadows(shS, 0, sunx, suny, sunz, 0.7f);
		tree_shadows(shS, sunx, suny, sunz);
	}
	bake_light();
}

/* ---------------------------------------------------------------- */
/* lighting                                                          */

static float flicker(float t)
{
	return 0.9f + 0.05f * sinf(t * 11.3f) + 0.035f * sinf(t * 23.7f + 1.3f) +
	    0.03f * sinf(t * 5.1f + 0.4f) + 0.02f * (vnoise(t * 9, 0, 141) - 0.5f);
}

static float tc_unit[3];		/* the flames' colour */

/* the light falling on one surface point: what stays put (base) and
 * what flickers with the flames (fire). k is the kind of surface, N its
 * normal, P where it is, (lx, ly) where to look the light up, A its
 * linear albedo. */
static void light_at(int k, const float *N, const float *P, float lx, float ly,
    const float *A, float ao, float ks, float *base, float *fire_out)
{
	const float *tc = tc_unit;
	const float vx = 0, vy = 0.55f, vz = 0.835f;	/* towards the camera */
	float a[3], g[3], c[3];
	float dr = 0, dg = 0, db = 0, sp = 0, sr = 0, sg = 0, sb = 0;
	int f;

	grid3(amb, lx, ly, a);
	grid3(glw, lx, ly, g);
	/* sky light from above, a little bounce from the front */
	{
		float hemi = 0.55f + 0.45f * N[2] + 0.12f * N[1];
		c[0] = (a[0] * hemi + g[0]) * ao;
		c[1] = (a[1] * hemi + g[1]) * ao;
		c[2] = (a[2] * hemi + g[2]) * ao;
	}
	for (f = 0; f < nfire; f++) {
		struct fire *F = &fire[f];
		float Lx = F->x - P[0], Ly = F->y - P[1], Lz = F->z - P[2];
		float d2 = Lx * Lx + Ly * Ly + Lz * Lz, d = sqrtf(d2);
		float v, att, ndl, w, sh = 1, pw;
		if (d >= F->reach) continue;
		v = grid1(F->vis, lx, ly);
		if (v <= 0) continue;
		Lx /= d; Ly /= d; Lz /= d;
		ndl = N[0] * Lx + N[1] * Ly + N[2] * Lz;
		if (k == K_SPRITE)
			ndl = (ndl + 0.45f) / 1.45f;
		if (ndl <= 0) continue;
		w = 1 - d / F->reach;
		att = w * w / (1 + d2 * 0.38f);
		if (k == K_FLOOR && f == 0 && has_torch)
			sh = shadow_at(shT, P[0], P[1]);
		pw = F->power / 3.4f;
		att *= v * sh * (0.55f + 0.45f * ao) * pw;
		dr += tc[0] * att * ndl;
		dg += tc[1] * att * ndl;
		db += tc[2] * att * ndl;
		if (ks > 0) {
			float hx = Lx + vx, hy = Ly + vy, hz = Lz + vz;
			float hl = 1 / sqrtf(hx * hx + hy * hy + hz * hz);
			float nh = (N[0] * hx + N[1] * hy + N[2] * hz) * hl;
			if (nh > 0) {
				float s2 = nh * nh, s4 = s2 * s2, s8 = s4 * s4;
				sp += ks * s8 * s8 * s8 * 2.2f * att;
			}
		}
	}
	if (has_sun) {
		float ndl = N[0] * sunx + N[1] * suny + N[2] * sunz, sh = 1;
		if (k == K_SPRITE)
			ndl = (ndl + 0.45f) / 1.45f;
		if (ndl > 0) {
			if (k == K_FLOOR)
				sh = sun_shadow(P[0], P[1], 0) * shadow_at(shS, P[0], P[1]);
			sr += sunc[0] * ndl * sh;
			sg += sunc[1] * ndl * sh;
			sb += sunc[2] * ndl * sh;
		}
	}
	base[0] = A[0] * (c[0] + sr);
	base[1] = A[1] * (c[1] + sg);
	base[2] = A[2] * (c[2] + sb);
	fire_out[0] = A[0] * dr + sp * tc[0] * 0.5f;
	fire_out[1] = A[1] * dg + sp * tc[1] * 0.6f;
	fire_out[2] = A[2] * db + sp * tc[2] * 0.9f;
}

/* the light that stays put while the map does: everything but the
 * flames' flicker and the glows' animation, which compose() adds */
static void bake_rows(int y0, int y1)
{
	int x, y;

	for (y = y0; y < y1; y++)
		for (x = 0; x < bw; x++) {
			size_t i = (size_t)y * bw + x;
			float *o = &lbase[3 * i], *ot = &ltorch[3 * i];
			float N[3], A[3];

			if (knd[i] == K_VOID) {
				o[0] = o[1] = o[2] = 0;
				ot[0] = ot[1] = ot[2] = 0;
				continue;
			}
			N[0] = nrm[3 * i] / 127.0f;
			N[1] = nrm[3 * i + 1] / 127.0f;
			N[2] = nrm[3 * i + 2] / 127.0f;
			A[0] = lin_lut[alb[3 * i]];
			A[1] = lin_lut[alb[3 * i + 1]];
			A[2] = lin_lut[alb[3 * i + 2]];
			light_at(knd[i], N, &wp[3 * i], lu[2 * i], lu[2 * i + 1], A,
			    aob[i] / 255.0f, spc[i] / 255.0f, o, ot);
		}
}

static void bake_light(void)
{
	float tint = V.town && !V.night ? 0.25f : 1.0f;

	tc_unit[0] = 1.0f * 3.4f * tint;
	tc_unit[1] = 0.58f * 3.4f * tint;
	tc_unit[2] = 0.26f * 3.4f * tint;
	par_rows(bake_rows, bh);
}

/* this frame's light: the baked light, the torch's flicker, the glows */
static float c_t, c_fl;

static void compose_rows(int y0, int y1)
{
	float t = c_t, fl = c_fl;
	size_t i, n = (size_t)y1 * bw;

	for (i = (size_t)y0 * bw; i < n; i++) {
		float *o = &hdr[3 * i], *b = &lbase[3 * i], *ot = &ltorch[3 * i];
		o[0] = b[0] + ot[0] * fl;
		o[1] = b[1] + ot[1] * fl;
		o[2] = b[2] + ot[2] * fl;
		if (emi[3 * i] | emi[3 * i + 1] | emi[3 * i + 2]) {
			int x = (int)(i % bw), y = (int)(i / bw);
			float m = 1, P0 = wp[3 * i], P1 = wp[3 * i + 1];
			switch (anm[i]) {
			case A_TWINKLE: {
				float ph = hf(x / KS, y / KS, 151) * 6.28f;
				float s = sinf(t * 2.3f + ph);
				m = s > 0.6f ? 0.5f + (s - 0.6f) * 6 : 0.5f;
				break;
			}
			case A_PULSE: m = 0.7f + 0.3f * sinf(t * 2.0f); break;
			case A_MAGMA:
				m = 0.75f + 0.25f * sinf(t * 1.3f + P0 * 2.1f + P1 * 1.7f);
				break;
			case A_WINDOW: m = 0.92f + 0.08f * fl; break;
			case A_FLAME: m = fl * fl; break;
			}
			o[0] += emi[3 * i] / 64.0f * m;
			o[1] += emi[3 * i + 1] / 64.0f * m;
			o[2] += emi[3 * i + 2] / 64.0f * m;
		}
	}
}

static void compose(float t)
{
	c_t = t;
	c_fl = flicker(t);
	par_rows(compose_rows, bh);
}

/* ---------------------------------------------------------------- */
/* particles                                                         */

static void splat(float sx, float sy, float r, float g, float b, int big)
{
	int x = (int)sx, y = (int)sy, i, j;

	for (j = -1; j <= 1; j++)
		for (i = -1; i <= 1; i++) {
			float w;
			size_t p;
			if (x + i < 0 || y + j < 0 || x + i >= bw || y + j >= bh) continue;
			w = (i == 0 && j == 0) ? 1 : (i == 0 || j == 0) ? 0.35f : 0.12f;
			if (!big && !(i == 0 && j == 0)) w *= 0.4f;
			p = ((size_t)(y + j) * bw + x + i) * 3;
			hdr[p] += r * w; hdr[p + 1] += g * w; hdr[p + 2] += b * w;
		}
}

static void particles(float t)
{
	int n = MW * MH * 2 / 3, i, x, y;
	float fl = flicker(t);

	/* dust drifting through the light */
	for (i = 0; i < n; i++) {
		float px = hf(i, 0, 161) * MW, py = hf(i, 1, 161) * MH;
		float pz = 0.15f + hf(i, 2, 161) * 0.9f;
		float ph = hf(i, 3, 161) * 6.28f, l, a[3], tv = 0;
		int cx, cy;
		px += sinf(t * 0.21f + ph) * 0.6f + t * 0.03f;
		py += cosf(t * 0.17f + ph * 1.3f) * 0.4f;
		pz += sinf(t * 0.4f + ph * 0.7f) * 0.12f;
		px = fmodf(px, (float)MW);
		cx = (int)px; cy = (int)py;
		if (cy < 0 || cy >= MH || !known(cx, cy) || blk(cx, cy)) continue;
		grid3(amb, px, py, a);
		l = (a[0] + a[1] + a[2]) * 0.4f;
		if (has_torch) {
			float dx = px - tlx, dy = py - tly, dz = pz - tlz;
			float d2 = dx * dx + dy * dy + dz * dz;
			tv = grid1(vis, px, py) * 2.2f / (1 + d2 * 1.2f);
		}
		if (has_sun && !V.night)
			l += 0.35f;
		l = (l + tv) * (0.6f + 0.4f * sinf(t * 1.7f + ph * 3));
		if (l < 0.02f) continue;
		splat(px * T, (py - pz) * T, l * 0.9f, l * 0.75f, l * 0.55f, hf(i, 4, 161) < 0.3f);
	}
	/* fireflies over the grass and in the woods, on summer nights */
	if (V.town && V.night)
		for (i = 0; i < MW * MH / 10; i++) {
			float px = hf(i, 0, 401) * MW, py = hf(i, 1, 401) * MH;
			float ph = hf(i, 2, 401) * 6.28f, pz, b;
			int cx, cy;
			px += sinf(t * 0.31f + ph) * 0.7f + sinf(t * 0.9f + ph * 2) * 0.15f;
			py += cosf(t * 0.23f + ph * 1.7f) * 0.5f;
			pz = 0.25f + 0.2f * sinf(t * 0.5f + ph);
			cx = (int)px; cy = (int)py;
			if (cx < 0 || cy < 0 || cx >= MW || cy >= MH || blk(cx, cy) ||
			    !known(cx, cy))
				continue;
			b = sinf(t * (0.8f + hf(i, 3, 401)) + ph);
			b = b > 0.3f ? (b - 0.3f) * 3.5f : 0;
			if (b <= 0) continue;
			splat(px * T, (py - pz) * T, b * 0.55f, b * 0.95f, b * 0.25f, 1);
		}
	/* embers from the torch */
	if (has_torch)
		for (i = 0; i < 16; i++) {
			float life = 1.1f + hf(i, 0, 171) * 0.8f;
			float ph = fmodf(t / life + hf(i, 1, 171), 1);
			float ex = tlx - 0.02f + sinf(ph * 5 + i) * 0.06f * (1 + ph * 2) + (hf(i, 2, 171) - 0.5f) * 0.1f;
			float ez = tlz + 0.15f + ph * (0.5f + hf(i, 3, 171) * 0.4f);
			float b = (1 - ph) * (1 - ph) * 5 * fl;
			splat(ex * T, (tly - 0.05f - ez) * T, b, b * 0.42f, b * 0.08f, 0);
		}
	/* sparks from the sconces */
	for (i = has_torch; i < nfire; i++) {
		int e;
		if (!fire[i].embers) continue;
		for (e = 0; e < 5; e++) {
			float life = 1.3f + hf(i, e, 175) * 0.8f;
			float ph = fmodf(t / life + hf(e, i, 176), 1);
			float ex = fire[i].x + sinf(ph * 5 + e) * 0.05f * (1 + ph * 2);
			float ez = fire[i].z + 0.2f + ph * 0.55f;
			float b = (1 - ph) * (1 - ph) * 4 * fl;
			splat(ex * T, (fire[i].y - 0.1f - ez) * T, b, b * 0.42f, b * 0.08f, 0);
		}
	}
	/* sparks rising from magma and runes */
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++) {
			int c = ct[y][x];
			float life, ph, b, ex, ez;
			if (c != T_MAGMA && c != T_RUNE) continue;
			if (hsh(x + V.wx0, y + V.wy0, 181) % 3) continue;
			life = 2.2f + hf(x, y, 182);
			ph = fmodf(t / life + hf(x, y, 183), 1);
			ex = x + 0.2f + hf(x, y, 184) * 0.6f + sinf(ph * 4) * 0.08f;
			ez = (c == T_MAGMA ? chgt[y][x] : 0.05f) + ph * 0.9f;
			b = sinf(ph * 3.14159f) * 2.4f;
			if (c == T_MAGMA)
				splat(ex * T, (y + 0.4f - ez) * T, b, b * 0.35f, b * 0.06f, 0);
			else
				splat(ex * T, (y + 0.6f - ez) * T, b * 0.5f, b * 0.2f, b, 0);
		}
}

/* ---------------------------------------------------------------- */
/* post: bloom, depth of field, tone                                 */

/* a box blur of radius r on a w x h rgb float image, in place, along
 * rows then columns */
static void box_blur(float *img, float *tmp, int w, int h, int r)
{
	int x, y, k;
	float inv = 1.0f / (2 * r + 1);

	for (y = 0; y < h; y++) {
		float s[3] = { 0, 0, 0 };
		float *row = img + (size_t)y * w * 3, *o = tmp + (size_t)y * w * 3;
		for (k = -r; k <= r; k++) {
			int xx = k < 0 ? 0 : k >= w ? w - 1 : k;
			s[0] += row[3 * xx]; s[1] += row[3 * xx + 1]; s[2] += row[3 * xx + 2];
		}
		for (x = 0; x < w; x++) {
			int a = x - r < 0 ? 0 : x - r, b = x + r + 1 >= w ? w - 1 : x + r + 1;
			o[3 * x] = s[0] * inv; o[3 * x + 1] = s[1] * inv; o[3 * x + 2] = s[2] * inv;
			s[0] += row[3 * b] - row[3 * a];
			s[1] += row[3 * b + 1] - row[3 * a + 1];
			s[2] += row[3 * b + 2] - row[3 * a + 2];
		}
	}
	for (x = 0; x < w; x++) {
		float s[3] = { 0, 0, 0 };
		for (k = -r; k <= r; k++) {
			int yy = k < 0 ? 0 : k >= h ? h - 1 : k;
			float *p = tmp + ((size_t)yy * w + x) * 3;
			s[0] += p[0]; s[1] += p[1]; s[2] += p[2];
		}
		for (y = 0; y < h; y++) {
			int a = y - r < 0 ? 0 : y - r, b = y + r + 1 >= h ? h - 1 : y + r + 1;
			float *o = img + ((size_t)y * w + x) * 3;
			float *pa = tmp + ((size_t)a * w + x) * 3, *pb = tmp + ((size_t)b * w + x) * 3;
			o[0] = s[0] * inv; o[1] = s[1] * inv; o[2] = s[2] * inv;
			s[0] += pb[0] - pa[0]; s[1] += pb[1] - pa[1]; s[2] += pb[2] - pa[2];
		}
	}
}

/* average f x f blocks of src (bw x bh) into dst; optionally keep only
 * what is brighter than thr */
static void down(const float *src, int bw, int bh, float *dst, int f, float thr,
    int *ow, int *oh)
{
	int w = (bw + f - 1) / f, h = (bh + f - 1) / f, x, y, i, j;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			float s[3] = { 0, 0, 0 };
			int n = 0;
			for (j = 0; j < f; j++)
				for (i = 0; i < f; i++) {
					int sx = x * f + i, sy = y * f + j;
					const float *p;
					if (sx >= bw || sy >= bh) continue;
					p = src + ((size_t)sy * bw + sx) * 3;
					if (thr > 0) {
						float l = p[0] * 0.3f + p[1] * 0.55f + p[2] * 0.15f;
						if (l > thr) {
							float k = (l - thr) / l;
							s[0] += p[0] * k; s[1] += p[1] * k; s[2] += p[2] * k;
						}
					} else {
						s[0] += p[0]; s[1] += p[1]; s[2] += p[2];
					}
					n++;
				}
			if (n == 0) n = 1;
			dst[3 * ((size_t)y * w + x)] = s[0] / n;
			dst[3 * ((size_t)y * w + x) + 1] = s[1] / n;
			dst[3 * ((size_t)y * w + x) + 2] = s[2] / n;
		}
	*ow = w;
	*oh = h;
}

static inline void sample(const float *img, int w, int h, float x, float y, float *o)
{
	int ix, iy, ix1, iy1;
	float tx, ty;
	const float *a, *b, *c, *d;

	x = clampf(x - 0.5f, 0, w - 1.001f);
	y = clampf(y - 0.5f, 0, h - 1.001f);
	ix = (int)x; iy = (int)y;
	tx = x - ix; ty = y - iy;
	ix1 = ix + 1 < w ? ix + 1 : ix;
	iy1 = iy + 1 < h ? iy + 1 : iy;
	a = img + ((size_t)iy * w + ix) * 3; b = img + ((size_t)iy * w + ix1) * 3;
	c = img + ((size_t)iy1 * w + ix) * 3; d = img + ((size_t)iy1 * w + ix1) * 3;
	o[0] = mixf(mixf(a[0], b[0], tx), mixf(c[0], d[0], tx), ty);
	o[1] = mixf(mixf(a[1], b[1], tx), mixf(c[1], d[1], tx), ty);
	o[2] = mixf(mixf(a[2], b[2], tx), mixf(c[2], d[2], tx), ty);
}

static inline float aces(float x)
{
	return clampf((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0, 1);
}

static uint32_t *p_out;
static int p_stride, p_w1, p_h1, p_w2, p_h2, p_wd, p_hd;

static void post_rows(int y0, int y1)
{
	uint32_t *out = p_out;
	int stride = p_stride, w1 = p_w1, h1 = p_h1, w2 = p_w2, h2 = p_h2;
	int wd = p_wd, hd = p_hd, x, y, bw = ow;
	float fy = focus_row;
	float sharp = 5.0f * TO, ramp = 7.0f * TO;
	float cx = ow * 0.5f, cy = oh * 0.5f;
	float vr = 1 / (cx * cx + cy * cy);
	float t = c_t, ms = 1.0f / TO;
	/* low mist: how thick, and the colour of the dark in it */
	float mk = V.town ? (V.night ? 0.22f : 0.0f) : 0.30f;
	float mf[3] = { .002f, .003f, .006f };
	/* light shafts from the sky, slanting down from the upper left */
	float rk = V.town ? (V.night ? 0.025f : 0.13f) : 0.0f;
	float rc[3] = { 1.0f, .86f, .62f };

	if (V.night) { rc[0] = .45f; rc[1] = .58f; rc[2] = .95f; }

	for (y = y0; y < y1; y++) {
		float dist = fabsf(y + 0.5f - fy);
		float f = 0.7f * smooth(sharp, sharp + ramp, dist);
		float haze = f * 0.10f;
		for (x = 0; x < bw; x++) {
			size_t i = (size_t)y * bw + x;
			float c[3], b1[3], b2[3], d[3], r, g, b, l, v;

			c[0] = ho[3 * i]; c[1] = ho[3 * i + 1]; c[2] = ho[3 * i + 2];
			if (f > 0.001f) {
				sample(blurA, wd, hd, (x + 0.5f) / 2, (y + 0.5f) / 2, d);
				c[0] = mixf(c[0], d[0], f);
				c[1] = mixf(c[1], d[1], f);
				c[2] = mixf(c[2], d[2], f);
			}
			sample(blm1, w1, h1, (x + 0.5f) / 4, (y + 0.5f) / 4, b1);
			sample(blm2, w2, h2, (x + 0.5f) / 16, (y + 0.5f) / 16, b2);
			r = c[0] + b1[0] * 0.65f + b2[0] * 0.55f;
			g = c[1] + b1[1] * 0.65f + b2[1] * 0.55f;
			b = c[2] + b1[2] * 0.65f + b2[2] * 0.55f;
			if (mk > 0) {
				/* mist drifting over the ground, lit by what is near */
				float wx = (x + 0.5f) * ms + V.wx0, wy = (y + 0.5f) * ms + V.wy0;
				float m = fbm(wx * 0.35f + t * 0.045f, wy * 0.7f + t * 0.012f, 411);
				m = smooth(0.38f, 0.78f, m) * mk;
				if (m > 0.002f) {
					sample(blurA, wd, hd, (x + 0.5f) / 2, (y + 0.5f) / 2, d);
					r += m * (mf[0] + d[0] * 0.9f);
					g += m * (mf[1] + d[1] * 0.9f);
					b += m * (mf[2] + d[2] * 0.9f);
				}
			}
			if (rk > 0) {
				float u = (x * 0.8f - y * 0.6f) * ms + V.wx0 * 0.8f - V.wy0 * 0.6f;
				float sh = vnoise(u * 0.55f + t * 0.06f, t * 0.03f, 421);
				sh = sh * sh * sh * sh * smooth(0.1f, 0.45f, vnoise(u * 0.13f, 0, 422));
				sh *= rk * (1.15f - (float)y / oh);
				r += sh * rc[0]; g += sh * rc[1]; b += sh * rc[2];
			}
			/* haze where it is out of focus */
			l = fminf(1, (r + g + b) * 3);
			r = mixf(r, 0.05f, haze * l); g = mixf(g, 0.06f, haze * l);
			b = mixf(b, 0.09f, haze * l);
			/* exposure, filmic curve */
			r = aces(r * 1.35f); g = aces(g * 1.35f); b = aces(b * 1.35f);
			/* grade: cool shadows, warm highlights, a touch more colour */
			l = r * 0.3f + g * 0.55f + b * 0.15f;
			r = mixf(l, r, 1.12f); g = mixf(l, g, 1.12f); b = mixf(l, b, 1.12f);
			{
				/* tint the shadows, but leave black black */
				float sh = (1 - l) * smooth(0, 0.08f, l);
				r += sh * 0.004f + l * 0.02f;
				g += sh * 0.012f + l * 0.008f;
				b += sh * 0.026f - l * 0.012f;
			}
			/* vignette */
			v = ((x - cx) * (x - cx) + (y - cy) * (y - cy)) * vr;
			v = 1 - 0.38f * v * v;
			r *= v; g *= v; b *= v;
			out[(size_t)y * stride + x] = 0xFF000000u |
			    (uint32_t)srgb_lut[(int)(clampf(r, 0, 1) * 4095)] << 16 |
			    (uint32_t)srgb_lut[(int)(clampf(g, 0, 1) * 4095)] << 8 |
			    (uint32_t)srgb_lut[(int)(clampf(b, 0, 1) * 4095)];
		}
	}
}


static void post(uint32_t *out, int stride)
{
	int w1, h1, w2, h2, wd, hd;

	/* bloom: a tight glow and a wide one */
	down(ho, ow, oh, blm1, 4, 0.75f, &w1, &h1);
	box_blur(blm1, blurB, w1, h1, 2);
	box_blur(blm1, blurB, w1, h1, 2);
	down(ho, ow, oh, blm2, 16, 0.6f, &w2, &h2);
	box_blur(blm2, blurB, w2, h2, 2);
	box_blur(blm2, blurB, w2, h2, 2);
	/* depth of field: a blurred copy at half size */
	down(ho, ow, oh, blurA, 2, 0, &wd, &hd);
	box_blur(blurA, blurB, wd, hd, (TO + 15) / 16 + 1);
	box_blur(blurA, blurB, wd, hd, (TO + 15) / 16 + 1);
	p_out = out; p_stride = stride;
	p_w1 = w1; p_h1 = h1; p_w2 = w2; p_h2 = h2; p_wd = wd; p_hd = hd;
	par_rows(post_rows, oh);
}

/* ---------------------------------------------------------------- */
/* the camera                                                        */
/*
 * The G-buffer is the diorama seen straight on (an oblique view, G
 * pixels to a square). The camera tilts it: rows near the top of the
 * view are further away, so smaller, rows near the bottom nearer and
 * larger, with the middle row at its true size. For a tilted plane the
 * scale is linear in the screen row: s(v) = 1 + K * (v - 1/2), v from 0
 * at the top to 1 at the bottom. Integrating 1/s down the screen gives
 * the source row.
 */
#define TILT	0.30f

struct cam { float wo, ho, sc, ox, oy; };	/* sizes in output px; G->output; origin */

static void cam_for(int mapw, int maph, int tile, int ml, int mt, struct cam *c)
{
	c->wo = (float)mapw * tile;
	c->ho = (float)maph * tile;
	c->sc = (float)tile / G;
	c->ox = (float)ml * G;
	c->oy = (float)mt * G;
}

/* output pixel -> G-buffer pixel */
static inline void o2s(const struct cam *c, float xo, float yo, float *xs, float *ys)
{
	float v = yo / c->ho, sv = 1 + TILT * (v - 0.5f);
	float ym = c->ho * 0.5f + c->ho / TILT * logf(sv);
	float xm = c->wo * 0.5f + (xo - c->wo * 0.5f) / sv;

	*xs = xm / c->sc + c->ox;
	*ys = ym / c->sc + c->oy;
}

/* G-buffer pixel -> output pixel */
static inline void s2o(const struct cam *c, float xs, float ys, float *xo, float *yo)
{
	float xm = (xs - c->ox) * c->sc, ym = (ys - c->oy) * c->sc;
	float sv = expf((ym - c->ho * 0.5f) * TILT / c->ho);

	*yo = ((sv - 1) / TILT + 0.5f) * c->ho;
	*xo = c->wo * 0.5f + (xm - c->wo * 0.5f) * sv;
}

void hd_margins(int mapw, int maph, int *ml, int *mt, int *mr, int *mb)
{
	/* the top row is 1 / (1 - K/2) as wide as the map, and the view
	 * reaches a little above it; sprites and walls need a square more */
	int side = (int)ceilf(mapw * (1 / (1 - TILT / 2) - 1) / 2) + 1;

	*ml = *mr = side;
	*mt = 2;
	*mb = 1;
	(void)maph;
}

int hd_pick(int mapw, int maph, int tile, int px, int py, int *tx, int *ty)
{
	struct cam c;
	float xs, ys;

	if (px < 0 || py < 0 || px >= mapw * tile || py >= maph * tile)
		return 0;
	cam_for(mapw, maph, tile, 0, 0, &c);
	o2s(&c, px + 0.5f, py + 0.5f, &xs, &ys);
	*tx = (int)floorf(xs / G);
	*ty = (int)floorf(ys / G);
	return *tx >= 0 && *ty >= 0 && *tx < mapw && *ty < maph;
}

void hd_cellpos(int mapw, int maph, int tile, int tx, int ty, int *px, int *py)
{
	struct cam c;
	float xo, yo;

	cam_for(mapw, maph, tile, 0, 0, &c);
	s2o(&c, (tx + 0.5f) * G, (ty + 0.5f) * G, &xo, &yo);
	*px = (int)xo;
	*py = (int)yo;
}

static struct cam CAM;

/* the camera's picture of the lit G-buffer, into ho; pixel art keeps
 * its edges ("sharp bilinear") where it is magnified */
static void warp_rows(int y0, int y1)
{
	int x, y;

	for (y = y0; y < y1; y++) {
		float sv = 1 + TILT * ((y + 0.5f) / CAM.ho - 0.5f);
		float mag = sv * CAM.sc, sharp = mag > 1 ? mag : 1;
		for (x = 0; x < ow; x++) {
			float xs, ys, fx, fy, tx, ty;
			int ix, iy, ix1, iy1;
			float *o = &ho[3 * ((size_t)y * ow + x)];
			const float *a, *b, *c, *d;

			o2s(&CAM, x + 0.5f, y + 0.5f, &xs, &ys);
			fx = xs - 0.5f;
			fy = ys - 0.5f;
			if (fx < 0 || fy < 0 || fx >= bw - 1 || fy >= bh - 1) {
				o[0] = o[1] = o[2] = 0;
				continue;
			}
			ix = (int)fx; iy = (int)fy;
			tx = clampf((fx - ix - 0.5f) * sharp + 0.5f, 0, 1);
			ty = clampf((fy - iy - 0.5f) * sharp + 0.5f, 0, 1);
			ix1 = ix + 1; iy1 = iy + 1;
			a = &hdr[3 * ((size_t)iy * bw + ix)];
			b = &hdr[3 * ((size_t)iy * bw + ix1)];
			c = &hdr[3 * ((size_t)iy1 * bw + ix)];
			d = &hdr[3 * ((size_t)iy1 * bw + ix1)];
			o[0] = mixf(mixf(a[0], b[0], tx), mixf(c[0], d[0], tx), ty);
			o[1] = mixf(mixf(a[1], b[1], tx), mixf(c[1], d[1], tx), ty);
			o[2] = mixf(mixf(a[2], b[2], tx), mixf(c[2], d[2], tx), ty);
		}
	}
}

/* ---------------------------------------------------------------- */
/* sprites, drawn and lit each frame, so they can move               */

static int hovers(int t)
{
	return t == T_m_b || t == T_M_F || t == T_m_e || t == T_M_G ||
	    t == T_M_E || t == T_M_W || t == T_M_B;
}

static void frame_sprite(int x, int y, int t, float tm, float fl)
{
	struct sprite *s = &spr[t];
	int i, j, si, sj, sx, sy, sp = sprite_px(t);
	float ph = hf(x + V.wx0, y + V.wy0, 201) * 6.28f;
	float footy = y + 0.82f;

	sprite_origin(x, y, t, &sx, &sy);
	if (t >= T_PLAYER) {
		if (hovers(t))
			sy -= (int)(4 + 3 * sinf(tm * 2.2f + ph));
		else if (sinf(tm * 2.4f + ph) > 0.35f)
			sy -= 1;		/* breathing */
	} else if (t == T_GOLD || t == T_GEM || t == T_m_coins) {
		;
	}
	for (j = 0; j < s->h; j++)
		for (i = 0; i < s->w; i++) {
			float N[3], P[3], A[3], base[3], fire3[3], E[3] = { 0, 0, 0 };
			float l, col3[3];
			int e = s->e[j][i];
			if (!s->a[j][i]) continue;
			if (e >= 3 && e <= 4 && t == T_PLAYER && !V.light)
				continue;	/* no light: an unlit torch */
			A[0] = lin_lut[s->r[j][i]];
			A[1] = lin_lut[s->g[j][i]];
			A[2] = lin_lut[s->b[j][i]];
			N[0] = s->nx[j][i] / 127.0f;
			N[1] = 0.75f;
			N[2] = -s->ny[j][i] / 127.0f + 0.45f;
			l = 1 / sqrtf(N[0] * N[0] + N[1] * N[1] + N[2] * N[2]);
			N[0] *= l; N[1] *= l; N[2] *= l;
			P[0] = (sx + (i + 0.5f) * sp) / T;
			P[1] = footy;
			P[2] = (float)((s->foot + 1 - j) * sp) / T;
			light_at(K_SPRITE, N, P, x + 0.5f, y + 0.6f, A, 1, 0.25f,
			    base, fire3);
			if (e == 1) {
				float tw = sinf(tm * 2.3f + (i * 0.7f + j * 1.3f) * 16 / s->w + ph);
				float m = tw > 0.6f ? 0.5f + (tw - 0.6f) * 6 : 0.5f;
				E[0] = A[0] * 0.8f * m; E[1] = A[1] * 0.8f * m; E[2] = A[2] * 0.8f * m;
			} else if (e == 5) {
				E[0] = A[0] * 2.5f; E[1] = A[1] * 2.5f; E[2] = A[2] * 2.5f;
			} else if (e >= 3) {
				float k = (e == 4 ? 5.0f : 3.5f) * fl * fl;
				E[0] = A[0] * k; E[1] = A[1] * k * 0.8f; E[2] = A[2] * k * 0.5f;
			}
			col3[0] = base[0] + fire3[0] * fl + E[0];
			col3[1] = base[1] + fire3[1] * fl + E[1];
			col3[2] = base[2] + fire3[2] * fl + E[2];
			for (sj = 0; sj < sp; sj++)
				for (si = 0; si < sp; si++) {
					int px = sx + i * sp + si, py = sy + j * sp + sj;
					float *o;
					if (px < 0 || py < 0 || px >= bw || py >= bh) continue;
					if (occ[(size_t)py * bw + px] > y + 1) continue;
					o = &hdr[3 * ((size_t)py * bw + px)];
					o[0] = col3[0]; o[1] = col3[1]; o[2] = col3[2];
				}
		}
}

static void frame_sprites(float tm)
{
	float fl = flicker(tm);
	int x, y;

	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++)
			if (is_sprite(ct[y][x]))
				frame_sprite(x, y, ct[y][x], tm, fl);
}

/* the square under the mouse: a soft gold outline on the ground */
static void hover_outline(uint32_t *out, int stride, int hx, int hy, float tm)
{
	float cx[4], cy[4], a = 0.55f + 0.25f * sinf(tm * 4);
	int k, n;

	s2o(&CAM, (hx + 0.06f) * G, (hy + 0.06f) * G, &cx[0], &cy[0]);
	s2o(&CAM, (hx + 0.94f) * G, (hy + 0.06f) * G, &cx[1], &cy[1]);
	s2o(&CAM, (hx + 0.94f) * G, (hy + 0.94f) * G, &cx[2], &cy[2]);
	s2o(&CAM, (hx + 0.06f) * G, (hy + 0.94f) * G, &cx[3], &cy[3]);
	for (k = 0; k < 4; k++) {
		float x0 = cx[k], y0 = cy[k], x1 = cx[(k + 1) & 3], y1 = cy[(k + 1) & 3];
		float len = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
		int steps = (int)len * 2 + 1;
		for (n = 0; n <= steps; n++) {
			float u = (float)n / steps, px = mixf(x0, x1, u), py = mixf(y0, y1, u);
			int dx, dy;
			for (dy = -1; dy <= 1; dy++)
				for (dx = -1; dx <= 1; dx++) {
					int X = (int)px + dx, Y = (int)py + dy;
					uint32_t p;
					float w = (dx == 0 && dy == 0) ? a : a * 0.35f;
					int r, g, b;
					if (X < 0 || Y < 0 || X >= ow || Y >= oh) continue;
					p = out[(size_t)Y * stride + X];
					r = (int)mixf((float)(p >> 16 & 255), 255, w);
					g = (int)mixf((float)(p >> 8 & 255), 222, w);
					b = (int)mixf((float)(p & 255), 150, w);
					out[(size_t)Y * stride + X] = 0xFF000000u | r << 16 | g << 8 | b;
				}
		}
	}
}

/* the way a click would walk: gold dots with a dark rim on the ground,
 * a gentle pulse running along them towards the target */
static void trail_dots(uint32_t *out, int stride, const struct hd_frame *fr,
    float tm)
{
	int k, dx, dy, r = TO >= 48 ? 4 : 3;

	for (k = 0; k < fr->ntrail; k++) {
		float cx, cy, a = 0.8f + 0.2f * sinf(tm * 5 - k * 0.6f);

		s2o(&CAM, (fr->trail[2 * k] + fr->ml + 0.5f) * G,
		    (fr->trail[2 * k + 1] + fr->mt + 0.5f) * G, &cx, &cy);
		for (dy = -r - 1; dy <= r + 1; dy++)
			for (dx = -r - 1; dx <= r + 1; dx++) {
				int X = (int)cx + dx, Y = (int)cy + dy, rr, g, b;
				int d2 = dx * dx + dy * dy;
				float w, tr, tg, tb;
				uint32_t p;

				if (X < 0 || Y < 0 || X >= ow || Y >= oh)
					continue;
				if (d2 > (r + 1) * (r + 1))
					continue;
				if (d2 > r * r) {	/* the rim */
					w = 0.55f; tr = 30; tg = 20; tb = 10;
				} else {
					w = a; tr = 255; tg = 226;
					tb = d2 <= 1 ? 200 : 120;
				}
				p = out[(size_t)Y * stride + X];
				rr = (int)mixf((float)(p >> 16 & 255), tr, w);
				g = (int)mixf((float)(p >> 8 & 255), tg, w);
				b = (int)mixf((float)(p & 255), tb, w);
				out[(size_t)Y * stride + X] =
				    0xFF000000u | rr << 16 | g << 8 | b;
			}
	}
}

void hd_render(uint32_t *out, int stride, const struct hd_frame *fr,
    const struct hd_view *v)
{
	static int inited;
	int x, y, ew, eh;
	uint32_t key;
	float t = fr->ms / 1000.0f, fxo, fyo;

	if (!inited) {
		init_luts();
		init_sprites();
		inited = 1;
	}
	ew = fr->ml + fr->mapw + fr->mr;
	eh = fr->mt + fr->maph + fr->mb;
	MW = ew < MAXW ? ew : MAXW;
	MH = eh < MAXH ? eh : MAXH;
	T = G;
	KS = G / AP;
	TO = fr->tile;
	V = *v;
	V.wx0 -= fr->ml;
	V.wy0 -= fr->mt;
	plx = ply = -1;
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++) {
			int c = fr->tiles[y * fr->rowlen + x];
			ct[y][x] = (unsigned char)(c < mm_ntiles ? c : T_UNKNOWN);
			cf[y][x] = fr->flags[y * fr->rowlen + x];
			if (c == T_PLAYER) { plx = x; ply = y; }
			chgt[y][x] = 0;
			if (is_block(ct[y][x]))
				chgt[y][x] = c == T_RUBBLE ? 0.3f : V.town ? 0.6f : 0.78f;
			if (V.town && ct[y][x] == T_UNKNOWN) {
				int wx = x + V.wx0, wy = y + V.wy0;
				if (wx < 0 || wy < 0 || wx >= V.ww || wy >= V.wh)
					ct[y][x] = CT_FOREST;
			}
		}
	label_buildings();
	place_sconces();
	ensure(MW * G, MH * G);
	ensure_art(MW * AP, MH * AP);
	ensure_out(fr->mapw * fr->tile, fr->maph * fr->tile);
	cam_for(fr->mapw, fr->maph, fr->tile, fr->ml, fr->mt, &CAM);
	key = map_key();
	if (!gb_valid || key != last_key) {
		build();
		last_key = key;
		gb_valid = 1;
	}
	compose(t);
	frame_sprites(t);
	particles(t);
	par_rows(warp_rows, oh);
	if (ply >= 0) {
		s2o(&CAM, (plx + 0.5f) * G, (ply + 0.6f) * G, &fxo, &fyo);
		focus_row = fyo;
	} else
		focus_row = oh * 0.5f;
	post(out, stride);
	trail_dots(out, stride, fr, t);
	if (fr->hover_x >= 0 && fr->hover_y >= 0)
		hover_outline(out, stride, fr->hover_x + fr->ml,
		    fr->hover_y + fr->mt, t);
}
