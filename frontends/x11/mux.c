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
 * The host's side of TD/SMP, the protocol by which a DEC terminal carries
 * several sessions over one serial line.  It is what a terminal server did
 * for a VT420 or VT520: here it is done for the terminal's Comm1, with a
 * program for each session.
 *
 * A command is DC4, an opcode, parameters and FS, a parameter being its
 * value plus 40h; sessions are named A to D.  Either side may send for a
 * session only as many characters as the other has granted it credits
 * for.  Outside commands, characters belong to the session last selected
 * by the side sending them, and a DC4, XON or XOFF among them is sent as
 * DC4 and a letter.  What this firmware was seen to do is in
 * https://github.com/dgl/vt525-research/blob/main/re/notes/tdsmp.md
 */

#include <stdint.h>
#include <string.h>

#include "extern.h"

#define DC4		0x14
#define FS		0x1c
#define XON		0x11
#define XOFF		0x13

#define GRANT		2048	/* credits kept out for each session */
#define LOW		512	/* topped up when fewer are left */
#define PROBE		2000	/* ms between askings if it will */

struct msession {
	int	alive;		/* its program is running */
	int	open;
	int	credits;	/* characters we may send the terminal */
	int	granted;	/* characters it may still send us */
};

static struct msession	ms[MUX_MAX];
static int		nms;
static int		enabled;
static int		paused;		/* the terminal sent XOFF */
static int		rx_session = -1; /* the one it is sending for */
static int		tx_session = -1; /* the one we last selected */
static int		incommand;	/* 1 after DC4, 2 in a command */
static uint8_t		command[64];
static size_t		commandlen;
static uint8_t		queue[1024];	/* commands to be sent */
static size_t		queuelen;
static int64_t		probed = -PROBE;

static void	send(const char *, int, const uint8_t *, size_t);
static void	result(uint8_t, uint8_t, int);
static void	grant(int);
static void	data(uint8_t);
static void	handle(const uint8_t *, size_t);
static int	which(uint8_t);
static int	decode(const uint8_t *, size_t);
static void	open_all(void);
static void	start(void);

/*
 * Keep a copy of where things stand, or go back to it: the terminal is
 * run ahead of time to see what it will do, and that is then undone.
 */
void
mux_keep(int back)
{
	static struct msession	k_ms[MUX_MAX];
	static uint8_t		k_command[sizeof(command)];
	static uint8_t		k_queue[sizeof(queue)];
	static size_t		k_commandlen, k_queuelen;
	static int		k_enabled, k_paused, k_rx, k_tx, k_incommand;

	if (!back) {
		memcpy(k_ms, ms, sizeof(ms));
		memcpy(k_command, command, sizeof(command));
		memcpy(k_queue, queue, sizeof(queue));
		k_commandlen = commandlen;
		k_queuelen = queuelen;
		k_enabled = enabled;
		k_paused = paused;
		k_rx = rx_session;
		k_tx = tx_session;
		k_incommand = incommand;
	} else {
		memcpy(ms, k_ms, sizeof(ms));
		memcpy(command, k_command, sizeof(command));
		memcpy(queue, k_queue, sizeof(queue));
		commandlen = k_commandlen;
		queuelen = k_queuelen;
		enabled = k_enabled;
		paused = k_paused;
		rx_session = k_rx;
		tx_session = k_tx;
		incommand = k_incommand;
	}
}

void
mux_init(int n)
{
	int i;

	nms = n;
	for (i = 0; i < n; i++)
		ms[i].alive = 1;
}

/* Whether sessions are being carried, and not just the first as it is. */
int
mux_enabled(void)
{
	return enabled;
}

int
mux_paused(void)
{
	return paused;
}

/* Queue a command: an opcode string, a session or -1, and parameters. */
static void
send(const char *op, int s, const uint8_t *p, size_t len)
{
	size_t oplen = strlen(op);

	if (queuelen + oplen + len + 3 > sizeof(queue))
		return;
	queue[queuelen++] = DC4;
	memcpy(queue + queuelen, op, oplen);
	queuelen += oplen;
	if (s >= 0)
		queue[queuelen++] = 'A' + s;
	memcpy(queue + queuelen, p, len);
	queuelen += len;
	queue[queuelen++] = FS;
}

