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
 * Intel 80C32 interpreter.
 *
 * Interrupts are polled between instructions.  A flag raised in the last
 * machine cycle of an instruction is seen one instruction later, and RETI
 * or a write to IE or IP holds off every source for one instruction.  The
 * serial port is not implemented beyond its registers.
 *
 * MAME's 8051 core (src/devices/cpu/mcs51, BSD-3-Clause, by Steve Ellenoff,
 * Manuel Abadia and Couriersud) was read as a reference for how the timers
 * and interrupts behave, and this was checked against it by running ROMs
 * of random instructions through both.  The table of machine cycles has
 * the same values as MAME's.
 */

#include <stdint.h>
#include <string.h>

#include "mcs51.h"

#define S(a)		c->sfr[(a) & 0x7f]
#define ACC		S(SFR_ACC)
#define PSW		S(SFR_PSW)

#define PSW_CY		0x80
#define PSW_AC		0x40
#define PSW_OV		0x04

#define TCON_IT0	0x01
#define TCON_IE0	0x02
#define TCON_IT1	0x04
#define TCON_IE1	0x08
#define TCON_TR0	0x10
#define TCON_TF0	0x20
#define TCON_TR1	0x40
#define TCON_TF1	0x80

#define T2CON_CPRL2	0x01
#define T2CON_CT2	0x02
#define T2CON_TR2	0x04
#define T2CON_TCLK	0x10
#define T2CON_RCLK	0x20
#define T2CON_EXF2	0x40
#define T2CON_TF2	0x80

#define PCON_IDL	0x01
#define PCON_PD		0x02

#define NSOURCES	6

static const uint8_t cycles[256] = {
	1, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 2, 2, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 2, 2, 4, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 1, 2, 4, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 1, 1, 1, 2, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2,
	2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1
};

static uint8_t	sfr_read(struct mcs51 *, uint8_t, int);
static void	sfr_write(struct mcs51 *, uint8_t, uint8_t);
static uint8_t	direct_read(struct mcs51 *, uint8_t, int);
static void	direct_write(struct mcs51 *, uint8_t, uint8_t);
static int	bit_read(struct mcs51 *, uint8_t, int);
static void	bit_write(struct mcs51 *, uint8_t, int);
static uint8_t	fetch(struct mcs51 *);
static void	push(struct mcs51 *, uint8_t);
static uint8_t	pop(struct mcs51 *);
static void	set_flag(struct mcs51 *, uint8_t, int);
static void	add(struct mcs51 *, uint8_t, int);
static void	sub(struct mcs51 *, uint8_t, int);
static void	jump_rel(struct mcs51 *, uint8_t);
static int	timer_running(const struct mcs51 *, int);
static void	timers(struct mcs51 *);
static uint8_t	pending(const struct mcs51 *);
static int	interrupts(struct mcs51 *);
static void	execute(struct mcs51 *, uint8_t);

void
mcs51_reset(struct mcs51 *c)
{
	int i;

	memset(c->sfr, 0, sizeof(c->sfr));
	c->pc = 0;
	c->lines = 0;
	c->irq_active = 0;
	c->irq_delayed = 0;
	c->irq_prio = -1;
	c->t0_pulses = 0;
	c->t1_pulses = 0;
	S(SFR_SP) = 7;
	for (i = 3; i >= 0; i--)
		sfr_write(c, SFR_P0 + i * 0x10, 0xff);
}

/* PSW with the parity flag, which is not kept up to date in the register. */
uint8_t
mcs51_psw(const struct mcs51 *c)
{
	uint8_t a = c->sfr[SFR_ACC & 0x7f];

	a ^= a >> 4;
	a ^= a >> 2;
	a ^= a >> 1;
	return (c->sfr[SFR_PSW & 0x7f] & 0xfe) | (a & 1);
}

