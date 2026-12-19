/*
 * io_desk.c - Umoria's screen and keyboard layer for the desktop build,
 * in place of the curses io.c. It is the C900 port's io900.c with the
 * Coherent terminal replaced by SDL2 input (gui.c); the screen logic is
 * unchanged. GPL-3.0-or-later, like Umoria.
 *
 * The game still draws an 80 x 24 text screen; we keep it in scr[][]
 * and remember, for each cell the game drew through print() (the map),
 * which tile it shows. put_qio() then paints the hi-res display with
 * c9gfx:
 *   - the map as 24 x 19 tiles around the player, when the map area
 *     holds only map cells, or else the whole text screen as a page
 *     (inventory, stores, the character sheet);
 *   - the stat block and status line in the side panel;
 *   - the message line and the last eight messages underneath.
 * Keyboard and mouse: gui.c, which turns them into Umoria keys.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <ctype.h>

#include "config.h"
#include "constant.h"
#include "types.h"
#include "externs.h"
#include "c9gfx.h"
#include "tiles.h"
#include "gui.h"
#include "hd2d.h"


#define SROWS	24
#define SCOLS	80
#define MAPCOL	13		/* first screen column of the map */
#define MAPROW	1
#define MAPROWS	SCREEN_HEIGHT
#define MAPCOLS	SCREEN_WIDTH

static char scr[SROWS][SCOLS], savscr[SROWS][SCOLS];
static char tl[SROWS][SCOLS], savtl[SROWS][SCOLS];	/* tile or -1 */
static int cury, curx;
static int term_on;

/* what gui.c needs to know about the screen */
int io_map_ox, io_map_oy;	/* screen cell at the map's top left */
int io_pagemode;		/* a text page is shown instead of the map */
int io_at_cmd;			/* the game is waiting for a command */
int io_text_entry;		/* get_string() is reading a line */
int io_mapmode;			/* screen_map() is showing the level */
int io_msg_back;		/* the message rows scrolled back this far */

const char *io_row(int r)
{
	static char b[SCOLS + 1];

	if (r < 0 || r >= SROWS)
		return "";
	memcpy(b, scr[r], SCOLS);
	b[SCOLS] = 0;
	return b;
}
static char montab[128] = T_MONTAB;

static void vput(row, col, ch, t)
int row, col, ch, t;
{
	if (row < 0 || row >= SROWS || col < 0 || col >= SCOLS)
		return;
	scr[row][col] = ch;
	tl[row][col] = t;
}

static void vstr(row, col, s)
int row, col;
char *s;
{
	io_at_cmd = 0;
	while (*s && col < SCOLS)
		vput(row, col++, *s++, -1);
	cury = row;
	curx = col;
}

static void vclear(row, col)	/* to the end of the line */
int row, col;
{
	for (; col < SCOLS; col++)
		vput(row, col, ' ', -1);
}

static int itemtile(t, ch)
inven_type *t;
int ch;
{
	switch (t->tval) {
	case TV_MISC:		return (T_MISC);
	case TV_CHEST:		return (T_CHEST);
	case TV_SLING_AMMO:
	case TV_BOLT:
	case TV_ARROW:		return (T_AMMO);
	case TV_SPIKE:		return (T_SPIKE);
	case TV_LIGHT:		return (T_LIGHT);
	case TV_BOW:		return (T_BOW);
	case TV_HAFTED:		return (T_HAFTED);
	case TV_POLEARM:	return (T_POLEARM);
	case TV_SWORD:		return (T_SWORD);
	case TV_DIGGING:	return (T_DIGGER);
	case TV_BOOTS:		return (T_BOOTS);
	case TV_GLOVES:		return (T_GLOVES);
	case TV_CLOAK:		return (T_CLOAK);
	case TV_HELM:		return (T_HELM);
	case TV_SHIELD:		return (T_SHIELD);
	case TV_HARD_ARMOR:	return (T_HARD_ARMOR);
	case TV_SOFT_ARMOR:	return (T_SOFT_ARMOR);
	case TV_AMULET:		return (T_AMULET);
	case TV_RING:		return (T_RING);
	case TV_STAFF:		return (T_STAFF);
	case TV_WAND:		return (T_WAND);
	case TV_SCROLL1:
	case TV_SCROLL2:	return (T_SCROLL);
	case TV_POTION1:
	case TV_POTION2:	return (T_POTION);
	case TV_FLASK:		return (T_FLASK);
	case TV_FOOD:		return (T_FOOD);
	case TV_MAGIC_BOOK:	return (T_MAGIC_BOOK);
	case TV_PRAYER_BOOK:	return (T_PRAYER_BOOK);
	case TV_GOLD:		return (ch == '*' ? T_VEIN_TREASURE : T_GOLD);
	case TV_INVIS_TRAP:	return (T_TRAP);
	case TV_VIS_TRAP:	return (ch == ';' ? T_RUNE : T_TRAP);
	case TV_RUBBLE:		return (T_RUBBLE);
	case TV_OPEN_DOOR:	return (t->p1 ? T_DOOR_BROKEN : T_DOOR_OPEN);
	case TV_CLOSED_DOOR:	return (T_DOOR_CLOSED);
	case TV_UP_STAIR:	return (T_STAIRS_UP);
	case TV_DOWN_STAIR:	return (T_STAIRS_DOWN);
	case TV_SECRET_DOOR:	return (T_GRANITE);
	case TV_STORE_DOOR:
		if (ch >= '1' && ch <= '8')
			return (T_STORE_GENERAL + ch - '1');
		return (T_STORE_GENERAL);
	}
	return (T_MISC);
}

