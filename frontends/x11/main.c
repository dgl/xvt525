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

#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <langinfo.h>
#include <limits.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "extern.h"
#include "vt525.h"

#include "nvdefault.h"

#define SLICE		10		/* ms between looks at the world */
#define MUXSPEED	19200		/* what sessions are told the line is */
#define MAXSLICE	100		/* ms of terminal time made up at once */
#define HURRY		600		/* ms it takes to load a shape */
#define MAXHURRY	3000
#define MAXSTALL	1000		/* ms to wait for it to catch up */
#define LOOKAHEAD	500		/* ms the terminal is run on when idle */
#define MAXLOOKAHEAD	8000		/* when it has been idle for a while */
#define BOOTLIMIT	60000000	/* us of start-up run at full speed */
#define SETTLE		1500000		/* us from port running to listening */
#define NVRAMDELAY	1000		/* ms from a change to writing it out */

#define RAWSIZE		1024
#define PENDSIZE	(UTF8_CHUNK * UTF8_EXPAND > RAWSIZE + FILTER_MAX ? \
			    UTF8_CHUNK * UTF8_EXPAND : RAWSIZE + FILTER_MAX)
#define MUXSHARE	128		/* characters a session sends in turn */

/* One of the terminal's sessions, and the program that is on it. */
struct session {
	int		master;		/* its pseudo-terminal, -1 once gone */
	pid_t		pid;
	struct utf8	utf8;
	struct filter	filter;
	/* from the program: as it came, and as the terminal is to have it */
	uint8_t		raw[RAWSIZE];
	size_t		rawlen, rawpos;
	uint8_t		pend[PENDSIZE];
	size_t		pendlen, pendpos;
	int64_t		stall;		/* since when, waiting; -1 if not */
	/* from the terminal, and what is pasted, to the program */
	uint8_t		out[8192 + 65536];
	size_t		outlen;
	int		rows, columns;	/* as its pseudo-terminal has them */
	int		width, height;	/* of a character, likewise */
};

static uint8_t	rom[VT525_ROM_SIZE];

static struct session	sessions[MUX_MAX];
static int		nsessions = 1;
static int		turn;		/* whose turn it is on the line */

/* On its way to the terminal: emptied before it is filled again. */
static uint8_t		line[PENDSIZE * 2 + 16];
static size_t		linelen, linepos;
static const struct utf8 *linefast;	/* whose parts of it need not wait */
static int		fastpos;

static int		translate;
static int		authentic;
static int		secure = 1;	/* leave out what is not safe to send */
static int		fast;		/* nothing waits for the line */
static int		looking;	/* running the terminal on, to see */
static struct vt525	*terminal;
static int64_t		stalled = -1;	/* since when, waiting to go on */
static int		hurry;		/* ms to run the terminal on */
static volatile sig_atomic_t gotchild;

static __dead void usage(void);
static int	sharing(const struct vt525 *);
static void	line_speed(const struct vt525 *, int *, int *);
static void	sigchld(int);
static void	load_rom(const char *);
static int	open_nvram(const char *, uint8_t *);
static void	save_nvram(int, const uint8_t *);
static char	*default_path(const char *);
static int	rx(void *);
static void	tx(void *, uint8_t);
static void	gone(struct session *);
static int	take(struct session *);
static void	fill(void);
static void	fill_plain(struct session *);
static void	fill_mux(void);
static int	drained(void);
static void	translate_mux(struct session *);
static void	drain(struct session *);
static int	running(void);
static int64_t	now_ms(void);

/*
 * The speed of the line, for programs that ask.  Sessions that share it
 * get nothing like it: the terminal lets a session send it some 2500
 * characters a second at best, whatever the speed, and a program that
 * pads for a faster line than that keeps the terminal busy with padding
 * for several times as long as it meant to.
 */
static void
line_speed(const struct vt525 *vt, int *tx, int *rx)
{
	vt525_speed(vt, 0, tx, rx);
	if (nsessions > 1) {
		if (*tx > MUXSPEED)
			*tx = MUXSPEED;
		if (*rx > MUXSPEED)
			*rx = MUXSPEED;
	}
}

