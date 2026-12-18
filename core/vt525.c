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
 * DEC VT525 video terminal: an 80C32 running the terminal's own firmware,
 * a gate array (video, three serial ports, keyboard port, block mover),
 * a Bt481 RAMDAC and a 24C164 serial EEPROM.
 *
 * Nothing here is taken from DEC documentation of the hardware; it is what
 * the V2.1 firmware was seen to need.  Guesses are marked XXX.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "lk411.h"
#include "mcs51.h"
#include "vt525.h"

#include "glyphs.h"

/*
 * Time is counted in twelfths of a dot clock period (39.629 MHz), which
 * makes a machine cycle, a scanline and the timer 0 input period integers.
 */
#define UNITS_PER_SEC	475548000ULL
#define CYCLE		288			/* 24 dot clocks */
#define LINE		(1045 * 12)
#define FRAME		(520ULL * LINE)
#define VBLANK_AT	(480ULL * LINE)
#define T0_PERIOD	(LINE * 13 / 12)	/* XXX one per displayed line */
#define USEC(n)		((n) * UNITS_PER_SEC / 1000000)
#define NEVER		UINT64_MAX
#define MARK_EVERY	2048			/* instructions */

#define RAM_SIZE	0x200000
#define LOW_RAM		0x20000
#define FONT_RAM	0x10000
#define LINE_TABLE	0x27e00

#define ROWS		256
#define COLS		256

#define BLINK_FRAMES	72			/* 1 s in each state */

/*
 * Where the V2.1 firmware (ROM 23-011ED-00) keeps a few things in RAM,
 * found by watching it.  Used only when the ROM is that one.
 */
#define FW_CRC		0x5410d3f3
#define FW_ACTIVE	0x274dd		/* session that has the keyboard */
#define FW_SESSION(n)	(LOW_RAM + (n) * 0x1800)
#define FW_ICON		0x85c		/* in a session: length, text */
#define FW_TITLE	0xd58
#define FW_PAGE		0x02		/* bits 3-5: lines to a page */
#define FW_COLUMNS	0x8d9		/* 80 or 132 */
#define FW_PORT		0x0b		/* low 4 bits: 1 comm1, 2 comm2, 0 none */
/*
 * In the session's port data, which is the last 2K of its three.  There is
 * another copy of this 100h further on, but that one is cleared on leaving
 * Set-Up and only filled again on entering it.
 */
#define FW_LIMITS	0x1402		/* bits 7-6 Fkey limit, 5 seven bits,
					   4-3 transmit limit */
/*
 * A fault in how credits are given to a session by TD/SMP (3:C951).  Where
 * the session is one that 69h + n bit 0 is set for, the transmit rate limit
 * is looked at with DPTR, and if there is none the number of credits is then
 * stored through DPTR as if it still had the address of the session's count
 * (08D3h): on the settings, at C9A9.
 */
#define FW_MEND_BANK	3
#define FW_MEND_PC	0xc9aa		/* after the MOVX at C9A9 */
#define FW_MEND_FROM	0x1402
#define FW_MEND_TO	0x08d3
#define FW_MAXTITLE	64
/*
 * Page memory, where the firmware keeps what every session has on its
 * pages whether or not it is on the screen: 32K pages of rows, a row being
 * 132 cells of colours, attribute and character.
 */
#define FW_PAGEMEM	0x50000
#define FW_PAGEMEMS	4
#define FW_PAGEROWS	82
#define FW_ROW0		2
#define FW_ROWSIZE	(132 * 3)

/* Gate array registers, as offsets from 7f80. */
#define REG_LINESEL	0x31		/* bit 1: which line table */
#define REG_FRAME	0x39		/* colour of the frame */
#define REG_SOUND	0x33		/* bit 7 on; bit 6 bell, not keyclick */
#define REG_CONTEXT	0x32
#define REG_PAGE	0x36
#define REG_MODE	0x38
#define REG_SESSION	0x3b
#define REG_PORT	0x3f
#define REG_MOVER	0x40
#define REG_MOVERCMD	0x49
#define REG_SCROLL	0x4a		/* smooth scroll: scanlines so far */
#define REG_SCROLLLAST	0x4b		/* and the lines that are moving */
#define REG_SCROLLFIRST	0x4c
#define REG_REND	0x4d
#define REG_SIZE	0x4e
#define REG_COLOR	0x4f
#define REG_MOVERDATA	0x56
#define REG_KBDTX	0x78
#define REG_KBDRX	0x7a
#define REG_STATUS	0x7b

#define STATUS_KBDRX	0x02
#define STATUS_KBDERR	0x0c
#define STATUS_VBLANK	0x10
#define STATUS_KBDCLK	0x20
#define STATUS_KBDTX	0x40

enum {
	UART_MODE, UART_SPEED, UART_COMMAND, UART_TXDATA, UART_CONTROL,
	UART_INT, UART_THRESHOLD, UART_RINGBASE, UART_RINGMASK, UART_MODEM,
	UART_STATUS, UART_MODEMCHANGE, UART_EXTRA, UART_NREGS
};

struct uart {
	uint8_t			regs[UART_NREGS];
	uint8_t			mode;		/* line format in effect */
	uint8_t			speed;
	uint16_t		wptr;
	uint16_t		count;
	uint8_t			rx_event;
	uint8_t			level_event;
	int			tx_busy;
	uint8_t			tx_byte;
	uint64_t		tx_done;
	int			rx_byte;	/* on the line, or -1 */
	uint64_t		rx_next;
	struct vt525_serial	host;
};

enum kbd_state { KBD_IDLE, KBD_INHIBIT, KBD_HOST, KBD_DEVICE, KBD_DEVEND };

#define KBD_BIT		USEC(100)

struct eeprom {
	uint8_t		data[VT525_NVRAM_SIZE];
	int		dirty;
	int		scl;
	int		sda;		/* as driven by the CPU */
	int		out;		/* as driven by the EEPROM */
	enum { EE_IDLE, EE_RX, EE_ACK, EE_TX, EE_MACK } state;
	enum { EE_DEVSEL, EE_ADDR, EE_DATA } phase;
	int		nbits;
	int		reading;
	uint8_t		shift;
	uint16_t	addr;
};

struct vt525 {
	struct mcs51	 cpu;
	const uint8_t	*rom;
	int		 known;		/* the firmware is the one FW_* fit */
	int		 mend;		/* put right what it does wrong */
	unsigned int	 bells;
	int		 nblink;	/* cells that blink */
	uint64_t	 softpages;	/* pages soft fonts were shown from */
	uint8_t		*ram;
	struct vt525_cell *cells;
	uint64_t	 now;
	uint64_t	 next;		/* earliest event */
	uint64_t	 t0_next;
	uint64_t	 vblank_next;
	unsigned int	 frame;
	unsigned int	 generation;

	uint8_t		 p1;
	uint8_t		 page;
	uint8_t		 latch;		/* RAM read pipeline */

	/* passing over loops that wait; see wait_loop() */
	int		 noskip;
	unsigned int	 idles;
	int		 busy;		/* something the program can see changed */
	unsigned int	 since;		/* instructions since the mark was set */
	uint64_t	 mark_time;
	const uint8_t	*mark_code;
	struct mcs51	 mark;
	uint8_t		 mark_latch;
	uint8_t		 regs[0x80];
	uint8_t		 mover[8];
	uint8_t		 mover_data;
	int		 vblank_int;

	struct uart	 uart[VT525_PORTS];
	int8_t		 uart_decode[0x80];

