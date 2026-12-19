/*
 * gui.c - mouse, arrow keys and a toolbar for the C900 tile front end.
 *
 * Everything here works by handing Umoria ordinary keystrokes, the same
 * ones a player would type. The game's rules, prompts and save files are
 * untouched: a click to walk across a room is a run of movement keys, a
 * toolbar button is the command's key, a click on a menu line is that
 * line's letter. Both of Umoria's key sets are supported (the "rogue-like
 * commands" option).
 *
 *   keyboard   arrow keys, the numeric keypad, Home/End/PgUp/PgDn for
 *              diagonals; Shift runs, Ctrl tunnels; full screen with
 *              F11, Alt/Option+Enter or Cmd+Ctrl+F; Ctrl/Cmd and plus
 *              make the tiles bigger (48 and 64 pixels), minus smaller
 *              and then shows more map, 0 resets; F9 or Ctrl/Cmd+Shift+T
 *              changes the phosphor (white, green, amber); F8 or
 *              Ctrl/Cmd+Shift+L switches between the HD-2D look and
 *              the classic C900 screen
 *   map        hover to describe a square; left-click to walk there
 *              (doors are opened on the way, monsters attacked when
 *              adjacent); right-click for a menu of actions; when the
 *              game asks for a direction, click the square
 *   level map  on the M map, click a place to walk there
 *   messages   the mouse wheel scrolls back through older messages
 *   menus      hover and click a line such as "a) a Ration of Food",
 *              or use Up/Down and Enter
 *   toolbar    buttons for the common commands, which change to
 *              Yes/No, More, Close and so on when the game is asking
 *              something
 *
 * Copyright (C) 2026; GPL-3.0-or-later, like the Umoria sources.
 */
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include <SDL.h>

#include "config.h"
#include "constant.h"
#include "types.h"
#include "externs.h"
#include "c9gfx.h"
#include "gui.h"

#define SROWS	24
#define SCOLS	80
#define ESC	27

/* ---------------------------------------------------------------- */
/* the key queue                                                     */

static int kq[256];
static int kq_head, kq_tail;
static int quitting;

static void push(int c)
{
	int n = (kq_tail + 1) & 255;

	if (n != kq_head) {
		kq[kq_tail] = c;
		kq_tail = n;
	}
}

static void pushs(const char *s)
{
	while (*s)
		push((unsigned char)*s++);
}

static int pop(void)
{
	int c;

	if (kq_head == kq_tail)
		return -1;
	c = kq[kq_head];
	kq_head = (kq_head + 1) & 255;
	return c;
}

static void clear_queue(void)
{
	kq_head = kq_tail = 0;
}

const char *gui_error(void)
{
	return SDL_GetError();
}

void gui_delay(int ms)
{
	SDL_Delay(ms);
}

/* ---------------------------------------------------------------- */
/* what the game is asking for                                       */

enum { CX_CMD, CX_MORE, CX_YN, CX_DIR, CX_PAGE, CX_TEXT, CX_OTHER };

static int context(void)
{
	const char *m = io_row(0);

	if (strstr(m, "-more-"))
		return CX_MORE;
	if (io_text_entry)
		return CX_TEXT;
	if (strstr(m, "[y/n]"))
		return CX_YN;
	if (strstr(m, "irection"))
		return CX_DIR;
	if (io_pagemode)
		return CX_PAGE;
	if (io_at_cmd)
		return CX_CMD;
	return CX_OTHER;
}

/* direction d (1-9, keypad layout) as dy, dx */
static const int ddy[10] = { 0, 1, 1, 1, 0, 0, 0, -1, -1, -1 };
static const int ddx[10] = { 0, -1, 0, 1, -1, 0, 1, -1, 0, 1 };

static int dir_of(int dy, int dx)
{
	int d;

	dy = (dy > 0) - (dy < 0);
	dx = (dx > 0) - (dx < 0);
	for (d = 1; d <= 9; d++)
		if (d != 5 && ddy[d] == dy && ddx[d] == dx)
			return d;
	return 0;
}

/* the movement key for direction d in the current key set */
static int move_key(int d)
{
	static const char rogue[] = " bjnh.lyku";

	return rogue_like_commands ? rogue[d] : '0' + d;
}

static void push_move(int d)
{
	push(move_key(d));
}

static void push_run(int d)
{
	if (rogue_like_commands)
		push(toupper(move_key(d)));
	else {
		push('.');
		push('0' + d);
	}
}

static void push_tunnel(int d)
{
	if (rogue_like_commands)
		push(move_key(d) & 0x1F);
	else {
		push('T');
		push('0' + d);
	}
}

/* a command that then asks for a direction */
static void push_dircmd(int orig, int rogue, int d)
{
	push(rogue_like_commands ? rogue : orig);
	push('0' + d);		/* get_dir() takes digits in both key sets */
}

/* ---------------------------------------------------------------- */
/* the map under the mouse                                           */

static int mouse_x = -1, mouse_y = -1;	/* canvas pixels */

static int on_map(int px, int py, int *dy, int *dx)
{
	int tx, ty;

	if (io_pagemode || !gx_pick(px, py, &tx, &ty))
		return 0;
	*dy = io_map_oy + ty + panel_row_prt;
	*dx = io_map_ox + tx + panel_col_prt;
	return *dy >= 0 && *dy < cur_height && *dx >= 0 && *dx < cur_width;
}

static int known(int y, int x)
{
	cave_type *c = &cave[y][x];

	return c->pl || c->tl || c->fm;
}

static int item_at(int y, int x)
{
	int t = cave[y][x].tptr;

	return (t != 0 && known(y, x)) ? t_list[t].tval : 0;
}

/* an item that walking onto picks up (Umoria 5.6 picks up as you
 * walk; '-' and a direction doesn't, except gold) */
static int pickable(int t)
{
	return t >= TV_MISC && t <= TV_MAX_OBJECT;
}

static int monster_at(int y, int x)
{
	int m = cave[y][x].cptr;

	return (m > 1 && m_list[m].ml) ? m : 0;
}

/* monsters in view within NEAR squares: a walk stops when one appears */
#define NEAR 10
static int visible_monsters(void)
{
	int i, n = 0, dy, dx;

	for (i = MIN_MONIX; i < mfptr; i++)
		if (m_list[i].ml) {
			dy = m_list[i].fy - char_row;
			dx = m_list[i].fx - char_col;
			if (dy >= -NEAR && dy <= NEAR && dx >= -NEAR && dx <= NEAR)
				n++;
		}
	return n;
}

/* a short description of dungeon square y, x for the info line */
static void describe(int y, int x, char *out, int n)
{
	bigvtype obj;
	int m, t;
	cave_type *c = &cave[y][x];

	if (y == char_row && x == char_col) {
		snprintf(out, n, "You, the %s %s.", race[py.misc.prace].trace,
		    class[py.misc.pclass].title);
		return;
	}
	if ((m = monster_at(y, x)) != 0) {
		snprintf(out, n, "A %s. Click to attack it when it is next to you.",
		    c_list[m_list[m].mptr].name);
		return;
	}
	if (!known(y, x)) {
		snprintf(out, n, "Unknown.");
		return;
	}
	if ((t = item_at(y, x)) != 0 && t != TV_SECRET_DOOR &&
	    t != TV_INVIS_TRAP) {
		objdes(obj, &t_list[c->tptr], TRUE);
		snprintf(out, n, "%s.", obj);
		out[0] = toupper((unsigned char)out[0]);
		return;
	}
	switch (c->fval) {
	case MAGMA_WALL:	snprintf(out, n, "A magma vein."); break;
	case QUARTZ_WALL:	snprintf(out, n, "A quartz vein."); break;
	case BOUNDARY_WALL:	snprintf(out, n, "Permanent rock."); break;
	case GRANITE_WALL:	snprintf(out, n, "A granite wall."); break;
	default:		snprintf(out, n, "The floor."); break;
	}
}

