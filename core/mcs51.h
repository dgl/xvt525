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

#ifndef MCS51_H
#define MCS51_H

#include <stdint.h>

/* Special function registers. */
#define SFR_P0		0x80
#define SFR_SP		0x81
#define SFR_DPL		0x82
#define SFR_DPH		0x83
#define SFR_PCON	0x87
#define SFR_TCON	0x88
#define SFR_TMOD	0x89
#define SFR_TL0		0x8a
#define SFR_TL1		0x8b
#define SFR_TH0		0x8c
#define SFR_TH1		0x8d
#define SFR_P1		0x90
#define SFR_SCON	0x98
#define SFR_SBUF	0x99
#define SFR_P2		0xa0
#define SFR_IE		0xa8
#define SFR_P3		0xb0
#define SFR_IP		0xb8
#define SFR_T2CON	0xc8
#define SFR_RCAP2L	0xca
#define SFR_RCAP2H	0xcb
#define SFR_TL2		0xcc
#define SFR_TH2		0xcd
#define SFR_PSW		0xd0
#define SFR_ACC		0xe0
#define SFR_B		0xf0

/* Input lines, as bits of mcs51.lines; set means asserted (pin low). */
#define MCS51_INT0	0
#define MCS51_INT1	1

struct mcs51;

struct mcs51_bus {
	uint8_t	(*xread)(void *, uint16_t);
	void	(*xwrite)(void *, uint16_t, uint8_t);
	uint8_t	(*pins)(void *, int);			/* levels at a port */
	void	(*port)(void *, int, uint8_t);		/* port latch written */
	void	(*trace)(void *, const struct mcs51 *);	/* may be NULL */
};

struct mcs51 {
	const uint8_t		*code;		/* 64K of program memory */
	const struct mcs51_bus	*bus;
	void			*arg;
	uint8_t			 iram[256];
	uint8_t			 sfr[128];
	uint16_t		 pc;
	uint8_t			 lines;
	uint8_t			 irq_active;	/* priority levels in service */
	uint8_t			 irq_delayed;
	int8_t			 irq_prio;
	uint8_t			 t0_pulses;
	uint8_t			 t1_pulses;
	uint8_t			 noticed;	/* see mcs51_steady() */
};

void	 mcs51_reset(struct mcs51 *);
int	 mcs51_step(struct mcs51 *);
void	 mcs51_set_line(struct mcs51 *, int, int);
void	 mcs51_t0_pulse(struct mcs51 *);
uint8_t	 mcs51_psw(const struct mcs51 *);
int	 mcs51_steady(const struct mcs51 *, unsigned long *);
void	 mcs51_t0_add(struct mcs51 *, unsigned long);

#endif /* MCS51_H */