/* Report on a command of the terminal's about a session. */
static void
result(uint8_t op, uint8_t id, int ok)
{
	uint8_t p[3];

	p[0] = op;
	p[1] = id;
	p[2] = ok ? '@' : 'e';
	send("=", -1, p, 3);
}

/* Keep the terminal in credits for a session. */
static void
grant(int s)
{
	uint8_t p[3];
	int add;

	if (!ms[s].open || ms[s].granted >= LOW)
		return;
	add = GRANT - ms[s].granted;
	ms[s].granted += add;
	p[0] = 0x20 | ((add >> 10) & 0x1f);
	p[1] = 0x20 | ((add >> 5) & 0x1f);
	p[2] = 0x40 | ((add >> 10) & 0x20) | (add & 0x1f);
	send("+", s, p, 3);
}

/* The number of credits in the parameters after a session's name. */
static int
decode(const uint8_t *p, size_t len)
{
	int hi = 0, mid = 0, z;

	if (len == 0)
		return 0;
	z = p[len - 1];
	if (len >= 2)
		mid = p[len - 2] & 0x1f;
	if (len >= 3)
		hi = p[len - 3] & 0x1f;
	return ((z & 0x20) << 10) | (hi << 10) | (mid << 5) | (z & 0x1f);
}

static int
which(uint8_t id)
{
	int s = id - 'A';

	return s >= 0 && s < nms ? s : -1;
}

static void
open_all(void)
{
	int s;

	for (s = 0; s < nms; s++)
		if (ms[s].alive && !ms[s].open)
			send("\"", s, (const uint8_t *)"@", 1);
}

static void
start(void)
{
	if (!enabled) {
		enabled = 1;
		open_all();
	}
}

/* A character of a session's from the terminal. */
static void
data(uint8_t b)
{
	int s = rx_session;

	if (s < 0 || !ms[s].alive)
		return;
	ms[s].granted--;
	host_key(s, b);
	grant(s);
}

static void
handle(const uint8_t *c, size_t len)
{
	const uint8_t *p = c + 1;
	uint8_t n[3];
	int s, i;

	if (len == 0)
		return;
	len--;
	s = len > 0 ? which(p[0]) : -1;

	switch (c[0]) {
	case '!':
		if (len > 0 && p[0] == '@') {
			/* it is not doing this: begin again, say we are */
			enabled = 0;
			rx_session = tx_session = -1;
			for (i = 0; i < nms; i++) {
				ms[i].open = 0;
				ms[i].credits = ms[i].granted = 0;
			}
			n[0] = 'A';
			n[1] = len > 1 ? p[1] : 'A';
			n[2] = '@' + nms;
			send("!", -1, n, 3);
		} else {
			/* its answer to our asking */
			send("=!a@", -1, NULL, 0);
			if (len > 0 && p[0] == 'B') {
				/* it has sessions from before: ask which */
				enabled = 1;
				send(";", -1, NULL, 0);
			} else
				start();
		}
		break;
	case '=':
		if (len >= 2 && p[0] == '!' && p[len - 1] == '@')
			start();
		else if (len >= 3 && p[0] == '"' && (p[len - 1] == '@' ||
		    p[len - 1] == 'c') && (s = which(p[1])) >= 0) {
			ms[s].open = 1;
			grant(s);
		}
		break;
	case '"':			/* it opens a session */
		if (len == 0)
			break;
		result('"', p[0], s >= 0);
		if (s >= 0) {
			ms[s].open = 1;
			grant(s);
		}
		break;
	case '#':			/* what follows is this session's */
		if (len == 0)
			break;
		rx_session = s;
		result('#', p[0], s >= 0);
		if (s >= 0)
			grant(s);
		break;
	case '+':
		if (s < 0)
			break;
		/* the report on our opening it does not always come */
		ms[s].open = 1;
		ms[s].credits += decode(p + 1, len - 1);
		if (ms[s].credits > 65535)
			ms[s].credits = 65535;
		grant(s);
		break;
	case '0':
		if (len == 0)
			break;
		if (s >= 0)
			ms[s].credits = 0;
		result('0', p[0], 1);
		break;
	case '-':
		if (len == 0)
			break;
		result('-', p[0], 1);
		if (s >= 0) {
			ms[s].granted = 0;
			grant(s);
		}
		break;
	case '*':
		if (len == 0)
			break;
		for (i = 0; i < nms; i++)
			if (p[0] == '@' || i == s)
				ms[i].credits = ms[i].granted = 0;
		result('*', p[0], 1);
		for (i = 0; i < nms; i++)
			grant(i);
		break;
	case '.':
		if (len == 0)
			break;
		if (s >= 0)
			ms[s].open = 0;
		result('.', p[0], 1);
		break;
	case '/':
		enabled = 0;
		send("=/a@", -1, NULL, 0);
		break;
	case '?':
		if (len == 0)
			break;
		result('?', p[0], s >= 0 && ms[s].open);
		break;
	case '<':			/* it begins to name its sessions */
		send("=<a@", -1, NULL, 0);
		break;
	case '>':			/* and has done: open the others */
		send("=>a@", -1, NULL, 0);
		open_all();
		break;
	case ';':
		send("=;a@", -1, NULL, 0);
		send("<", -1, NULL, 0);
		open_all();
		send(">", -1, NULL, 0);
		break;
	}
}