/* the tile for symbol ch drawn at dungeon position y, x */
static int tilefor(ch, y, x)
int ch, y, x;
{
	register cave_type *c;

	ch &= 0x7F;
	if (ch == ' ')
		return (T_UNKNOWN);
	if (y < 0 || y >= cur_height || x < 0 || x >= cur_width)
		return (montab[ch]);
	c = &cave[y][x];
	if (ch == '@' && c->cptr == 1)
		return (T_PLAYER);
	if (c->cptr > 1 && m_list[c->cptr].ml &&
	    c_list[m_list[c->cptr].mptr].cchar == ch)
		return (montab[ch]);
	if (c->tptr != 0 && t_list[c->tptr].tchar == ch)
		return (itemtile(&t_list[c->tptr], ch));
	if (ch == '.')
		return ((c->pl || c->tl) ? T_FLOOR : T_FLOOR_DARK);
	if (ch == '#' || ch == '%')
		switch (c->fval) {
		case MAGMA_WALL:	return (T_MAGMA);
		case QUARTZ_WALL:	return (T_QUARTZ);
		case BOUNDARY_WALL:	return (T_PERMANENT);
		default:		return (T_GRANITE);
		}
	return (montab[ch]);	/* hallucination and the like */
}

/* ---------------------------------------------------------------- */
/* painting                                                          */

static int overlay()
{
	register int r, c;

	for (r = MAPROW; r < MAPROW + MAPROWS; r++)
		for (c = MAPCOL; c < SCOLS; c++)
			if (tl[r][c] < 0 && scr[r][c] != ' ')
				return (1);
	return (0);
}

static void line(dst, src, n, w)	/* n chars of src, padded to w */
char *dst, *src;
int n, w;
{
	int i;

	for (i = 0; i < n && i < w; i++)
		dst[i] = src[i] ? src[i] : ' ';
	for (; i < w; i++)
		dst[i] = ' ';
	dst[w] = 0;
}

/* the town's roads, for the HD-2D look: a road between the two rows
 * of shops, and a path from each shop's door to it */
static unsigned char road[MAX_HEIGHT][MAX_WIDTH];
static int road_w, road_h;
static long road_turn = -1;

static int open_sq(y, x)
int y, x;
{
	return (y > 0 && x > 0 && y < cur_height - 1 && x < cur_width - 1 &&
	    cave[y][x].fval < MIN_CLOSED_SPACE);
}