/* ---------------------------------------------------------------- */
/* walking to a clicked square                                       */

static int tr_on, tr_y, tr_x;		/* the target */
static int tr_py, tr_px, tr_moved;	/* where the last step started */
static int tr_mons, tr_msg;		/* monsters seen, messages so far */
static int tr_nopick;			/* step with '-': leave items lie */
static char tr_msgtext[VTYPESIZ];
static short dist[MAX_HEIGHT][MAX_WIDTH];

static int passable(int y, int x)
{
	cave_type *c = &cave[y][x];
	int t;

	if (!known(y, x) || c->fval > MAX_CAVE_FLOOR)
		return 0;
	t = c->tptr ? t_list[c->tptr].tval : 0;
	if (t == TV_RUBBLE || t == TV_SECRET_DOOR)
		return 0;
	return 1;
}

static int avoid(int y, int x)	/* passable, but not on the way */
{
	int t = cave[y][x].tptr ? t_list[cave[y][x].tptr].tval : 0;

	return t == TV_VIS_TRAP || t == TV_UP_STAIR || t == TV_DOWN_STAIR ||
	    t == TV_STORE_DOOR || monster_at(y, x);
}

/* for the clickrel test helper: a square a click would walk to */
static unsigned char reach[MAX_HEIGHT][MAX_WIDTH];
static int clickrel_ok(int y, int x)
{
	return y > 0 && x > 0 && y < cur_height - 1 && x < cur_width - 1 &&
	    x - panel_col_prt - io_map_ox >= 0 &&
	    x - panel_col_prt - io_map_ox < GX_MAPW &&
	    y - panel_row_prt - io_map_oy >= 0 &&
	    y - panel_row_prt - io_map_oy < GX_MAPH &&
	    passable(y, x) && reach[y][x] && !avoid(y, x);
}

/* the first step from the player towards y, x, or 0 */
static int path_step(int ty, int tx)
{
	static int qy[MAX_HEIGHT * MAX_WIDTH], qx[MAX_HEIGHT * MAX_WIDTH];
	int h = 0, t = 0, d, y, x, ny, nx, best = 0, bd = 32767;

	for (y = 0; y < cur_height; y++)
		for (x = 0; x < cur_width; x++)
			dist[y][x] = 32767;
	dist[ty][tx] = 0;
	qy[t] = ty; qx[t++] = tx;
	while (h < t) {
		y = qy[h]; x = qx[h++];
		for (d = 1; d <= 9; d++) {
			if (d == 5)
				continue;
			ny = y + ddy[d]; nx = x + ddx[d];
			if (ny < 0 || nx < 0 || ny >= cur_height ||
			    nx >= cur_width || dist[ny][nx] != 32767)
				continue;
			if (ny == char_row && nx == char_col) {
				dist[ny][nx] = dist[y][x] + 1;
				continue;
			}
			if (!passable(ny, nx) || avoid(ny, nx))
				continue;
			dist[ny][nx] = dist[y][x] + 1;
			qy[t] = ny; qx[t++] = nx;
		}
	}
	for (d = 1; d <= 9; d++) {
		if (d == 5)
			continue;
		ny = char_row + ddy[d]; nx = char_col + ddx[d];
		if (ny < 0 || nx < 0 || ny >= cur_height || nx >= cur_width)
			continue;
		if (dist[ny][nx] < bd) {
			bd = dist[ny][nx];
			best = d;
		}
	}
	return bd < 32767 ? best : 0;
}

static char info[GX_W_MAX / 8 + 1];
static int info_cx = -1;

static void travel_stop(const char *why)
{
	if (getenv("MACMORIA_TRACE"))
		fprintf(stderr, "[walk] stop at %d,%d (target %d,%d): %s\n",
		    char_row, char_col, tr_y, tr_x, why ? why :
		    char_row == tr_y && char_col == tr_x ? "arrived" :
		    "interrupted (a key, a click or a prompt)");
	tr_on = 0;
	if (why)
		snprintf(info, sizeof info, "%s", why);
}

static void travel_start(int y, int x)
{
	tr_on = 1;
	tr_y = y; tr_x = x;
	tr_py = -1; tr_px = -1; tr_moved = 0;
	tr_nopick = 0;
	tr_mons = visible_monsters();
	tr_msg = last_msg;
	snprintf(tr_msgtext, sizeof tr_msgtext, "%s", old_msg[last_msg]);
}

/* at a command prompt while walking: queue the next step, or stop */
static void travel_next(void)
{
	int d, ny, nx, t;

	if (char_row == tr_y && char_col == tr_x) {
		travel_stop(NULL);
		return;
	}
	if (tr_moved && char_row == tr_py && char_col == tr_px) {
		travel_stop("Stopped: the way is blocked.");
		return;
	}
	if (last_msg != tr_msg || strcmp(old_msg[last_msg], tr_msgtext)) {
		travel_stop("Stopped: something happened.");
		return;
	}
	if (visible_monsters() > tr_mons) {
		travel_stop("Stopped: a monster came into view.");
		return;
	}
	if (py.flags.confused || py.flags.blind || py.flags.afraid) {
		travel_stop("Stopped: you are not in a state to walk safely.");
		return;
	}
	d = path_step(tr_y, tr_x);
	if (d == 0) {
		travel_stop("There is no known way there.");
		return;
	}
	ny = char_row + ddy[d]; nx = char_col + ddx[d];
	if (monster_at(ny, nx)) {
		travel_stop("Stopped: a monster is in the way.");
		return;
	}
	t = cave[ny][nx].tptr ? t_list[cave[ny][nx].tptr].tval : 0;
	tr_py = char_row; tr_px = char_col;
	if (t == TV_CLOSED_DOOR) {
		tr_moved = 0;		/* opening takes the turn */
		push_dircmd('o', 'o', d);
	} else {
		tr_moved = 1;
		if (tr_nopick) {	/* '-' and a direction, in both key sets */
			push('-');
			push('0' + d);
		} else
			push_move(d);
	}
	SDL_Delay(35);
}

/* a left click on dungeon square y, x at the command prompt */
static void map_click(int y, int x)
{
	int dy = y - char_row, dx = x - char_col, d, t;

	if (dy == 0 && dx == 0) {
		t = item_at(y, x);
		if (t == TV_UP_STAIR)
			push('<');
		else if (t == TV_DOWN_STAIR)
			push('>');
		else
			snprintf(info, sizeof info,
			    "Right-click yourself for actions here.");
		return;
	}
	d = dir_of(dy, dx);
	if (dy >= -1 && dy <= 1 && dx >= -1 && dx <= 1) {
		t = item_at(y, x);
		if (t == TV_CLOSED_DOOR && !monster_at(y, x))
			push_dircmd('o', 'o', d);
		else
			push_move(d);	/* walks, or attacks a monster */
		return;
	}
	if (!known(y, x) && !monster_at(y, x)) {
		snprintf(info, sizeof info, "You don't know what is there.");
		return;
	}
	travel_start(y, x);
	travel_next();
}

