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
 * DEC LK411 keyboard, at the level of the bytes on its PS/2 lines.
 *
 * It works in scan code set 3: each key has one code, sent when the key
 * goes down and, after F0h, when it comes up.  The terminal turns off the
 * keyboard's own repeat (F8h) and repeats keys itself, so repeat is not
 * implemented here.
 *
 * What an LK411 answers to AFh and its second identification byte are not
 * known; the terminal only needs AFh not to be answered with FEh.
 */

#include <stdint.h>
#include <string.h>

#include "lk411.h"

static void	put(struct lk411 *, uint8_t);
static void	defaults(struct lk411 *);

static void
put(struct lk411 *k, uint8_t b)
{
	unsigned int next = (k->head + 1) % LK411_QUEUE;

	if (next == k->tail)
		return;
	k->queue[k->head] = b;
	k->head = next;
}

static void
defaults(struct lk411 *k)
{
	k->leds = 0;
	k->rate = 0x2b;
	k->make_break = 1;
}

void
lk411_reset(struct lk411 *k)
{
	memset(k, 0, sizeof(*k));
	defaults(k);
}

/* The power-on test has finished. */
void
lk411_selftest(struct lk411 *k)
{
	put(k, 0xaa);
	memset(k->down, 0, sizeof(k->down));
	k->scanning = 1;
}

/* Next byte for the host, or -1. */
int
lk411_get(struct lk411 *k)
{
	uint8_t b;

	if (k->head == k->tail)
		return -1;
	b = k->queue[k->tail];
	k->tail = (k->tail + 1) % LK411_QUEUE;
	if (b != 0xfe)
		k->last = b;
	return b;
}

/* The host cut the last byte short; send it again. */
void
lk411_unget(struct lk411 *k)
{
	k->tail = (k->tail + LK411_QUEUE - 1) % LK411_QUEUE;
}

/* A byte from the host.  Returns 1 if the keyboard is to reset itself. */
int
lk411_command(struct lk411 *k, uint8_t b)
{
	uint8_t pending = k->pending;

	k->pending = 0;
	if (pending != 0 && b < 0x80) {
		switch (pending) {
		case 0xed:
			k->leds = b;
			break;
		case 0xf3:
			k->rate = b;
			break;
		}
		put(k, 0xfa);
		if (pending == 0xf0 && b == 0)
			put(k, 3);
		return 0;
	}

	switch (b) {
	case 0xaf:
		put(k, 0xfa);
		break;
	case 0xed:		/* set indicators */
	case 0xf0:		/* select scan code set */
	case 0xf3:		/* set repeat rate and delay */
		k->pending = b;
		put(k, 0xfa);
		break;
	case 0xee:		/* echo */
		put(k, 0xee);
		break;
	case 0xf2:		/* identify */
		put(k, 0xfa);
		put(k, 0xab);
		put(k, 0x83);
		break;
	case 0xf4:		/* enable */
		memset(k->down, 0, sizeof(k->down));
		k->scanning = 1;
		put(k, 0xfa);
		break;
	case 0xf5:		/* defaults, disable */
		defaults(k);
		k->scanning = 0;
		put(k, 0xfa);
		break;
	case 0xf6:		/* defaults */
		defaults(k);
		put(k, 0xfa);
		break;
	case 0xf7:		/* all keys repeat */
	case 0xf9:		/* all keys make only */
		k->make_break = 0;
		put(k, 0xfa);
		break;
	case 0xf8:		/* all keys make and break */
	case 0xfa:		/* all keys make, break and repeat */
		k->make_break = 1;
		put(k, 0xfa);
		break;
	case 0xfe:		/* resend */
		put(k, k->last);
		break;
	case 0xff:		/* reset */
		defaults(k);
		k->head = k->tail = 0;
		k->scanning = 0;
		put(k, 0xfa);
		return 1;
	default:
		put(k, 0xfe);
		break;
	}
	return 0;
}

/* Returns whether the key was not already as it is now said to be. */
int
lk411_key(struct lk411 *k, uint8_t code, int down)
{
	uint8_t mask = 1 << (code & 7);

	if (!k->scanning || code == 0 || code > 0x84)
		return 0;
	if (down) {
		if (k->down[code >> 3] & mask)
			return 0;
		k->down[code >> 3] |= mask;
		put(k, code);
	} else {
		if (!(k->down[code >> 3] & mask))
			return 0;
		k->down[code >> 3] &= ~mask;
		if (k->make_break) {
			put(k, 0xf0);
			put(k, code);
		}
	}
	return 1;
}
