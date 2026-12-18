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
 * Characters the terminal has not got, shown by loading their shapes into
 * its soft font (DECDLD).  It has one, of 96 characters, for all of its
 * sessions, so a shape is loaded when its character is first met and its
 * place given to another when it is no longer on the screen or on a page
 * of any session.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "vt525.h"

#include "extern.h"

#include "boxtab.h"

#define NSLOTS		96
#define NMISSING	64

struct slot {
	uint32_t	cp;		/* 0 if free */
	uint8_t		second;		/* right half of a wide character */
	uint8_t		loaded;		/* a bit for each session that has
					   given the terminal its shape */
	unsigned int	seq;		/* when last sent */
};

static struct slot	slots[NSLOTS];
static uint32_t		missing[NMISSING];	/* no font has these */
static unsigned int	nextmissing;
static struct vt525	*term;
static unsigned int	seq;		/* counts what has been translated */
static unsigned int	settled;	/* the terminal has got as far as this */
static unsigned int	handed;		/* its idle count when last given all */
static int		nowait;
static int		session;	/* the one being translated for */
static int		given = 1;	/* it has all that was translated */
static unsigned int	resets;
static int		width, height;	/* of a cell being drawn */
static int		cellwidth;	/* of a cell of the screen */
static int		scanned;
static uint8_t		onscreen[NSLOTS];

static int	cell_slot(const struct vt525_cell *, int);
static void	scan(void);
static int	take(int, int *);
static int	builtin(uint32_t, uint16_t *);
static void	rect(uint16_t *, int, int, int, int, int);
static int	box(uint32_t, uint16_t *);
static size_t	load(int, int, int, const uint16_t *, uint8_t *);

/*
 * The place in the soft font of a character on the screen, or -1.  The
 * firmware numbers them in blocks of 48, and within a block differently
 * for 132 columns; see
 * https://github.com/dgl/vt525-research/blob/main/re/notes/asic-registers.md
 */
static int
cell_slot(const struct vt525_cell *cell, int w)
{
	int n = cell->ch;

	if (cell->page == 0)
		return -1;
	if (w < 10) {
		if (n >= 0x68)
			n -= 0x48;
		else
			n -= 0x30;
	}
	if (n < 0 || n >= 48)
		return -1;
	n += (cell->attr >> 4) * 48;
	return n < NSLOTS ? n : -1;
}

/*
 * Called before a run of characters is translated for a session of the
 * terminal, from 0.  With wait set, soft_put() may say to come back later.
 */
void
soft_begin(struct vt525 *vt, int n, int wait)
{
	struct vt525_screen s;
	int w, h;

	term = vt;
	session = n;
	nowait = !wait;
	if (soft_ready())
		settled = seq;
	seq++;
	given = 0;
	scanned = 0;
	vt525_screen(vt, &s);
	w = s.cellwidth;
	h = s.cellheight;
	if (h != height) {
		/* shapes are for one height of cell */
		soft_reset();
		height = h;
	}
	cellwidth = w;
}

/*
 * The terminal's soft font is no longer what was put there: it has been
 * reset, or the program has loaded one of its own.  What is on the screen
 * keeps its place, to be given its shape again when next wanted.
 */
void
soft_reset(void)
{
	int i;

	for (i = 0; i < NSLOTS; i++)
		slots[i].loaded = 0;
	resets++;
}

/*
 * How many times that has happened.  A session that had the soft font as
 * G3 before may not have now.
 */
unsigned int
soft_resets(void)
{
	return resets;
}

/*
 * Called when the terminal has been given the last of a run, and of any
 * other that was begun since.
 */
void
soft_end(void)
{
	if (term != NULL)
		handed = vt525_idles(term);
	given = 1;
}

/* Whether the terminal has acted on all it has been given. */
int
soft_ready(void)
{
	return term == NULL || (given && vt525_idles(term) != handed);
}

/*
 * Note which places are in use: on the screen, and on the pages of each
 * session, which has more lines than the screen shows and need not be the
 * session that is showing.
 */
static void
scan(void)
{
	struct vt525_screen s;
	struct vt525_cell cell;
	int l, c, n;

	if (vt525_soft_used(term, onscreen) == -1)
		memset(onscreen, 0, sizeof(onscreen));
	vt525_screen(term, &s);
	for (l = 0; l < s.nlines; l++)
		for (c = 0; c < s.columns; c++) {
			vt525_cell(term, s.lines[l].row, c, &cell);
			if ((n = cell_slot(&cell, s.cellwidth)) >= 0)
				onscreen[n] = 1;
		}
	scanned = 1;
}

/*
 * Find places for a character of n cells.  One may be taken from a
 * character that is not on the screen, once the terminal has got as far
 * as the last use of it.
 */
