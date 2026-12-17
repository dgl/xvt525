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
 * Make the Alt key of a VT520 or VT525 a Meta key: have each key that
 * types a character send ESC and that character when Alt is held.
 *
 * The terminal is asked which keys those are and what they type, so it
 * is the same whatever the keyboard and its language.  A key that types
 * characters is then given a sequence of ours for Alt (DECPAK), and
 * Delete, Tab, Return and the space bar, which the terminal counts as
 * function keys, are given one as those are (DECPFK).
 */

#include <err.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <termios.h>
#include <unistd.h>

#define MAXKEY		140	/* key numbers go no higher */
#define TIMEOUT		2000	/* ms to wait for the terminal to answer */
#define UDS		100	/* function number: send a sequence */
#define ALT		3	/* modifier number */

/* The keys that type one character but are function keys all the same. */
static const int	fkeys[] = { 15, 16, 43, 61 };

static int		tty = -1;
static struct termios	saved;
static int		restore;

static __dead void usage(void);
static void	cooked(void);
static void	interrupted(int);
static void	say(const char *, ...)
		    __attribute__((__format__ (printf, 1, 2)));
static int	next(void);
static int	answer(int, int, char *, size_t);
static int	memory(int *);
static int	keytype(int);
static int	field(const char *, int, char *, size_t);
static int	alpha(int);
static int	function(int);

static __dead void
usage(void)
{
	fprintf(stderr, "usage: %s [-r]\n", getprogname());
	exit(1);
}

static void
cooked(void)
{
	if (tty != -1)
		(void)tcsetattr(tty, TCSAFLUSH, &saved);
}

static void
interrupted(int sig)
{
	cooked();
	_exit(128 + sig);
}

/* Send the terminal something. */
static void
say(const char *fmt, ...)
{
	char buf[256];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n < 0 || (size_t)n >= sizeof(buf))
		errx(1, "sequence too long");
	if (write(tty, buf, n) != n)
		err(1, "write");
}

/* The next character from the terminal, or -1 if it is too long coming. */
static int
next(void)
{
	struct pollfd pfd;
	unsigned char c;

	pfd.fd = tty;
	pfd.events = POLLIN;
	if (poll(&pfd, 1, TIMEOUT) != 1 || read(tty, &c, 1) != 1)
		return -1;
	return c;
}

/*
 * Read what the terminal says back: a control sequence that ends with
 * final, or if dcs is set a device control string that begins with it.
 * What lies between is put in buf.  Anything else that comes first, such
 * as what was typed meanwhile, is passed over.  Returns -1 if the terminal
 * does not say it.
 */
static int
answer(int dcs, int final, char *buf, size_t size)
{
	size_t n;
	int c, intro;

	for (;;) {
		/* the introducer, in seven bits or eight */
		if ((c = next()) == -1)
			return -1;
		if (c == 0x1b) {
			if ((c = next()) == -1)
				return -1;
			intro = c + 0x40;
		} else
			intro = c;
		if (intro != (dcs ? 0x90 : 0x9b))
			continue;

		for (n = 0;;) {
			if ((c = next()) == -1)
				return -1;
			if (dcs && c == 0x1b) {
				if (next() == -1)	/* the rest of ST */
					return -1;
				c = 0x9c;
			}
			if (c == 0x9c || (!dcs && c >= 0x40 && c < 0x7f))
				break;
			if (c < 0x20 || c > 0x7e)
				continue;
			if (n + 1 < size)
				buf[n++] = c;
		}
		buf[n] = '\0';
		if (!dcs) {
			if (c == final)
				return 0;
		} else if (n >= 2 && buf[0] == '"' && buf[1] == final) {
			memmove(buf, buf + 2, n - 1);
			return 0;
		}
	}
}

/* How much room there is for key definitions (DECRQPKFM), or -1. */
static int
memory(int *total)
{
	char buf[64];
	int avail;

	say("\033[+x");
	if (answer(0, 'y', buf, sizeof(buf)) == -1 ||
	    sscanf(buf, "%d;%d+", total, &avail) != 2)
		return -1;
	return avail;
}

/* 0 for a key that types characters, 1 for a function key, -1 for none. */
static int
keytype(int key)
{
	char buf[64];
	int k, type;

	say("\033[%d,u", key);
	if (answer(0, 'v', buf, sizeof(buf)) == -1 ||
	    sscanf(buf, "%d;%d,", &k, &type) != 2 || k != key)
		return -1;
	return type;
}

/* The nth part of a key definition, parts being set apart by slashes. */
static int
field(const char *def, int n, char *buf, size_t size)
{
	size_t len;

	for (; n > 0; n--) {
		if ((def = strchr(def, '/')) == NULL)
			return -1;
		def++;
	}
	len = strcspn(def, "/");
	if (len >= size)
		return -1;
	memcpy(buf, def, len);
	buf[len] = '\0';
	return 0;
}

/*
 * A key that types characters.  Its definition is the characters it
 * types, two hexadecimal digits each or a period for none, and what it
 * does with Alt.  Returns 1 if it was given a sequence or its own back,
 * 0 if it was left alone, and -1 if the terminal would not have it.
 */