void
mcs51_set_line(struct mcs51 *c, int line, int asserted)
{
	uint8_t bit = 1 << line;
	uint8_t edge = line == MCS51_INT0 ? TCON_IT0 : TCON_IT1;
	uint8_t flag = line == MCS51_INT0 ? TCON_IE0 : TCON_IE1;

	if (asserted) {
		if (!(S(SFR_TCON) & edge) || !(c->lines & bit))
			S(SFR_TCON) |= flag;
		c->lines |= bit;
	} else {
		if (!(S(SFR_TCON) & edge))
			S(SFR_TCON) &= ~flag;
		c->lines &= ~bit;
	}
}

/* One falling edge on the T0 pin. */
void
mcs51_t0_pulse(struct mcs51 *c)
{
	if (timer_running(c, 0) && c->t0_pulses < 0xff)
		c->t0_pulses++;
}

/*
 * For passing over a loop that waits for an interrupt.  The caller sets
 * noticed to 0 and looks at it later: it is set when the program was
 * interrupted, read a timer, or had a timer overflow, all of which make
 * time matter to what it does.
 *
 * mcs51_steady() says whether, with no instructions run, nothing would
 * change but the count of pulses on T0, and how many of those there may be
 * before that timer overflows.  mcs51_t0_add() then counts that many or
 * fewer at once.
 */
int
mcs51_steady(const struct mcs51 *c, unsigned long *room)
{
	uint8_t tmod = c->sfr[SFR_TMOD & 0x7f], tcon = c->sfr[SFR_TCON & 0x7f];
	uint8_t t2con = c->sfr[SFR_T2CON & 0x7f];
	unsigned long left;

	if (c->sfr[SFR_PCON & 0x7f] & (PCON_IDL | PCON_PD))
		return 0;
	/* timers that count machine cycles */
	if ((t2con & (T2CON_TR2 | T2CON_CT2)) == T2CON_TR2)
		return 0;
	if (tcon & TCON_TR1) {
		if ((tmod & 0x03) == 3)
			return 0;
		if (!(tmod & 0x40) && (tmod & 0x30) != 0x30)
			return 0;
	}
	*room = ~0UL;
	if (!(tcon & TCON_TR0))
		return 1;
	if (!(tmod & 0x04) || (tmod & 0x08))
		return 0;
	switch (tmod & 0x03) {
	case 0:
		left = 0x2000 - ((c->sfr[SFR_TH0 & 0x7f] << 5) |
		    (c->sfr[SFR_TL0 & 0x7f] & 0x1f));
		break;
	case 1:
		left = 0x10000 - ((c->sfr[SFR_TH0 & 0x7f] << 8) |
		    c->sfr[SFR_TL0 & 0x7f]);
		break;
	default:
		left = 0x100 - c->sfr[SFR_TL0 & 0x7f];
		break;
	}
	/* a pulse already seen may be about to overflow it */
	if (left <= c->t0_pulses)
		return 0;
	*room = left - c->t0_pulses - 1;
	return 1;
}

void
mcs51_t0_add(struct mcs51 *c, unsigned long n)
{
	switch (c->sfr[SFR_TMOD & 0x7f] & 0x03) {
	case 0:
		n += (c->sfr[SFR_TH0 & 0x7f] << 5) |
		    (c->sfr[SFR_TL0 & 0x7f] & 0x1f);
		c->sfr[SFR_TH0 & 0x7f] = n >> 5;
		c->sfr[SFR_TL0 & 0x7f] = n & 0x1f;
		break;
	case 1:
		n += (c->sfr[SFR_TH0 & 0x7f] << 8) | c->sfr[SFR_TL0 & 0x7f];
		c->sfr[SFR_TH0 & 0x7f] = n >> 8;
		c->sfr[SFR_TL0 & 0x7f] = n;
		break;
	default:
		c->sfr[SFR_TL0 & 0x7f] += n;
		break;
	}
}

