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
 * A VT525 does things for the computer it is connected to that should not
 * be done for whatever a program happens to write: the output of cat(1)
 * on a file from somewhere else, say.  It can be told to say what keys
 * send, and to send back at once text that it was given, either of which
 * lets what is written to it type commands; its firmware can be made to
 * write over its own memory; and it can be left unable to hear or to be
 * typed at.  The control functions that do those things are left out of
 * what the terminal is sent.  What was tried on the firmware is in
 * https://github.com/dgl/vt525-research/blob/main/re/notes/firmware-audit.md
 *
 * A control function is held back until all of it has come and is then
 * sent or not, so the terminal sees nothing of one that is left out, and
 * what it does see of any other is exactly what was looked at.  Whatever
 * may begin one for the terminal, ESC or a C1 control, begins one here,
 * wherever it comes, and a C1 control is sent as ESC and a letter, so that
 * a terminal that is ignoring the eighth bit sees the same control function
 * as was looked at.  One that is not as the standard has them, or is
 * longer than any the terminal knows, is left out too: what the firmware
 * would make of it is not known.
 *
 * Only what the terminal's VT modes take is known here, and leaving them
 * for another emulation is one of the things left out.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "extern.h"

enum { GROUND, ESCAPE, CSI, DCS, IGNORE, STRING };

#define ENQ	0x05
#define CAN	0x18
#define SUB	0x1a
#define ESC	0x1b
#define DEL	0x7f
#define ST	0x9c

#define MAXVALUE	65535

struct function {
	uint8_t	inter;		/* its intermediate character, or 0 */
	uint8_t	final;
};

/* Control sequences that are left out, whatever their parameters. */
static const struct function badcsi[] = {
	{ 0,   'i' },		/* MC: send the screen to the host; printing */
	{ 0,   'y' },		/* DECTST: self-tests */
	{ ' ', '~' },		/* DECTME: be another make of terminal */
	{ '+', 'z' },		/* DECPKA: lock or forget key definitions */
	{ '+', 'q' },		/* DECELF: turn off Set-Up and the like */
	{ '*', 'g' },		/* DECLFKC: what F1 to F5 do */
	{ '*', 'u' },		/* DECSCP: which port a session is on */
	{ '*', 'r' },		/* DECSCS: speed of the line */
	{ '+', 'w' },		/* DECSPP: format of the line */
	{ '*', 's' },		/* DECSFC: flow control */
	{ '"', 'u' },		/* DECSTRL: transmit rate limit */
	{ ',', 'x' }		/* DECSPMA: share out memory to sessions */
};

/* Device control strings that are left out. */
static const struct function baddcs[] = {
	{ 0,   '|' },		/* DECUDK: what keys send */
	{ '"', 'x' },		/* DECPFK */
	{ '"', 'y' },		/* DECPAK */
	{ '"', 'z' },		/* DECCKD */
	{ 0,   'v' },		/* DECLANS: the answerback message */
	{ 0,   'r' },		/* DECLBAN: the banner message */
	{ '!', 'z' },		/* DECDMAC: a macro could hold any of these */
	{ '$', 'p' }		/* DECRSTS, DECCTR: unchecked by the firmware */
};

/* Modes that are not set or reset. */
static const int	badansi[] = { 2 };	/* KAM: lock the keyboard */
/* DECKPM: keys send their positions; DECMCM: modem control */
static const int	baddec[] = { 81, 99 };

static size_t	flush(struct filter *, uint8_t *);
static void	ground(struct filter *);
static size_t	introduce(struct filter *, uint8_t, uint8_t *);
static int	listed(const struct function *, size_t, int, uint8_t);
static int	body(const struct filter *, int *, int *, int *, int *);
static int	modes_ok(const struct filter *, int, int);
static int	first(const struct filter *);
static int	csi_ok(const struct filter *, uint8_t);
static int	dcs_ok(const struct filter *, uint8_t);

static size_t
flush(struct filter *f, uint8_t *out)
{
	size_t n = f->len;

	memcpy(out, f->held, n);
	f->len = 0;
	return n;
}

static void
ground(struct filter *f)
{
	f->state = GROUND;
	f->len = 0;
	f->drop = 0;
}

