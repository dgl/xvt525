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

#ifndef VT525_H
#define VT525_H

#include <stddef.h>
#include <stdint.h>

#define VT525_ROM_SIZE		0x80000
#define VT525_NVRAM_SIZE	2048
#define VT525_WIDTH		802
#define VT525_HEIGHT		480
#define VT525_PORTS		3
#define VT525_MAXLINES		64
#define VT525_MAXCOLS		132

struct mcs51;
struct vt525;

/*
 * A serial port as the host sees it.  rx is asked for the next byte for
 * the terminal whenever the line is free and the terminal has room; it
 * returns -1 if there is none.  tx is given each byte the terminal sends.
 */
/*
 * What is connected to a serial port.  rx is asked for the next character
 * to arrive, once a character time while the terminal has room, and
 * returns -1 if there is none; with VT525_RX_NOW added to a character it
 * arrives at once, not at the speed of the line.  tx is given each
 * character the terminal sends.
 */
#define VT525_RX_NOW	0x100

struct vt525_serial {
	int	(*rx)(void *);
	void	(*tx)(void *, uint8_t);
	void	*arg;
};

/* One character position, as the gate array holds it. */
struct vt525_cell {
	uint8_t	ch;		/* glyph number */
	uint8_t	attr;		/* bits 0-1: font */
	uint8_t	rend;		/* VT525_REND_* */
	uint8_t	color;		/* foreground << 4 | background */
	uint8_t	size;		/* VT525_SIZE_* */
	uint8_t	half;		/* right half of a double width character */
	uint8_t	page;		/* soft font: 32K page of RAM it is in, or 0 */
};

#define VT525_REND_INVISIBLE	0x08
#define VT525_REND_UNDERLINE	0x10
#define VT525_REND_REVERSE	0x20
#define VT525_REND_BLINK	0x40
#define VT525_REND_DIM		0x80

#define VT525_SIZE_DHEIGHT	0x01
#define VT525_SIZE_DWIDTH	0x02
#define VT525_SIZE_BOTTOM	0x04

/* One line of the display. */
struct vt525_line {
	uint8_t	row;		/* row of display memory shown here */
	uint8_t	attr;		/* VT525_LINE_* */
	int	y;		/* first scanline */
	int	height;		/* scanlines of it that show */
	int	skip;		/* scanlines of it above those, not shown */
};

#define VT525_LINE_SIDES	0x08
#define VT525_LINE_BELOW	0x10
#define VT525_LINE_ABOVE	0x20
#define VT525_LINE_WINDOW2	0x80

struct vt525_screen {
	int			nlines;
	int			columns;	/* 80 or 132 */
	int			cellwidth;	/* 10 or 6 pixels */
	int			cellheight;	/* scanlines to a row */
	struct vt525_line	lines[VT525_MAXLINES];
};

struct vt525	*vt525_new(const uint8_t *, size_t);
void		 vt525_free(struct vt525 *);
void		 vt525_reset(struct vt525 *);
void		 vt525_run(struct vt525 *, uint64_t);
uint64_t	 vt525_time(const struct vt525 *);
unsigned int	 vt525_idles(const struct vt525 *);
void		 vt525_noskip(struct vt525 *, int);
void		 vt525_mend(struct vt525 *, int);
void		 vt525_copy(struct vt525 *, const struct vt525 *);
int		 vt525_online(const struct vt525 *);

void		 vt525_serial(struct vt525 *, int, const struct vt525_serial *);
int		 vt525_key(struct vt525 *, uint8_t, int);
int		 vt525_leds(const struct vt525 *);
unsigned int	 vt525_bells(const struct vt525 *);
int		 vt525_session(const struct vt525 *);
size_t		 vt525_title(const struct vt525 *, int, char *, size_t);
int		 vt525_fkey_limit(const struct vt525 *, int);
int		 vt525_port(const struct vt525 *, int);
int		 vt525_size(const struct vt525 *, int, int *, int *);
int		 vt525_cellsize(const struct vt525 *, int, int *, int *);
int		 vt525_soft_used(const struct vt525 *, uint8_t [96]);
void		 vt525_speed(const struct vt525 *, int, int *, int *);

uint8_t		*vt525_nvram(struct vt525 *);
int		 vt525_nvram_dirty(struct vt525 *);

unsigned int	 vt525_generation(const struct vt525 *);
void		 vt525_render(const struct vt525 *, uint32_t *);
void		 vt525_screen(const struct vt525 *, struct vt525_screen *);
void		 vt525_cell(const struct vt525 *, int, int, struct vt525_cell *);
uint32_t	 vt525_unicode(const struct vt525_cell *);

/* For tests and debugging. */
void		 vt525_trace(struct vt525 *,
		    void (*)(void *, int, const struct mcs51 *), void *);
uint8_t		 vt525_peek(const struct vt525 *, uint32_t);
uint8_t		 vt525_iram(const struct vt525 *, uint8_t);
uint8_t		 vt525_reg(const struct vt525 *, uint8_t);
uint8_t		 vt525_palette(const struct vt525 *, uint8_t, int);

#endif /* VT525_H */