static uint8_t
sfr_read(struct mcs51 *c, uint8_t addr, int rmw)
{
	uint8_t v;

	switch (addr) {
	case SFR_TL0:
	case SFR_TH0:
	case SFR_TL1:
	case SFR_TH1:
	case SFR_TL2:
	case SFR_TH2:
		c->noticed = 1;
		return S(addr);
	case SFR_P0:
	case SFR_P1:
	case SFR_P2:
		if (rmw)
			return S(addr);
		return S(addr) & c->bus->pins(c->arg, (addr - SFR_P0) >> 4);
	case SFR_P3:
		if (rmw)
			return S(addr);
		v = S(addr) & c->bus->pins(c->arg, 3);
		if (c->lines & (1 << MCS51_INT0))
			v &= ~0x04;
		if (c->lines & (1 << MCS51_INT1))
			v &= ~0x08;
		return v;
	case SFR_PSW:
		return mcs51_psw(c);
	default:
		return S(addr);
	}
}

static void
sfr_write(struct mcs51 *c, uint8_t addr, uint8_t v)
{
	S(addr) = v;
	switch (addr) {
	case SFR_P0:
	case SFR_P1:
	case SFR_P2:
	case SFR_P3:
		c->bus->port(c->arg, (addr - SFR_P0) >> 4, v);
		break;
	case SFR_IE:
	case SFR_IP:
		c->irq_delayed = 0xff;
		break;
	}
}

static uint8_t
direct_read(struct mcs51 *c, uint8_t addr, int rmw)
{
	if (addr < 0x80)
		return c->iram[addr];
	return sfr_read(c, addr, rmw);
}

static void
direct_write(struct mcs51 *c, uint8_t addr, uint8_t v)
{
	if (addr < 0x80)
		c->iram[addr] = v;
	else
		sfr_write(c, addr, v);
}

static int
bit_read(struct mcs51 *c, uint8_t bit, int rmw)
{
	uint8_t v;

	if (bit < 0x80)
		v = c->iram[0x20 + (bit >> 3)];
	else
		v = sfr_read(c, bit & 0xf8, rmw);
	return (v >> (bit & 7)) & 1;
}

static void
bit_write(struct mcs51 *c, uint8_t bit, int set)
{
	uint8_t addr, mask = 1 << (bit & 7);
	uint8_t v;

	addr = bit < 0x80 ? 0x20 + (bit >> 3) : (bit & 0xf8);
	v = direct_read(c, addr, 1);
	direct_write(c, addr, set ? (v | mask) : (v & ~mask));
}

static uint8_t
fetch(struct mcs51 *c)
{
	return c->code[c->pc++];
}

static void
push(struct mcs51 *c, uint8_t v)
{
	c->iram[++S(SFR_SP)] = v;
}

static uint8_t
pop(struct mcs51 *c)
{
	return c->iram[S(SFR_SP)--];
}

static void
set_flag(struct mcs51 *c, uint8_t flag, int set)
{
	if (set)
		PSW |= flag;
	else
		PSW &= ~flag;
}

static void
add(struct mcs51 *c, uint8_t v, int cin)
{
	unsigned int a = ACC;
	unsigned int r = a + v + cin;
	int c6 = ((a & 0x7f) + (v & 0x7f) + cin) > 0x7f;

	set_flag(c, PSW_CY, r > 0xff);
	set_flag(c, PSW_AC, ((a & 0x0f) + (v & 0x0f) + cin) > 0x0f);
	set_flag(c, PSW_OV, c6 != (r > 0xff));
	ACC = r;
}

static void
sub(struct mcs51 *c, uint8_t v, int cin)
{
	int a = ACC;
	int r = a - v - cin;
	int b6 = ((a & 0x7f) - (v & 0x7f) - cin) < 0;

	set_flag(c, PSW_CY, r < 0);
	set_flag(c, PSW_AC, ((a & 0x0f) - (v & 0x0f) - cin) < 0);
	set_flag(c, PSW_OV, b6 != (r < 0));
	ACC = r;
}

static void
jump_rel(struct mcs51 *c, uint8_t off)
{
	c->pc += (int8_t)off;
}

static int
timer_running(const struct mcs51 *c, int timer)
{
	uint8_t tcon = c->sfr[SFR_TCON & 0x7f];
	uint8_t tmod = c->sfr[SFR_TMOD & 0x7f] >> (timer ? 4 : 0);

	if (!(tcon & (timer ? TCON_TR1 : TCON_TR0)))
		return 0;
	/* GATE: count only while the INTn pin is high. */
	if ((tmod & 0x08) && (c->lines & (1 << (timer ? MCS51_INT1 : MCS51_INT0))))
		return 0;
	return 1;
}