/* Whether two or more of the terminal's sessions are on Comm1. */
static int
sharing(const struct vt525 *vt)
{
	int n, port, count = 0;

	for (n = 1; n <= MUX_MAX; n++) {
		if ((port = vt525_port(vt, n)) == -1)
			return 1;	/* who knows: ask */
		count += port == 1;
	}
	return count >= 2;
}

static __dead void
usage(void)
{
	fprintf(stderr, "usage: %s [-AFkSUu] [-m sessions] [-n nvram] "
	    "[-r rom] [-s scale] [-t term]\n\t[command [argument ...]]\n",
	    getprogname());
	exit(1);
}

static void
sigchld(int sig)
{
	(void)sig;
	gotchild = 1;
}

static void
load_rom(const char *path)
{
	struct stat sb;
	ssize_t n;
	size_t off = 0;
	int fd;

	if ((fd = open(path, O_RDONLY)) == -1)
		err(1, "%s", path);
	if (fstat(fd, &sb) == -1)
		err(1, "%s", path);
	if (sb.st_size != VT525_ROM_SIZE)
		errx(1, "%s: not a %d byte ROM image", path, VT525_ROM_SIZE);
	while (off < sizeof(rom)) {
		if ((n = read(fd, rom + off, sizeof(rom) - off)) == -1) {
			if (errno == EINTR)
				continue;
			err(1, "%s", path);
		}
		if (n == 0)
			errx(1, "%s: short read", path);
		off += n;
	}
	close(fd);
}

/*
 * Open the file the EEPROM is kept in, and load it if it has contents.
 * If it has none the terminal starts with its factory settings, or ours.
 */
static int
open_nvram(const char *path, uint8_t *data)
{
	uint8_t buf[VT525_NVRAM_SIZE];
	ssize_t n;
	int fd;

	if ((fd = open(path, O_RDWR | O_CREAT, 0600)) == -1)
		err(1, "%s", path);
	if ((n = pread(fd, buf, sizeof(buf), 0)) == -1)
		err(1, "%s", path);
	if (n == (ssize_t)sizeof(buf))
		memcpy(data, buf, sizeof(buf));
	else {
		if (n != 0)
			warnx("%s: wrong size, ignored", path);
		if (!authentic)
			memcpy(data, nvdefault, sizeof(nvdefault));
	}
	return fd;
}

static void
save_nvram(int fd, const uint8_t *data)
{
	if (pwrite(fd, data, VT525_NVRAM_SIZE, 0) != VT525_NVRAM_SIZE)
		warn("saving settings");
}

/* The name of a file in ~/.vt525, making the directory if need be. */
static char *
default_path(const char *file)
{
	const char *home;
	char *dir, *path;

	if ((home = getenv("HOME")) == NULL || *home == '\0')
		errx(1, "HOME is not set");
	if (asprintf(&dir, "%s/.vt525", home) == -1 ||
	    asprintf(&path, "%s/%s", dir, file) == -1)
		err(1, NULL);
	if (mkdir(dir, 0700) == -1 && errno != EEXIST)
		err(1, "%s", dir);
	free(dir);
	return path;
}

/*
 * The terminal asks for the next character on its line.  With VT525_RX_NOW
 * it does not wait the time a character takes at the speed of the line.
 */
static int
rx(void *arg)
{
	int i, b;

	(void)arg;
	if (linepos == linelen) {
		/* not what is read while only looking ahead: it is undone */
		if (looking)
			return -1;
		fill();
		if (linepos == linelen)
			return -1;
	}
	b = line[linepos];
	if (fast)
		b |= VT525_RX_NOW;
	/* shapes for the soft font do not wait for the line */
	for (i = fastpos; linefast != NULL && i < linefast->nfast; i++) {
		if (linepos >= linefast->fast[i].start +
		    linefast->fast[i].len) {
			fastpos = i + 1;
			continue;
		}
		if (linepos >= linefast->fast[i].start) {
			b |= VT525_RX_NOW;
			if (linepos == linefast->fast[i].start &&
			    hurry < MAXHURRY)
				hurry += HURRY;
		}
		break;
	}
	if (++linepos == linelen && (linefast != NULL || drained()))
		soft_end();
	return b;
}

static void
tx(void *arg, uint8_t b)
{
	(void)arg;
	if (nsessions > 1)
		mux_from_terminal(b);
	else
		host_key(0, b);
}

