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
#include "nvdefault.h"
#include "vt525.h"

#define SLICE		10		/* ms between looks at the world */
#define MAXSLICE	100		/* ms of terminal time made up at once */
#define HURRY		600		/* ms it takes to load a shape */
#define MAXHURRY	3000
#define MAXSTALL	1000		/* ms to wait for it to catch up */
#define LOOKAHEAD	500		/* ms the terminal is run on when idle */
#define MAXLOOKAHEAD	8000		/* when it has been idle for a while */
#define BOOTLIMIT	60000000	/* us of start-up run at full speed */
#define SETTLE		1500000		/* us from port running to listening */
#define NVRAMDELAY	1000		/* ms from a change to writing it out */

static uint8_t	rom[VT525_ROM_SIZE];

/* From the program to the terminal: emptied before it is filled again. */
static uint8_t	inbuf[UTF8_CHUNK * UTF8_EXPAND > 1024 ?
		    UTF8_CHUNK * UTF8_EXPAND : 1024];
static size_t	inlen, inpos;

/* From the terminal, and what is pasted, to the program. */
static uint8_t	outbuf[8192 + 65536];
static size_t	outlen;

static struct utf8	utf8;
static int		translate;
static struct vt525	*terminal;
static int		fastpos;
static uint8_t		raw[1024];	/* from the program, as it came */
static size_t		rawlen, rawpos;
static int64_t		stalled = -1;	/* since when, waiting to go on */
static int		hurry;		/* ms to run the terminal on */
static int		master = -1;
static int		authentic;	/* the terminal and no more */
static volatile sig_atomic_t gotchild;

static __dead void usage(void);
static void	sigchld(int);
static void	load_rom(const char *);
static int	open_nvram(const char *, uint8_t *);
static void	save_nvram(int, const uint8_t *);
static char	*default_path(const char *);
static int	rx(void *);
static void	tx(void *, uint8_t);
static int	pty_read(void);
static int	pty_write(void);
static int64_t	now_ms(void);