/* Advance the timers by one machine cycle. */
static void
timers(struct mcs51 *c)
{
	uint8_t tmod = S(SFR_TMOD);
	int mode0 = tmod & 3, mode1 = (tmod >> 4) & 3;
	unsigned int n, delta;

	if (S(SFR_TCON) & TCON_TR0) {
		delta = (tmod & 0x04) ? c->t0_pulses : 1;
		c->t0_pulses = 0;
		if (!timer_running(c, 0))
			delta = 0;
		switch (mode0) {
		case 0:
			n = ((S(SFR_TH0) << 5) | (S(SFR_TL0) & 0x1f)) + delta;
			if (n > 0x1fff)
				S(SFR_TCON) |= TCON_TF0;
			S(SFR_TH0) = n >> 5;
			S(SFR_TL0) = n & 0x1f;
			break;
		case 1:
			n = ((S(SFR_TH0) << 8) | S(SFR_TL0)) + delta;
			if (n > 0xffff)
				S(SFR_TCON) |= TCON_TF0;
			S(SFR_TH0) = n >> 8;
			S(SFR_TL0) = n;
			break;
		case 2:
			n = S(SFR_TL0) + delta;
			if (n > 0xff) {
				S(SFR_TCON) |= TCON_TF0;
				n += S(SFR_TH0);
			}
			S(SFR_TL0) = n;
			break;
		case 3:
			n = S(SFR_TL0) + delta;
			if (n > 0xff)
				S(SFR_TCON) |= TCON_TF0;
			S(SFR_TL0) = n;
			break;
		}
	}

	if (mode0 == 3) {
		/* TH0 is a second timer run by TR1; timer 1 runs freely. */
		if (S(SFR_TCON) & TCON_TR1) {
			n = S(SFR_TH0) + 1;
			if (n > 0xff)
				S(SFR_TCON) |= TCON_TF1;
			S(SFR_TH0) = n;
		}
		delta = (mode1 == 3) ? 0 : 1;
	} else if (S(SFR_TCON) & TCON_TR1) {
		delta = (tmod & 0x40) ? c->t1_pulses : 1;
		c->t1_pulses = 0;
		if (!timer_running(c, 1))
			delta = 0;
	} else
		delta = 0;

	if (delta != 0) {
		int overflow = 0;

		switch (mode1) {
		case 0:
			n = ((S(SFR_TH1) << 5) | (S(SFR_TL1) & 0x1f)) + delta;
			overflow = n > 0x1fff;
			S(SFR_TH1) = n >> 5;
			S(SFR_TL1) = n & 0x1f;
			break;
		case 1:
			n = ((S(SFR_TH1) << 8) | S(SFR_TL1)) + delta;
			overflow = n > 0xffff;
			S(SFR_TH1) = n >> 8;
			S(SFR_TL1) = n;
			break;
		case 2:
			n = S(SFR_TL1) + delta;
			overflow = n > 0xff;
			if (overflow)
				n += S(SFR_TH1);
			S(SFR_TL1) = n;
			break;
		}
		if (overflow && mode0 != 3)
			S(SFR_TCON) |= TCON_TF1;
	}

	if ((S(SFR_T2CON) & (T2CON_TR2 | T2CON_CT2)) == T2CON_TR2) {
		n = ((S(SFR_TH2) << 8) | S(SFR_TL2)) + 1;
		if (n > 0xffff) {
			if (!(S(SFR_T2CON) & (T2CON_RCLK | T2CON_TCLK)))
				S(SFR_T2CON) |= T2CON_TF2;
			if (!(S(SFR_T2CON) & T2CON_CPRL2) ||
			    (S(SFR_T2CON) & (T2CON_RCLK | T2CON_TCLK)))
				n = (S(SFR_RCAP2H) << 8) | S(SFR_RCAP2L);
		}
		S(SFR_TH2) = n >> 8;
		S(SFR_TL2) = n;
	}
}

