/*
 * gui.h - desktop input and interface for the C900 tile front end.
 * Copyright (C) 2026 Andrew Christison; GPL-3.0-or-later, like the Umoria sources.
 */
#ifndef GUI_H
#define GUI_H

int gui_getkey(void);		/* next Umoria key; -1 if the window closed */
int gui_poll(void);		/* 1 if the player pressed a key or clicked */
void gui_delay(int ms);
const char *gui_error(void);

/* from io_desk.c */
extern int io_map_ox, io_map_oy, io_pagemode, io_at_cmd, io_text_entry;
extern int io_mapmode;		/* the M map of the level is shown */
extern int io_msg_back;		/* message rows scrolled back (mouse wheel) */
#define IO_MSG_BACK_MAX	(MAX_SAVE_MSG - GX_MROWS)
const char *io_row(int r);

#endif
