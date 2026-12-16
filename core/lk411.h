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

#ifndef LK411_H
#define LK411_H

#include <stdint.h>

#define LK411_QUEUE	32

struct lk411 {
	uint8_t		queue[LK411_QUEUE];
	unsigned int	head;
	unsigned int	tail;
	uint8_t		last;		/* last byte sent, for resend */
	uint8_t		pending;	/* command awaiting its parameter */
	uint8_t		leds;
	uint8_t		rate;
	int		scanning;
	int		make_break;
	uint8_t		down[32];
};

void	lk411_reset(struct lk411 *);
void	lk411_selftest(struct lk411 *);
int	lk411_command(struct lk411 *, uint8_t);
void	lk411_key(struct lk411 *, uint8_t, int);
int	lk411_get(struct lk411 *);
void	lk411_unget(struct lk411 *);

#endif /* LK411_H */