/* A character from the terminal for the program on a session. */
void
host_key(int n, uint8_t b)
{
	struct session *s = &sessions[n];

	if (s->master == -1 || s->outlen + 2 > sizeof(s->out))
		return;
	if (translate)
		s->outlen += utf8_from_terminal(b, s->out + s->outlen);
	else
		s->out[s->outlen++] = b;
}

/*
 * Text pasted into the window goes to the program as if typed: a line
 * ends with a carriage return, and other control characters are left out
 * so that pasting cannot act as anything but typing.
 */
void
host_paste(const unsigned char *data, size_t len, int isutf8)
{
	struct session *s = &sessions[0];
	size_t i;
	uint32_t cp;
	int need, n;

	/* to the session that has the keyboard */
	if (mux_enabled() && (n = vt525_session(terminal)) >= 1 &&
	    n <= nsessions)
		s = &sessions[n - 1];
	if (s->master == -1)
		return;

	for (i = 0; i < len && s->outlen + 4 <= sizeof(s->out); i++) {
		cp = data[i];
		need = 0;
		if (isutf8 && cp >= 0x80) {
			if ((cp & 0xe0) == 0xc0)
				cp &= 0x1f, need = 1;
			else if ((cp & 0xf0) == 0xe0)
				cp &= 0x0f, need = 2;
			else if ((cp & 0xf8) == 0xf0)
				cp &= 0x07, need = 3;
			else
				continue;
			for (; need > 0 && i + 1 < len &&
			    (data[i + 1] & 0xc0) == 0x80; need--)
				cp = (cp << 6) | (data[++i] & 0x3f);
			if (need > 0)
				continue;
		}
		if (cp == '\n') {
			if (i > 0 && data[i - 1] == '\r')
				continue;
			cp = '\r';
		}
		if ((cp < 0x20 && cp != '\t' && cp != '\r') ||
		    (cp >= 0x7f && cp < 0xa0) || cp > 0x10ffff)
			continue;
		if (!translate)
			s->out[s->outlen++] = cp < 0x100 ? cp : '?';
		else if (cp < 0x80)
			s->out[s->outlen++] = cp;
		else if (cp < 0x800) {
			s->out[s->outlen++] = 0xc0 | (cp >> 6);
			s->out[s->outlen++] = 0x80 | (cp & 0x3f);
		} else if (cp < 0x10000) {
			s->out[s->outlen++] = 0xe0 | (cp >> 12);
			s->out[s->outlen++] = 0x80 | ((cp >> 6) & 0x3f);
			s->out[s->outlen++] = 0x80 | (cp & 0x3f);
		} else {
			s->out[s->outlen++] = 0xf0 | (cp >> 18);
			s->out[s->outlen++] = 0x80 | ((cp >> 12) & 0x3f);
			s->out[s->outlen++] = 0x80 | ((cp >> 6) & 0x3f);
			s->out[s->outlen++] = 0x80 | (cp & 0x3f);
		}
	}
}

/* A session's program has ended, or closed its terminal. */
static void
gone(struct session *s)
{
	if (s->master == -1)
		return;
	close(s->master);
	s->master = -1;
	s->outlen = 0;
	if (nsessions > 1)
		mux_closed(s - sessions);
}

/* Take more from a session's program, if there is any.  0 if not. */
static int
take(struct session *s)
{
	ssize_t n;

	if (s->master == -1)
		return 0;
	/*
	 * A little at a time when it is to be translated, as which shapes
	 * the soft font has room for depends on what is on the screen.
	 */
	if ((n = read(s->master, s->raw, translate ? UTF8_CHUNK :
	    sizeof(s->raw))) == -1) {
		if (errno != EAGAIN && errno != EINTR)
			gone(s);	/* EIO: nothing has the other side open */
		return 0;
	}
	if (n == 0) {
		gone(s);
		return 0;
	}
	s->rawpos = 0;
	s->rawlen = n;
	return 1;
}

/* The line is empty: find the next of what is to go to the terminal. */
static void
fill(void)
{
	linepos = linelen = 0;
	linefast = NULL;
	fastpos = 0;
	if (nsessions > 1) {
		/* commands go whole, between what the sessions send */
		linelen = mux_commands(line, sizeof(line));
		if (linelen > 0)
			return;
		if (mux_enabled()) {
			fill_mux();
			return;
		}
	}
	fill_plain(&sessions[0]);
}