/* ---------------------------------------------------------------- */
/* the M map of the whole level                                      */
/*
 * screen_map() (io_desk.c) has gfx_sdl.c draw the whole level, one
 * square per cell. A click picks a square to walk to; the map closes
 * with a key, as usual, and the walk starts when the game is back at
 * its command prompt.
 */
static int pend_on, pend_y, pend_x;	/* a walk to start after the map */

/* the level square under canvas pixel px, py */
static int lvmap_cell(int px, int py, int *r, int *c)
{
	return io_mapmode && gx_lm_cell(px, py, r, c);
}

/* find_reach() sets reach[][]: the squares a walk from the player could
 * end on, reached over known ground, the same way path_step() searches
 * (stairs, doors, traps and monsters only as the last square) */
static void find_reach(void)
{
	static int qy[MAX_HEIGHT * MAX_WIDTH], qx[MAX_HEIGHT * MAX_WIDTH];
	int h = 0, t = 0, d, y, x, ny, nx;

	memset(reach, 0, sizeof reach);
	reach[char_row][char_col] = 1;
	qy[t] = char_row; qx[t++] = char_col;
	while (h < t) {
		y = qy[h]; x = qx[h++];
		for (d = 1; d <= 9; d++) {
			if (d == 5)
				continue;
			ny = y + ddy[d]; nx = x + ddx[d];
			if (ny < 0 || nx < 0 || ny >= cur_height ||
			    nx >= cur_width || reach[ny][nx] ||
			    !passable(ny, nx))
				continue;
			reach[ny][nx] = 1;
			if (!avoid(ny, nx)) {
				qy[t] = ny; qx[t++] = nx;
			}
		}
	}
}

/* the square to walk to for a click on square r, c of the map: that
 * square if a walk can end there; else, since the squares can be only
 * a few pixels across, stairs or a shop door next to it, or the nearest
 * known floor. Returns 1 with y, x set, or 0 (and why in *why) */
static int lvmap_target(int r, int c, int *ty, int *tx, const char **why)
{
	int px, py, s = gx_lm_rect(r, c, &px, &py);
	int k = s >= 8 ? 1 : 2;		/* how far round to look */
	int y, x, t, d, best = -1, bd = 1 << 30;

	*why = "You don't know of a way there.";
	if (r == char_row && c == char_col) {
		*why = "You are here.";
		return 0;
	}
	find_reach();
	for (y = r - k; y <= r + k; y++)
		for (x = c - k; x <= c + k; x++) {
			if (y < 0 || x < 0 || y >= cur_height ||
			    x >= cur_width || (y == char_row && x == char_col))
				continue;
			if (!passable(y, x))
				continue;
			if (!reach[y][x]) {
				*why = "There is no known way there.";
				continue;
			}
			d = (y - r) * (y - r) + (x - c) * (x - c);
			t = item_at(y, x);
			if (d == 0)
				d = -2;		/* the square itself */
			else if (t == TV_UP_STAIR || t == TV_DOWN_STAIR ||
			    t == TV_STORE_DOOR)
				d = -1;		/* what the player wants */
			else if (avoid(y, x))
				continue;
			if (d < bd) {
				bd = d;
				best = y * MAX_WIDTH + x;
			}
		}
	if (best < 0)
		return 0;
	*ty = best / MAX_WIDTH;
	*tx = best % MAX_WIDTH;
	return 1;
}

/* the info line while the mouse is over the map */
static int lvmap_describe(char *out, int n)
{
	int r, c, y, x;
	const char *why;
	char d[GX_W_MAX / 8 + 1];

	if (!lvmap_cell(mouse_x, mouse_y, &r, &c))
		return 0;
	if (!lvmap_target(r, c, &y, &x, &why)) {
		snprintf(out, n, "%s", why);
		return 1;
	}
	describe(y, x, d, sizeof d);
	snprintf(out, n, "Walk to: %s", d);
	return 1;
}

/* a click on the map: close it, and walk once it has closed */
static int lvmap_click(int px, int py)
{
	int r, c, y, x;
	const char *why;

	if (!lvmap_cell(px, py, &r, &c))
		return 0;
	if (!lvmap_target(r, c, &y, &x, &why)) {
		snprintf(info, sizeof info, "%s", why);
		return -1;
	}
	pend_on = 1;
	pend_y = y;
	pend_x = x;
	push(ESC);
	return 1;
}

/* ---------------------------------------------------------------- */
/* the right-click menu                                              */

#define PM_MAX 10
static int pm_target_y, pm_target_x;
static struct {
	int on, x, y, w, n, hot;
	char label[PM_MAX][32];
	char keys[PM_MAX][8];
} pm;

static void pm_add(const char *label, const char *keys)
{
	if (pm.n < PM_MAX) {
		snprintf(pm.label[pm.n], sizeof pm.label[0], "%s", label);
		snprintf(pm.keys[pm.n], sizeof pm.keys[0], "%s", keys);
		pm.n++;
	}
}

static void pm_add_dir(const char *label, int orig, int rogue, int d)
{
	char k[4];

	k[0] = rogue_like_commands ? rogue : orig;
	k[1] = '0' + d;
	k[2] = 0;
	pm_add(label, k);
}

static void pm_open(int px, int py, int y, int x)
{
	int dy = y - char_row, dx = x - char_col, d, t, i, w;
	char k[4];

	memset(&pm, 0, sizeof pm);
	t = item_at(y, x);
	if (dy == 0 && dx == 0) {
		if (t == TV_UP_STAIR)
			pm_add("Go up the stairs", "<");
		if (t == TV_DOWN_STAIR)
			pm_add("Go down the stairs", ">");
		pm_add("Search", "s");
		pm_add("Rest until healed", "R*\r");
		pm_add("Rest one turn", rogue_like_commands ? "." : "5");
		pm_add(rogue_like_commands ? "Search mode" : "Search mode",
		    rogue_like_commands ? "#" : "S");
	} else if (dy >= -1 && dy <= 1 && dx >= -1 && dx <= 1) {
		d = dir_of(dy, dx);
		k[0] = move_key(d); k[1] = 0;
		pm_add(monster_at(y, x) ? "Attack" : "Step here", k);
		if (!monster_at(y, x) && pickable(t)) {
			k[0] = '-'; k[1] = '0' + d; k[2] = 0;
			pm_add("Step here, leave the item", k);
		}
		if (t == TV_CLOSED_DOOR) {
			pm_add_dir("Open", 'o', 'o', d);
			pm_add_dir("Jam with a spike", 'j', 'S', d);
		}
		if (t == TV_OPEN_DOOR)
			pm_add_dir("Close", 'c', 'c', d);
		if (t == TV_VIS_TRAP || t == TV_CHEST)
			pm_add_dir("Disarm", 'D', 'D', d);
		if (t == TV_CHEST)
			pm_add_dir("Open", 'o', 'o', d);
		pm_add_dir("Bash", 'B', 'f', d);
		if (rogue_like_commands) {
			k[0] = move_key(d) & 0x1F; k[1] = 0;
			pm_add("Tunnel", k);
		} else
			pm_add_dir("Tunnel", 'T', 'T', d);
		pm_add_dir("Look this way", 'l', 'x', d);
	} else {
		pm_add("Walk here", "");
		pm_add("Walk here, pick nothing up", "\002");
		d = dir_of(dy, dx);
		pm_add_dir("Look this way", 'l', 'x', d);
		pm_add_dir("Run this way", '.', '.', d);
		if (rogue_like_commands) {
			k[0] = toupper(move_key(d)); k[1] = 0;
			strcpy(pm.keys[pm.n - 1], k);
		}
	}
	w = 0;
	for (i = 0; i < pm.n; i++)
		if ((int)strlen(pm.label[i]) > w)
			w = strlen(pm.label[i]);
	pm.w = 8 * w + 16;
	pm.x = px; pm.y = py;
	if (pm.x + pm.w > GX_W)
		pm.x = GX_W - pm.w;
	if (pm.y + 20 * pm.n + 4 > GX_C900_H)
		pm.y = GX_C900_H - 20 * pm.n - 4;
	pm.hot = -1;
	pm.on = 1;
	pm_target_y = y; pm_target_x = x;
}