	struct lk411	 kbd;
	enum kbd_state	 kbd_state;
	uint8_t		 kbd_status;
	uint8_t		 kbd_rx;
	uint8_t		 kbd_byte;
	uint64_t	 kbd_t0;	/* start of the frame in progress */
	uint64_t	 kbd_next;
	uint64_t	 kbd_bat;	/* end of the keyboard's self test */

	struct eeprom	 ee;

	uint8_t		 pal[256][3];
	uint8_t		 pal_addr;
	uint8_t		 pal_comp;
	uint8_t		 pal_mask;
	uint8_t		 pal_other[8];

	void		(*trace)(void *, int, const struct mcs51 *);
	void		*trace_arg;
};

static uint32_t	crc32(const uint8_t *, size_t);
static uint8_t	xread(void *, uint16_t);
static void	xwrite(void *, uint16_t, uint8_t);
static uint8_t	pins(void *, int);
static void	port(void *, int, uint8_t);
static void	trace(void *, const struct mcs51 *);

static uint32_t	low_address(const struct vt525 *, uint16_t);
static uint8_t	ram_read(struct vt525 *, uint32_t);
static void	ram_write(struct vt525 *, uint32_t, uint8_t);
static uint8_t	io_read(struct vt525 *, uint8_t);
static void	io_write(struct vt525 *, uint8_t, uint8_t);
static void	mover_command(struct vt525 *, uint8_t);
static void	cell_command(struct vt525 *, uint8_t);
static void	update_int0(struct vt525 *);
static void	update_int1(struct vt525 *);
static void	wait_loop(struct vt525 *, uint64_t);
static void	events(struct vt525 *);
static void	schedule(struct vt525 *);

static uint64_t	uart_bit(uint8_t);
static uint64_t	uart_char(const struct uart *, int);
static uint8_t	uart_read(struct vt525 *, int, int);
static void	uart_write(struct vt525 *, int, int, uint8_t);
static void	uart_rx(struct vt525 *, int, uint8_t);
static void	uart_events(struct vt525 *, int);

static int	kbd_clock(const struct vt525 *);
static void	kbd_write(struct vt525 *, uint8_t);
static void	kbd_kick(struct vt525 *);
static void	kbd_events(struct vt525 *);

static void	ee_lines(struct eeprom *, int, int);
static void	ee_byte(struct eeprom *);

static void	dac_write(struct vt525 *, int, uint8_t);
static uint8_t	dac_read(struct vt525 *, int);

static const struct mcs51_bus bus = { xread, xwrite, pins, port, NULL };
static const struct mcs51_bus bus_trace = { xread, xwrite, pins, port, trace };

/* Comm1: 7feb-7ff5, 7fdb, 7fd9; Comm2: 7f90-7f9c; Comm3: 7fe0-7fea, 7fda, 7fd8 */
static const uint8_t uart_regs[VT525_PORTS][UART_NREGS] = {
	{ 0x6b, 0x6c, 0x6d, 0x6e, 0x6f, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75,
	    0x5b, 0x59 },
	{ 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x18, 0x19, 0x1a, 0x1b,
	    0x1c, 0x17 },
	{ 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a,
	    0x5a, 0x58 }
};

struct vt525 *
vt525_new(const uint8_t *rom, size_t len)
{
	struct vt525 *vt;
	int p, r;

	if (len != VT525_ROM_SIZE)
		return NULL;
	if ((vt = calloc(1, sizeof(*vt))) == NULL)
		return NULL;
	vt->ram = calloc(1, RAM_SIZE);
	vt->cells = calloc(ROWS * COLS, sizeof(*vt->cells));
	if (vt->ram == NULL || vt->cells == NULL) {
		vt525_free(vt);
		return NULL;
	}
	vt->rom = rom;
	vt->known = crc32(rom, len) == FW_CRC;
	vt->cpu.bus = &bus;
	vt->cpu.arg = vt;
	memset(vt->ee.data, 0xff, sizeof(vt->ee.data));

	memset(vt->uart_decode, -1, sizeof(vt->uart_decode));
	for (p = 0; p < VT525_PORTS; p++)
		for (r = 0; r < UART_NREGS; r++)
			vt->uart_decode[uart_regs[p][r]] = (p << 4) | r;

	vt525_reset(vt);
	return vt;
}

