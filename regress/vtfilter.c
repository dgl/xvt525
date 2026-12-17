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
 * Put standard input through xvt525's filter, for tests.  What comes out
 * is written as vtrun's -i takes it: every character as \xNN.  With an
 * argument it is not put through the filter but is written that way.
 */

#include <stdio.h>

#include "extern.h"

int
main(int argc, char *argv[])
{
	static struct filter f;
	uint8_t out[FILTER_MAX];
	size_t i, n;
	int c;

	(void)argv;
	while ((c = getchar()) != EOF) {
		if (argc > 1) {
			printf("\\x%02x", c);
			continue;
		}
		n = filter_byte(&f, c, out);
		for (i = 0; i < n; i++)
			printf("\\x%02x", out[i]);
	}
	putchar('\n');
	return 0;
}