static int
alpha(int key)
{
	char def[640], codes[64], fn[8], want[128], is[640];

	say("\033[%d,w", key);
	if (answer(1, '~', def, sizeof(def)) == -1 || atoi(def) != key ||
	    field(def, 1, codes, sizeof(codes)) == -1 ||
	    field(def, 2, fn, sizeof(fn)) == -1)
		return -1;
	if (restore) {
		if (atoi(fn) != UDS)
			return 0;
		say("\033P\"z%d/%d\033\\", key, key);	/* DECCKD */
		return 1;
	}
	/* types nothing alone, or an accent for the next character */
	if (strspn(codes, "0123456789ABCDEFabcdef") < 2)
		return 0;
	/* Alt and the key do something else already */
	if (atoi(fn) != 0 && atoi(fn) != UDS)
		return 0;
	(void)snprintf(want, sizeof(want), "%d/%s/%d/1B%.2s/0", key, codes,
	    UDS, codes);
	say("\033P\"y%s\033\\\033[%d,w", want, key);
	if (answer(1, '~', is, sizeof(is)) == -1 || strcasecmp(is, want) != 0)
		return -1;
	return 1;
}

/* A function key that types one character, likewise. */
static int
function(int key)
{
	char def[640], fn[8], seq[16], want[64], is[640];

	say("\033[%d;%d,w", key, ALT);
	if (answer(1, '}', def, sizeof(def)) == -1 || atoi(def) != key ||
	    field(def, 2, fn, sizeof(fn)) == -1)
		return -1;
	if (restore) {
		if (atoi(fn) != UDS || field(def, 3, seq, sizeof(seq)) == -1 ||
		    strncasecmp(seq, "1B", 2) != 0 || strlen(seq) != 4)
			return 0;
		say("\033P\"z%d/%d\033\\", key, key);	/* DECCKD */
		return 1;
	}
	/* what it sends alone */
	say("\033[%d;0,w", key);
	if (answer(1, '}', def, sizeof(def)) == -1 || atoi(def) != key ||
	    field(def, 3, seq, sizeof(seq)) == -1)
		return -1;
	if (strlen(seq) != 2)
		return 0;
	(void)snprintf(want, sizeof(want), "%d/%d/%d/1B%s/0", key, ALT, UDS,
	    seq);
	say("\033P\"x%s\033\\\033[%d;%d,w", want, key, ALT);
	if (answer(1, '}', is, sizeof(is)) == -1 || strcasecmp(is, want) != 0)
		return -1;
	return 1;
}

int
main(int argc, char *argv[])
{
	struct termios raw;
	size_t i;
	int ch, key, type, total, before, after, done = 0, failed = 0;

	while ((ch = getopt(argc, argv, "r")) != -1) {
		switch (ch) {
		case 'r':
			restore = 1;
			break;
		default:
			usage();
		}
	}
	if (argc != optind)
		usage();

	if ((tty = open("/dev/tty", O_RDWR)) == -1)
		err(1, "/dev/tty");
	if (pledge("stdio tty", NULL) == -1)
		err(1, "pledge");
	if (tcgetattr(tty, &saved) == -1)
		err(1, "tcgetattr");
	if (atexit(cooked) != 0)
		err(1, "atexit");
	(void)signal(SIGINT, interrupted);
	(void)signal(SIGTERM, interrupted);
	(void)signal(SIGHUP, interrupted);
	raw = saved;
	cfmakeraw(&raw);
	raw.c_cc[VMIN] = 1;
	raw.c_cc[VTIME] = 0;
	if (tcsetattr(tty, TCSAFLUSH, &raw) == -1)
		err(1, "tcsetattr");

	if ((before = memory(&total)) == -1)
		errx(1, "the terminal does not say how much room it has for "
		    "key definitions:\nit is not a VT520 or VT525, or it is "
		    "not being sent what asks");

	for (key = 1; key <= MAXKEY; key++) {
		if ((type = keytype(key)) == -1)
			break;		/* no such key: there are no more */
		if (type == 0)
			type = alpha(key);
		else {
			for (i = 0; i < sizeof(fkeys) / sizeof(fkeys[0]); i++)
				if (fkeys[i] == key)
					break;
			if (i == sizeof(fkeys) / sizeof(fkeys[0]))
				continue;
			type = function(key);
		}
		if (type == -1)
			failed++;
		else
			done += type;
	}
	after = memory(&total);
	cooked();

	if (failed > 0) {
		warnx("%d key%s would not take a definition (%d of %d bytes "
		    "free): there is no\nroom, key definitions are locked in "
		    "Set-Up, or the terminal is not being\nsent what defines "
		    "keys, as with xvt525 unless it is given -S", failed,
		    failed == 1 ? "" : "s", after, total);
		return 1;
	}
	printf("%d key%s %s; %d of %d bytes are free for definitions, %d "
	    "before.\n", done, done == 1 ? "" : "s",
	    restore ? "are as they were without us" :
	    "send ESC and their character with Alt", after, total, before);
	printf("To keep it so, choose \"Save key definitions\" from the "
	    "Keyboard menu of Set-Up.\n");
	return 0;
}