static void make_roads()
{
	static short qy[MAX_HEIGHT * MAX_WIDTH], qx[MAX_HEIGHT * MAX_WIDTH];
	static short from[MAX_HEIGHT][MAX_WIDTH];
	int y, x, r0, h, t, d, k;
	static int dy[4] = { 1, -1, 0, 0 }, dx[4] = { 0, 0, 1, -1 };

	if (road_turn == turn && road_w == cur_width && road_h == cur_height)
		return;
	road_turn = turn;
	road_w = cur_width;
	road_h = cur_height;
	memset(road, 0, sizeof road);
	if (dun_level != 0)
		return;
	r0 = cur_height / 2 - 1;
	for (y = r0; y <= r0 + 1; y++)
		for (x = 1; x < cur_width - 1; x++)
			if (open_sq(y, x))
				road[y][x] = 1;
	for (y = 1; y < cur_height - 1; y++)
		for (x = 1; x < cur_width - 1; x++) {
			register cave_type *c = &cave[y][x];
			int sy = -1, sx = -1;
			if (c->tptr == 0 || t_list[c->tptr].tval != TV_STORE_DOOR)
				continue;
			road[y][x] = 2;
			/* the open square outside the door */
			for (d = 0; d < 4; d++)
				if (open_sq(y + dy[d], x + dx[d]) &&
				    cave[y + dy[d]][x + dx[d]].tptr == 0) {
					sy = y + dy[d]; sx = x + dx[d];
					break;
				}
			if (sy < 0)
				continue;
			/* the shortest way from there to the road */
			memset(from, -1, sizeof from);
			h = t = 0;
			qy[t] = sy; qx[t++] = sx;
			from[sy][sx] = 4;
			while (h < t) {
				int cy = qy[h], cx = qx[h++];
				if (road[cy][cx] == 1) {
					while (from[cy][cx] != 4) {
						k = from[cy][cx];
						road[cy][cx] = 1;
						cy -= dy[k]; cx -= dx[k];
					}
					road[cy][cx] = 1;
					break;
				}
				/* straight on first, so paths run in lines */
				for (k = 0; k < 4; k++) {
					int ny = cy + dy[k], nx = cx + dx[k];
					if (!open_sq(ny, nx) || from[ny][nx] >= 0)
						continue;
					from[ny][nx] = k;
					qy[t] = ny; qx[t++] = nx;
				}
			}
		}
}

/* what is known about the dungeon square at screen row r, column c,
 * for the HD-2D look */
static int cellflags(r, c)
int r, c;
{
	int y = r + panel_row_prt, x = c + panel_col_prt, f;
	register cave_type *p;

	if (y < 0 || x < 0 || y >= cur_height || x >= cur_width)
		return (0);
	p = &cave[y][x];
	f = HD_IN;
	if (p->pl) f |= HD_PL;
	if (p->tl) f |= HD_TL;
	if (p->fm) f |= HD_FM;
	if (p->lr) f |= HD_ROOM;
	if (dun_level == 0 && road[y][x])
		f |= HD_ROAD;
	return (f);
}

/* paint the game screen into c9gfx; gx_flush() then shows it. Also
 * called by gfx_sdl.c when the window's size changes the map view. */
