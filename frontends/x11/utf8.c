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
 * line drawing and technical symbols.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "extern.h"

/* What to do with a character; U_SET and up are a set to take it from. */
enum { U_DROP, U_CHAR, U_WIDE, U_SET };

struct utf8map {
	uint32_t	first;
	uint32_t	last;
	uint8_t		kind;
	uint8_t		ch;
};

#include "utf8tab.h"

static int	compare(const void *, const void *);
static size_t	put(struct utf8 *, uint32_t, uint8_t *);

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

/* One character for the terminal; at most UTF8_EXPAND bytes. */
static size_t
put(struct utf8 *u, uint32_t cp, uint8_t *out)
{
	const struct utf8map *m;
	const char *p;
	size_t n = 0;

	if (cp < 0x100) {
		/* anything may have changed the character sets */
		u->designated = 0;
		out[0] = cp;
		return 1;
	}
	m = bsearch(&cp, utf8tab, sizeof(utf8tab) / sizeof(utf8tab[0]),
	    sizeof(utf8tab[0]), compare);
	if (m == NULL) {
		u->designated = 0;
		out[0] = '?';
		return 1;
	}
	switch (m->kind) {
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
		if (u->designated != m->kind) {
			out[n++] = 0x1b;
			for (p = utf8sets[m->kind - U_SET]; *p != '\0'; p++)
				out[n++] = *p;
			u->designated = m->kind;
		}
		out[n++] = 0x1b;
		out[n++] = 'O';
		out[n++] = m->ch;
		return n;
	}
}

/*
 * UTF-8 from a program to bytes for the terminal.  out must have room for
 * UTF8_EXPAND bytes for each byte of input.
 */
size_t
utf8_to_terminal(struct utf8 *u, const uint8_t *in, size_t len, uint8_t *out)
{
	size_t i, n = 0;
	uint8_t b;

	for (i = 0; i < len; i++) {
		b = in[i];
		if (u->need > 0) {
			if ((b & 0xc0) == 0x80) {
				u->cp = (u->cp << 6) | (b & 0x3f);
				if (--u->need == 0)
					n += put(u, u->cp, out + n);
				continue;
			}
			/* cut short: show that, then take this byte anew */
			u->need = 0;
			n += put(u, 0xfffd, out + n);
		}
		if (b < 0x80)
			n += put(u, b, out + n);
		else if ((b & 0xe0) == 0xc0 && b >= 0xc2) {
			u->cp = b & 0x1f;
			u->need = 1;
		} else if ((b & 0xf0) == 0xe0) {
			u->cp = b & 0x0f;
			u->need = 2;
		} else if ((b & 0xf8) == 0xf0 && b <= 0xf4) {
			u->cp = b & 0x07;
			u->need = 3;
		} else
			n += put(u, 0xfffd, out + n);
	}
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