/* the toolbar's Rest: how long, as a menu above the button at x, y */
static void rest_menu(int x, int y)
{
	int i, w = 0;

	memset(&pm, 0, sizeof pm);
	pm_add("Until healed", "R*\r");	/* 5.6 has no '&' (as needed) */
	pm_add("10 turns", "R10\r");
	pm_add("50 turns", "R50\r");
	pm_add("100 turns", "R100\r");
	pm_add("500 turns", "R500\r");
	for (i = 0; i < pm.n; i++)
		if ((int)strlen(pm.label[i]) > w)
			w = strlen(pm.label[i]);
	pm.w = 8 * w + 16;
	pm.x = x;
	pm.y = y - (20 * pm.n + 4) - 2;
	pm.hot = -1;
	pm.on = 1;
}

static int pm_item(int px, int py)
{
	if (px < pm.x || px >= pm.x + pm.w || py < pm.y + 2)
		return -1;
	py = (py - pm.y - 2) / 20;
	return py < pm.n ? py : -1;
}

/* ---------------------------------------------------------------- */
/* menu lines on a text page                                         */

/* the choices on a text page: "a) Human", "b) a Ration of Food", ... */
struct choice { int r, c0, c1, letter; };
static struct choice ch[80];
static int nch;

/* does a choice end at s[i] (a ')' or '>'): followed by a space, the
 * end of the line, or for "<f>ile" the rest of a word */
static int choice_end(const char *s, int i)
{
	return i + 1 >= SCOLS || s[i + 1] == ' ' ||
	    (s[i] == '>' && isalpha((unsigned char)s[i + 1]));
}

static void add_choice(int r, int c0, int letter)
{
	if (nch < (int)(sizeof ch / sizeof ch[0])) {
		ch[nch].r = r;
		ch[nch].c0 = c0;
		ch[nch].letter = letter;
		nch++;
	}
}

/*
 * The choices on a text page, as Umoria writes them:
 *   a) Human            one letter and ')' between spaces
 *   i/e/t/w/x) Lists    several letters for one line (the shops)
 *   ESC) Exit           Escape; ^R) a control key
 *   <f>ile              a letter in angle brackets (the character sheet)
 */
static void find_choices(void)
{
	int r, i, j, k, n;
	const char *s;

	nch = 0;
	if (!io_pagemode || io_mapmode)	/* map symbols aren't choices */
		return;
	for (r = 0; r < SROWS; r++) {
		s = io_row(r);
		n = nch;
		for (i = 0; i < SCOLS - 1; i++) {
			if (i > 0 && s[i - 1] != ' ')
				continue;
			if (!strncmp(s + i, "ESC)", 4) && choice_end(s, i + 3)) {
				add_choice(r, i, ESC);
				i += 3;
			} else if (s[i] == '^' && i + 2 < SCOLS &&
			    isupper((unsigned char)s[i + 1]) && s[i + 2] == ')' &&
			    choice_end(s, i + 2)) {
				add_choice(r, i, s[i + 1] & 0x1F);
				i += 2;
			} else if (s[i] == '<' && i + 2 < SCOLS &&
			    islower((unsigned char)s[i + 1]) && s[i + 2] == '>' &&
			    choice_end(s, i + 2)) {
				add_choice(r, i, s[i + 1]);
				i += 2;
			} else if (islower((unsigned char)s[i])) {
				/* a, or a/b/c, then ')' */
				for (j = i; j + 1 < SCOLS &&
				    islower((unsigned char)s[j]) &&
				    s[j + 1] == '/'; j += 2)
					;
				if (j + 1 >= SCOLS || !islower((unsigned char)s[j]) ||
				    s[j + 1] != ')' || !choice_end(s, j + 1))
					continue;
				for (k = i; k <= j; k += 2)
					add_choice(r, k, s[k]);
				i = j + 1;
			}
		}
		for (k = n; k < nch; k++) {	/* each runs to the next one */
			int e = (k + 1 < nch) ? ch[k + 1].c0 : SCOLS;
			while (e > ch[k].c0 && (s[e - 1] == ' ' || s[e - 1] == '/'))
				e--;
			if (e <= ch[k].c0)
				e = ch[k].c0 + 1;
			ch[k].c1 = e;
		}
	}
}

static int choice_at(int px, int py)
{
	int r, c, k;

	if (!io_pagemode || py < GX_PG_Y || py >= GX_MAP_PX_H || px < GX_PG_X)
		return -1;
	r = (py - GX_PG_Y) / GX_PG_PITCH;
	c = (px - GX_PG_X) / 8;
	find_choices();
	for (k = 0; k < nch; k++)
		if (ch[k].r == r && c >= ch[k].c0 - 1 && c < ch[k].c1 + 1)
			return k;
	return -1;
}

static int kb_choice = -1;	/* the choice picked with the arrow keys */

static void choice_step(int delta)
{
	find_choices();
	if (nch == 0) {
		kb_choice = -1;
		return;
	}
	if (kb_choice < 0 || kb_choice >= nch)
		kb_choice = delta > 0 ? 0 : nch - 1;
	else
		kb_choice = (kb_choice + delta + nch) % nch;
}

/* ---------------------------------------------------------------- */
/* the toolbar                                                       */

#define BAR_INFO_Y	(GX_C900_H + 4)
#define BTN_Y		(GX_C900_H + 26)
#define BTN_H		24
#define BTN_PER_ROW	11
#define BTN_W		93

struct button {
	const char *label;
	const char *orig, *rogue;	/* keys to send */
};

static const struct button cmd_buttons[] = {
	{ "Inventory", "i", "i" },	{ "Equipment", "e", "e" },
	{ "Wear/Wield", "w", "w" },	{ "Take off", "t", "T" },
	{ "Drop", "d", "d" },		{ "Eat", "E", "E" },
	{ "Quaff", "q", "q" },		{ "Read", "r", "r" },
	{ "Cast", "m", "m" },		{ "Pray", "p", "p" },
	{ "Fire/Throw", "f", "t" },
	{ "Search", "s", "s" },		{ "Rest...", "\001", "\001" },
	{ "Up <", "<", "<" },		{ "Down >", ">", ">" },
	{ "Map", "M", "M" },		{ "Locate", "L", "W" },
	{ "Character", "C", "C" },	{ "Messages", "\020", "\020" },
	{ "Options", "=", "=" },	{ "Help", "?", "?" },
	{ "Save+Quit", "\030", "\030" },
};