void io_repaint(void)
{
	char buf[GX_MCOLS + 1];
	int r, c, k, x, y, ox, oy, pr, pc, n, page;
	char *s;

	/* messages: the message line, then the ones before it */
	/* (the M map's top border is on row 0: not a message) */
	line(buf, io_mapmode ? "" : scr[0], io_mapmode ? 0 : SCOLS, GX_MCOLS);
	gx_msg(0, 0, buf);
	k = 1;
	for (r = 0; r < SCOLS; r++)
		if (scr[0][r] != ' ')
			break;
	if (r == SCOLS)
		k = 0;
	for (r = 1; r < GX_MROWS; r++, k++) {
		n = last_msg - k - io_msg_back;
		while (n < 0)
			n += MAX_SAVE_MSG;
		line(buf, old_msg[n], (int)strlen(old_msg[n]), GX_MCOLS);
		gx_msg(r, 0, buf);
	}

	page = overlay() || io_mapmode;	/* the M map is a page too */
	io_pagemode = page;
	gx_page(page);
	if (page) {
		for (r = 0; r < SROWS; r++) {
			char row[SCOLS];

			/* the map's ASCII cells under a menu are noise: blank them */
			for (c = 0; c < SCOLS; c++)
				row[c] = tl[r][c] >= 0 ? ' ' : scr[r][c];
			line(buf, row, SCOLS, SCOLS);
			gx_ptext(r, 0, buf);
		}
		gx_clrpanel();
		return;
	}

	/* the side panel: the stat block, then the status line's fields */
	for (r = MAPROW; r < MAPROW + MAPROWS; r++) {
		line(buf, scr[r], MAPCOL, GX_PCOLS);
		gx_panel(r - MAPROW, 0, buf);
	}
	for (r = MAPROWS; r < GX_PROWS; r++) {
		line(buf, "", 0, GX_PCOLS);
		gx_panel(r, 0, buf);
	}
	s = scr[SROWS - 1];
	r = MAPROWS + 1;
	for (c = 0; c < SCOLS && r < GX_PROWS; ) {
		while (c < SCOLS && s[c] == ' ')
			c++;
		if (c >= SCOLS)
			break;
		for (k = c; k < SCOLS; k++)
			if (s[k] == ' ' && (k + 1 >= SCOLS || s[k + 1] == ' '))
				break;
		line(buf, s + c, k - c, GX_PCOLS);
		gx_panel(r++, 0, buf);
		c = k;
	}

	/* the map: GX_MAPW x GX_MAPH tiles (24 x 19 on the C900) around
	 * the player, inside the panel of the dungeon Umoria has drawn */
	pr = char_row - panel_row_prt;
	pc = char_col - panel_col_prt;
	ox = pc - GX_MAPW / 2;
	if (ox > MAPCOL + MAPCOLS - GX_MAPW)
		ox = MAPCOL + MAPCOLS - GX_MAPW;
	if (ox < MAPCOL)
		ox = MAPCOL;
	oy = pr - GX_MAPH / 2;
	if (oy > MAPROW + MAPROWS - GX_MAPH)
		oy = MAPROW + MAPROWS - GX_MAPH;
	if (oy < MAPROW)
		oy = MAPROW;
	io_map_ox = ox;
	io_map_oy = oy;
	for (y = 0; y < GX_MAPH; y++)
		for (x = 0; x < GX_MAPW; x++) {
			k = tl[oy + y][ox + x];
			gx_tile(x, y, k < 0 ? T_UNKNOWN : k);
		}
	/* the HD look sees a little round the map: what Umoria shows there */
	make_roads();
	{
		int ml, mt, mr, mb, r, c, wy, wx;

		gx_hdmargins(&ml, &mt, &mr, &mb);
		for (y = -mt; y < GX_MAPH + mb; y++)
			for (x = -ml; x < GX_MAPW + mr; x++) {
				r = oy + y;
				c = ox + x;
				wy = r + panel_row_prt;
				wx = c + panel_col_prt;
				if (r >= MAPROW && r < MAPROW + MAPROWS &&
				    c >= MAPCOL && c < SCOLS)
					k = tl[r][c] < 0 ? T_UNKNOWN : tl[r][c];
				else if (wy >= 0 && wy < cur_height && wx >= 0 &&
				    wx < cur_width)
					k = tilefor(loc_symbol(wy, wx), wy, wx);
				else
					k = T_UNKNOWN;
				gx_hdcell(x, y, k, cellflags(r, c));
			}
	}
	{
		struct hd_view v;

		v.town = dun_level == 0;
		v.depth = dun_level;
		/* the town is lit by day; at night only the shops are */
		v.night = v.town && char_row >= 0 && char_row < cur_height &&
		    !cave[char_row][char_col].pl;
		v.wx0 = ox + panel_col_prt;
		v.wy0 = oy + panel_row_prt;
		v.ww = cur_width;
		v.wh = cur_height;
		v.light = player_light ? 2 : 0;
		gx_view(&v);
		gx_stats(py.misc.chp, py.misc.mhp, py.misc.cmana, py.misc.mana);
	}
}

static void paint()
{
	io_repaint();
	gx_flush();
}

/* ---------------------------------------------------------------- */
/* terminal                                                          */

void init_curses()
{
	int r, c;

	for (r = 0; r < SROWS; r++)
		for (c = 0; c < SCOLS; c++) {
			scr[r][c] = savscr[r][c] = ' ';
			tl[r][c] = savtl[r][c] = -1;
		}
	if (gx_open() < 0) {
		printf("moria: cannot open a window: %s\n", gui_error());
		exit(1);
	}
	moriaterm();
}

void moriaterm()
{
	term_on = 1;
	gx_redraw();
}

void restore_term()
{
	if (!term_on)
		return;
	gx_close();
	term_on = 0;
}

void shell_out()
{
	msg_print("There is no shell escape in this version.");
}