/*
 * A character from the terminal.  Until sessions are being carried all
 * but its answer to our asking are the first session's, as they come.
 */
void
mux_from_terminal(uint8_t b)
{
	if (enabled && (b == XON || b == XOFF)) {
		/* of the line, wherever they come */
		paused = b == XOFF;
		return;
	}
	switch (incommand) {
	case 0:
		if (b == DC4)
			incommand = 1;
		else if (enabled)
			data(b);
		else
			host_key(0, b);
		return;
	case 1:
		if (enabled && (b == 'Q' || b == 'S' || b == 'T')) {
			incommand = 0;
			data(b == 'Q' ? XON : b == 'S' ? XOFF : DC4);
			return;
		}
		if (!enabled && b != '!') {
			/* a Ctrl-T that was typed */
			incommand = 0;
			host_key(0, DC4);
			mux_from_terminal(b);
			return;
		}
		incommand = 2;
		commandlen = 0;
		/* FALLTHROUGH */
	default:
		if (b == FS) {
			incommand = 0;
			handle(command, commandlen);
		} else if (commandlen < sizeof(command))
			command[commandlen++] = b;
		else
			incommand = 0;		/* not a command: noise */
		return;
	}
}

/* Ask the terminal, now and then, whether it will carry sessions. */
void
mux_tick(int64_t now)
{
	uint8_t p[3];

	if (enabled || now - probed < PROBE)
		return;
	probed = now;
	paused = 0;
	p[0] = '@';
	p[1] = 'A';
	p[2] = '@' + nms;
	send("!", -1, p, 3);
}

/*
 * Take the commands waiting to be sent, if they fit; with no room given,
 * only say how much there is.
 */
size_t
mux_commands(uint8_t *out, size_t size)
{
	size_t len = queuelen;

	if (out == NULL)
		return len;
	if (len > size)
		return 0;
	memcpy(out, queue, len);
	queuelen = 0;
	return len;
}

/* How many characters of a session's the terminal will take now. */
int
mux_credits(int s)
{
	return enabled && !paused && ms[s].open ? ms[s].credits : 0;
}

/*
 * Make len characters of a session's, no more than it has credits for,
 * ready for the line; out has room for twice as many and four more.
 */
size_t
mux_data(int s, const uint8_t *in, size_t len, uint8_t *out)
{
	size_t i, n = 0;

	if (tx_session != s) {
		out[n++] = DC4;
		out[n++] = '#';
		out[n++] = 'A' + s;
		out[n++] = FS;
		tx_session = s;
	}
	for (i = 0; i < len; i++) {
		if (in[i] == DC4 || in[i] == XON || in[i] == XOFF) {
			out[n++] = DC4;
			out[n++] = in[i] == DC4 ? 'T' : in[i] == XON ? 'Q' :
			    'S';
		} else
			out[n++] = in[i];
	}
	ms[s].credits -= len;
	return n;
}

/* A session's program has ended. */
void
mux_closed(int s)
{
	ms[s].alive = 0;
	if (ms[s].open) {
		ms[s].open = 0;
		send(".", s, (const uint8_t *)"@", 1);
	}
}