static const struct button more_buttons[] = {
	{ "More", " ", " " }, { "Escape", "\033", "\033" },
};
static const struct button yn_buttons[] = {
	{ "Yes", "y", "y" }, { "No", "n", "n" }, { "Escape", "\033", "\033" },
};
static const struct button dir_buttons[] = {
	{ "Escape", "\033", "\033" },
};
static const struct button page_buttons[] = {
	{ "Escape", "\033", "\033" }, { "Space", " ", " " },
	{ "Enter", "\r", "\r" },
};
static const struct button other_buttons[] = {
	{ "Show list", "*", "*" }, { "Escape", "\033", "\033" },
	{ "Enter", "\r", "\r" }, { "Space", " ", " " },
};
static const struct button text_buttons[] = {
	{ "Enter", "\r", "\r" }, { "Escape", "\033", "\033" },
};

static const struct button *buttons(int cx, int *n)
{
#define SET(a) do { *n = sizeof(a) / sizeof(a[0]); return a; } while (0)
	switch (cx) {
	case CX_CMD:	SET(cmd_buttons);
	case CX_MORE:	SET(more_buttons);
	case CX_YN:	SET(yn_buttons);
	case CX_DIR:	SET(dir_buttons);
	case CX_PAGE:	SET(page_buttons);
	case CX_TEXT:	SET(text_buttons);
	default:	SET(other_buttons);
	}
#undef SET
}

static int button_at(int px, int py, int n)
{
	int i;

	if (py < BTN_Y || py >= BTN_Y + 2 * (BTN_H + 2))
		return -1;
	i = ((py - BTN_Y) / (BTN_H + 2)) * BTN_PER_ROW + (px - 2) / BTN_W;
	if (px < 2 || (px - 2) / BTN_W >= BTN_PER_ROW || i >= n)
		return -1;
	return i;
}

static void hint(int cx, char *out, int n)
{
	switch (cx) {
	case CX_CMD:
		snprintf(out, n, "Click to walk, right-click for actions. "
		    "Arrows move, Shift+arrow runs.");
		break;
	case CX_MORE:	snprintf(out, n, "Click or press Space for more."); break;
	case CX_YN:	snprintf(out, n, "Answer yes or no."); break;
	case CX_DIR:	snprintf(out, n, "Click a square, or press an arrow key, for the direction."); break;
	case CX_PAGE:
		if (io_mapmode) {
			snprintf(out, n, "Click a place to walk there. "
			    "Any key closes the map.");
			break;
		}
		find_choices();
		snprintf(out, n, nch ? "Click a choice, or press its letter. "
		    "Arrow keys and Enter work too." :
		    "Click or press a key to go on.");
		break;
	case CX_TEXT:	snprintf(out, n, "Type, then press Enter."); break;
	default:	snprintf(out, n, "Choose with a letter, or Show list to pick with the mouse."); break;
	}
}

/* drawn over the C900 screen each time the canvas is shown */
void gui_overlay(void)
{
	const struct button *b;
	int cx = context(), n, i, x, y, hot, r, my, mx;
	char line[GX_W_MAX / 8 + 1];

	if (pm.on && cx != CX_CMD)
		pm.on = 0;

	/* the toolbar strip */
	gx_fill(0, GX_C900_H, GX_W, 2, 1);
	if (info[0] && info_cx < 0)
		info_cx = cx;
	if (info[0] && info_cx != cx)
		info[0] = 0;
	if (!info[0])
		info_cx = -1;
	if (info[0])
		snprintf(line, sizeof line, "%s", info);
	else if (io_msg_back > 0)
		snprintf(line, sizeof line, "Showing older messages (%d back). "
		    "Scroll down, or press a key, to return.", io_msg_back);
	else if (cx == CX_PAGE && lvmap_describe(line, sizeof line))
		;
	else if (on_map(mouse_x, mouse_y, &my, &mx) && !pm.on)
		describe(my, mx, line, sizeof line);
	else
		hint(cx, line, sizeof line);
	gx_text(4, BAR_INFO_Y, line, 0);
	b = buttons(cx, &n);
	hot = button_at(mouse_x, mouse_y, n);
	for (i = 0; i < n; i++) {
		const char *lab = b[i].label;
		x = 2 + (i % BTN_PER_ROW) * BTN_W;
		y = BTN_Y + (i / BTN_PER_ROW) * (BTN_H + 2);
		gx_frame(x, y, BTN_W - 2, BTN_H);
		gx_text(x + (BTN_W - 2 - 8 * (int)strlen(lab)) / 2, y + 4, lab, 0);
		if (i == hot)
			gx_xor(x + 1, y + 1, BTN_W - 4, BTN_H - 2);
	}

	/* the map: the square under the mouse */
	if (!pm.on && on_map(mouse_x, mouse_y, &my, &mx) &&
	    (cx == CX_CMD || cx == CX_DIR)) {
		gx_pick(mouse_x, mouse_y, &x, &y);
		gx_hover(x, y);
	}

	/* the level map: the place under the mouse */
	if (cx == CX_PAGE && lvmap_cell(mouse_x, mouse_y, &r, &i)) {
		int s = gx_lm_rect(r, i, &x, &y), w = s + 6;

		gx_xor(x - 3, y - 3, w, 1);
		gx_xor(x - 3, y + s + 2, w, 1);
		gx_xor(x - 3, y - 2, 1, w - 2);
		gx_xor(x + s + 2, y - 2, 1, w - 2);
	}

	/* a text page: the choice under the mouse, or picked with the keys */
	if (cx == CX_PAGE || cx == CX_OTHER) {
		r = choice_at(mouse_x, mouse_y);
		find_choices();
		if (r < 0 && kb_choice < nch)
			r = kb_choice;
		if (r >= 0)
			gx_xor(GX_PG_X + 8 * ch[r].c0 - 4,
			    GX_PG_Y + ch[r].r * GX_PG_PITCH - 2,
			    8 * (ch[r].c1 - ch[r].c0) + 8, 20);
	}

	/* -more-: the message line is a button too */
	if (cx == CX_MORE && mouse_y >= GX_MSG_Y && mouse_y < GX_MSG_Y + 18 &&
	    mouse_y < GX_C900_H)
		gx_xor(0, GX_MSG_Y - 1, GX_W, 18);

	/* the right-click menu */
	if (pm.on) {
		gx_fill(pm.x, pm.y, pm.w, 20 * pm.n + 4, 0);
		gx_frame(pm.x, pm.y, pm.w, 20 * pm.n + 4);
		gx_frame(pm.x + 2, pm.y + 2, pm.w - 4, 20 * pm.n);
		for (i = 0; i < pm.n; i++) {
			gx_text(pm.x + 8, pm.y + 4 + 20 * i, pm.label[i], 0);
			if (i == pm.hot)
				gx_xor(pm.x + 3, pm.y + 3 + 20 * i, pm.w - 6, 18);
		}
	}
}

/* ---------------------------------------------------------------- */
/* events                                                            */

static int last_kp;	/* the last key was on the keypad: skip its text */
static int eat_text;	/* the last key was a zoom: skip its text */

static int keypad_dir(SDL_Keycode k)
{
	switch (k) {
	case SDLK_UP: case SDLK_KP_8:		return 8;
	case SDLK_DOWN: case SDLK_KP_2:		return 2;
	case SDLK_LEFT: case SDLK_KP_4:		return 4;
	case SDLK_RIGHT: case SDLK_KP_6:	return 6;
	case SDLK_HOME: case SDLK_KP_7:		return 7;
	case SDLK_PAGEUP: case SDLK_KP_9:	return 9;
	case SDLK_END: case SDLK_KP_1:		return 1;
	case SDLK_PAGEDOWN: case SDLK_KP_3:	return 3;
	case SDLK_KP_5: case SDLK_CLEAR:	return 5;
	}
	return 0;
}

