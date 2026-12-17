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
 * The terminal works in ISO Latin-1; programs today write UTF-8.  A
 * character Latin-1 has not got is taken from another of the terminal's
 * character sets if one has it: Latin-2, Greek, Cyrillic, Hebrew, Turkish,
 * line drawing and technical symbols.  One that none of them has is
 * loaded into the terminal's soft font, if a shape for it can be had.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "extern.h"

/* What to do with a character; U_SET and up are a set to take it from. */
enum { U_DROP, U_CHAR, U_WIDE, U_SET };
#define U_APPROX	0x80	/* something like it, not the character */
#define U_SOFT		0x7f	/* as designated: the soft font */

struct utf8map {
	uint32_t	first;
	uint32_t	last;
	uint8_t		kind;
	uint8_t		ch;
};

#include "utf8tab.h"

static int	compare(const void *, const void *);
static size_t	put(struct utf8 *, uint32_t, uint8_t *, int *);

static int
compare(const void *key, const void *entry)
{
	uint32_t cp = *(const uint32_t *)key;
	const struct utf8map *m = entry;

	if (cp < m->first)
		return -1;
	if (cp > m->last)
		return 1;
	return 0;
}

/*
 * One character for the terminal; at most SOFT_MAX bytes.  With *wait
 * set there is nothing, and it is to be tried again when the terminal has
 * caught up.
 */
static size_t
put(struct utf8 *u, uint32_t cp, uint8_t *out, int *wait)
{
	const struct utf8map *m;
	const char *p;
	size_t loaded, n = 0;
	int is, kind;

	*wait = 0;

	if (cp < 0x100) {
		/* anything may have changed the character sets */
		u->designated = 0;
		/*
		 * Keep track of control strings, a window's title for one:
		 * nothing can be put into the middle of those.
		 */
		if (u->esc) {
			u->esc = 0;
			u->string = cp == 'P' || cp == ']' || cp == '^' ||
			    cp == '_' || cp == 'X';
			/* a reset, or perhaps a soft font of the program's */
			if (u->soft && (cp == 'c' || cp == 'P'))
				soft_reset();
		} else if (cp == 0x1b)
			u->esc = 1;
		else if (cp == 0x90 || cp == 0x98 ||
		    (cp >= 0x9d && cp <= 0x9f)) {
			u->string = 1;
			if (u->soft && cp == 0x90)
				soft_reset();
		}
		else if (cp == 0x9c || cp == 0x18 || cp == 0x1a)
			u->string = 0;
		out[0] = cp;
		return 1;
	}
	u->esc = 0;
	m = bsearch(&cp, utf8tab, sizeof(utf8tab) / sizeof(utf8tab[0]),
	    sizeof(utf8tab[0]), compare);
	kind = m != NULL ? m->kind & ~U_APPROX : U_CHAR;
	if (u->string) {
		out[0] = kind == U_CHAR && m != NULL ? m->ch : '?';
		return kind != U_DROP;
	}

	/* What the terminal has not got may be had from a font. */
	if (u->soft && (m == NULL || (m->kind & U_APPROX) || kind == U_WIDE)) {
		is = u->designated == U_SOFT && u->resets == soft_resets();
		n = soft_put(cp, kind == U_WIDE ? 2 : 1, &is, out, &loaded,
		    wait);
		if (n == 0 && *wait)
			return 0;
		if (n > 0) {
			u->designated = U_SOFT;
			u->resets = soft_resets();
			if (loaded > 0 && u->nfast < UTF8_NFAST) {
				u->fast[u->nfast].start = out - u->base;
				u->fast[u->nfast++].len = loaded;
			}
			return n;
		}
	}
	if (m == NULL) {
		u->designated = 0;
		out[0] = '?';
		return 1;
	}
	switch (kind) {
	case U_DROP:
		return 0;
	case U_WIDE:
		u->designated = 0;
		out[0] = out[1] = '?';
		return 2;
	case U_CHAR:
		u->designated = 0;
		out[0] = m->ch;
		return 1;
	default:
		/*
		 * Make the character's set G3, unless the last character
		 * sent left it so, then take the one character from it
		 * with a single shift.
		 */
		if (u->designated != kind) {
			out[n++] = 0x1b;
			for (p = utf8sets[kind - U_SET]; *p != '\0'; p++)
				out[n++] = *p;
			u->designated = kind;
		}
		out[n++] = 0x1b;
		out[n++] = 'O';
		out[n++] = m->ch;
		return n;
	}
}

/*
 * UTF-8 from a program to bytes for the terminal.  out must have room for
 * UTF8_EXPAND bytes for each byte of input.  The parts of the output that
 * load shapes, which the program did not send and should not have to wait
 * for, are noted in u->fast.  *used is set to how much of the input was
 * taken: short of all of it, the rest is to be given again once the
 * terminal has acted on what it has been sent.
 */
size_t
utf8_to_terminal(struct utf8 *u, const uint8_t *in, size_t len, uint8_t *out,
    size_t *used)
{
	size_t i, j, k, n = 0;
	uint32_t cp;
	uint8_t b, pass[FILTER_MAX];
	int wait;

	u->nfast = 0;
	u->base = out;
	*used = 0;

	if (u->held != 0) {
		n = put(u, u->held, out, &wait);
		if (wait)
			return 0;
		u->held = 0;
	}
	for (i = 0; i < len; i++) {
		b = in[i];
		if (u->need > 0) {
			if ((b & 0xc0) == 0x80) {
				u->cp = (u->cp << 6) | (b & 0x3f);
				if (--u->need > 0)
					continue;
				cp = u->cp;
			} else {
				/* cut short: show that, and take this again */
				u->need = 0;
				cp = 0xfffd;
				i--;
			}
		} else if (b < 0x80)
			cp = b;
		else if ((b & 0xe0) == 0xc0 && b >= 0xc2) {
			u->cp = b & 0x1f;
			u->need = 1;
			continue;
		} else if ((b & 0xf0) == 0xe0) {
			u->cp = b & 0x0f;
			u->need = 2;
			continue;
		} else if ((b & 0xf8) == 0xf0 && b <= 0xf4) {
			u->cp = b & 0x07;
			u->need = 3;
			continue;
		} else
			cp = 0xfffd;

		if (u->filter != NULL) {
			/* control functions are made of these alone */
			if (cp < 0x100) {
				k = filter_byte(u->filter, cp, pass);
				for (j = 0; j < k; j++)
					n += put(u, pass[j], out + n, &wait);
				continue;
			}
			if (filter_other(u->filter))
				continue;
		}
		n += put(u, cp, out + n, &wait);
		if (wait) {
			u->held = cp;
			i++;
			break;
		}
	}
	*used = i;
	return n;
}

/* A byte from the terminal as UTF-8; 8-bit controls become ESC and a letter. */
size_t
utf8_from_terminal(uint8_t b, uint8_t out[2])
{
	if (b < 0x80) {
		out[0] = b;
		return 1;
	}
	if (b < 0xa0) {
		out[0] = 0x1b;
		out[1] = b - 0x40;
	} else {
		out[0] = 0xc0 | (b >> 6);
		out[1] = 0x80 | (b & 0x3f);
	}
	return 2;
}