/* What one program has written, for a terminal that has it to itself. */
static void
fill_plain(struct session *s)
{
	size_t used;

	if (stalled != -1) {
		/* give up on it after a while */
		if (!soft_ready() && now_ms() - stalled < MAXSTALL)
			return;
	} else if (s->rawpos == s->rawlen && !take(s))
		return;
	if (!translate) {
		if (secure)
			linelen = filter_bytes(&s->filter, s->raw, s->rawlen,
			    line);
		else {
			linelen = s->rawlen;
			memcpy(line, s->raw, linelen);
		}
		s->rawpos = s->rawlen;
		return;
	}
	s->utf8.nfast = 0;
	soft_begin(terminal, 0, stalled == -1);
	linelen = utf8_to_terminal(&s->utf8, s->raw + s->rawpos,
	    s->rawlen - s->rawpos, line, &used);
	s->rawpos += used;
	/*
	 * Short of all of it, a place in the soft font may come free when
	 * the terminal has caught up: wait for that.
	 */
	stalled = s->utf8.held != 0 ? now_ms() : -1;
	if (linelen == 0)
		soft_end();
	else
		linefast = &s->utf8;
}

/*
 * Whether sessions sharing the line have nothing translated that is yet
 * to be put on it.
 */
static int
drained(void)
{
	int i;

	if (nsessions == 1 || !translate)
		return 0;
	for (i = 0; i < nsessions; i++)
		if (sessions[i].pendpos != sessions[i].pendlen)
			return 0;
	return 1;
}

/* More of what a session's program has written, as the terminal takes it. */
static void
translate_mux(struct session *s)
{
	size_t used;
	int i;

	s->pendpos = 0;
	if (!translate) {
		if (secure)
			s->pendlen = filter_bytes(&s->filter, s->raw,
			    s->rawlen, s->pend);
		else {
			s->pendlen = s->rawlen;
			memcpy(s->pend, s->raw, s->rawlen);
		}
		s->rawpos = s->rawlen;
		return;
	}
	soft_begin(terminal, s - sessions, s->stall == -1);
	s->pendlen = utf8_to_terminal(&s->utf8, s->raw + s->rawpos,
	    s->rawlen - s->rawpos, s->pend, &used);
	s->rawpos += used;
	/* as in fill_plain(): a place may come free in the soft font */
	s->stall = s->utf8.held != 0 ? now_ms() : -1;
	if (s->stall != -1)
		stalled = s->stall;
	/* the terminal draws its screen again for each shape: not waited for */
	for (i = 0; i < s->utf8.nfast; i++)
		if (hurry < MAXHURRY)
			hurry += HURRY;
	if (drained())
		soft_end();
}

/* A share of what the next session has, that the terminal has room for. */
static void
fill_mux(void)
{
	struct session *s;
	size_t n;
	int64_t now = now_ms();
	int i, credits;

	/*
	 * A session waits for the terminal to catch up with all it has been
	 * sent, and nothing new is begun for any meanwhile; but not for
	 * long, as a session may be kept from sending what it has.
	 */
	stalled = -1;
	for (i = 0; i < nsessions; i++)
		if (sessions[i].stall != -1 &&
		    now - sessions[i].stall < MAXSTALL)
			stalled = sessions[i].stall;

	for (i = 0; i < nsessions; i++) {
		turn = (turn + 1) % nsessions;
		s = &sessions[turn];
		credits = mux_credits(turn);
		if (s->pendpos == s->pendlen) {
			if (s->stall != -1) {
				/* give up on it after a while */
				if (!soft_ready() && now - s->stall < MAXSTALL)
					continue;
			} else if (credits <= 0 || stalled != -1 ||
			    (s->rawpos == s->rawlen && !take(s)))
				continue;
			translate_mux(s);
		}
		if (credits <= 0)
			continue;
		n = s->pendlen - s->pendpos;
		if (n > (size_t)credits)
			n = credits;
		if (n > MUXSHARE)
			n = MUXSHARE;
		if (n == 0)
			continue;
		linelen = mux_data(turn, s->pend + s->pendpos, n, line);
		s->pendpos += n;
		return;
	}
}

