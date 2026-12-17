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
struct vt525_cell;

/* filter.c */
#define FILTER_MAX	64	/* most that one character can let through */

struct filter {
	int		state;
	int		drop;		/* in a control string left out */
	uint8_t		first;		/* least final of what is ignored */
	uint8_t		held[FILTER_MAX];
	size_t		len;
	size_t		intro;		/* how much of it is the introducer */
};

size_t	 filter_byte(struct filter *, uint8_t, uint8_t *);
size_t	 filter_bytes(struct filter *, const uint8_t *, size_t, uint8_t *);
int	 filter_other(struct filter *);

/* keymap.c */
#define KEY_ESCAPE	0xff	/* not a key of the terminal's: Escape */
void	 keymap_init(void *, uint8_t [256], int);

/* main.c */
void	 host_paste(const unsigned char *, size_t, int);
void	 host_key(int, uint8_t);

/* mux.c */
#define MUX_MAX		4
void	 mux_init(int);
void	 mux_keep(int);
int	 mux_enabled(void);
int	 mux_paused(void);
void	 mux_from_terminal(uint8_t);
void	 mux_tick(int64_t);
size_t	 mux_commands(uint8_t *, size_t);
int	 mux_credits(int);
size_t	 mux_data(int, const uint8_t *, size_t, uint8_t *);
void	 mux_closed(int);

/* pty.c */
pid_t	 pty_spawn(int *, char **, const char *, int, int, int);
void	 pty_speed(int, int, int);
void	 pty_size(int, int, int, int, int);

/* utf8.c */
#define UTF8_CHUNK	32	/* bytes translated at a time */
#define UTF8_NFAST	UTF8_CHUNK

struct utf8 {
	uint32_t	cp;
	int		need;
	int		designated;
	int		esc;		/* the last character was ESC */
	int		string;		/* in a control string */
	int		soft;		/* use the soft font */
	unsigned int	resets;		/* of it, when it was made G3 */
	struct filter	*filter;	/* what is sent goes through, or NULL */
	uint32_t	held;		/* a character waiting for a place */
	const uint8_t	*base;
	struct {
		size_t	start, len;
	}		fast[UTF8_NFAST];
	int		nfast;
};

#define SOFT_MAX	270	/* most bytes to show one character */
#define UTF8_EXPAND	(SOFT_MAX / 3)	/* most one byte of input can become */
#if FILTER_MAX > UTF8_EXPAND
#error "FILTER_MAX is more than UTF8_EXPAND"
#endif

size_t	 utf8_to_terminal(struct utf8 *, const uint8_t *, size_t, uint8_t *,
	    size_t *);
size_t	 utf8_from_terminal(uint8_t, uint8_t [2]);

/* font.c */
#define FONT_ROWS	16
void	 font_start(void);
int	 font_render(uint32_t, int, int, int, uint16_t *);

/* soft.c */
void	 soft_begin(struct vt525 *, int, int);
void	 soft_end(void);
void	 soft_reset(void);
unsigned int soft_resets(void);
int	 soft_ready(void);
size_t	 soft_put(uint32_t, int, int *, uint8_t *, size_t *, int *);
uint32_t soft_unicode(const struct vt525_cell *, int, int *);

/* x11.c */
void	 x_open(int, int, int);
int	 x_fd(void);
int	 x_keydown(void);
int	 x_events(struct vt525 *);
void	 x_draw(const struct vt525 *);
void	 x_title(const char *, const char *);
void	 x_bell(void);
int	 x_pending(void);

#endif /* EXTERN_H */
