/*
 * Copyright (c) 2026 David Leadbeater
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * Shapes for characters the terminal has not got, from the fonts on this
 * machine, to be loaded into the terminal as a soft font.
 *
 * Font files are complicated and come from anywhere, so they are read by
 * a process of their own that can do nothing but read files and answer on
 * a socket.  It is started before anything else is open.
 */

#include <sys/types.h>
#include <sys/socket.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include "extern.h"

#define NFACES		8
#define TIMEOUT		2000		/* ms to wait for an answer */

struct request {
	uint32_t	cp;
	uint8_t		cells;		/* 1 or 2 */
	uint8_t		width;		/* of a cell, in pixels */
	uint8_t		height;
	uint8_t		pad;
};

struct reply {
	uint16_t	ok;
	uint16_t	rows[FONT_ROWS * 2];
};

struct face {
	char		*file;
	int		 index;
	FT_Face		 face;
	unsigned int	 used;
};

static int		sock = -1;

static FT_Library	library;
static struct face	faces[NFACES];
static unsigned int	tick;

static void	helper(int) __dead;
static int	io(int, void *, size_t, int);
static FT_Face	open_face(const char *, int);
static FT_Face	find(uint32_t);
static int	render(const struct request *, uint16_t *);

/* Start the process that reads fonts.  Without it there are no shapes. */
void
font_start(void)
{
	int sv[2];

	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == -1) {
		warn("socketpair");
		return;
	}
	switch (fork()) {
	case -1:
		warn("fork");
		close(sv[0]);
		close(sv[1]);
		return;
	case 0:
		close(sv[0]);
		helper(sv[1]);
	}
	close(sv[1]);
	if (fcntl(sv[0], F_SETFD, FD_CLOEXEC) == -1)
		warn("fcntl");
	sock = sv[0];
}

/*
 * The shape of a character, to fill one or two cells: a word for each row
 * of each cell, bit 0 the leftmost pixel.  Returns 0 if no font has it.
 */
int
font_render(uint32_t cp, int cells, int width, int height, uint16_t *rows)
{
	struct request req;
	struct reply rep;

	if (sock == -1)
		return 0;
	memset(&req, 0, sizeof(req));
	req.cp = cp;
	req.cells = cells;
	req.width = width;
	req.height = height;
	if (!io(sock, &req, sizeof(req), 1) ||
	    !io(sock, &rep, sizeof(rep), 0)) {
		/* it has died or is stuck: do without */
		close(sock);
		sock = -1;
		return 0;
	}
	if (rep.ok != 1)
		return 0;
	memcpy(rows, rep.rows, sizeof(rep.rows));
	return 1;
}

/* Read or write all of a buffer; in the parent, give up after a while. */
static int
io(int fd, void *buf, size_t len, int out)
{
	struct pollfd pfd;
	char *p = buf;
	ssize_t n;

	while (len > 0) {
		if (fd == sock) {
			pfd.fd = fd;
			pfd.events = out ? POLLOUT : POLLIN;
			if (poll(&pfd, 1, TIMEOUT) <= 0)
				return 0;
		}
		n = out ? write(fd, p, len) : read(fd, p, len);
		if (n == -1 && errno == EINTR)
			continue;
		if (n <= 0)
			return 0;
		p += n;
		len -= n;
	}
	return 1;
}

static void
helper(int fd)
{
	struct request req;
	struct reply rep;

	/* nothing of the parent's is wanted here */
	signal(SIGPIPE, SIG_IGN);
	if (!FcInit() || FT_Init_FreeType(&library) != 0)
		_exit(1);
	/* Make the list of fonts now, while a cache of it may be written. */
	(void)FcConfigGetFonts(NULL, FcSetSystem);
	if (pledge("stdio rpath", NULL) == -1)
		_exit(1);

	while (io(fd, &req, sizeof(req), 0)) {
		memset(&rep, 0, sizeof(rep));
		if ((req.cells == 1 || req.cells == 2) && req.width >= 4 &&
		    req.width <= 10 && req.height >= 6 &&
		    req.height <= FONT_ROWS && req.cp <= 0x10ffff)
			rep.ok = render(&req, rep.rows);
		if (!io(fd, &rep, sizeof(rep), 1))
			break;
	}
	_exit(0);
}

/* A font file opened, kept for the next character from it. */
static FT_Face
open_face(const char *file, int idx)
{
	struct face *f, *old = &faces[0];
	int i;

	tick++;
	for (i = 0; i < NFACES; i++) {
		f = &faces[i];
		if (f->file != NULL && f->index == idx &&
		    strcmp(f->file, file) == 0) {
			f->used = tick;
			return f->face;
		}
		if (f->used < old->used)
			old = f;
	}
	if (old->file != NULL) {
		FT_Done_Face(old->face);
		free(old->file);
		old->file = NULL;
	}
	old->used = 0;
	if (FT_New_Face(library, file, idx, &old->face) != 0)
		return NULL;
	if ((old->file = strdup(file)) == NULL) {
		FT_Done_Face(old->face);
		return NULL;
	}
	old->index = idx;
	old->used = tick;
	return old->face;
}