/* Interrupt request flags, one bit for each source in vector order. */
static uint8_t
pending(const struct mcs51 *c)
{
	uint8_t tcon = c->sfr[SFR_TCON & 0x7f];
	uint8_t r = 0;

	if (tcon & TCON_IE0)
		r |= 0x01;
	if (tcon & TCON_TF0)
		r |= 0x02;
	if (tcon & TCON_IE1)
		r |= 0x04;
	if (tcon & TCON_TF1)
		r |= 0x08;
	if (c->sfr[SFR_SCON & 0x7f] & 0x03)
		r |= 0x10;
	if (c->sfr[SFR_T2CON & 0x7f] & (T2CON_TF2 | T2CON_EXF2))
		r |= 0x20;
	return r;
}

/* Enter an interrupt if one is due; returns the machine cycles used. */
static int
interrupts(struct mcs51 *c)
{
	uint8_t ints;
	int i, source = 0, prio = -1;

	ints = pending(c);
	if (S(SFR_IE) & 0x80)
		ints &= S(SFR_IE);
	else
		ints = 0;
	ints &= ~c->irq_delayed;
	c->irq_delayed = 0;
	if (ints == 0)
		return 0;

	S(SFR_PCON) &= ~PCON_IDL;

	for (i = 0; i < NSOURCES; i++) {
		int p;

		if (!(ints & (1 << i)))
			continue;
		p = (S(SFR_IP) >> i) & 1;
		if (p > prio) {
			prio = p;
			source = i;
		}
	}
	if (c->irq_active != 0 && prio <= c->irq_prio)
		return 0;

	c->noticed = 1;
	push(c, c->pc);
	push(c, c->pc >> 8);
	c->pc = (source << 3) | 3;
	c->irq_prio = prio;
	c->irq_active |= 1 << prio;

	switch (source) {
	case 0:
		if (S(SFR_TCON) & TCON_IT0)
			S(SFR_TCON) &= ~TCON_IE0;
		break;
	case 1:
		S(SFR_TCON) &= ~TCON_TF0;
		break;
	case 2:
		if (S(SFR_TCON) & TCON_IT1)
			S(SFR_TCON) &= ~TCON_IE1;
		break;
	case 3:
		S(SFR_TCON) &= ~TCON_TF1;
		break;
	}
	return 2;
}

/* Run one instruction; returns the machine cycles it took. */
int
mcs51_step(struct mcs51 *c)
{
	uint8_t before, flags, op;
	int i, n;

	n = interrupts(c);

	if (S(SFR_PCON) & (PCON_IDL | PCON_PD))
		n++;
	else {
		if (c->bus->trace != NULL)
			c->bus->trace(c->arg, c);
		op = fetch(c);
		n += cycles[op];
		execute(c, op);
	}

	flags = pending(c);
	for (i = n; i > 1; i--)
		timers(c);
	before = pending(c);
	timers(c);
	c->irq_delayed |= pending(c) & ~before;
	if (pending(c) != flags)
		c->noticed = 1;

	return n;
}