/* Give a session's program what the terminal has sent it. */
static void
drain(struct session *s)
{
	ssize_t n;

	while (s->master != -1 && s->outlen > 0) {
		if ((n = write(s->master, s->out, s->outlen)) == -1) {
			if (errno != EAGAIN && errno != EINTR)
				gone(s);
			return;
		}
		s->outlen -= n;
		memmove(s->out, s->out + n, s->outlen);
	}
}

/*
 * Whether to go on: until the program has ended, or with sessions being
 * carried, until all of them have.
 */
static int
running(void)
{
	int i;

	if (!mux_enabled())
		return sessions[0].master != -1;
	for (i = 0; i < nsessions; i++)
		if (sessions[i].master != -1)
			return 1;
	return 0;
}

static int64_t
now_ms(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) == -1)
		err(1, "clock_gettime");
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int
main(int argc, char *argv[])
{
	struct vt525_serial host = { rx, tx, NULL };
	struct pollfd pfd[1 + MUX_MAX];
	struct session *s;
	struct vt525 *vt, *keep;
	const char *errstr, *nvram = NULL, *rompath = NULL, *term = "vt525";
	char title[80], icon[80], shown_title[80] = "", shown_icon[80] = "";
	unsigned int bells;
	int64_t last, now, elapsed, ahead = 0, dirty_at = -1;
	int64_t lookahead = LOOKAHEAD;
	size_t before;
	pid_t pid;
	int ch, i, noshapes = 0, nvfd, rawkeys = 0, scale = 1, uflag = -1;
	int timeout, pending, stuck = 0, held, outs, status, rows, columns;
	int width, height;
	int txspeed = 0, rxspeed = 0, newtx, newrx;

	while ((ch = getopt(argc, argv, "AFkm:n:r:Ss:t:Uu")) != -1) {
		switch (ch) {
		case 'A':
			authentic = 1;
			break;
		case 'F':
			noshapes = 1;
			break;
		case 'k':
			rawkeys = 1;
			break;
		case 'm':
			nsessions = strtonum(optarg, 2, MUX_MAX, &errstr);
			if (errstr != NULL)
				errx(1, "number of sessions is %s: %s",
				    errstr, optarg);
			break;
		case 'n':
			nvram = optarg;
			break;
		case 'r':
			rompath = optarg;
			break;
		case 'S':
			secure = 0;
			break;
		case 's':
			scale = strtonum(optarg, 1, 8, &errstr);
			if (errstr != NULL)
				errx(1, "scale is %s: %s", errstr, optarg);
			break;
		case 't':
			term = optarg;
			break;
		case 'U':
			uflag = 0;
			break;
		case 'u':
			uflag = 1;
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;

	if (uflag == -1) {
		setlocale(LC_CTYPE, "");
		uflag = strcmp(nl_langinfo(CODESET), "UTF-8") == 0;
	}
	translate = uflag;
	if (authentic)
		secure = 0;
	if (secure)
		for (i = 0; i < MUX_MAX; i++)
			sessions[i].utf8.filter = &sessions[i].filter;
	for (i = 0; i < MUX_MAX; i++)
		sessions[i].stall = -1;
	/* The terminal has one soft font, which its sessions share. */
	if (translate && !noshapes) {
		/* before there is anything open for it to inherit */
		font_start();
		for (i = 0; i < nsessions; i++)
			sessions[i].utf8.soft = 1;
	}

	if (rompath == NULL)
		rompath = default_path("vt525.rom");
	if (nvram == NULL)
		nvram = default_path("nvram");

	load_rom(rompath);
	if ((vt = vt525_new(rom, sizeof(rom))) == NULL)
		err(1, NULL);
	terminal = vt;
	vt525_mend(vt, !authentic);
	nvfd = open_nvram(nvram, vt525_nvram(vt));

	x_open(scale, rawkeys, authentic);

	/*
	 * The power-on tests take ten seconds of the terminal's time, and
	 * what it receives before they are quite over is lost.  Run through
	 * them at full speed before starting the program.
	 */
	while (!vt525_online(vt) && vt525_time(vt) < BOOTLIMIT) {
		vt525_run(vt, 20000);
		x_draw(vt);
		if (!x_events(vt))
			return 0;
	}
	vt525_run(vt, SETTLE);

	if (signal(SIGCHLD, sigchld) == SIG_ERR)
		err(1, "signal");
	line_speed(vt, &txspeed, &rxspeed);
	for (i = 0; i < nsessions; i++)
		sessions[i].pid = pty_spawn(&sessions[i].master,
		    argc > 0 ? argv : NULL, term, i + 1, txspeed, rxspeed);
	for (i = 0; i < nsessions; i++) {
		sessions[i].rows = 24;		/* as pty_spawn() has it */
		sessions[i].columns = 80;
		sessions[i].width = 10;
		sessions[i].height = 16;
	}
	for (; i < MUX_MAX; i++)
		sessions[i].master = -1;
	if (nsessions > 1)
		mux_init(nsessions);
	vt525_serial(vt, 0, &host);

	/*
	 * Programs take it that text wraps at the right margin, as terminfo
	 * says of this terminal; the terminal's own default is that it does
	 * not.  Turn it on (DECAWM) as an initialisation string would.
	 */
	if (!authentic && nsessions == 1) {
		memcpy(line, "\033[?7h", 5);
		linelen = 5;
	}

	bells = vt525_bells(vt);	/* it rang at power on */
	if ((keep = vt525_new(rom, VT525_ROM_SIZE)) == NULL)
		err(1, NULL);

	/*
	 * Everything is open; all that is left is reading and writing, and
	 * telling the pseudo-terminals the speed of the line.
	 */
	if (pledge("stdio tty", NULL) == -1)
		err(1, "pledge");

	pfd[0].fd = x_fd();
	pfd[0].events = POLLIN;

	last = now_ms();
	for (;;) {
		now = now_ms();
		elapsed = now - last;
		last = now;
		if (elapsed > MAXSLICE)
			elapsed = MAXSLICE;

		/*
		 * A terminal whose sessions do not share Comm1 is not
		 * asked whether it will carry them: it would show the
		 * question on its screen.
		 */
		if (nsessions > 1 && (mux_enabled() || sharing(vt)))
			mux_tick(now);
		if (linepos == linelen)
			fill();
		pending = linepos != linelen;

		/*
		 * With the Fkey rate limit of Set-Up set to None, what
		 * programs write is not held to the speed of the line or
		 * of the terminal: while there is any, the terminal is
		 * given it as fast as it takes it and is run as fast as
		 * this machine can, unless it has stopped taking it.
		 *
		 * The terminal also draws its whole screen again when given
		 * a shape for its soft font.  That is our doing and not the
		 * program's, so the time it takes is not waited for either.
		 */
		fast = !authentic && vt525_fkey_limit(vt, 1) == 0;
		if (((fast && pending && !stuck) || stalled != -1) &&
		    hurry < MAXSLICE)
			hurry = MAXSLICE;
		before = linepos;
		/*
		 * Not with a key held down: the terminal repeats a key by
		 * its own clock, and would for time that did not pass.
		 */
		held = x_keydown();
		if (hurry > 0 && !held) {
			elapsed += hurry < MAXSLICE ? hurry : MAXSLICE;
			hurry -= hurry < MAXSLICE ? hurry : MAXSLICE;
		}
		if (elapsed > 0) {
			vt525_run(vt, elapsed * 1000);
			if (pending)
				stuck = linepos == before;
		}
		if (linepos == linelen)
			stuck = 0;

		for (i = 0; i < nsessions; i++)
			drain(&sessions[i]);
		if (!running())
			break;
		x_draw(vt);

		if (vt525_bells(vt) != bells) {
			bells = vt525_bells(vt);
			x_bell();
		}

		/* The window is called what a program called the session. */
		vt525_title(vt, 0, title, sizeof(title));
		vt525_title(vt, 1, icon, sizeof(icon));
		if (strcmp(title, shown_title) != 0 ||
		    strcmp(icon, shown_icon) != 0) {
			memcpy(shown_title, title, sizeof(title));
			memcpy(shown_icon, icon, sizeof(icon));
			x_title(*title != '\0' ? title : "VT525",
			    *icon != '\0' ? icon : *title != '\0' ? title :
			    "VT525");
		}

		/*
		 * And what size its page is, which programs and Set-Up
		 * may change.
		 */
		for (i = 0; i < nsessions; i++) {
			s = &sessions[i];
			if (s->master == -1 ||
			    vt525_size(vt, i + 1, &rows, &columns) == -1 ||
			    vt525_cellsize(vt, i + 1, &width, &height) == -1 ||
			    (rows == s->rows && columns == s->columns &&
			    width == s->width && height == s->height))
				continue;
			s->rows = rows;
			s->columns = columns;
			s->width = width;
			s->height = height;
			pty_size(s->master, rows, columns, width, height);
		}

		/* Programs may ask their terminal what speed the line is. */
		line_speed(vt, &newtx, &newrx);
		if (newtx != txspeed || newrx != rxspeed) {
			txspeed = newtx;
			rxspeed = newrx;
			for (i = 0; i < nsessions; i++)
				if (sessions[i].master != -1)
					pty_speed(sessions[i].master,
					    txspeed, rxspeed);
		}

		if (vt525_nvram_dirty(vt))
			dirty_at = now_ms();
		if (dirty_at != -1 && now_ms() - dirty_at >= NVRAMDELAY) {
			save_nvram(nvfd, vt525_nvram(vt));
			dirty_at = -1;
		}

		outs = 0;
		for (i = 0; i < nsessions; i++)
			outs += sessions[i].outlen > 0;

		/*
		 * With nothing going to or from the terminal, run it on
		 * until it changes the screen or has something to say, and
		 * sleep until the time that happens at, so that an idle
		 * terminal wakes us only to blink its cursor.  A copy is
		 * kept of it as it is now, in case we are woken sooner.
		 */
		timeout = SLICE;
		if (x_pending() || (!held && (hurry > 0 || (fast &&
		    linepos != linelen && !stuck))))
			timeout = 0;
		else if (linepos == linelen && stalled == -1 && outs == 0 &&
		    dirty_at == -1 && (nsessions == 1 || mux_enabled())) {
			unsigned int gen = vt525_generation(vt);

			vt525_copy(keep, vt);
			mux_keep(0);
			looking = 1;
			outs = 0;
			while (ahead < lookahead && outs == 0 &&
			    vt525_generation(vt) == gen &&
			    vt525_bells(vt) == bells) {
				vt525_run(vt, SLICE * 1000);
				ahead += SLICE;
				/* it may speak to us and not to a program */
				outs = mux_commands(NULL, 0) > 0;
				for (i = 0; i < nsessions; i++)
					outs += sessions[i].outlen > 0;
			}
			looking = 0;
		}
		if (ahead > 0)
			timeout = ahead;

		for (i = 0; i < nsessions; i++) {
			s = &sessions[i];
			pfd[1 + i].fd = s->master;	/* -1 is passed over */
			pfd[1 + i].events = 0;
			/*
			 * what is read, there is room for at once; a
			 * session that may send nothing is not read
			 */
			if (linepos == linelen && stalled == -1 &&
			    s->pendpos == s->pendlen &&
			    (mux_enabled() ? mux_credits(i) > 0 : i == 0))
				pfd[1 + i].events |= POLLIN;
			if (s->outlen > 0 && ahead == 0)
				pfd[1 + i].events |= POLLOUT;
		}
		if (poll(pfd, 1 + nsessions, timeout) == -1 && errno != EINTR)
			err(1, "poll");

		if (ahead > 0) {
			/*
			 * Woken before that time, there may be something
			 * for the terminal: go back to how it was, to be
			 * run for the time that has really passed.
			 */
			if (now_ms() - last < ahead) {
				vt525_copy(vt, keep);
				mux_keep(1);
				for (i = 0; i < nsessions; i++)
					sessions[i].outlen = 0;
				lookahead = LOOKAHEAD;
			} else {
				last += ahead;
				/* left alone: look further next time */
				if (ahead == lookahead &&
				    lookahead < MAXLOOKAHEAD)
					lookahead *= 2;
			}
			ahead = 0;
		}

		if (!x_events(vt))
			break;
		if (gotchild) {
			gotchild = 0;
			while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
				for (i = 0; i < nsessions; i++)
					if (sessions[i].pid == pid)
						gone(&sessions[i]);
		}
	}

	if (dirty_at != -1 || vt525_nvram_dirty(vt))
		save_nvram(nvfd, vt525_nvram(vt));
	return 0;
}