/* a key press; returns 1 if it gave the game a key */
static int key(SDL_KeyboardEvent *e)
{
	SDL_Keycode k = e->keysym.sym;
	int mod = e->keysym.mod, cx = context(), d;

	last_kp = (k >= SDLK_KP_DIVIDE && k <= SDLK_KP_PERIOD);
	info[0] = 0;
	pm.on = 0;
	eat_text = 0;
	/* full screen: F11 (taken by macOS), Alt/Option+Enter, Cmd+Ctrl+F */
	if (k == SDLK_F11 || (k == SDLK_RETURN && (mod & KMOD_ALT)) ||
	    (k == SDLK_f && (mod & KMOD_GUI) && (mod & KMOD_CTRL))) {
		gx_toggle_fullscreen();
		return 0;
	}
	/* the phosphor: F9, or Ctrl/Cmd+Shift+T (Ctrl+T alone is the
	 * wizard's teleport) */
	if (k == SDLK_F9 || (k == SDLK_t && (mod & KMOD_SHIFT) &&
	    (mod & (KMOD_CTRL | KMOD_GUI)))) {
		gx_tint();
		eat_text = 1;
		return 0;
	}
	/* the look: HD-2D or the C900's own */
	if (k == SDLK_F8 || (k == SDLK_l && (mod & KMOD_SHIFT) &&
	    (mod & (KMOD_CTRL | KMOD_GUI)))) {
		gx_look();
		eat_text = 1;
		return 0;
	}
	/* zoom: Ctrl or Cmd with - (more map), = or + (bigger), 0 (reset) */
	if ((mod & (KMOD_CTRL | KMOD_GUI)) && (k == SDLK_MINUS ||
	    k == SDLK_KP_MINUS || k == SDLK_EQUALS || k == SDLK_PLUS ||
	    k == SDLK_KP_PLUS || k == SDLK_0 || k == SDLK_KP_0)) {
		gx_zoom(k == SDLK_MINUS || k == SDLK_KP_MINUS ? -1 :
		    k == SDLK_0 || k == SDLK_KP_0 ? 0 : 1);
		eat_text = 1;	/* in case the system types the key too */
		return 0;
	}
	if (k == SDLK_F1) {
		push('?');
		return 1;
	}
	d = keypad_dir(k);
	if (d) {
		if (cx == CX_PAGE && (d == 8 || d == 2 || d == 4 || d == 6)) {
			find_choices();
			if (nch) {
				choice_step(d == 2 || d == 6 ? 1 : -1);
				return 0;
			}
		}
		if (cx == CX_CMD) {
			if (d == 5)
				push(rogue_like_commands ? '.' : '5');
			else if (mod & KMOD_SHIFT)
				push_run(d);
			else if (mod & KMOD_CTRL)
				push_tunnel(d);
			else
				push_move(d);
			return 1;
		}
		if (cx == CX_DIR || cx == CX_MORE) {
			if (cx == CX_DIR && d != 5)
				push('0' + d);
			else if (cx == CX_MORE)
				push(' ');
			return 1;
		}
		if (cx != CX_TEXT && (k >= SDLK_KP_1 && k <= SDLK_KP_9)) {
			last_kp = 0;	/* let the digit through as text */
			return 0;
		}
		return 0;
	}
	switch (k) {
	case SDLK_RETURN: case SDLK_KP_ENTER:
		find_choices();
		if ((cx == CX_PAGE || cx == CX_OTHER) && kb_choice >= 0 &&
		    kb_choice < nch) {
			push(ch[kb_choice].letter);
			kb_choice = -1;
		} else
			push('\r');
		return 1;
	case SDLK_ESCAPE:	push(ESC); kb_choice = -1; return 1;
	case SDLK_BACKSPACE:	push(CTRL('H')); return 1;
	case SDLK_DELETE:	push(DELETE); return 1;
	case SDLK_TAB:		return 0;
	}
	if ((mod & KMOD_CTRL) && k >= SDLK_a && k <= SDLK_z) {
		push((k - SDLK_a + 1));
		return 1;
	}
	return 0;
}

static int text(const char *t)
{
	int n = 0;

	if (eat_text) {
		eat_text = 0;
		if (strchr("-=+0", t[0]) && !t[1])
			return 0;
	}

	if (last_kp && isdigit((unsigned char)t[0]) && !t[1]) {
		last_kp = 0;
		return 0;
	}
	for (; *t; t++)
		if ((unsigned char)*t >= 32 && (unsigned char)*t < 127) {
			push((unsigned char)*t);
			n++;
		}
	if (n)
		kb_choice = -1;
	return n;
}

/* a mouse click; returns 1 if it gave the game a key */
static int click(SDL_MouseButtonEvent *e)
{
	int cx = context(), n, i, y, x, r;
	const struct button *b;

	mouse_x = e->x; mouse_y = e->y;
	info[0] = 0;
	if (pm.on) {
		i = pm_item(e->x, e->y);
		pm.on = 0;
		if (i < 0 || e->button != SDL_BUTTON_LEFT)
			return 0;
		if (pm.keys[i][0] == 0 || pm.keys[i][0] == 2) {	/* walk */
			travel_start(pm_target_y, pm_target_x);
			tr_nopick = pm.keys[i][0] == 2;
			travel_next();
		} else
			pushs(pm.keys[i]);
		return 1;
	}
	b = buttons(cx, &n);
	if ((i = button_at(e->x, e->y, n)) >= 0) {
		if (e->button == SDL_BUTTON_LEFT && b[i].orig[0] == 1) {
			rest_menu(2 + (i % BTN_PER_ROW) * BTN_W,
			    BTN_Y + (i / BTN_PER_ROW) * (BTN_H + 2));
			return 0;
		}
		if (e->button == SDL_BUTTON_LEFT) {
			pushs(rogue_like_commands ? b[i].rogue : b[i].orig);
			return 1;
		}
		return 0;
	}
	if (e->button == SDL_BUTTON_RIGHT && cx != CX_CMD && cx != CX_TEXT) {
		push(cx == CX_MORE ? ' ' : ESC);	/* right-click backs out */
		return 1;
	}
	if (cx == CX_MORE && e->y >= GX_MSG_Y - 20 && e->y < GX_C900_H) {
		push(' ');
		return 1;
	}
	if (cx == CX_PAGE && e->button == SDL_BUTTON_LEFT &&
	    (r = lvmap_click(e->x, e->y)) != 0)
		return r > 0;
	if (cx == CX_PAGE || cx == CX_OTHER) {
		r = choice_at(e->x, e->y);
		if (r >= 0) {
			push(ch[r].letter);
			kb_choice = -1;
			return 1;
		}
		find_choices();
		if (cx == CX_PAGE && nch == 0 && e->button == SDL_BUTTON_LEFT &&
		    e->y < GX_C900_H) {
			push(' ');	/* "press any key" pages */
			return 1;
		}
		return 0;
	}
	if (!on_map(e->x, e->y, &y, &x))
		return 0;
	if (cx == CX_DIR) {
		i = dir_of(y - char_row, x - char_col);
		if (i) {
			push('0' + i);
			return 1;
		}
		return 0;
	}
	if (cx != CX_CMD)
		return 0;
	if (e->button == SDL_BUTTON_RIGHT) {
		pm_open(e->x, e->y, y, x);
		return 0;
	}
	if (e->button == SDL_BUTTON_LEFT) {
		map_click(y, x);
		return kq_head != kq_tail;
	}
	return 0;
}