static int
take(int n, int *got)
{
	int i, j, found = 0, pass;

	for (pass = 0; pass < 2 && found < n; pass++) {
		if (pass == 1 && !scanned)
			scan();
		for (i = 0; i < NSLOTS && found < n; i++) {
			struct slot *s = &slots[i];

			if (s->cp != 0 && (pass == 0 || onscreen[i] ||
			    s->seq > settled))
				continue;
			for (j = 0; j < found; j++)
				if (got[j] == i)
					break;
			if (j == found)
				got[found++] = i;
		}
	}
	if (found < n)
		return 0;
	/* the other half of a wide character goes with it */
	for (j = 0; j < n; j++) {
		struct slot *s = &slots[got[j]];

		if (s->cp == 0)
			continue;
		for (i = 0; i < NSLOTS; i++)
			if (i != got[j] && slots[i].cp == s->cp)
				slots[i].cp = 0;
		s->cp = 0;
	}
	return 1;
}

/*
 * What to send the terminal to show a character of one or two cells from
 * the soft font, in at most SOFT_MAX bytes: the shape if it is not there
 * already, then the character.  *designated says whether the soft font is
 * G3 already, and *loaded is set to how much of the result is the shape.
 * Returns 0 if it cannot be done; with *wait set, it could be once the
 * terminal has caught up with what it has been sent.
 */
size_t
soft_put(uint32_t cp, int cells, int *designated, uint8_t *out,
    size_t *loaded, int *wait)
{
	uint16_t rows[2][FONT_ROWS * 2];
	int got[2], f, i, n = 0, reload;
	size_t len = 0;

	*loaded = 0;
	*wait = 0;
	if (term == NULL || cp == 0 || cellwidth == 0)
		return 0;
	for (f = 0; f < cells; f++)
		for (i = 0; i < NSLOTS; i++)
			if (slots[i].cp == cp && slots[i].second == f) {
				got[f] = i;
				n++;
				break;
			}
	/*
	 * The font is one for all sessions, but a session can only make it
	 * G3 and is only shown a character of it when the shape was loaded
	 * in that session: so each loads what it uses.
	 */
	if (n < cells || !(slots[got[0]].loaded & (1 << session))) {
		reload = n == cells;
		for (i = 0; i < NMISSING; i++)
			if (missing[i] == cp)
				return 0;
		/*
		 * The terminal has a soft font for 80 columns and another
		 * for 132, and shows neither character if it was given
		 * only the other: so both, as the program may change the
		 * width before the terminal has got as far as this.
		 */
		memset(rows, 0, sizeof(rows));
		for (f = 0; f < 2; f++) {
			width = f == 0 ? 10 : 6;
			if (!builtin(cp, rows[f]) && !font_render(cp, cells,
			    width, height, rows[f]) && width == cellwidth) {
				missing[nextmissing++ % NMISSING] = cp;
				return 0;
			}
		}
		if (!reload && !take(cells, got)) {
			/*
			 * There may be one when the terminal has done what
			 * it has been told so far, such as clear the screen.
			 */
			*wait = !nowait;
			return 0;
		}
		for (i = 0; i < cells; i++) {
			if (!reload)
				slots[got[i]].loaded = 0;
			slots[got[i]].cp = cp;
			slots[got[i]].second = i;
			slots[got[i]].loaded |= 1 << session;
		}
		for (f = 0; f < 2; f++) {
			width = f == 0 ? 10 : 6;
			/* in one go if it can be: the terminal is slow */
			if (cells == 2 && got[1] == got[0] + 1)
				len += load(got[0], 0, 2, rows[f], out + len);
			else
				for (i = 0; i < cells; i++)
					len += load(got[i], i, 1, rows[f],
					    out + len);
		}
	}
	*loaded = len;
	if (!*designated) {
		memcpy(out + len, "\033/ @", 4);
		len += 4;
		*designated = 1;
	}
	for (i = 0; i < cells; i++) {
		slots[got[i]].seq = seq;
		out[len++] = 0x1b;
		out[len++] = 'O';
		out[len++] = 0x20 + got[i];
	}
	return len;
}

/*
 * The sequence that loads the shapes of count cells, from the given half
 * of a character on, into as many places from n.
 */