/*
 * What a sequence is, from the character that follows ESC, or that a C1
 * control is ESC and.  The introducer itself is being held.
 */
static size_t
introduce(struct filter *f, uint8_t c, uint8_t *out)
{
	f->intro = f->len;
	f->drop = 0;
	switch (c) {
	case '[':
		f->state = CSI;
		return 0;
	case 'P':
		f->state = DCS;
		return 0;
	case ']':
	case '^':
	case '_':
	case 'X':
		/* a title, or nothing the terminal knows */
		f->state = STRING;
		return flush(f, out);
	default:
		f->state = GROUND;
		return flush(f, out);
	}
}

static int
listed(const struct function *list, size_t n, int inter, uint8_t final)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (list[i].inter == inter && list[i].final == final)
			return 1;
	return 0;
}

/*
 * Look over the parameters and intermediates being held.  Returns the
 * number of intermediates, with the last in *inter.  *marks is set to how
 * many private markers there are, *dec to whether that is one '?' before
 * anything else, and *colon to whether there is a colon.
 */
static int
body(const struct filter *f, int *inter, int *marks, int *dec, int *colon)
{
	size_t i;
	int n = 0;

	*inter = *marks = *dec = *colon = 0;
	for (i = f->intro; i < f->len; i++) {
		if (f->held[i] < 0x30) {
			*inter = f->held[i];
			n++;
		} else if (f->held[i] == ':')
			*colon = 1;
		else if (f->held[i] >= 0x3c) {
			if (i == f->intro && f->held[i] == '?')
				*dec = 1;
			(*marks)++;
		}
	}
	if (*marks != 1)
		*dec = 0;
	return n;
}

/* Whether none of the modes a set or reset names is one to leave alone. */
static int
modes_ok(const struct filter *f, int marks, int dec)
{
	const int *bad = dec ? baddec : badansi;
	size_t i, j, nbad;
	int value = 0;

	/* which modes it would be taken to mean is not known */
	if (marks > 0 && !dec)
		return 0;
	nbad = dec ? sizeof(baddec) / sizeof(baddec[0]) :
	    sizeof(badansi) / sizeof(badansi[0]);
	for (i = f->intro + dec; i <= f->len; i++) {
		if (i < f->len && f->held[i] >= '0' && f->held[i] <= '9') {
			value = value * 10 + (f->held[i] - '0');
			if (value > MAXVALUE)
				value = MAXVALUE;
			continue;
		}
		for (j = 0; j < nbad; j++)
			if (value == bad[j])
				return 0;
		value = 0;
	}
	return 1;
}

static int
csi_ok(const struct filter *f, uint8_t final)
{
	int n, inter, marks, dec, colon;

	if ((n = body(f, &inter, &marks, &dec, &colon)) > 1)
		return 0;	/* the terminal has none like that */
	if (listed(badcsi, sizeof(badcsi) / sizeof(badcsi[0]), inter, final))
		return 0;
	if (n > 0)
		return 1;
	/* DECPCTERM: keys send scan codes.  Not DECSTBM, the margins. */
	if (final == 'r' && marks > 0)
		return 0;
	if (final == 'h' || final == 'l')
		return !colon && modes_ok(f, marks, dec);
	/*
	 * Not DECSLPP with fewer than 24 lines, which the terminal takes
	 * as 24: to xterm those are window operations, and programs that
	 * take any terminal for one (tmux) ask the size of the window with
	 * them, which would undo a longer page.
	 */
	if (final == 't' && marks == 0 && first(f) < 24)
		return 0;
	return 1;
}

/* The first parameter being held: 0 if it is left out. */
static int
first(const struct filter *f)
{
	size_t i;
	int value = 0;

	for (i = f->intro; i < f->len && f->held[i] >= '0' &&
	    f->held[i] <= '9'; i++) {
		value = value * 10 + (f->held[i] - '0');
		if (value > MAXVALUE)
			value = MAXVALUE;
	}
	return value;
}

static int
dcs_ok(const struct filter *f, uint8_t final)
{
	int n, inter, marks, dec, colon;

	if ((n = body(f, &inter, &marks, &dec, &colon)) > 1)
		return 0;
	return !listed(baddcs, sizeof(baddcs) / sizeof(baddcs[0]), inter,
	    final);
}