static __dead void
usage(void)
{
	fprintf(stderr, "usage: %s [-AFkUu] [-n nvram] [-r rom] [-s scale] "
	    "[-t term] [command [argument ...]]\n", getprogname());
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

/* Open the file the EEPROM is kept in, and load it if it has contents. */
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
		/* settings that suit a pseudo-terminal; see mknvram.py */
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

static int
rx(void *arg)
{
	int i, b;

	(void)arg;
	if (inpos == inlen)
		return -1;
	b = inbuf[inpos];
	/* shapes for the soft font do not wait for the line */
	for (i = fastpos; i < utf8.nfast; i++) {
		if (inpos >= utf8.fast[i].start + utf8.fast[i].len) {
			fastpos = i + 1;
			continue;
		}
		if (inpos >= utf8.fast[i].start) {
			b |= VT525_RX_NOW;
			if (inpos == utf8.fast[i].start && hurry < MAXHURRY)
				hurry += HURRY;
		}
		break;
	}
	if (++inpos == inlen && translate)
		soft_end();
	return b;
}

static void
tx(void *arg, uint8_t b)
{
	(void)arg;
	if (outlen + 2 > sizeof(outbuf))
		return;
	if (translate)
		outlen += utf8_from_terminal(b, outbuf + outlen);
	else
		outbuf[outlen++] = b;
}

/*
 * Text pasted into the window goes to the program as if typed: a line
 * ends with a carriage return, and other control characters are left out
 * so that pasting cannot act as anything but typing.
 */
void
host_paste(const unsigned char *data, size_t len, int isutf8)
{
	size_t i;
	uint32_t cp;
	int need;

	for (i = 0; i < len && outlen + 4 <= sizeof(outbuf); i++) {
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
			outbuf[outlen++] = cp < 0x100 ? cp : '?';
		else if (cp < 0x80)
			outbuf[outlen++] = cp;
		else if (cp < 0x800) {
			outbuf[outlen++] = 0xc0 | (cp >> 6);
			outbuf[outlen++] = 0x80 | (cp & 0x3f);
		} else if (cp < 0x10000) {
			outbuf[outlen++] = 0xe0 | (cp >> 12);
			outbuf[outlen++] = 0x80 | ((cp >> 6) & 0x3f);
			outbuf[outlen++] = 0x80 | (cp & 0x3f);
		} else {
			outbuf[outlen++] = 0xf0 | (cp >> 18);
			outbuf[outlen++] = 0x80 | ((cp >> 12) & 0x3f);
			outbuf[outlen++] = 0x80 | ((cp >> 6) & 0x3f);
			outbuf[outlen++] = 0x80 | (cp & 0x3f);
		}
	}
}

/* Take more from the program, if all it sent before is used.  0 at the end. */
static int
pty_read(void)
{
	size_t used;
	ssize_t n;

	if (inpos != inlen)
		return 1;
	if (stalled != -1) {
		/* give up on it after a while */
		if (!soft_ready() && now_ms() - stalled < MAXSTALL)
			return 1;
	} else if (rawpos == rawlen) {
		/*
		 * A little at a time when it is to be translated, as which
		 * shapes the soft font has room for depends on what is on
		 * the screen.
		 */
		if ((n = read(master, raw, translate ? UTF8_CHUNK :
		    sizeof(raw))) == -1) {
			if (errno == EAGAIN || errno == EINTR)
				return 1;
			return 0;	/* EIO: nothing has the other side open */
		}
		if (n == 0)
			return 0;
		rawpos = 0;
		rawlen = n;
	}
	inpos = 0;
	fastpos = 0;
	utf8.nfast = 0;
	if (translate) {
		soft_begin(terminal, stalled == -1);
		inlen = utf8_to_terminal(&utf8, raw + rawpos, rawlen - rawpos,
		    inbuf, &used);
		rawpos += used;
		/*
		 * Short of all of it, a place in the soft font may come
		 * free when the terminal has caught up: wait for that.
		 */
		stalled = utf8.held != 0 ? now_ms() : -1;
		if (inlen == 0)
			soft_end();
	} else {
		inlen = rawlen;
		memcpy(inbuf, raw, inlen);
		rawpos = rawlen;
	}
	return 1;
}

static int
pty_write(void)
{
	ssize_t n;

	while (outlen > 0) {
		if ((n = write(master, outbuf, outlen)) == -1) {
			if (errno == EAGAIN || errno == EINTR)
				return 1;
			return 0;
		}
		memmove(outbuf, outbuf + n, outlen - n);
		outlen -= n;
	}
	return 1;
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
	struct pollfd pfd[2];
	struct vt525 *vt;
	const char *errstr, *nvram = NULL, *rompath = NULL, *term = "vt525";
	char title[80], icon[80], shown_title[80] = "", shown_icon[80] = "";
	unsigned int bells;
	int64_t last, now, elapsed, ahead = 0, dirty_at = -1;
	int64_t lookahead = LOOKAHEAD;
	int timeout;
	struct vt525 *keep;
	pid_t pid;
	int ch, noshapes = 0, nvfd, rawkeys = 0, scale = 1, uflag = -1;
	int status, txspeed, rxspeed, newtx, newrx;

	while ((ch = getopt(argc, argv, "AFkn:r:s:t:Uu")) != -1) {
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
		case 'n':
			nvram = optarg;
			break;
		case 'r':
			rompath = optarg;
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
	if (translate && !noshapes) {
		/* before there is anything open for it to inherit */
		font_start();
		utf8.soft = 1;
	}

	if (rompath == NULL)
		rompath = default_path("vt525.rom");
	if (nvram == NULL)
		nvram = default_path("nvram");

	load_rom(rompath);
	if ((vt = vt525_new(rom, sizeof(rom))) == NULL)
		err(1, NULL);
	terminal = vt;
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
	vt525_speed(vt, 0, &txspeed, &rxspeed);
	pid = pty_spawn(&master, argc > 0 ? argv : NULL, term, txspeed,
	    rxspeed);
	vt525_serial(vt, 0, &host);

	/*
	 * Programs take it that text wraps at the right margin, as terminfo
	 * says of this terminal; the terminal's own default is that it does
	 * not.  Turn it on (DECAWM) as an initialisation string would.
	 */
	if (!authentic) {
		memcpy(inbuf, "\033[?7h", 5);
		inlen = 5;
	}

	bells = vt525_bells(vt);	/* it rang at power on */
	if ((keep = vt525_new(rom, VT525_ROM_SIZE)) == NULL)
		err(1, NULL);

	/*
	 * Everything is open; all that is left is reading and writing, and
	 * telling the pseudo-terminal the speed of the line.
	 */
	if (pledge("stdio tty", NULL) == -1)
		err(1, "pledge");

	pfd[0].fd = x_fd();
	pfd[0].events = POLLIN;
	pfd[1].fd = master;

	last = now_ms();
	for (;;) {
		now = now_ms();
		elapsed = now - last;
		last = now;
		if (elapsed > MAXSLICE)
			elapsed = MAXSLICE;
		/*
		 * The terminal draws its whole screen again when given a
		 * shape for its soft font.  That is our doing and not the
		 * program's, so the time it takes is not waited for.
		 */
		if (stalled != -1 && hurry < MAXSLICE)
			hurry = MAXSLICE;
		if (hurry > 0) {
			elapsed += hurry < MAXSLICE ? hurry : MAXSLICE;
			hurry -= hurry < MAXSLICE ? hurry : MAXSLICE;
		}
		if (elapsed > 0)
			vt525_run(vt, elapsed * 1000);

		if (!pty_write())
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

		/* Programs may ask their terminal what speed the line is. */
		vt525_speed(vt, 0, &newtx, &newrx);
		if (newtx != txspeed || newrx != rxspeed) {
			txspeed = newtx;
			rxspeed = newrx;
			if (master != -1)
				pty_speed(master, txspeed, rxspeed);
		}

		if (vt525_nvram_dirty(vt))
			dirty_at = now_ms();
		if (dirty_at != -1 && now_ms() - dirty_at >= NVRAMDELAY) {
			save_nvram(nvfd, vt525_nvram(vt));
			dirty_at = -1;
		}

		/*
		 * With nothing going to or from the terminal, run it on
		 * until it changes the screen or has something to say, and
		 * sleep until the time that happens at, so that an idle
		 * terminal wakes us only to blink its cursor.  A copy is
		 * kept of it as it is now, in case we are woken sooner.
		 */
		timeout = SLICE;
		if (x_pending() || hurry > 0)
			timeout = 0;
		else if (inpos == inlen && rawpos == rawlen &&
		    stalled == -1 && outlen == 0 && dirty_at == -1) {
			unsigned int gen = vt525_generation(vt);

			vt525_copy(keep, vt);
			while (ahead < lookahead && outlen == 0 &&
			    vt525_generation(vt) == gen &&
			    vt525_bells(vt) == bells) {
				vt525_run(vt, SLICE * 1000);
				ahead += SLICE;
			}
		}
		if (ahead > 0)
			timeout = ahead;

		pfd[1].events = 0;
		if (inpos == inlen && rawpos == rawlen && stalled == -1)
			pfd[1].events |= POLLIN;
		if (outlen > 0 && ahead == 0)
			pfd[1].events |= POLLOUT;
		if (poll(pfd, 2, timeout) == -1 && errno != EINTR)
			err(1, "poll");

		if (ahead > 0) {
			/*
			 * Woken before that time, there may be something
			 * for the terminal: go back to how it was, to be
			 * run for the time that has really passed.
			 */
			if (now_ms() - last < ahead) {
				vt525_copy(vt, keep);
				outlen = 0;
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
		if (!pty_read())
			break;
		if (gotchild) {
			gotchild = 0;
			if (waitpid(pid, &status, WNOHANG) == pid)
				break;
		}
	}

	if (dirty_at != -1 || vt525_nvram_dirty(vt))
		save_nvram(nvfd, vt525_nvram(vt));
	return 0;
}