static size_t
load(int n, int half, int count, const uint16_t *rows, uint8_t *out)
{
	size_t len = 0;
	int i, x, y, top, v, pss;

	/* 80 or 132 columns, and 24, 36 or 48 lines */
	pss = (width < 10 ? 2 : 1) + (height <= 8 ? 20 : height <= 10 ? 10 : 0);
	out[len++] = 0x1b;
	out[len++] = 'P';
	out[len++] = '1';
	out[len++] = ';';
	if (n >= 10)
		out[len++] = '0' + n / 10;
	out[len++] = '0' + n % 10;
	out[len++] = ';';
	out[len++] = '1';		/* leave the others be */
	out[len++] = ';';
	if (width >= 10)
		out[len++] = '1';
	out[len++] = '0' + width % 10;
	out[len++] = ';';
	if (pss >= 10)
		out[len++] = '0' + pss / 10;
	out[len++] = '0' + pss % 10;
	out[len++] = ';';
	out[len++] = '2';		/* the whole cell */
	out[len++] = ';';
	if (height >= 10)
		out[len++] = '1';
	out[len++] = '0' + height % 10;
	out[len++] = ';';
	out[len++] = '1';		/* a set of 96 */
	out[len++] = '{';
	out[len++] = ' ';
	out[len++] = '@';
	for (i = 0; i < count; i++) {
		if (i > 0)
			out[len++] = ';';
		for (top = 0; top < height; top += 6) {
			if (top > 0)
				out[len++] = '/';
			for (x = 0; x < width; x++) {
				v = 0;
				for (y = 0; y < 6 && top + y < height; y++)
					if (rows[(top + y) * 2 + half + i] &
					    (1 << x))
						v |= 1 << y;
				out[len++] = 0x3f + v;
			}
		}
	}
	out[len++] = 0x1b;
	out[len++] = '\\';
	return len;
}

/*
 * The character a cell of the screen shows from the soft font, for text
 * that is copied; 0 if it is not known.  *second is set for the right
 * half of a wide character.
 */
uint32_t
soft_unicode(const struct vt525_cell *cell, int w, int *second)
{
	int n;

	*second = 0;
	if ((n = cell_slot(cell, w)) < 0 || slots[n].cp == 0)
		return 0;
	*second = slots[n].second;
	return slots[n].cp;
}

/* Fill a rectangle of one cell, corners included. */
static void
rect(uint16_t *rows, int x0, int y0, int x1, int y1, int set)
{
	int x, y;

	for (y = y0 < 0 ? 0 : y0; y <= y1 && y < height; y++)
		for (x = x0 < 0 ? 0 : x0; x <= x1 && x < width; x++) {
			if (set)
				rows[y * 2] |= 1 << x;
			else
				rows[y * 2] &= ~(1 << x);
		}
}

/*
 * Lines that must meet those of the cells around them, and the
 * terminal's own, are drawn here and not taken from a font.
 *
 * Each of the four arms is a bar from its edge to the far side of the
 * arms that cross it.  A double line is a thick bar with its middle taken
 * out, which closes the corners as it should.
 */
static int
box(uint32_t cp, uint16_t *rows)
{
	/* first and last pixel of a stroke: [1] light, [2] heavy, [3] double */
	int vx[4][2], hy[4][2], ix[2], iy[2];
	uint16_t inner[FONT_ROWS * 2];
	int arm[4], cx, cy, i, x, y, s, vs, hs;
	uint8_t arms = boxarms[cp - 0x2500];

	if (cp >= 0x2571 && cp <= 0x2573) {
		for (y = 0; y < height; y++) {
			x = y * width / height;
			if (cp != 0x2571)
				rows[y * 2] |= 1 << x;
			if (cp != 0x2572)
				rows[y * 2] |= 1 << (width - 1 - x);
		}
		return 1;
	}
	if (arms == 0)
		return 0;

	if (width >= 10) {
		vx[1][0] = 4, vx[1][1] = 5;	/* as the terminal's are */
		vx[2][0] = 3, vx[2][1] = 6;
		vx[3][0] = 2, vx[3][1] = 7;
		ix[0] = 4, ix[1] = 5;
		cy = height / 2;
	} else {
		cx = width / 2 - 1;
		vx[1][0] = vx[1][1] = cx;
		vx[2][0] = vx[3][0] = cx - 1;
		vx[2][1] = vx[3][1] = cx + 1;
		ix[0] = ix[1] = cx;
		cy = height / 2 - 1;
	}
	hy[1][0] = hy[1][1] = cy;
	hy[2][0] = hy[3][0] = cy - 1;
	hy[2][1] = hy[3][1] = cy + 1;
	iy[0] = iy[1] = cy;

	/* up, down, left, right */
	for (i = 0; i < 4; i++)
		arm[i] = (arms >> (i * 2)) & 3;
	vs = arm[0] > arm[1] ? arm[0] : arm[1];
	hs = arm[2] > arm[3] ? arm[2] : arm[3];
	if (vs == 0)
		vs = 1;
	if (hs == 0)
		hs = 1;

	memset(inner, 0, sizeof(inner));
	if ((s = arm[0]) != 0) {
		rect(rows, vx[s][0], 0, vx[s][1], hy[hs][1], 1);
		if (s == 3)
			rect(inner, ix[0], 0, ix[1],
			    hs == 3 ? iy[1] : hy[hs][0] - 1, 1);
	}
	if ((s = arm[1]) != 0) {
		rect(rows, vx[s][0], hy[hs][0], vx[s][1], height - 1, 1);
		if (s == 3)
			rect(inner, ix[0], hs == 3 ? iy[0] : hy[hs][1] + 1,
			    ix[1], height - 1, 1);
	}
	if ((s = arm[2]) != 0) {
		rect(rows, 0, hy[s][0], vx[vs][1], hy[s][1], 1);
		if (s == 3)
			rect(inner, 0, iy[0],
			    vs == 3 ? ix[1] : vx[vs][0] - 1, iy[1], 1);
	}
	if ((s = arm[3]) != 0) {
		rect(rows, vx[vs][0], hy[s][0], width - 1, hy[s][1], 1);
		if (s == 3)
			rect(inner, vs == 3 ? ix[0] : vx[vs][1] + 1, iy[0],
			    width - 1, iy[1], 1);
	}
	for (y = 0; y < height; y++)
		rows[y * 2] &= ~inner[y * 2];
	return 1;
}