static uint32_t
crc32(const uint8_t *p, size_t len)
{
	uint32_t crc = 0xffffffff;
	int i;

	while (len-- > 0) {
		crc ^= *p++;
		for (i = 0; i < 8; i++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
	}
	return ~crc;
}

void
vt525_free(struct vt525 *vt)
{
	if (vt == NULL)
		return;
	free(vt->ram);
	free(vt->cells);
	free(vt);
}

/* Power-on reset.  RAM, display memory and the EEPROM keep their contents. */
void
vt525_reset(struct vt525 *vt)
{
	struct uart *u;
	int p;

	vt->now = 0;
	vt->t0_next = T0_PERIOD;
	vt->vblank_next = VBLANK_AT;
	vt->frame = 0;
	vt->generation++;

	vt->page = 0;
	vt->latch = 0;
	memset(vt->regs, 0, sizeof(vt->regs));
	vt->regs[REG_PORT] = 0x02;
	memset(vt->mover, 0, sizeof(vt->mover));
	vt->mover_data = 0;
	vt->vblank_int = 0;

	for (p = 0; p < VT525_PORTS; p++) {
		u = &vt->uart[p];
		memset(u->regs, 0, sizeof(u->regs));
		u->mode = 0x21;
		u->speed = 0x66;
		u->wptr = u->count = 0;
		u->rx_event = u->level_event = 0;
		u->tx_busy = 0;
		u->tx_done = NEVER;
		u->rx_byte = -1;
		u->rx_next = u->host.rx != NULL ? 0 : NEVER;
	}

	lk411_reset(&vt->kbd);
	vt->kbd_state = KBD_IDLE;
	vt->kbd_status = 0;
	vt->kbd_rx = 0;
	vt->kbd_t0 = 0;
	vt->kbd_next = NEVER;
	vt->kbd_bat = USEC(300000);

	vt->ee.state = EE_IDLE;
	vt->ee.scl = vt->ee.sda = vt->ee.out = 1;

	vt->pal_mask = 0xff;

	mcs51_reset(&vt->cpu);
	schedule(vt);
}

/* Run the terminal for a number of microseconds. */
void
vt525_run(struct vt525 *vt, uint64_t usec)
{
	uint64_t end = vt->now + USEC(usec);
	int p, rearm = 0;

	/* A host that had nothing to send is asked again now. */
	for (p = 0; p < VT525_PORTS; p++)
		if (vt->uart[p].rx_next == NEVER &&
		    vt->uart[p].host.rx != NULL) {
			vt->uart[p].rx_next = vt->now;
			rearm = 1;
		}
	if (rearm)
		schedule(vt);

	while (vt->now < end) {
		vt->now += (uint64_t)mcs51_step(&vt->cpu) * CYCLE;
		if (vt->now >= vt->next)
			events(vt);
		if (vt->cpu.pc == vt->mark.pc || ++vt->since > MARK_EVERY)
			wait_loop(vt, end);
	}
}

/*
 * The firmware waits for something to do in a loop that polls memory,
 * which would take all of a processor to run as written.  Instead, see
 * that it is going round in circles and jump ahead.
 *
 * A place in the program is marked, with a copy of the processor's state.
 * If the program comes back to it with the same state, having written
 * nothing, read nothing that changes by itself, and with nothing having
 * happened in the hardware meanwhile, it will keep on doing so until
 * something does happen.  Whole turns of the loop are then passed over, up
 * to the next thing due to happen; what the program does afterwards is
 * just what it would have done had the turns been run.
 */
static void
wait_loop(struct vt525 *vt, uint64_t end)
{
	struct mcs51 *c = &vt->cpu, *m = &vt->mark;
	uint64_t period, until, turns;
	unsigned long room, pulses;
	int p, same;

	same = !vt->busy && !c->noticed && c->pc == m->pc &&
	    c->code == vt->mark_code && vt->latch == vt->mark_latch &&
	    c->lines == m->lines && c->irq_active == m->irq_active &&
	    c->irq_delayed == m->irq_delayed && c->irq_prio == m->irq_prio &&
	    memcmp(c->iram, m->iram, sizeof(c->iram)) == 0;
	if (same) {
		/* the timer counting lines may have moved on */
		m->sfr[SFR_TL0 & 0x7f] = c->sfr[SFR_TL0 & 0x7f];
		m->sfr[SFR_TH0 & 0x7f] = c->sfr[SFR_TH0 & 0x7f];
		same = memcmp(c->sfr, m->sfr, sizeof(c->sfr)) == 0;
	}
	period = vt->now - vt->mark_time;

	if (same && period > 0) {
		/* waiting, and not for want of looking at what it was sent */
		for (p = 0; p < VT525_PORTS; p++)
			if (vt->uart[p].rx_byte >= 0 || vt->uart[p].count > 0)
				break;
		if (p == VT525_PORTS)
			vt->idles++;
	}

	if (same && !vt->noskip && period > 0 && mcs51_steady(c, &room)) {
		until = end;
		if (vt->vblank_next < until)
			until = vt->vblank_next;
		if (vt->kbd_next < until)
			until = vt->kbd_next;
		if (vt->kbd_bat < until)
			until = vt->kbd_bat;
		for (p = 0; p < VT525_PORTS; p++) {
			if (vt->uart[p].tx_done < until)
				until = vt->uart[p].tx_done;
			if (vt->uart[p].rx_next < until)
				until = vt->uart[p].rx_next;
		}
		/* the pulse that overflows the timer is not passed over */
		if (room != ~0UL && room < (NEVER - vt->t0_next) / T0_PERIOD &&
		    vt->t0_next + room * T0_PERIOD < until)
			until = vt->t0_next + room * T0_PERIOD;

		if (until > vt->now && (turns = (until - vt->now - 1) /
		    period) > 0) {
			vt->now += turns * period;
			if (vt->now >= vt->t0_next) {
				pulses = (vt->now - vt->t0_next) / T0_PERIOD +
				    1;
				vt->t0_next += pulses * T0_PERIOD;
				if (room != ~0UL)
					mcs51_t0_add(c, pulses);
				schedule(vt);
			}
		}
	}

	*m = *c;
	vt->mark_code = c->code;
	vt->mark_latch = vt->latch;
	vt->mark_time = vt->now;
	vt->since = 0;
	vt->busy = 0;
	c->noticed = 0;
}

/*
 * Have the firmware's known fault put right, or not.  The one there is so
 * far: with several sessions on a port and no transmit rate limit, a
 * session's word size and rate limits are written over with a number of
 * credits (see FW_MEND_PC).
 */
void
vt525_mend(struct vt525 *vt, int on)
{
	vt->mend = on && vt->known;
}

/* Run every instruction, as when they are being compared with others. */
void
vt525_noskip(struct vt525 *vt, int on)
{
	vt->noskip = on;
}

/*
 * A count of the times the terminal has been found waiting with nothing
 * left to take of what it has been sent: when it has moved on, all that
 * was sent before has been acted on.
 */
unsigned int
vt525_idles(const struct vt525 *vt)
{
	return vt->idles;
}

/* Microseconds since reset. */
uint64_t
vt525_time(const struct vt525 *vt)
{
	return vt->now / (UNITS_PER_SEC / 1000000);
}

void
vt525_serial(struct vt525 *vt, int p, const struct vt525_serial *host)
{
	if (p < 0 || p >= VT525_PORTS)
		return;
	vt->uart[p].host = *host;
	vt->uart[p].rx_next = host->rx != NULL ? vt->now : NEVER;
	schedule(vt);
}

/*
 * A key, by its LK411 scan code, went down or came up.  Returns 0 if the
 * terminal took no notice, as of a key that is said to go down again.
 */
int
vt525_key(struct vt525 *vt, uint8_t code, int down)
{
	if (!lk411_key(&vt->kbd, code, down))
		return 0;
	kbd_kick(vt);
	return 1;
}

/*
 * Make one terminal the same as another made from the same ROM, as to
 * go back to a state that was kept.
 */
void
vt525_copy(struct vt525 *dst, const struct vt525 *src)
{
	uint8_t *ram = dst->ram;
	struct vt525_cell *cells = dst->cells;

	memcpy(ram, src->ram, RAM_SIZE);
	memcpy(cells, src->cells, ROWS * COLS * sizeof(*cells));
	*dst = *src;
	dst->ram = ram;
	dst->cells = cells;
	dst->cpu.arg = dst;
}

/*
 * Whether the firmware has a serial port running, which it has once its
 * power-on tests are over.
 */
int
vt525_online(const struct vt525 *vt)
{
	int p;

	for (p = 0; p < VT525_PORTS; p++)
		if (vt->uart[p].regs[UART_COMMAND] == 0x03 &&
		    !(vt->uart[p].regs[UART_CONTROL] & 0x80))
			return 1;
	return 0;
}

/* The session that has the keyboard, 1 to 4, or 0 if that is not known. */
int
vt525_session(const struct vt525 *vt)
{
	int n;

	if (!vt->known)
		return 0;
	n = vt->ram[FW_ACTIVE];
	return n >= 1 && n <= 4 ? n : 0;
}

/*
 * The size of a session's page, which is what a program on it has to
 * write on: -1 if it is not known.
 */
int
vt525_size(const struct vt525 *vt, int n, int *rows, int *columns)
{
	/* by bits 4-5, and with bit 3 as well */
	static const int lines[2][4] = {
		{ 24, 36, 48, 72 }, { 25, 42, 48, 72 }
	};
	const uint8_t *s;

	if (!vt->known || n < 1 || n > 4)
		return -1;
	s = &vt->ram[FW_SESSION(n)];
	if (s[FW_COLUMNS] != 80 && s[FW_COLUMNS] != 132)
		return -1;
	*rows = lines[(s[FW_PAGE] >> 3) & 1][(s[FW_PAGE] >> 4) & 3];
	*columns = s[FW_COLUMNS];
	return 0;
}

/*
 * The size in pixels of a character of a session, by its columns and the
 * lines its screen shows: -1 if it is not known.
 */
int
vt525_cellsize(const struct vt525 *vt, int n, int *width, int *height)
{
	/* scanlines to a row for 24, 36 and 48 lines; 3 was not seen */
	static const int scanlines[4] = { 16, 10, 8, 16 };
	const uint8_t *s;

	if (!vt->known || n < 1 || n > 4)
		return -1;
	s = &vt->ram[FW_SESSION(n)];
	if (s[FW_COLUMNS] != 80 && s[FW_COLUMNS] != 132)
		return -1;
	*width = s[FW_COLUMNS] == 132 ? 6 : 10;
	*height = scanlines[s[FW_PAGE] & 3];
	return 0;
}

/*
 * The serial port a session is on, of Set-Up's Port select: 1 or 2, 0 if
 * the session has none, -1 if it is not known.
 */
int
vt525_port(const struct vt525 *vt, int n)
{
	if (!vt->known || n < 1 || n > 4)
		return -1;
	return vt->ram[FW_SESSION(n) + FW_PORT] & 0x0f;
}

/*
 * Which characters of the soft font are on a page of any session: used[n]
 * is set for the one whose code is 20h + n.  Rows that belong to no page
 * are looked at too, so more may be said to be than are.  Returns -1 if
 * it is not known.
 */
int
vt525_soft_used(const struct vt525 *vt, uint8_t used[96])
{
	const uint8_t *row, *cell;
	int p, r, c;

	if (!vt->known)
		return -1;
	memset(used, 0, 96);
	for (p = 0; p < FW_PAGEMEMS; p++) {
		row = &vt->ram[FW_PAGEMEM + p * 0x8000 + FW_ROW0];
		for (r = 0; r < FW_PAGEROWS; r++, row += FW_ROWSIZE)
			for (c = 0; c < 132; c++) {
				cell = row + c * 3;
				/* font 3, and a code of a set of 96 */
				if ((cell[1] & 0x03) == 0x03 &&
				    cell[2] >= 0x20 && cell[2] < 0x80)
					used[cell[2] - 0x20] = 1;
			}
	}
	return 0;
}

/*
 * A session's Fkey rate limit, of Set-Up's Communication menu, in
 * characters a second: 0 if it is None, -1 if it is not known.
 */
int
vt525_fkey_limit(const struct vt525 *vt, int n)
{
	static const int limits[4] = { 0, 150, 50, 30 };

	if (!vt->known || n < 1 || n > 4)
		return -1;
	return limits[vt->ram[FW_SESSION(n) + FW_LIMITS] >> 6];
}

/*
 * The window title or icon name a program gave the session that has the
 * keyboard, in the terminal's character set.  Returns its length, 0 if
 * there is none or it is not known where to look.
 */
size_t
vt525_title(const struct vt525 *vt, int icon, char *buf, size_t size)
{
	const uint8_t *p;
	size_t i, len;
	int n;

	if (size == 0)
		return 0;
	buf[0] = '\0';
	if ((n = vt525_session(vt)) == 0)
		return 0;
	p = &vt->ram[FW_SESSION(n) + (icon ? FW_ICON : FW_TITLE)];
	len = p[0];
	if (len > FW_MAXTITLE)
		return 0;
	if (len > size - 1)
		len = size - 1;
	for (i = 0; i < len; i++) {
		uint8_t c = p[1 + i];

		/* nothing a window manager might act on */
		if (c < 0x20 || (c >= 0x7f && c < 0xa0))
			c = '?';
		buf[i] = c;
	}
	buf[len] = '\0';
	return len;
}

/* How many times the bell has rung; it also does at power on. */
unsigned int
vt525_bells(const struct vt525 *vt)
{
	return vt->bells;
}

/* Keyboard indicators, as last set by the terminal. */
int
vt525_leds(const struct vt525 *vt)
{
	return vt->kbd.leds;
}

uint8_t *
vt525_nvram(struct vt525 *vt)
{
	return vt->ee.data;
}

/* Whether the EEPROM was written since the last call. */
int
vt525_nvram_dirty(struct vt525 *vt)
{
	int dirty = vt->ee.dirty;

	vt->ee.dirty = 0;
	return dirty;
}

void
vt525_trace(struct vt525 *vt, void (*fn)(void *, int, const struct mcs51 *),
    void *arg)
{
	vt->trace = fn;
	vt->trace_arg = arg;
	vt->cpu.bus = fn != NULL ? &bus_trace : &bus;
}

uint8_t
vt525_peek(const struct vt525 *vt, uint32_t addr)
{
	return vt->ram[addr & (RAM_SIZE - 1)];
}

uint8_t
vt525_iram(const struct vt525 *vt, uint8_t addr)
{
	return vt->cpu.iram[addr];
}

/* What was last written to a register of the gate array, 7F80h + n. */
uint8_t
vt525_reg(const struct vt525 *vt, uint8_t n)
{
	return vt->regs[n & 0x7f];
}

/* A component, 0 to 2, of an entry of the palette. */
uint8_t
vt525_palette(const struct vt525 *vt, uint8_t entry, int component)
{
	return vt->pal[entry][component % 3];
}

static void
trace(void *arg, const struct mcs51 *c)
{
	struct vt525 *vt = arg;

	vt->trace(vt->trace_arg, (vt->p1 >> 4) & 7, c);
}

/*
 * Memory.  RAM is addressed linearly by the block mover.  The CPU sees
 * linear 20000-27f7f at 0000-7f7f, except that 0000-0fff and 1000-17ff are
 * 2K pages chosen by two registers (the data of the session and of the
 * serial port being worked on), and at 8000-ffff the 32K page chosen by
 * the page register.  The gate array is at 7f80-7fff.
 */

static uint32_t
low_address(const struct vt525 *vt, uint16_t addr)
{
	uint32_t a = addr;

	if (a < 0x1000)
		a += vt->regs[REG_SESSION] << 11;
	else if (a < 0x1800)
		a += (vt->regs[REG_PORT] << 11) - 0x1000;
	return LOW_RAM | (a & 0x7fff);
}

/*
 * A RAM read returns the byte fetched by the previous read and starts the
 * fetch for its own address.  Bit 7 of the page register maps the ROM
 * cartridge into data space; none is fitted.
 */
static uint8_t
ram_read(struct vt525 *vt, uint32_t addr)
{
	uint8_t v = vt->latch;

	vt->latch = (vt->page & 0x80) ? 0xff : vt->ram[addr];
	return v;
}

static void
ram_write(struct vt525 *vt, uint32_t addr, uint8_t v)
{
	if (vt->ram[addr] == v)
		return;
	vt->busy = 1;
	vt->ram[addr] = v;
	if ((addr >= FONT_RAM && addr < LOW_RAM) ||
	    ((vt->softpages >> (addr >> 15)) & 1) ||
	    (addr >= LINE_TABLE && addr < LINE_TABLE + 0x100))
		vt->generation++;
}

static uint8_t
xread(void *arg, uint16_t addr)
{
	struct vt525 *vt = arg;

	if (addr >= 0x8000)
		return ram_read(vt, ((vt->page & 0x3f) << 15) | (addr & 0x7fff));
	if (addr >= 0x7f80)
		return io_read(vt, addr & 0x7f);
	return ram_read(vt, low_address(vt, addr));
}

static void
xwrite(void *arg, uint16_t addr, uint8_t v)
{
	struct vt525 *vt = arg;

	if (addr >= 0x8000) {
		if (!(vt->page & 0x80))
			ram_write(vt, ((vt->page & 0x3f) << 15) |
			    (addr & 0x7fff), v);
	} else if (addr >= 0x7f80)
		io_write(vt, addr & 0x7f, v);
	else {
		if (vt->mend && addr == FW_MEND_FROM &&
		    vt->cpu.pc == FW_MEND_PC &&
		    ((vt->p1 >> 4) & 7) == FW_MEND_BANK)
			addr = FW_MEND_TO;
		ram_write(vt, low_address(vt, addr), v);
	}
}

/* P1.0 = gate array ready, P1.1 = EEPROM SCL, P1.2 = EEPROM SDA. */
static uint8_t
pins(void *arg, int n)
{
	struct vt525 *vt = arg;
	uint8_t v;

	if (n != 1)
		return 0xff;
	/* XXX gate array commands take no time, so it is always ready. */
	v = 0xfb;
	if (vt->ee.out)
		v |= 0x04;
	return v;
}

static void
port(void *arg, int n, uint8_t v)
{
	struct vt525 *vt = arg;

	if (n != 1)
		return;
	if ((vt->p1 ^ v) & 0x06)
		vt->busy = 1;
	vt->p1 = v;
	vt->cpu.code = vt->rom + ((size_t)((v >> 4) & 7) << 16);
	ee_lines(&vt->ee, (v >> 1) & 1, (v >> 2) & 1);
}

static uint8_t
io_read(struct vt525 *vt, uint8_t reg)
{
	int d;

	/*
	 * What a serial port's registers read as changes only when the
	 * port does something, which sets busy itself.
	 */
	if (reg >= 0x20 && reg < 0x28) {
		vt->busy = 1;
		return dac_read(vt, reg & 7);
	}
	switch (reg) {
	case REG_MOVERDATA:
		return vt->mover_data;
	case REG_KBDRX:
		return vt->kbd_rx;
	case REG_STATUS:
		vt->busy = 1;		/* the clock line is in it */
		return vt->kbd_status | (vt->vblank_int ? STATUS_VBLANK : 0) |
		    (kbd_clock(vt) ? STATUS_KBDCLK : 0);
	}
	if ((d = vt->uart_decode[reg]) >= 0)
		return uart_read(vt, d >> 4, d & 0x0f);
	return 0;
}

static void
io_write(struct vt525 *vt, uint8_t reg, uint8_t v)
{
	int d;

	/* Setting a page that is set already changes nothing. */
	if (!((reg == REG_PAGE && vt->page == v) || ((reg == REG_SESSION ||
	    reg == REG_PORT) && vt->regs[reg] == v)))
		vt->busy = 1;
	if (reg >= 0x20 && reg < 0x28) {
		dac_write(vt, reg & 7, v);
		return;
	}
	if (reg >= REG_MOVER && reg < REG_MOVER + 8) {
		vt->mover[reg - REG_MOVER] = v;
		return;
	}
	switch (reg) {
	case REG_PAGE:
		vt->page = v;
		return;
	case REG_MOVERCMD:
		mover_command(vt, v);
		return;
	case REG_KBDTX:
		kbd_write(vt, v);
		return;
	case REG_STATUS:
		vt->kbd_status &= ~(v & (STATUS_KBDRX | STATUS_KBDERR));
		if (v & STATUS_VBLANK)
			vt->vblank_int = 0;
		update_int0(vt);
		return;
	case REG_SOUND:
		/* F0h for 120 ms is the bell, B0h for 19 ms a keyclick */
		if ((v & 0xc0) == 0xc0 && !(vt->regs[reg] & 0x80))
			vt->bells++;
		break;
	case REG_LINESEL:
		/*
		 * The firmware goes from one line table to the other every
		 * second, mostly with the same in both.
		 */
		if (((vt->regs[reg] ^ v) & 0x02) &&
		    memcmp(&vt->ram[LINE_TABLE], &vt->ram[LINE_TABLE + 0x80],
		    0x80) != 0)
			vt->generation++;
		break;
	case REG_FRAME:
	case REG_MODE:
	case REG_SCROLL:
	case REG_SCROLLFIRST:
	case REG_SCROLLLAST:
		if (vt->regs[reg] != v)
			vt->generation++;
		break;
	}
	vt->regs[reg] = v;
	if ((d = vt->uart_decode[reg]) >= 0)
		uart_write(vt, d >> 4, d & 0x0f, v);
}

/*
 * Block mover.  Source and destination are linear addresses packed 7, 8
 * and 6 bits to a register; the count is negated.  13h counts the
 * addresses up and 03h down.  The other commands work on display memory.
 */
static void
mover_command(struct vt525 *vt, uint8_t cmd)
{
	const uint8_t *m = vt->mover;
	uint32_t src, dst;
	unsigned int count;
	int step;

	if (cmd != 0x13 && cmd != 0x03) {
		cell_command(vt, cmd);
		return;
	}

	src = (m[0] & 0x7f) | (m[1] << 7) | ((uint32_t)m[2] << 15);
	dst = (m[3] & 0x7f) | (m[4] << 7) | ((uint32_t)m[5] << 15);
	count = -(m[6] | (m[7] << 8)) & 0xffff;
	step = (cmd & 0x10) ? 1 : -1;
	for (; count != 0; count--, src += step, dst += step) {
		vt->mover_data = vt->ram[src & (RAM_SIZE - 1)];
		ram_write(vt, dst & (RAM_SIZE - 1), vt->mover_data);
	}
}

/*
 * Display memory is addressed by row (in units of two scanlines) and
 * column.  There is one; the firmware repaints it to change session.
 * 9ch writes a character, 9eh erases.
 *
 * bch writes a character of a soft font, one a program has loaded.  Its
 * shape is not looked up by character number as those of the built-in
 * fonts are, but is in the 32K page of RAM the third register names, in
 * the 2K block the high bits of the attribute byte name, at the offset
 * that is the character number: 48 characters to a block.
 *
 * 9dh copies cells.  The source is a linear address as the block mover
 * has it, 256 cells to a row; 8dh is taken to be the same counting down,
 * as 03h is to 13h.
 */
static void
cell_command(struct vt525 *vt, uint8_t cmd)
{
	const uint8_t *m = vt->mover;
	struct vt525_cell *cell, *from, new;
	unsigned int col = m[3], count = -m[6] & 0xff;
	unsigned int src, dst;
	int half = 0, changed = 0, step;

	if (count == 0)
		count = 0x100;
	if (cmd == 0x9d || cmd == 0x8d) {
		src = (m[0] & 0x7f) | (m[1] << 7) | ((m[2] & 0x01) << 15);
		dst = m[4] * COLS + col;
		step = cmd == 0x9d ? 1 : -1;
		for (; count != 0; count--, src += step, dst += step) {
			from = &vt->cells[src & (ROWS * COLS - 1)];
			cell = &vt->cells[dst & (ROWS * COLS - 1)];
			if (memcmp(cell, from, sizeof(*cell)) != 0) {
				vt->nblink += !!(from->rend & VT525_REND_BLINK) -
				    !!(cell->rend & VT525_REND_BLINK);
				*cell = *from;
				changed = 1;
			}
		}
		if (changed)
			vt->generation++;
		return;
	}
	if (cmd != 0x9c && cmd != 0x9e && cmd != 0xbc)
		return;
	for (; count != 0 && col < COLS; count--, col++, half ^= 1) {
		cell = &vt->cells[m[4] * COLS + col];
		new.ch = cmd != 0x9e ? m[0] : 0;
		new.attr = cmd != 0x9e ? m[1] : 0;
		new.page = cmd == 0xbc ? m[2] & 0x3f : 0;
		new.rend = vt->regs[REG_REND];
		new.color = vt->regs[REG_COLOR];
		new.size = vt->regs[REG_SIZE];
		new.half = half;
		if (memcmp(cell, &new, sizeof(new)) != 0) {
			/* some of these may not be on the screen */
			vt->nblink += !!(new.rend & VT525_REND_BLINK) -
			    !!(cell->rend & VT525_REND_BLINK);
			*cell = new;
			changed = 1;
		}
	}
	if (cmd == 0xbc)
		vt->softpages |= 1ULL << (m[2] & 0x3f);
	if (changed)
		vt->generation++;
}

/* INT0: keyboard byte received or vertical interrupt. */
static void
update_int0(struct vt525 *vt)
{
	mcs51_set_line(&vt->cpu, MCS51_INT0,
	    vt->vblank_int || (vt->kbd_status & STATUS_KBDRX));
}

/* INT1: serial ports. */
static void
update_int1(struct vt525 *vt)
{
	int p, state = 0;

	for (p = 0; p < VT525_PORTS; p++)
		if (uart_read(vt, p, UART_INT) != 0)
			state = 1;
	mcs51_set_line(&vt->cpu, MCS51_INT1, state);
}

static void
events(struct vt525 *vt)
{
	int p;

	while (vt->now >= vt->t0_next) {
		mcs51_t0_pulse(&vt->cpu);
		vt->t0_next += T0_PERIOD;
	}
	while (vt->now >= vt->vblank_next) {
		vt->busy = 1;
		vt->vblank_int = 1;
		update_int0(vt);
		vt->vblank_next += FRAME;
		if (++vt->frame % BLINK_FRAMES == 0 && vt->nblink > 0)
			vt->generation++;
	}
	if (vt->now >= vt->kbd_next || vt->now >= vt->kbd_bat) {
		vt->busy = 1;
		kbd_events(vt);
	}
	for (p = 0; p < VT525_PORTS; p++)
		if (vt->now >= vt->uart[p].tx_done ||
		    vt->now >= vt->uart[p].rx_next)
			uart_events(vt, p);
	schedule(vt);
}

static void
schedule(struct vt525 *vt)
{
	uint64_t next;
	int p;

	next = vt->t0_next;
	if (vt->vblank_next < next)
		next = vt->vblank_next;
	if (vt->kbd_next < next)
		next = vt->kbd_next;
	if (vt->kbd_bat < next)
		next = vt->kbd_bat;
	for (p = 0; p < VT525_PORTS; p++) {
		if (vt->uart[p].tx_done < next)
			next = vt->uart[p].tx_done;
		if (vt->uart[p].rx_next < next)
			next = vt->uart[p].rx_next;
	}
	vt->next = next;
}

/*
 * Serial ports.  The gate array puts received characters in a ring in low
 * RAM, where the firmware reads them, acknowledging each one.
 *
 * The host is asked for a character only when the ring is nearly empty,
 * so the firmware never has cause to send XOFF.
 */

static const int uart_rates[16] = {
	300, 600, 1200, 2400, 4800, 9600, 19200, 38400, 57600, 76800,
	115200, 9600, 9600, 9600, 9600, 9600
};

static uint64_t
uart_bit(uint8_t rate)
{
	return UNITS_PER_SEC / uart_rates[rate & 0x0f];
}

/* The speeds a port is set to send and receive at, in bits a second. */
void
vt525_speed(const struct vt525 *vt, int p, int *tx, int *rx)
{
	const struct uart *u = &vt->uart[p];

	*tx = uart_rates[u->speed & 0x0f];
	*rx = uart_rates[u->speed >> 4];
}

/* Time to send or receive one character. */
static uint64_t
uart_char(const struct uart *u, int rx)
{
	int bits;

	/* mode bit 0 = 8 data bits, bit 4 = parity */
	bits = 1 + ((u->mode & 0x01) ? 8 : 7) + ((u->mode & 0x10) ? 1 : 0) + 1;
	return bits * uart_bit(rx ? u->speed >> 4 : u->speed);
}

static uint8_t
uart_read(struct vt525 *vt, int p, int reg)
{
	const struct uart *u = &vt->uart[p];

	switch (reg) {
	case UART_INT:
		/*
		 * bit 1 = ring filled to the threshold, bit 2 = ring drained,
		 * bit 3 = transmitter empty
		 */
		return (u->level_event | (u->tx_busy ? 0 : 0x08)) &
		    u->regs[UART_INT];
	case UART_STATUS:
		/* bit 6 = ring not empty, bit 7 = character received */
		return (u->count != 0 ? 0x40 : 0) | u->rx_event;
	default:
		return 0;
	}
}

static void
uart_write(struct vt525 *vt, int p, int reg, uint8_t v)
{
	struct uart *u = &vt->uart[p];

	if (reg != UART_STATUS)
		u->regs[reg] = v;

	switch (reg) {
	case UART_MODE:
		u->mode = v;
		break;
	case UART_SPEED:
		u->speed = v;
		break;
	case UART_COMMAND:
		if (v != 0x03) {
			u->wptr = u->count = 0;
			u->rx_event = u->level_event = 0;
		}
		break;
	case UART_TXDATA:
		/* XXX in loopback the transmitter needs control bit 0 */
		if ((u->regs[UART_CONTROL] & 0x80) &&
		    !(u->regs[UART_CONTROL] & 0x01))
			break;
		u->tx_busy = 1;
		u->tx_byte = v;
		u->tx_done = vt->now + uart_char(u, 0);
		schedule(vt);
		break;
	case UART_STATUS:
		/* XXX the levels being in units of 16 is a guess */
		if ((v & 0x08) && u->count != 0) {
			u->count--;
			if (u->count == u->regs[UART_EXTRA] * 16)
				u->level_event |= 0x04;
		}
		u->rx_event &= ~v;
		u->level_event &= ~v;
		break;
	}
	update_int1(vt);
}

static void
uart_rx(struct vt525 *vt, int p, uint8_t v)
{
	struct uart *u = &vt->uart[p];
	unsigned int size;

	if (u->regs[UART_COMMAND] != 0x03)
		return;
	if (!(u->mode & 0x01))
		v &= 0x7f;
	size = ((~u->regs[UART_RINGMASK] & 0xff) << 8) | 0xff;
	u->wptr = (u->wptr + 1) & size;
	vt->ram[LOW_RAM | (((u->regs[UART_RINGBASE] << 8) + u->wptr) & 0x7fff)]
	    = v;
	if (u->count <= size)
		u->count++;
	u->rx_event = 0x80;
	if (u->regs[UART_THRESHOLD] != 0 &&
	    u->count == u->regs[UART_THRESHOLD] * 16)
		u->level_event |= 0x02;
	update_int1(vt);
}

static void
uart_events(struct vt525 *vt, int p)
{
	struct uart *u = &vt->uart[p];
	int room;
	int loopback = (u->regs[UART_CONTROL] & 0x80) != 0;

	if (vt->now >= u->tx_done) {
		vt->busy = 1;
		u->tx_done = NEVER;
		u->tx_busy = 0;
		if (loopback)
			uart_rx(vt, p, u->tx_byte);
		else if (u->host.tx != NULL)
			u->host.tx(u->host.arg,
			    (u->mode & 0x01) ? u->tx_byte : u->tx_byte & 0x7f);
		update_int1(vt);
	}

	if (vt->now >= u->rx_next) {
		if (u->rx_byte >= 0) {
			vt->busy = 1;
			if (!loopback)
				uart_rx(vt, p, u->rx_byte);
			u->rx_byte = -1;
		}
		room = u->regs[UART_THRESHOLD] * 16;
		if (room == 0 || room > 64)
			room = 64;
		if (u->host.rx == NULL)
			u->rx_next = NEVER;
		else {
			if (!loopback && u->regs[UART_COMMAND] == 0x03 &&
			    u->count + 1 < room)
				u->rx_byte = u->host.rx(u->host.arg);
			/* with nothing to come, wait for vt525_run() */
			if (u->rx_byte < 0)
				u->rx_next = NEVER;
			else if (u->rx_byte & VT525_RX_NOW) {
				u->rx_byte &= 0xff;
				u->rx_next = vt->now + USEC(20);
			} else
				u->rx_next = vt->now + uart_char(u, 1);
		}
	}
}

/*
 * Keyboard port.  Bytes are passed whole, but the clock line is modelled
 * because the firmware counts its pulses: eleven a byte, low for the first
 * half of each 100 us bit.  To send, the terminal holds the clock low for
 * 150 us and the keyboard then clocks the byte in.
 */

static int
kbd_clock(const struct vt525 *vt)
{
	uint64_t t;

	switch (vt->kbd_state) {
	case KBD_INHIBIT:
		return 0;
	case KBD_HOST:
	case KBD_DEVICE:
	case KBD_DEVEND:
		t = vt->now - vt->kbd_t0;
		return t % KBD_BIT >= KBD_BIT / 2;
	default:
		return 1;
	}
}

static void
kbd_write(struct vt525 *vt, uint8_t v)
{
	if (vt->kbd_state == KBD_DEVICE)
		lk411_unget(&vt->kbd);
	vt->kbd_status &= ~STATUS_KBDTX;
	vt->kbd_byte = v;
	vt->kbd_state = KBD_INHIBIT;
	vt->kbd_next = vt->now + USEC(150);
	schedule(vt);
}

/* The keyboard may have something to send. */
static void
kbd_kick(struct vt525 *vt)
{
	if (vt->kbd_state != KBD_IDLE || vt->kbd.head == vt->kbd.tail)
		return;
	if (vt->kbd_next == NEVER) {
		vt->kbd_next = vt->kbd_t0 + USEC(50);
		if (vt->kbd_next < vt->now)
			vt->kbd_next = vt->now;
		schedule(vt);
	}
}

static void
kbd_events(struct vt525 *vt)
{
	int b;

	if (vt->now >= vt->kbd_bat) {
		vt->kbd_bat = NEVER;
		lk411_selftest(&vt->kbd);
		kbd_kick(vt);
	}
	if (vt->now < vt->kbd_next)
		return;

	switch (vt->kbd_state) {
	case KBD_IDLE:
		vt->kbd_next = NEVER;
		if ((b = lk411_get(&vt->kbd)) < 0)
			break;
		vt->kbd_byte = b;
		vt->kbd_state = KBD_DEVICE;
		vt->kbd_t0 = vt->now;
		vt->kbd_next = vt->now + 10 * KBD_BIT;
		break;
	case KBD_INHIBIT:
		vt->kbd_state = KBD_HOST;
		vt->kbd_t0 = vt->now;
		vt->kbd_next = vt->now + 11 * KBD_BIT;
		break;
	case KBD_HOST:
		vt->kbd_status |= STATUS_KBDTX;
		if (lk411_command(&vt->kbd, vt->kbd_byte))
			vt->kbd_bat = vt->now + USEC(300000);
		vt->kbd_state = KBD_IDLE;
		vt->kbd_t0 = vt->now;
		vt->kbd_next = NEVER;
		kbd_kick(vt);
		break;
	case KBD_DEVICE:
		vt->kbd_rx = vt->kbd_byte;
		vt->kbd_status |= STATUS_KBDRX;
		update_int0(vt);
		vt->kbd_state = KBD_DEVEND;
		vt->kbd_next = vt->kbd_t0 + 11 * KBD_BIT;
		break;
	case KBD_DEVEND:
		vt->kbd_state = KBD_IDLE;
		vt->kbd_t0 = vt->now;
		vt->kbd_next = NEVER;
		kbd_kick(vt);
		break;
	}
}

/*
 * 24C164 serial EEPROM.  The device select byte is 1010 followed by the
 * top three address bits and the direction.
 */

static void
ee_lines(struct eeprom *ee, int scl, int sda)
{
	if (ee->scl && scl && ee->sda != sda) {
		/* SDA changing while SCL is high: start or stop */
		if (!sda) {
			ee->state = EE_RX;
			ee->phase = EE_DEVSEL;
			ee->nbits = 0;
		} else
			ee->state = EE_IDLE;
		ee->out = 1;
	} else if (!ee->scl && scl) {
		switch (ee->state) {
		case EE_RX:
			ee->shift = (ee->shift << 1) | (sda & ee->out);
			ee->nbits++;
			break;
		case EE_MACK:
			ee->reading = !sda;
			break;
		default:
			break;
		}
	} else if (ee->scl && !scl) {
		switch (ee->state) {
		case EE_RX:
			if (ee->nbits == 8)
				ee_byte(ee);
			break;
		case EE_ACK:
			ee->nbits = 0;
			if (ee->reading) {
				ee->shift = ee->data[ee->addr];
				ee->addr = (ee->addr + 1) %
				    VT525_NVRAM_SIZE;
				ee->out = ee->shift >> 7;
				ee->state = EE_TX;
			} else {
				ee->out = 1;
				ee->state = EE_RX;
			}
			break;
		case EE_TX:
			if (++ee->nbits == 8) {
				ee->out = 1;
				ee->state = EE_MACK;
			} else
				ee->out = (ee->shift >> (7 - ee->nbits)) & 1;
			break;
		case EE_MACK:
			if (ee->reading) {
				ee->shift = ee->data[ee->addr];
				ee->addr = (ee->addr + 1) %
				    VT525_NVRAM_SIZE;
				ee->out = ee->shift >> 7;
				ee->nbits = 0;
				ee->state = EE_TX;
			} else
				ee->state = EE_IDLE;
			break;
		default:
			break;
		}
	}
	ee->scl = scl;
	ee->sda = sda;
}

/* A whole byte has arrived; acknowledge it or not. */
static void
ee_byte(struct eeprom *ee)
{
	uint8_t b = ee->shift;

	ee->reading = 0;
	switch (ee->phase) {
	case EE_DEVSEL:
		if ((b & 0xf0) != 0xa0) {
			ee->state = EE_IDLE;
			return;
		}
		if (b & 0x01) {
			ee->addr = ((b & 0x0e) << 7) | (ee->addr & 0xff);
			ee->reading = 1;
		} else {
			ee->addr = (b & 0x0e) << 7;
			ee->phase = EE_ADDR;
		}
		break;
	case EE_ADDR:
		ee->addr = (ee->addr & 0x700) | b;
		ee->phase = EE_DATA;
		break;
	case EE_DATA:
		if (ee->data[ee->addr] != b) {
			ee->data[ee->addr] = b;
			ee->dirty = 1;
		}
		/* a write does not cross a 16 byte page */
		ee->addr = (ee->addr & ~0x0f) | ((ee->addr + 1) & 0x0f);
		break;
	}
	ee->out = 0;
	ee->state = EE_ACK;
}

/* Bt481 RAMDAC: 256 entries of three 6-bit values. */

static void
dac_write(struct vt525 *vt, int reg, uint8_t v)
{
	switch (reg) {
	case 0:
	case 3:
		vt->pal_addr = v;
		vt->pal_comp = 0;
		break;
	case 1:
		if (vt->pal[vt->pal_addr][vt->pal_comp] != (v & 0x3f)) {
			vt->pal[vt->pal_addr][vt->pal_comp] = v & 0x3f;
			vt->generation++;
		}
		if (++vt->pal_comp == 3) {
			vt->pal_comp = 0;
			vt->pal_addr++;
		}
		break;
	case 2:
		vt->pal_mask = v;
		vt->generation++;
		break;
	default:
		vt->pal_other[reg] = v;
		break;
	}
}

static uint8_t
dac_read(struct vt525 *vt, int reg)
{
	uint8_t v;

	switch (reg) {
	case 0:
	case 3:
		return vt->pal_addr;
	case 1:
		v = vt->pal[vt->pal_addr][vt->pal_comp];
		if (++vt->pal_comp == 3) {
			vt->pal_comp = 0;
			vt->pal_addr++;
		}
		return v;
	case 2:
		return vt->pal_mask;
	default:
		return vt->pal_other[reg];
	}
}

/*
 * Display.  A table in low RAM gives the row of display memory shown on
 * each line of the screen and an attribute byte for the line; bit 1 of a
 * register chooses between two copies of the table.  Fonts are in RAM.
 */

unsigned int
vt525_generation(const struct vt525 *vt)
{
	return vt->generation;
}

void
vt525_screen(const struct vt525 *vt, struct vt525_screen *s)
{
	const uint8_t *table;
	int height, n, y = 0, first, last, offset;

	table = &vt->ram[LINE_TABLE | ((vt->regs[REG_LINESEL] & 0x02) << 6)];
	/* mode bits 0-3 = scanlines to a row - 1, bit 4 = 132 columns */
	height = (vt->regs[REG_MODE] & 0x0f) + 1;
	s->columns = (vt->regs[REG_MODE] & 0x10) ? 132 : 80;
	s->cellwidth = (vt->regs[REG_MODE] & 0x10) ? 6 : 10;
	s->cellheight = height;
	/*
	 * Smooth scrolling: the lines from first to last, one more than
	 * there is room for, are shown from offset scanlines down the
	 * first of them, in the room of one line fewer.  The firmware
	 * moves the offset on at each frame.  3Fh for the lines is none.
	 */
	first = vt->regs[REG_SCROLLFIRST] & 0x3f;
	last = vt->regs[REG_SCROLLLAST] & 0x3f;
	offset = vt->regs[REG_SCROLL] & 0x1f;
	if (offset > height)
		offset = height;
	for (n = 0; n < VT525_MAXLINES && y < VT525_HEIGHT; n++) {
		s->lines[n].row = table[n];
		s->lines[n].attr = table[0x40 + n];
		s->lines[n].y = y;
		s->lines[n].height = height;
		s->lines[n].skip = 0;
		if (first < last && last < VT525_MAXLINES) {
			if (n == first) {
				s->lines[n].skip = offset;
				s->lines[n].height = height - offset;
			} else if (n == last)
				s->lines[n].height = offset;
		}
		if (y + s->lines[n].height > VT525_HEIGHT)
			break;
		y += s->lines[n].height;
		if (s->lines[n].attr & 0x40) {
			n++;
			break;
		}
	}
	s->nlines = n;
}

void
vt525_cell(const struct vt525 *vt, int row, int col, struct vt525_cell *cell)
{
	*cell = vt->cells[(row & (ROWS - 1)) * COLS + (col & (COLS - 1))];
}

/* The Unicode character a cell shows, or U+FFFD if that is not known. */
uint32_t
vt525_unicode(const struct vt525_cell *cell)
{
	int font = cell->attr & 0x03;
	uint32_t c = 0;

	if (cell->page == 0 && font < 3)
		c = glyphs[font][cell->ch];
	return c != 0 ? c : 0xfffd;
}

/* Draw the screen as VT525_WIDTH by VT525_HEIGHT pixels of 0x00rrggbb. */
void
vt525_render(const struct vt525 *vt, uint32_t *pix)
{
	struct vt525_screen s;
	const struct vt525_cell *cell, *row;
	const struct vt525_line *line;
	uint32_t pen[256], fg, bg, frame, edge, addr, *dest;
	unsigned int bits, fgi, bgi, gcol, gr;
	int blink, i, l, r, col, x, gx, across;

	for (i = 0; i < 256; i++) {
		const uint8_t *e = vt->pal[i & vt->pal_mask];

		pen[i] = ((uint32_t)((e[0] << 2) | (e[0] >> 4)) << 16) |
		    (((e[1] << 2) | (e[1] >> 4)) << 8) |
		    ((e[2] << 2) | (e[2] >> 4));
	}
	blink = (vt->frame / BLINK_FRAMES) & 1;

	vt525_screen(vt, &s);
	memset(pix, 0, VT525_WIDTH * VT525_HEIGHT * sizeof(*pix));
	for (l = 0; l < s.nlines; l++) {
		line = &s.lines[l];
		row = &vt->cells[line->row * COLS];
		/*
		 * The frame of a window: lines at the sides of its rows and
		 * along the top and bottom ones.  Framed windows of Set-Up
		 * turned off leaves the lines' attributes as they were and
		 * makes the colour in 7FB9 entry 0, that of the background.
		 */
		edge = pen[vt->regs[REG_FRAME]];
		frame = (line->attr & VT525_LINE_SIDES) ? edge : 0;
		for (r = line->skip; r < line->skip + line->height; r++) {
			dest = &pix[(line->y + r - line->skip) * VT525_WIDTH];
			across = ((line->attr & VT525_LINE_BELOW) &&
			    r == s.cellheight - 1) ||
			    ((line->attr & VT525_LINE_ABOVE) && r == 0);
			*dest++ = frame;
			for (col = 0; col < s.columns; col++) {
				cell = &row[col];
				/*
				 * XXX blink shows as normal and dim in turn;
				 * that it uses the dim colours is a guess
				 */
				fgi = cell->color >> 4;
				bgi = cell->color & 0x0f;
				if (cell->rend & VT525_REND_DIM) {
					fgi |= 0x10;
					bgi |= 0x10;
				}
				/*
				 * Mode bit 6 is the light screen background
				 * of Set-Up, and DECSCNM: every cell has its
				 * colours the other way round, so one that
				 * is written reversed is as it would be.
				 */
				if (!(cell->rend & VT525_REND_REVERSE) !=
				    !(vt->regs[REG_MODE] & 0x40)) {
					i = fgi;
					fgi = bgi;
					bgi = i;
				}
				if ((cell->rend & VT525_REND_BLINK) && blink)
					fgi |= 0x10;
				/* nothing of an invisible character shows */
				if (cell->rend & VT525_REND_INVISIBLE)
					fgi = bgi;
				fg = pen[fgi];
				bg = pen[bgi];

				gr = r;
				if (cell->size & VT525_SIZE_DHEIGHT) {
					if (cell->size & VT525_SIZE_BOTTOM)
						gr += s.cellheight;
					gr /= 2;
				}
				/*
				 * 128 bytes a scanline for the same 8
				 * characters of 10 fonts: the left 8 pixels
				 * of each, then two more bits each, packed
				 * in nibbles.  The low bits of the cell's
				 * attribute byte choose the font.
				 */
				if (cell->page != 0) {
					/* a soft font; see cell_command() */
					gcol = cell->ch & 0x7f;
					addr = ((uint32_t)cell->page << 15) +
					    (cell->attr >> 4) * 0x800 +
					    gr * 0x80;
					addr &= RAM_SIZE - 1;
				} else {
					gcol = cell->ch >> 5;
					if (cell->attr & 0x03)
						gcol += 8 +
						    (cell->attr & 0x03) * 8;
					addr = FONT_RAM +
					    ((cell->ch >> 3) & 3) * 0x4000 +
					    (cell->ch & 7) * 0x800 + gr * 0x80;
				}
				bits = vt->ram[addr + gcol] |
				    (((vt->ram[addr + 0x50 + gcol / 2] >>
				    ((gcol & 1) * 4)) & 3) << 8);
				/*
				 * The underline is a scanline of the shape,
				 * so a double height character has it once,
				 * two scanlines thick, in its bottom half.
				 * XXX which scanline it is in rows of 10 and 8
				 */
				if ((cell->rend & VT525_REND_UNDERLINE) &&
				    gr == (unsigned int)s.cellheight - 2)
					bits = 0x3ff;
				else if (cell->size & VT525_SIZE_DWIDTH)
					bits &= (1U << s.cellwidth) - 1;
				if (across) {
					bits = 0x3ff;
					fg = edge;
				}
				for (x = 0; x < s.cellwidth; x++) {
					gx = x;
					if (cell->size & VT525_SIZE_DWIDTH)
						gx = (x + cell->half *
						    s.cellwidth) / 2;
					*dest++ = (bits >> gx) & 1 ? fg : bg;
				}
			}
			*dest = frame;
		}
	}
}