int suspend()
{
	return (0);
}

/* has the player pressed a key or clicked? (the key is used up, as
 * Umoria expects: it only interrupts resting, running and repeats) */
int check_input(int microsec)
{
	(void)microsec;
	return gui_poll();
}

void put_buffer(out_str, row, col)
char *out_str;
int row, col;
{
	vstr(row, col, out_str);
}

void put_qio()
{
	screen_change = TRUE;
	paint();
}

char inkey()
{
	int c, cmd;

	cmd = io_at_cmd;
	put_qio();
	io_at_cmd = cmd;
	command_count = 0;
	for (;;) {
		c = gui_getkey();
		if (c < 0) {	/* the window was closed */
			static int closing;

			io_at_cmd = 0;
			if (closing)	/* saving and leaving: answer the rest */
				return (ESCAPE);
			closing = 1;
			msg_flag = FALSE;
			if (!character_generated || character_saved || death)
				exit_game();
			disturb(1, 0);
			(void) strcpy(died_from, "(saved)");
			if (save_char())
				exit_game();
			(void) strcpy(died_from, "a slightly-too-early exit");
			exit_game();
		}
		c &= 0x7F;
		if (c == CTRL('R')) {
			gx_redraw();
			paint();
			continue;
		}
		if (c == '\r')
			c = '\n';
		io_at_cmd = 0;
		return (c);
	}
}

void flush()
{
	if (!eof_flag)
		while (check_input(0))
			;
}

void erase_line(row, col)
int row, col;
{
	if (row == MSG_LINE && msg_flag)
		msg_print(CNIL);
	vclear(row, col);
	cury = row;
	curx = col;
}

void clear_screen()
{
	int r;

	if (msg_flag)
		msg_print(CNIL);
	for (r = 0; r < SROWS; r++)
		vclear(r, 0);
	cury = curx = 0;
}

void clear_from(row)
int row;
{
	for (; row < SROWS; row++)
		vclear(row, 0);
}

void print(ch, row, col)
char ch;
int row, col;
{
	int t;

	t = tilefor(ch & 0xFF, row, col);
	row -= panel_row_prt;
	col -= panel_col_prt;
	vput(row, col, ch & 0x7F, t);
}

void move_cursor_relative(row, col)
int row, col;
{
	cury = row - panel_row_prt;
	curx = col - panel_col_prt;
	/* dungeon() puts the cursor on the player just before it reads a
	 * command: that is how gui.c knows the game wants a command */
	io_at_cmd = (row == char_row && col == char_col);
}

void count_msg_print(p)
char *p;
{
	int i;

	i = command_count;
	msg_print(p);
	command_count = i;
}

void prt(str_buff, row, col)
char *str_buff;
int row, col;
{
	if (row == MSG_LINE && msg_flag)
		msg_print(CNIL);
	vclear(row, col);
	put_buffer(str_buff, row, col);
}

void move_cursor(row, col)
int row, col;
{
	cury = row;
	curx = col;
}

/* from Umoria's io.c */
void msg_print(str_buff)
char *str_buff;
{
	register int old_len, new_len;
	int combine_messages;
	char in_char;

	combine_messages = FALSE;
	old_len = 0;
	if (msg_flag) {
		old_len = strlen(old_msg[last_msg]) + 1;
		if (str_buff)
			new_len = strlen(str_buff);
		else
			new_len = 0;
		if (!str_buff || (new_len + old_len + 2 >= 73)) {
			if (old_len > 73)
				old_len = 73;
			put_buffer(" -more-", MSG_LINE, old_len);
			wait_for_more = 1;
			do {
				in_char = inkey();
			} while ((in_char != ' ') && (in_char != ESCAPE) &&
			    (in_char != '\n') && (in_char != '\r'));
			wait_for_more = 0;
		} else
			combine_messages = TRUE;
	}
	if (!combine_messages)
		vclear(MSG_LINE, 0);
	if (str_buff) {
		command_count = 0;
		msg_flag = TRUE;
		if (combine_messages) {
			put_buffer(str_buff, MSG_LINE, old_len + 2);
			strcat(old_msg[last_msg], "  ");
			strcat(old_msg[last_msg], str_buff);
		} else {
			put_buffer(str_buff, MSG_LINE, 0);
			last_msg++;
			if (last_msg >= MAX_SAVE_MSG)
				last_msg = 0;
			strncpy(old_msg[last_msg], str_buff, VTYPESIZ);
			old_msg[last_msg][VTYPESIZ - 1] = '\0';
		}
	} else
		msg_flag = FALSE;
}