/* Shapes made here: lines, blocks, and patterns of dots. */
static int
builtin(uint32_t cp, uint16_t *rows)
{
	static const uint8_t quadrants[] = {
		0x4, 0x8, 0x1, 0xd, 0x9, 0x7, 0xb, 0x2, 0x6, 0xe
	};
	int w = width, h = height, x, y, i, n;

	if (cp >= 0x2500 && cp <= 0x257f)
		return box(cp, rows);

	if (cp >= 0x2580 && cp <= 0x259f) {
		if (cp == 0x2580)
			rect(rows, 0, 0, w - 1, h / 2 - 1, 1);
		else if (cp <= 0x2588)		/* lower eighths */
			rect(rows, 0, h - (int)(cp - 0x2580) * h / 8, w - 1,
			    h - 1, 1);
		else if (cp <= 0x258f)		/* left eighths */
			rect(rows, 0, 0, (int)(0x2590 - cp) * w / 8 - 1,
			    h - 1, 1);
		else if (cp == 0x2590)
			rect(rows, w / 2, 0, w - 1, h - 1, 1);
		else if (cp <= 0x2593) {	/* shades */
			for (y = 0; y < h; y++)
				for (x = 0; x < w; x++) {
					n = (x & 1) | ((y & 1) << 1);
					if ((cp == 0x2591 && n == 0) ||
					    (cp == 0x2592 && (n == 0 ||
					    n == 3)) || (cp == 0x2593 &&
					    n != 1))
						rows[y * 2] |= 1 << x;
				}
		} else if (cp == 0x2594)
			rect(rows, 0, 0, w - 1, h / 8 - 1, 1);
		else if (cp == 0x2595)
			rect(rows, w - w / 8 - 1, 0, w - 1, h - 1, 1);
		else {
			/* bit 0 upper left, 1 upper right, 2 lower left, 3 */
			n = quadrants[cp - 0x2596];
			for (i = 0; i < 4; i++)
				if (n & (1 << i))
					rect(rows, (i & 1) ? w / 2 : 0,
					    (i & 2) ? h / 2 : 0,
					    (i & 1) ? w - 1 : w / 2 - 1,
					    (i & 2) ? h - 1 : h / 2 - 1, 1);
		}
		return 1;
	}

	if (cp >= 0x2800 && cp <= 0x28ff) {
		/* braille: dots 1-3 and 7 on the left, 4-6 and 8 the right */
		static const uint8_t dot[8][2] = {
			{ 0, 0 }, { 0, 1 }, { 0, 2 }, { 1, 0 },
			{ 1, 1 }, { 1, 2 }, { 0, 3 }, { 1, 3 }
		};
		int dw = w >= 10 ? 2 : 1, dh = h >= 16 ? 2 : 1;

		for (i = 0; i < 8; i++) {
			if (!(cp & (1 << i)))
				continue;
			x = w / 4 + dot[i][0] * (w / 2) - dw / 2;
			y = h / 8 + dot[i][1] * (h / 4) - dh / 2;
			rect(rows, x, y, x + dw - 1, y + dh - 1, 1);
		}
		return 1;
	}

	if (cp >= 0x1fb00 && cp <= 0x1fb3b) {
		/* sextants: two across and three down */
		n = cp - 0x1fb00 + 1;
		if (n >= 21)
			n++;
		if (n >= 42)
			n++;
		for (i = 0; i < 6; i++)
			if (n & (1 << i))
				rect(rows, (i & 1) ? w / 2 : 0,
				    (i / 2) * h / 3,
				    (i & 1) ? w - 1 : w / 2 - 1,
				    (i / 2 + 1) * h / 3 - 1, 1);
		return 1;
	}
	return 0;
}
