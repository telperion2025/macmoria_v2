/*
 * sys.c - what Umoria's unix.c provides, for Linux, macOS and Windows:
 * the player's name, ~ in file names, open() with flags, and where the
 * game's files live.
 *
 *   read-only data (help pages, news)  data/ beside the program, or in
 *                                      the macOS app's Resources
 *   save file and high scores          the user's application data
 *                                      folder (SDL_GetPrefPath)
 *
 * Copyright (C) 2026 Andrew Christison; GPL-3.0-or-later, like the Umoria sources.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <signal.h>
#include <SDL.h>

#include "config.h"
#include "constant.h"
#include "types.h"
#include "externs.h"

/* config.h sends fopen and open here; these are the real ones */
#undef fopen
#undef open

#ifdef _WIN32
#include <io.h>
#define SEP "\\"
#else
#include <unistd.h>
#define SEP "/"
#endif

static int exists(const char *p)
{
	FILE *f = fopen(p, "r");

	if (f)
		fclose(f);
	return f != NULL;
}

/* where the read-only data files are */
static const char *datadir(void)
{
	static char dir[1024];
	char *base, probe[1100];

	if (dir[0])
		return dir;
	base = SDL_GetBasePath();
	if (base) {
		snprintf(dir, sizeof dir, "%sdata" SEP, base);
		snprintf(probe, sizeof probe, "%snews", dir);
		if (!exists(probe))
			snprintf(dir, sizeof dir, "%s", base);	/* .app Resources */
		SDL_free(base);
		snprintf(probe, sizeof probe, "%snews", dir);
		if (exists(probe))
			return dir;
	}
#ifdef MACMORIA_DATADIR
	snprintf(dir, sizeof dir, "%s" SEP, MACMORIA_DATADIR);
#else
	snprintf(dir, sizeof dir, "data" SEP);
#endif
	return dir;
}

/* where the save file and scores go */
static const char *prefdir(void)
{
	static char dir[1024];
	char *p;

	if (dir[0])
		return dir;
	/* MACMORIA_HOME: keep the save and scores there instead (a portable
	 * copy on a USB stick, or the automated tests) */
	if ((p = getenv("MACMORIA_HOME")) != NULL && p[0]) {
		snprintf(dir, sizeof dir, "%s%s", p,
		    (p[strlen(p) - 1] == '/' || p[strlen(p) - 1] == '\\') ? "" : SEP);
		return dir;
	}
	p = SDL_GetPrefPath("MacMoria", "MacMoria");
	if (p) {
		snprintf(dir, sizeof dir, "%s", p);
		SDL_free(p);
	} else
		snprintf(dir, sizeof dir, "." SEP);
	return dir;
}

/* the full name of one of Umoria's files (see config.h) */
char *mm_file(const char *name)
{
	static char buf[8][1200];
	static int k;
	char *b = buf[k++ & 7];

	if (!strcmp(name, "scores") || !strcmp(name, "moria-save") ||
	    !strcmp(name, "settings")) {
		snprintf(b, 1200, "%s%s", prefdir(), name);
		if (!strcmp(name, "scores") && !exists(b)) {
			FILE *f = fopen(b, "wb");	/* a new, empty table */
			if (f)
				fclose(f);
		}
	}
	else
		snprintf(b, 1200, "%s%s", datadir(), name);
	return b;
}

void user_name(char *buf)
{
	char *p = getenv("USER");

	if (p == NULL || p[0] == 0)
		p = getenv("USERNAME");
	if (p == NULL || p[0] == 0)
		p = getenv("LOGNAME");
	if (p == NULL || p[0] == 0)
		p = "player";
	strncpy(buf, p, 30);
	buf[30] = 0;
}

/* ~/x becomes $HOME/x; ~user is not supported */
int tilde(char *file, char *exp)
{
	char *h;

	*exp = '\0';
	if (file == NULL)
		return 0;
	if (*file == '~') {
		file++;
		if (*file != '/' && *file != '\\' && *file != '\0')
			return 0;
		h = getenv("HOME");
		if (h == NULL)
			h = getenv("USERPROFILE");
		if (h == NULL)
			return 0;
		strcpy(exp, h);
	}
	strcat(exp, file);
	return 1;
}

FILE *tfopen(char *file, char *mode)
{
	char buf[1024];
#ifdef _WIN32
	char m[8];

	/* Umoria's files are binary: no CR/LF translation */
	snprintf(m, sizeof m, "%s%s", mode, strchr(mode, 'b') ? "" : "b");
	mode = m;
#endif
	if (tilde(file, buf))
		return fopen(buf, mode);
	return NULL;
}

int topen(char *file, int flags, int mode)
{
	char buf[1024];

	if (!tilde(file, buf))
		return -1;
#ifdef _WIN32
	flags |= O_BINARY;
#endif
	return open(buf, flags, mode);
}

int system_cmd(char *p)
{
	(void)p;
	return -1;
}

#ifdef _WIN32
/* Unix calls Umoria makes, for Windows: one user, no process signals */
int getuid(void) { return 0; }
int getgid(void) { return 0; }
int setuid(int u) { (void)u; return 0; }
int setgid(int g) { (void)g; return 0; }
int sigsetmask(int m) { (void)m; return 0; }
int kill(int pid, int sig) { (void)pid; return raise(sig); }
char *index(const char *s, int c) { return strchr(s, c); }

/* one player at a time on this machine: locking always succeeds */
int flock(int fd, int op)
{
	(void)fd; (void)op;
	return 0;
}
#endif