int get_check(prompt)
char *prompt;
{
	int res;

	prt(prompt, 0, 0);
	if (curx > 73)
		curx = 73;
	put_buffer(" [y/n]", 0, curx);
	do {
		res = inkey();
	} while (res == ' ');
	erase_line(0, 0);
	return (res == 'Y' || res == 'y');
}

int get_com(prompt, command)
char *prompt;
char *command;
{
	int res;

	if (prompt)
		prt(prompt, 0, 0);
	*command = inkey();
	res = (*command != ESCAPE);
	erase_line(MSG_LINE, 0);
	return (res);
}

int get_string(in_str, row, column, slen)
char *in_str;
int row, column, slen;
{
	register int start_col, end_col, i;
	char *p;
	int flag, aborted;

	aborted = FALSE;
	flag = FALSE;
	for (i = 0; i < slen; i++)
		vput(row, column + i, ' ', -1);
	start_col = column;
	end_col = column + slen - 1;
	if (end_col > 79) {
		slen = 80 - column;
		end_col = 79;
	}
	p = in_str;
	io_text_entry = 1;
	do {
		vput(row, column, '_', -1);	/* a cursor */
		i = inkey();
		vput(row, column, ' ', -1);
		switch (i) {
		case ESCAPE:
			aborted = TRUE;
			break;
		case CTRL('J'):
		case CTRL('M'):
			flag = TRUE;
			break;
		case DELETE:
		case CTRL('H'):
			if (column > start_col) {
				column--;
				vput(row, column, ' ', -1);
				*--p = '\0';
			}
			break;
		default:
			if (!isprint(i) || column > end_col)
				bell();
			else {
				vput(row, column, i, -1);
				*p++ = i;
				column++;
			}
			break;
		}
	} while (!flag && !aborted);
	io_text_entry = 0;
	if (aborted)
		return (FALSE);
	while (p > in_str && p[-1] == ' ')
		p--;
	*p = '\0';
	return (TRUE);
}

void pause_line(prt_line)
int prt_line;
{
	prt("[Press any key to continue.]", prt_line, 23);
	inkey();
	erase_line(prt_line, 0);
}

void pause_exit(prt_line, delay)
int prt_line;
int delay;
{
	char dummy;

	prt("[Press any key to continue, or Q to exit.]", prt_line, 10);
	dummy = inkey();
	if (dummy == 'Q') {
		erase_line(prt_line, 0);
		if (delay > 0)
			gui_delay(1000 * delay);
		exit_game();
	}
	erase_line(prt_line, 0);
}

void save_screen()
{
	register int r, c;

	for (r = 0; r < SROWS; r++)
		for (c = 0; c < SCOLS; c++) {
			savscr[r][c] = scr[r][c];
			savtl[r][c] = tl[r][c];
		}
}

void restore_screen()
{
	register int r, c;

	for (r = 0; r < SROWS; r++)
		for (c = 0; c < SCOLS; c++) {
			scr[r][c] = savscr[r][c];
			tl[r][c] = savtl[r][c];
		}
}

void bell()
{
	put_qio();
}

/* the whole level, one picture per square (Umoria's io.c drew it as
 * text at one third scale). gfx_sdl.c draws it; gui.c walks to a
 * square that is clicked. */
void screen_map()
{
	register int i, j;
	char title[80];

	save_screen();
	clear_screen();
	if (dun_level == 0)
		strcpy(title, "Map of the town");
	else
		sprintf(title, "Map of the dungeon, %d feet down (level %d)",
		    dun_level * 50, dun_level);
	gx_levelmap(cur_width, cur_height, title);
	for (i = 0; i < cur_height; i++)
		for (j = 0; j < cur_width; j++)
			gx_lmcell(i, j, tilefor(loc_symbol(i, j), i, j));
	io_mapmode = 1;		/* gui.c: a click on the map walks there */
	inkey();
	io_mapmode = 0;
	gx_levelmap(0, 0, NULL);
	restore_screen();
}