static int n_click;

/* while a batch of waiting events is handled, draw once at the end, not
 * after each one: the HD look takes a while to draw, and the mouse sends
 * dozens of movements a second */
static int batching;

static void present(void)
{
	if (!batching)
		gx_present();
}

/* the mouse wheel: up shows older messages under the message line,
 * down comes back; 0 (a key or click) returns to the newest */
static void scroll_messages(int dy)
{
	int b = dy ? io_msg_back + dy : 0;

	if (b < 0)
		b = 0;
	if (b > IO_MSG_BACK_MAX)
		b = IO_MSG_BACK_MAX;
	if (b == io_msg_back)
		return;
	io_msg_back = b;
	io_repaint();
	present();
}

/* handle one event; returns 1 if the player gave the game input */
static int event(SDL_Event *e)
{
	switch (e->type) {
	case SDL_QUIT:
		quitting = 1;
		return 1;
	case SDL_KEYDOWN:
		scroll_messages(0);
		if (tr_on)
			travel_stop(NULL);
		return key(&e->key);
	case SDL_TEXTINPUT:
		return text(e->text.text);
	case SDL_MOUSEMOTION:
		mouse_x = e->motion.x; mouse_y = e->motion.y;
		if (pm.on)
			pm.hot = pm_item(mouse_x, mouse_y);
		if (info[0] && !tr_on)
			info[0] = 0;
		present();
		return 0;
	case SDL_MOUSEWHEEL:
		if (e->wheel.y != 0)	/* not sideways or tiny trackpad moves */
			scroll_messages(e->wheel.y);
		return 0;
	case SDL_MOUSEBUTTONDOWN:
		scroll_messages(0);
		if (tr_on) {
			travel_stop(NULL);
			if (context() != CX_CMD)
				return 1;
		}
		n_click = click(&e->button);
		present();
		return n_click;
	case SDL_WINDOWEVENT:
		/* now, not at the end of the batch: a new size lays the map
		 * out again before any click after it is placed on it */
		gx_present();
		return 0;
	}
	return 0;
}


/* ---------------------------------------------------------------- */
/* scripted input, for automated tests                               */
/*
 * With MACMORIA_SCRIPT=file the window takes its input from the file,
 * one command per line, fed through the same event handling as a real
 * keyboard and mouse:
 *   keys TEXT     raw keys for the game (\r \e \\ escapes)
 *   key NAME [shift|ctrl]   an SDL key, e.g. "key Up shift"
 *   click X Y [right]       a mouse click at canvas pixel X, Y
 *   move X Y      the mouse moves to X, Y
 *   shot FILE     save the canvas as a PGM picture
 *   clickobj down|up|store|self|item [right]   click the nearest such
 *                 thing (item: one lying on the floor) on the map view
 *                 or, when it is shown, on the M map; stairs and shop
 *                 doors right next to the player are skipped, since a
 *                 click steps onto those without a walk
 *   resize W H    the window changes size (the map view follows it)
 *   wheel N       the mouse wheel turns N notches (up is positive)
 *   menu N        click line N (from 0) of the open pop-up menu
 * At the end of the file the window "closes", which saves the game.
 */
static FILE *script;
static char *p_s;
static int script_tried;

static int scripted(void)
{
	char *p;

	if (!script_tried) {
		script_tried = 1;
		if ((p = getenv("MACMORIA_SCRIPT")) != NULL)
			script = fopen(p, "r");
	}
	return script != NULL;
}