/*
 * A character on its way to the terminal.  What is to be sent in its
 * place is put in out, which has room for FILTER_MAX, and how much that
 * is is returned.
 */
size_t
filter_byte(struct filter *f, uint8_t b, uint8_t *out)
{
	int drop;

	/* ENQ: send the answerback message, which someone may have set */
	if (b == ENQ)
		return 0;

	if (b == ESC) {
		/* what was being held ends here, unfinished */
		f->held[0] = b;
		f->len = 1;
		if (f->state != STRING)
			f->drop = 0;
		f->state = ESCAPE;
		return 0;
	}
	if (b >= 0x80 && b < 0xa0) {
		drop = f->state == STRING && f->drop;
		ground(f);
		if (b == ST && drop)
			return 0;	/* the end of what was left out */
		/*
		 * Sent as ESC and a letter, which is the same to the
		 * terminal when it takes these at all.  At VT100 level
		 * and in VT52 mode it does not: it drops the eighth bit,
		 * and would have CSI be ESC, and NEL be ENQ.
		 */
		f->held[0] = ESC;
		f->held[1] = b - 0x40;
		f->len = 2;
		return introduce(f, b - 0x40, out);
	}
	if (b == CAN || b == SUB) {
		ground(f);
		out[0] = b;
		return 1;
	}

	switch (f->state) {
	case GROUND:
		out[0] = b;
		return 1;
	case STRING:
		if (f->drop)
			return 0;
		out[0] = b;
		return 1;
	}

	/*
	 * In a control function.  The terminal acts on a control character
	 * where it comes, which is as good as before the function.
	 */
	if (b < 0x20) {
		out[0] = b;
		return 1;
	}
	if (b == DEL)
		return 0;
	if (b >= 0xa0) {
		/* not part of one: what there was of it is not sent */
		ground(f);
		out[0] = b;
		return 1;
	}

	switch (f->state) {
	case ESCAPE:
		drop = f->drop;
		f->drop = 0;
		if (f->len == 1) {
			if (drop && b == '\\') {
				ground(f);
				return 0;
			}
			if (b >= 0x40 && b < 0x60) {
				f->held[f->len++] = b;
				return introduce(f, b, out);
			}
		}
		if (b < 0x30) {
			if (f->len == 4) {
				/* more intermediates than any has */
				f->len = 0;
				f->first = 0x30;
				f->state = IGNORE;
			} else
				f->held[f->len++] = b;
			return 0;
		}
		f->held[f->len++] = b;
		f->state = GROUND;
		return flush(f, out);
	case CSI:
	case DCS:
		if (b >= 0x40) {
			if (f->state == CSI) {
				if (!csi_ok(f, b)) {
					ground(f);
					return 0;
				}
				f->state = GROUND;
			} else {
				f->state = STRING;
				if (!dcs_ok(f, b)) {
					f->len = 0;
					f->drop = 1;
					return 0;
				}
			}
			f->held[f->len++] = b;
			return flush(f, out);
		}
		/* too long, or a parameter after an intermediate */
		if (f->len == FILTER_MAX - 1 || (b >= 0x30 &&
		    f->len > f->intro && f->held[f->len - 1] < 0x30)) {
			f->len = 0;
			if (f->state == CSI) {
				f->first = 0x40;
				f->state = IGNORE;
			} else {
				f->state = STRING;
				f->drop = 1;
			}
			return 0;
		}
		f->held[f->len++] = b;
		return 0;
	case IGNORE:
		if (b >= f->first)
			ground(f);
		return 0;
	}
	return 0;
}

/*
 * A character that is not one of the terminal's own, and is shown some
 * other way, is on its way to it.  Returns whether it is to be left out,
 * being part of a control string that is.
 */
int
filter_other(struct filter *f)
{
	if (f->state == STRING)
		return f->drop;
	ground(f);
	return 0;
}

/*
 * Many characters at once.  out is to have room for FILTER_MAX more than
 * there are of them.
 */
size_t
filter_bytes(struct filter *f, const uint8_t *in, size_t len, uint8_t *out)
{
	size_t i, n = 0;

	for (i = 0; i < len; i++)
		n += filter_byte(f, in[i], out + n);
	return n;
}
