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

#ifndef EXTERN_H
#define EXTERN_H

#include <sys/types.h>

#include <stddef.h>
#include <stdint.h>

struct vt525;

/* keymap.c */
void	 keymap_init(void *, uint8_t [256]);

/* main.c */
void	 host_paste(const unsigned char *, size_t, int);

/* pty.c */
pid_t	 pty_spawn(int *, char **, const char *);

/* utf8.c */
struct utf8 {
	uint32_t	cp;
	int		need;
	int		designated;
};

#define UTF8_EXPAND	5	/* most bytes one byte of input can become */

size_t	 utf8_to_terminal(struct utf8 *, const uint8_t *, size_t, uint8_t *);
size_t	 utf8_from_terminal(uint8_t, uint8_t [2]);

/* x11.c */
void	 x_open(int);
int	 x_fd(void);
int	 x_events(struct vt525 *);
void	 x_draw(const struct vt525 *);
void	 x_title(const char *, const char *);
void	 x_bell(void);
int	 x_pending(void);

#endif /* EXTERN_H */