static void
execute(struct mcs51 *c, uint8_t op)
{
	uint8_t *reg = &c->iram[PSW & 0x18];
	uint8_t a, b, v;
	uint16_t addr;
	unsigned int n;
	int cy;

	/* The regular part of the map: operand selected by the low nibble. */
	if ((op & 0x0f) >= 4) {
		int mode = op & 0x0f;
		uint8_t daddr = 0;

		/* Instructions whose operand is not read first. */
		switch (op & 0xf0) {
		case 0x70:			/* MOV x,#imm */
			if (mode == 4)
				ACC = fetch(c);
			else if (mode == 5) {
				daddr = fetch(c);
				direct_write(c, daddr, fetch(c));
			} else if (mode < 8)
				c->iram[reg[mode & 1]] = fetch(c);
			else
				reg[mode & 7] = fetch(c);
			return;
		case 0x80:
			if (mode == 4) {	/* DIV AB */
				a = ACC;
				b = S(SFR_B);
				set_flag(c, PSW_CY, 0);
				if (b == 0)
					set_flag(c, PSW_OV, 1);
				else {
					set_flag(c, PSW_OV, 0);
					ACC = a / b;
					S(SFR_B) = a % b;
				}
			} else if (mode == 5) {	/* MOV dir,dir */
				v = direct_read(c, fetch(c), 0);
				direct_write(c, fetch(c), v);
			} else {		/* MOV dir,@Ri / MOV dir,Rn */
				daddr = fetch(c);
				if (mode < 8)
					v = c->iram[reg[mode & 1]];
				else
					v = reg[mode & 7];
				direct_write(c, daddr, v);
			}
			return;
		case 0xa0:
			if (mode == 4) {	/* MUL AB */
				n = ACC * S(SFR_B);
				ACC = n;
				S(SFR_B) = n >> 8;
				set_flag(c, PSW_CY, 0);
				set_flag(c, PSW_OV, n > 0xff);
			} else if (mode == 5) {
				;		/* undefined */
			} else {		/* MOV @Ri,dir / MOV Rn,dir */
				v = direct_read(c, fetch(c), 0);
				if (mode < 8)
					c->iram[reg[mode & 1]] = v;
				else
					reg[mode & 7] = v;
			}
			return;
		case 0xb0:			/* CJNE */
			if (mode == 4) {
				a = ACC;
				b = fetch(c);
			} else if (mode == 5) {
				a = ACC;
				b = direct_read(c, fetch(c), 0);
			} else if (mode < 8) {
				a = c->iram[reg[mode & 1]];
				b = fetch(c);
			} else {
				a = reg[mode & 7];
				b = fetch(c);
			}
			v = fetch(c);
			set_flag(c, PSW_CY, a < b);
			if (a != b)
				jump_rel(c, v);
			return;
		case 0xf0:
			if (mode == 4)		/* CPL A */
				ACC = ~ACC;
			else if (mode == 5)	/* MOV dir,A */
				direct_write(c, fetch(c), ACC);
			else if (mode < 8)
				c->iram[reg[mode & 1]] = ACC;
			else
				reg[mode & 7] = ACC;
			return;
		}

		/* Accumulator-only forms in column 4. */
		if (mode == 4) {
			switch (op) {
			case 0x04:
				ACC++;
				return;
			case 0x14:
				ACC--;
				return;
			case 0xc4:
				ACC = (ACC << 4) | (ACC >> 4);
				return;
			case 0xd4:		/* DA A */
				n = ACC;
				if ((PSW & PSW_AC) || (n & 0x0f) > 9)
					n += 0x06;
				if ((PSW & PSW_CY) || (n & 0xf0) > 0x90 ||
				    n > 0xff)
					n += 0x60;
				ACC = n;
				if (n > 0xff)
					PSW |= PSW_CY;
				return;
			case 0xe4:
				ACC = 0;
				return;
			}
			v = fetch(c);		/* immediate operand */
		} else if (mode == 5) {
			int rmw = op == 0x05 || op == 0x15 || op == 0xd5;

			daddr = fetch(c);
			v = direct_read(c, daddr, rmw);
		} else if (mode < 8)
			v = c->iram[reg[mode & 1]];
		else
			v = reg[mode & 7];

#define PUT(x) do {						\
	if (mode == 5)						\
		direct_write(c, daddr, (x));			\
	else if (mode < 8)					\
		c->iram[reg[mode & 1]] = (x);			\
	else							\
		reg[mode & 7] = (x);				\
} while (0)

		switch (op & 0xf0) {
		case 0x00:
			PUT(v + 1);
			break;
		case 0x10:
			PUT(v - 1);
			break;
		case 0x20:
			add(c, v, 0);
			break;
		case 0x30:
			add(c, v, (PSW & PSW_CY) != 0);
			break;
		case 0x40:
			ACC |= v;
			break;
		case 0x50:
			ACC &= v;
			break;
		case 0x60:
			ACC ^= v;
			break;
		case 0x90:
			sub(c, v, (PSW & PSW_CY) != 0);
			break;
		case 0xc0:			/* XCH */
			a = ACC;
			ACC = v;
			PUT(a);
			break;
		case 0xd0:
			if (mode == 6 || mode == 7) {	/* XCHD */
				a = ACC;
				ACC = (a & 0xf0) | (v & 0x0f);
				PUT((v & 0xf0) | (a & 0x0f));
			} else {		/* DJNZ */
				b = fetch(c);
				v--;
				PUT(v);
				if (v != 0)
					jump_rel(c, b);
			}
			break;
		case 0xe0:
			ACC = v;
			break;
		}
#undef PUT
		return;
	}

	if ((op & 0x0f) == 1) {			/* AJMP, ACALL */
		addr = fetch(c);
		if (op & 0x10) {
			push(c, c->pc);
			push(c, c->pc >> 8);
		}
		c->pc = (c->pc & 0xf800) | ((op & 0xe0) << 3) | addr;
		return;
	}

	switch (op) {
	case 0x00:				/* NOP */
		break;
	case 0x10:				/* JBC bit,rel */
		a = fetch(c);
		b = fetch(c);
		if (bit_read(c, a, 1)) {
			bit_write(c, a, 0);
			jump_rel(c, b);
		}
		break;
	case 0x20:				/* JB bit,rel */
		a = fetch(c);
		b = fetch(c);
		if (bit_read(c, a, 0))
			jump_rel(c, b);
		break;
	case 0x30:				/* JNB bit,rel */
		a = fetch(c);
		b = fetch(c);
		if (!bit_read(c, a, 0))
			jump_rel(c, b);
		break;
	case 0x40:				/* JC */
		b = fetch(c);
		if (PSW & PSW_CY)
			jump_rel(c, b);
		break;
	case 0x50:				/* JNC */
		b = fetch(c);
		if (!(PSW & PSW_CY))
			jump_rel(c, b);
		break;
	case 0x60:				/* JZ */
		b = fetch(c);
		if (ACC == 0)
			jump_rel(c, b);
		break;
	case 0x70:				/* JNZ */
		b = fetch(c);
		if (ACC != 0)
			jump_rel(c, b);
		break;
	case 0x80:				/* SJMP */
		b = fetch(c);
		jump_rel(c, b);
		break;
	case 0x90:				/* MOV DPTR,#imm16 */
		S(SFR_DPH) = fetch(c);
		S(SFR_DPL) = fetch(c);
		break;
	case 0xa0:				/* ORL C,/bit */
		if (!bit_read(c, fetch(c), 0))
			PSW |= PSW_CY;
		break;
	case 0xb0:				/* ANL C,/bit */
		if (bit_read(c, fetch(c), 0))
			PSW &= ~PSW_CY;
		break;
	case 0xc0:				/* PUSH dir */
		push(c, direct_read(c, fetch(c), 0));
		break;
	case 0xd0:				/* POP dir */
		a = fetch(c);
		direct_write(c, a, pop(c));
		break;
	case 0xe0:				/* MOVX A,@DPTR */
		ACC = c->bus->xread(c->arg, (S(SFR_DPH) << 8) | S(SFR_DPL));
		break;
	case 0xf0:				/* MOVX @DPTR,A */
		c->bus->xwrite(c->arg, (S(SFR_DPH) << 8) | S(SFR_DPL), ACC);
		break;

	case 0x02:				/* LJMP */
		addr = fetch(c) << 8;
		addr |= fetch(c);
		c->pc = addr;
		break;
	case 0x12:				/* LCALL */
		addr = fetch(c) << 8;
		addr |= fetch(c);
		push(c, c->pc);
		push(c, c->pc >> 8);
		c->pc = addr;
		break;
	case 0x32:				/* RETI */
		if (c->irq_prio >= 0)
			c->irq_active &= ~(1 << c->irq_prio);
		if (c->irq_active & 2)
			c->irq_prio = 1;
		else if (c->irq_active & 1)
			c->irq_prio = 0;
		else
			c->irq_prio = -1;
		c->irq_delayed = 0xff;
		/* FALLTHROUGH */
	case 0x22:				/* RET */
		addr = pop(c) << 8;
		addr |= pop(c);
		c->pc = addr;
		break;
	case 0x42:				/* ORL dir,A */
		a = fetch(c);
		direct_write(c, a, direct_read(c, a, 1) | ACC);
		break;
	case 0x52:				/* ANL dir,A */
		a = fetch(c);
		direct_write(c, a, direct_read(c, a, 1) & ACC);
		break;
	case 0x62:				/* XRL dir,A */
		a = fetch(c);
		direct_write(c, a, direct_read(c, a, 1) ^ ACC);
		break;
	case 0x72:				/* ORL C,bit */
		if (bit_read(c, fetch(c), 0))
			PSW |= PSW_CY;
		break;
	case 0x82:				/* ANL C,bit */
		if (!bit_read(c, fetch(c), 0))
			PSW &= ~PSW_CY;
		break;
	case 0x92:				/* MOV bit,C */
		bit_write(c, fetch(c), (PSW & PSW_CY) != 0);
		break;
	case 0xa2:				/* MOV C,bit */
		set_flag(c, PSW_CY, bit_read(c, fetch(c), 0));
		break;
	case 0xb2:				/* CPL bit */
		a = fetch(c);
		bit_write(c, a, !bit_read(c, a, 1));
		break;
	case 0xc2:				/* CLR bit */
		bit_write(c, fetch(c), 0);
		break;
	case 0xd2:				/* SETB bit */
		bit_write(c, fetch(c), 1);
		break;
	case 0xe2:				/* MOVX A,@Ri */
	case 0xe3:
		ACC = c->bus->xread(c->arg, (S(SFR_P2) << 8) | reg[op & 1]);
		break;
	case 0xf2:				/* MOVX @Ri,A */
	case 0xf3:
		c->bus->xwrite(c->arg, (S(SFR_P2) << 8) | reg[op & 1], ACC);
		break;

	case 0x03:				/* RR A */
		ACC = (ACC >> 1) | (ACC << 7);
		break;
	case 0x13:				/* RRC A */
		cy = ACC & 1;
		ACC = (ACC >> 1) | ((PSW & PSW_CY) ? 0x80 : 0);
		set_flag(c, PSW_CY, cy);
		break;
	case 0x23:				/* RL A */
		ACC = (ACC << 1) | (ACC >> 7);
		break;
	case 0x33:				/* RLC A */
		cy = ACC >> 7;
		ACC = (ACC << 1) | ((PSW & PSW_CY) ? 1 : 0);
		set_flag(c, PSW_CY, cy);
		break;
	case 0x43:				/* ORL dir,#imm */
		a = fetch(c);
		b = fetch(c);
		direct_write(c, a, direct_read(c, a, 1) | b);
		break;
	case 0x53:				/* ANL dir,#imm */
		a = fetch(c);
		b = fetch(c);
		direct_write(c, a, direct_read(c, a, 1) & b);
		break;
	case 0x63:				/* XRL dir,#imm */
		a = fetch(c);
		b = fetch(c);
		direct_write(c, a, direct_read(c, a, 1) ^ b);
		break;
	case 0x73:				/* JMP @A+DPTR */
		c->pc = ((S(SFR_DPH) << 8) | S(SFR_DPL)) + ACC;
		break;
	case 0x83:				/* MOVC A,@A+PC */
		ACC = c->code[(uint16_t)(c->pc + ACC)];
		break;
	case 0x93:				/* MOVC A,@A+DPTR */
		addr = ((S(SFR_DPH) << 8) | S(SFR_DPL)) + ACC;
		ACC = c->code[addr];
		break;
	case 0xa3:				/* INC DPTR */
		if (++S(SFR_DPL) == 0)
			S(SFR_DPH)++;
		break;
	case 0xb3:				/* CPL C */
		PSW ^= PSW_CY;
		break;
	case 0xc3:				/* CLR C */
		PSW &= ~PSW_CY;
		break;
	case 0xd3:				/* SETB C */
		PSW |= PSW_CY;
		break;
	}
}