/*
 * The font to take a character from: the first that has it of those
 * fontconfig would use for fixed width text, leaving out fonts in colour,
 * which have no shape that makes sense in one.
 */
static FT_Face
find(uint32_t cp)
{
	FcPattern *pat;
	FcCharSet *want, *has;
	FcFontSet *set;
	FcResult result;
	FcChar8 *file;
	FcBool color;
	FT_Face face = NULL;
	int i, idx;

	if ((pat = FcPatternCreate()) == NULL)
		return NULL;
	if ((want = FcCharSetCreate()) == NULL) {
		FcPatternDestroy(pat);
		return NULL;
	}
	FcCharSetAddChar(want, cp);
	FcPatternAddCharSet(pat, FC_CHARSET, want);
	FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)"monospace");
	FcPatternAddBool(pat, FC_COLOR, FcFalse);
	FcConfigSubstitute(NULL, pat, FcMatchPattern);
	FcDefaultSubstitute(pat);
	set = FcFontSort(NULL, pat, FcTrue, NULL, &result);
	FcCharSetDestroy(want);
	FcPatternDestroy(pat);
	if (set == NULL)
		return NULL;

	for (i = 0; i < set->nfont && face == NULL; i++) {
		if (FcPatternGetCharSet(set->fonts[i], FC_CHARSET, 0, &has) !=
		    FcResultMatch || !FcCharSetHasChar(has, cp))
			continue;
		if (FcPatternGetBool(set->fonts[i], FC_COLOR, 0, &color) ==
		    FcResultMatch && color)
			continue;
		if (FcPatternGetString(set->fonts[i], FC_FILE, 0, &file) !=
		    FcResultMatch)
			continue;
		if (FcPatternGetInteger(set->fonts[i], FC_INDEX, 0, &idx) !=
		    FcResultMatch)
			idx = 0;
		face = open_face((const char *)file, idx);
		if (face != NULL && (FT_HAS_COLOR(face) ||
		    FT_Get_Char_Index(face, cp) == 0))
			face = NULL;
	}
	FcFontSetDestroy(set);
	return face;
}

static int
render(const struct request *req, uint16_t *rows)
{
	FT_Face face;
	FT_GlyphSlot g;
	FT_Bitmap *b;
	int bw = req->cells * req->width, bh = req->height;
	int size, asc, desc, adv, x0, y0, x, y, i, best, on;
	unsigned int gi;

	if ((face = find(req->cp)) == NULL)
		return 0;
	gi = FT_Get_Char_Index(face, req->cp);
	g = face->glyph;
	b = &g->bitmap;

	if (FT_IS_SCALABLE(face)) {
		/* as big as has its lines fit the cell, less if too wide */
		if (face->ascender - face->descender <= 0)
			return 0;
		size = bh * face->units_per_EM /
		    (face->ascender - face->descender);
		for (;; size--) {
			if (size < 5)
				return 0;
			if (FT_Set_Pixel_Sizes(face, 0, size) != 0 ||
			    FT_Load_Glyph(face, gi, FT_LOAD_RENDER |
			    FT_LOAD_TARGET_MONO) != 0)
				return 0;
			if ((int)b->width <= bw && (int)b->rows <= bh)
				break;
		}
	} else {
		/* the tallest of its sizes that fits */
		best = -1;
		for (i = 0; i < face->num_fixed_sizes; i++)
			if (face->available_sizes[i].height <= bh &&
			    (best == -1 || face->available_sizes[i].height >
			    face->available_sizes[best].height))
				best = i;
		if (best == -1 || FT_Select_Size(face, best) != 0 ||
		    FT_Load_Glyph(face, gi, FT_LOAD_RENDER |
		    FT_LOAD_TARGET_MONO) != 0)
			return 0;
	}
	if (b->pixel_mode != FT_PIXEL_MODE_MONO &&
	    b->pixel_mode != FT_PIXEL_MODE_GRAY)
		return 0;

	/* On the font's baseline, its line in the middle of the cell. */
	asc = face->size->metrics.ascender >> 6;
	desc = -(face->size->metrics.descender >> 6);
	adv = g->advance.x >> 6;
	y0 = (bh - (asc + desc)) / 2 + asc - g->bitmap_top;
	if (y0 + (int)b->rows > bh)
		y0 = bh - (int)b->rows;
	if (y0 < 0)
		y0 = 0;
	if (adv > 0 && adv <= bw)
		x0 = (bw - adv) / 2 + g->bitmap_left;
	else
		x0 = (bw - (int)b->width) / 2;
	if (x0 + (int)b->width > bw)
		x0 = bw - (int)b->width;
	if (x0 < 0)
		x0 = 0;

	for (y = 0; y < (int)b->rows && y0 + y < bh; y++) {
		const unsigned char *line = b->buffer + y * b->pitch;

		for (x = 0; x < (int)b->width && x0 + x < bw; x++) {
			if (b->pixel_mode == FT_PIXEL_MODE_MONO)
				on = line[x >> 3] & (0x80 >> (x & 7));
			else
				on = line[x] > 127;
			if (on)
				rows[(y0 + y) * 2 + (x0 + x) / req->width] |=
				    1 << ((x0 + x) % req->width);
		}
	}
	return 1;
}