static void script_step(void)
{
	char line[512], a[256], b[64], c[64];
	SDL_Event e;
	int n;
	long at = ftell(script);

	if (fgets(line, sizeof line, script) == NULL) {
		quitting = 1;
		return;
	}
	line[strcspn(line, "\r\n")] = 0;
	memset(&e, 0, sizeof e);
	a[0] = b[0] = c[0] = 0;
	if (!strncmp(line, "keys ", 5)) {
		for (p_s = line + 5; *p_s; p_s++) {
			if (*p_s == '\\' && p_s[1]) {
				p_s++;
				push(*p_s == 'r' ? '\r' : *p_s == 'e' ? ESC :
				    *p_s == 'n' ? '\n' : *p_s);
			} else
				push((unsigned char)*p_s);
		}
		return;
	}
	n = sscanf(line, "%255s %63s %63s", a, b, c);
	if (n >= 2 && (!strcmp(a, "clickrel") || !strcmp(a, "clickobj")) &&
	    context() == CX_MORE) {
		/* a monster in the town did something: let the game get
		 * back to its prompt, then click */
		push(' ');
		fseek(script, at, SEEK_SET);
		return;
	}
	if (n >= 2 && !strcmp(a, "key")) {
		e.type = SDL_KEYDOWN;
		e.key.keysym.sym = SDL_GetKeyFromName(b);
		if (!strcmp(c, "shift")) e.key.keysym.mod = KMOD_LSHIFT;
		if (!strcmp(c, "ctrl")) e.key.keysym.mod = KMOD_LCTRL;
		event(&e);
	} else if (n >= 3 && (!strcmp(a, "click") || !strcmp(a, "move"))) {
		mouse_x = atoi(b); mouse_y = atoi(c);
		e.type = SDL_MOUSEMOTION;
		e.motion.x = mouse_x; e.motion.y = mouse_y;
		event(&e);
		if (!strcmp(a, "click")) {
			memset(&e, 0, sizeof e);
			e.type = SDL_MOUSEBUTTONDOWN;
			e.button.x = mouse_x; e.button.y = mouse_y;
			e.button.button = strstr(line, "right") ?
			    SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
			event(&e);
		}
	} else if (n >= 3 && !strcmp(a, "clickrel")) {
		/* test helper: click DX, DY squares from the player. The
		 * player can start anywhere in the town, so if that square
		 * is off the level or the screen, can't be walked to, or is
		 * a shop door or stairs, click the nearest square that is
		 * fine, preferring the mirror image (-DX, -DY) */
		int dx = atoi(b), dy = atoi(c), i, tx, ty, x, y, bd = 1 << 30;
		int wy = char_row + dy, wx = char_col + dx;
		find_reach();
		for (i = 0; i < 5; i++) {
			if (i == 4) {	/* none of the four: search */
				for (ty = 1; ty < cur_height - 1; ty++)
					for (tx = 1; tx < cur_width - 1; tx++) {
						int dd = (ty - wy) * (ty - wy) +
						    (tx - wx) * (tx - wx);
						if (dd < bd && (abs(ty - char_row) > 1 ||
						    abs(tx - char_col) > 1) &&
						    clickrel_ok(ty, tx)) {
							bd = dd;
							dy = ty - char_row;
							dx = tx - char_col;
						}
					}
				break;
			}
			ty = char_row + (i & 2 ? -dy : dy);
			tx = char_col + (i & 1 ? -dx : dx);
			if (clickrel_ok(ty, tx)) {
				dy = ty - char_row;
				dx = tx - char_col;
				break;
			}
		}
		if (getenv("MACMORIA_TRACE"))
			fprintf(stderr, "[clickrel] from %d,%d to %d,%d cx=%d\n",
			    char_row, char_col, char_row + dy, char_col + dx,
			    context());
		gx_cellpos(char_col + dx - panel_col_prt - io_map_ox,
		    char_row + dy - panel_row_prt - io_map_oy, &x, &y);
		mouse_x = x; mouse_y = y;
		e.type = SDL_MOUSEMOTION;
		e.motion.x = x; e.motion.y = y;
		event(&e);
		memset(&e, 0, sizeof e);
		e.type = SDL_MOUSEBUTTONDOWN;
		e.button.x = x; e.button.y = y;
		e.button.button = strstr(line, "right") ?
		    SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
		event(&e);
	} else if (n >= 2 && !strcmp(a, "clickobj")) {
		/* test helper: click the nearest down stair, up stair or
		 * store entrance, wherever it is on screen */
		int y, x, want, by = -1, bx = -1, bd = 1 << 30;
		want = !strcmp(b, "self") ? -1 : !strcmp(b, "down") ? TV_DOWN_STAIR :
		    !strcmp(b, "up") ? TV_UP_STAIR : !strcmp(b, "item") ? -2 :
		    TV_STORE_DOOR;
		for (y = 0; y < cur_height; y++)
			for (x = 0; x < cur_width; x++) {
				int dd = (y - char_row) * (y - char_row) +
				    (x - char_col) * (x - char_col);
				if (((want == -1 && dd == 0) || (want > 0 && dd > 2 &&
				    item_at(y, x) == want) || (want == -2 && dd > 0 &&
				    pickable(item_at(y, x)))) && dd < bd) {
					bd = dd; by = y; bx = x;
				}
			}
		if (by >= 0 && io_mapmode) {	/* its place on the M map */
			int sq = gx_lm_rect(by, bx, &x, &y);
			x += sq / 2;
			y += sq / 2;
			snprintf(line, sizeof line, "click %d %d", x, y);
			fprintf(stderr, "clickobj %s on the map -> %s\n", b, line);
			mouse_x = x; mouse_y = y;
			e.type = SDL_MOUSEBUTTONDOWN;
			e.button.x = x; e.button.y = y;
			e.button.button = SDL_BUTTON_LEFT;
			event(&e);
		} else if (by >= 0) {
			x = bx - panel_col_prt - io_map_ox;
			y = by - panel_row_prt - io_map_oy;
			/* off screen: head for the edge of the view that way */
			if (x < 0) x = 0;
			if (y < 0) y = 0;
			if (x > GX_MAPW - 1) x = GX_MAPW - 1;
			if (y > GX_MAPH - 1) y = GX_MAPH - 1;
			gx_cellpos(x, y, &x, &y);
			if (x < 1) x = 1;
			if (x > GX_MAP_PX_W - 2) x = GX_MAP_PX_W - 2;
			if (y > GX_MAP_PX_H - 2) y = GX_MAP_PX_H - 2;
			{
				snprintf(line, sizeof line, "click %d %d", x, y);
				fprintf(stderr, "clickobj %s -> %s cx=%d\n", b, line, context());
				mouse_x = x; mouse_y = y;
				e.type = SDL_MOUSEBUTTONDOWN;
				e.button.x = x; e.button.y = y;
				e.button.button = !strcmp(c, "right") ?
				    SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
				event(&e);
			}
		} else
			fprintf(stderr, "clickobj %s: none known\n", b);
	} else if (n >= 2 && !strcmp(a, "menu")) {
		if (!pm.on || atoi(b) >= pm.n) {
			fprintf(stderr, "menu %s: no such line\n", b);
			return;
		}
		e.type = SDL_MOUSEBUTTONDOWN;
		e.button.x = mouse_x = pm.x + 8;
		e.button.y = mouse_y = pm.y + 4 + 20 * atoi(b) + 8;
		e.button.button = SDL_BUTTON_LEFT;
		fprintf(stderr, "menu %s: %s\n", b, pm.label[atoi(b)]);
		event(&e);
	} else if (n >= 2 && !strcmp(a, "wheel")) {
		e.type = SDL_MOUSEWHEEL;
		e.wheel.y = atoi(b);
		event(&e);
	} else if (n >= 3 && !strcmp(a, "resize")) {
		gx_resize_window(atoi(b), atoi(c));
		gx_present();
	} else if (n >= 2 && !strcmp(a, "shot"))
		gx_save(b);
}

/* MACMORIA_TRACE=1: log what the game shows each time it asks for a
 * key, to stderr (for following a scripted test in CI logs) */
static void trace(void)
{
	static int on = -1;
	char m[SCOLS + 1], b[SCOLS + 1];
	int n;

	if (on < 0)
		on = getenv("MACMORIA_TRACE") != NULL;
	if (!on)
		return;
	snprintf(m, sizeof m, "%s", io_row(0));
	snprintf(b, sizeof b, "%s", io_row(SROWS - 1));
	for (n = (int)strlen(m); n > 0 && m[n - 1] == ' '; n--) m[n - 1] = 0;
	for (n = (int)strlen(b); n > 0 && b[n - 1] == ' '; n--) b[n - 1] = 0;
	fprintf(stderr, "[key? cx=%d page=%d] %s | %s\n", context(),
	    io_pagemode, m, b);
	fflush(stderr);
}

int gui_getkey(void)
{
	SDL_Event e;
	int c;

	trace();
	for (;;) {
		if (quitting)
			return -1;
		if ((c = pop()) >= 0)
			return c;
		if (pend_on && context() == CX_CMD) {	/* from the M map */
			pend_on = 0;
			travel_start(pend_y, pend_x);
		}
		c = context();
		if (pend_on && !io_mapmode && (c == CX_YN || c == CX_DIR ||
		    c == CX_TEXT || c == CX_PAGE))
			pend_on = 0;	/* the game is asking something else */
		if (tr_on && context() == CX_CMD) {
			batching = 1;	/* the step drawn by the game */
			while (SDL_PollEvent(&e))
				event(&e);
			batching = 0;
			if (tr_on && !quitting && kq_head == kq_tail)
				travel_next();
			continue;
		}
		if (tr_on && context() != CX_CMD)
			travel_stop(NULL);
		gx_present();
		if (scripted())
			script_step();
		/* the torch flickers and the dust drifts: draw again about
		 * 30 times a second while waiting */
		else if (gx_animating() ? SDL_WaitEventTimeout(&e, 33) :
		    SDL_WaitEvent(&e)) {
			/* this event and any others waiting, then draw once
			 * (above); stop at a key, so the game sees it first */
			batching = 1;
			event(&e);
			while (!quitting && kq_head == kq_tail && SDL_PollEvent(&e))
				event(&e);
			batching = 0;
		}
	}
}

/* while resting, running or repeating: did the player do anything? */
int gui_poll(void)
{
	SDL_Event e;
	int got = 0;
	static Uint32 last;

	if (scripted())
		return 0;
	batching = 1;		/* drawn below, at most every 50 ms */
	while (SDL_PollEvent(&e)) {
		if (e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONDOWN ||
		    e.type == SDL_QUIT) {
			if (e.type == SDL_QUIT)
				quitting = 1;
			got = 1;
		} else
			event(&e);
	}
	batching = 0;
	if (got)
		clear_queue();
	/* keep the window live during long rests */
	if (SDL_GetTicks() - last > 50) {
		gx_present();
		last = SDL_GetTicks();
	}
	return got;
}
