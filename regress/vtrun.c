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
 * Run the terminal without a display, for tests.
 *
 * usage: vtrun [-a] [-c cells] [-e nvram] [-i time:text] [-k time:code[:hold]]
 *	    [-m memory] [-p ppm] [-S] [-s start] [-T count] [-t trace] rom seconds
 *
 * -i sends text to Comm1 at a time in seconds; -k presses a key (hex scan
 * code) for a tenth of a second, or for hold seconds.  Text may use \e, \r, \n and \xNN.  What
 * the terminal sends on Comm1 is written to standard output.  -t writes
 * an instruction trace, from time -s on and of at most -T instructions;
 * -a adds each cell's glyph, attribute, rendition and colours to the -c
 * file;
 * -m writes the terminal's RAM at the end, followed by the CPU's, the gate
 * array's registers (80h) and the palette (300h).
 */

#include <err.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "mcs51.h"
#include "vt525.h"

#define MAXSCRIPT	256

struct script {
	double		 at;
	int		 key;		/* scan code, or -1 for text */
	int		 down;
	const char	*text;
};

static struct script	 script[MAXSCRIPT];
static int		 nscript;
static uint8_t		 input[65536];
static size_t		 inhead, intail;
static FILE		*tracefile;
static long long	 tracecount = -1;
static double		 tracestart;
static int		 noskip;
static int		 attrs;

static void	usage(void);
static void	add(double, int, int, const char *);
static int	compare(const void *, const void *);
static void	queue(const char *);
static int	rx(void *);
static void	tx(void *, uint8_t);
static void	trace(void *, int, const struct mcs51 *);
static void	load(const char *, uint8_t *, size_t, int);
static void	write_ppm(const struct vt525 *, const char *);
static void	write_cells(const struct vt525 *, const char *);

static void
usage(void)
{
	fprintf(stderr, "usage: vtrun [-a] [-c cells] [-e nvram] [-i time:text] "
	    "[-k time:code[:hold]] [-m memory]\n\t[-p ppm] [-S] [-s start] [-T count] [-t trace] rom seconds\n");
	exit(1);
}

static void
add(double at, int key, int down, const char *text)
{
	if (nscript == MAXSCRIPT)
		errx(1, "too many events");
	script[nscript].at = at;
	script[nscript].key = key;
	script[nscript].down = down;
	script[nscript].text = text;
	nscript++;
}

static int
compare(const void *a, const void *b)
{
	const struct script *x = a, *y = b;

	return (x->at > y->at) - (x->at < y->at);
}

static void
queue(const char *s)
{
	unsigned int v;

	for (; *s != '\0'; s++) {
		v = (unsigned char)*s;
		if (*s == '\\' && s[1] != '\0') {
			s++;
			switch (*s) {
			case 'e':
				v = 0x1b;
				break;
			case 'r':
				v = '\r';
				break;
			case 'n':
				v = '\n';
				break;
			case 'x':
				if (sscanf(s + 1, "%2x", &v) != 1)
					errx(1, "bad \\x escape");
				s += 2;
				break;
			default:
				v = (unsigned char)*s;
				break;
			}
		}
		if (inhead == sizeof(input))
			errx(1, "too much input");
		input[inhead++] = v;
	}
}

static int
rx(void *arg)
{
	(void)arg;
	if (intail == inhead)
		return -1;
	return input[intail++];
}

static void
tx(void *arg, uint8_t b)
{
	(void)arg;
	if (b >= 0x20 && b < 0x7f && b != '\\')
		putchar(b);
	else
		printf("\\x%02x", b);
}

static void
trace(void *arg, int bank, const struct mcs51 *c)
{
	const uint8_t *reg = &c->iram[c->sfr[SFR_PSW & 0x7f] & 0x18];

	(void)arg;
	if (tracecount == 0)
		return;
	if (tracecount > 0)
		tracecount--;
	fprintf(tracefile, "%X %04X %02X %02X %02X %02X%02X %02X %02X %02X\n",
	    bank, c->pc, c->sfr[SFR_ACC & 0x7f], mcs51_psw(c),
	    c->sfr[SFR_SP & 0x7f], c->sfr[SFR_DPH & 0x7f],
	    c->sfr[SFR_DPL & 0x7f], c->sfr[SFR_B & 0x7f], reg[0], reg[1]);
}

static void
load(const char *path, uint8_t *buf, size_t len, int exact)
{
	FILE *f;
	size_t n;

	if ((f = fopen(path, "rb")) == NULL)
		err(1, "%s", path);
	n = fread(buf, 1, len, f);
	if (ferror(f))
		err(1, "%s", path);
	if (exact && (n != len || fgetc(f) != EOF))
		errx(1, "%s: not %zu bytes", path, len);
	fclose(f);
}

static void
write_ppm(const struct vt525 *vt, const char *path)
{
	uint32_t *pix;
	FILE *f;
	int i;

	if ((pix = calloc(VT525_WIDTH * VT525_HEIGHT, sizeof(*pix))) == NULL)
		err(1, NULL);
	vt525_render(vt, pix);
	if ((f = fopen(path, "wb")) == NULL)
		err(1, "%s", path);
	fprintf(f, "P6\n%d %d\n255\n", VT525_WIDTH, VT525_HEIGHT);
	for (i = 0; i < VT525_WIDTH * VT525_HEIGHT; i++) {
		fputc(pix[i] >> 16, f);
		fputc(pix[i] >> 8, f);
		fputc(pix[i], f);
	}
	if (fclose(f) == EOF)
		err(1, "%s", path);
	free(pix);
}

/* The screen as text, one line each, with the line's row and attribute. */
static void
write_cells(const struct vt525 *vt, const char *path)
{
	struct vt525_screen s;
	struct vt525_cell cell;
	FILE *f;
	int l, col, end;

	if ((f = fopen(path, "w")) == NULL)
		err(1, "%s", path);
	vt525_screen(vt, &s);
	for (l = 0; l < s.nlines; l++) {
		for (end = s.columns; end > 0; end--) {
			vt525_cell(vt, s.lines[l].row, end - 1, &cell);
			if (cell.ch != 0 && cell.ch != ' ')
				break;
		}
		fprintf(f, "%02x %02x|", s.lines[l].row, s.lines[l].attr);
		for (col = 0; col < end; col++) {
			vt525_cell(vt, s.lines[l].row, col, &cell);
			if (cell.ch >= 0x20 && cell.ch < 0x7f)
				fputc(cell.ch, f);
			else if (cell.ch == 0)
				fputc(' ', f);
			else
				fprintf(f, "<%02x>", cell.ch);
		}
		fputc('\n', f);
		if (attrs) {
			fprintf(f, "     |");
			for (col = 0; col < end; col++) {
				vt525_cell(vt, s.lines[l].row, col, &cell);
				fprintf(f, "%02x.%02x.%02x.%02x ", cell.ch,
				    cell.attr, cell.rend, cell.color);
			}
			fputc('\n', f);
		}
	}
	if (fclose(f) == EOF)
		err(1, "%s", path);
}

int
main(int argc, char *argv[])
{
	static uint8_t rom[VT525_ROM_SIZE];
	struct vt525_serial host = { rx, tx, NULL };
	struct vt525 *vt;
	const char *cells = NULL, *memory = NULL, *nvram = NULL, *ppm = NULL;
	char *p;
	double at, seconds;
	uint64_t end;
	int ch, i, tracing = 0;

	while ((ch = getopt(argc, argv, "ac:e:i:k:m:p:s:T:t:S")) != -1) {
		switch (ch) {
		case 'a':
			attrs = 1;
			break;
		case 'c':
			cells = optarg;
			break;
		case 'e':
			nvram = optarg;
			break;
		case 'i':
			at = strtod(optarg, &p);
			if (*p != ':')
				usage();
			add(at, -1, 0, p + 1);
			break;
		case 'k':
			at = strtod(optarg, &p);
			if (*p != ':')
				usage();
			i = strtol(p + 1, &p, 16);
			add(at, i, 1, NULL);
			add(at + (*p == ':' ? strtod(p + 1, NULL) : 0.1), i, 0,
			    NULL);
			break;
		case 'm':
			memory = optarg;
			break;
		case 'p':
			ppm = optarg;
			break;
		case 's':
			tracestart = strtod(optarg, NULL);
			break;
		case 'S':
			noskip = 1;
			break;
		case 'T':
			tracecount = strtoll(optarg, NULL, 10);
			break;
		case 't':
			if ((tracefile = fopen(optarg, "w")) == NULL)
				err(1, "%s", optarg);
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;
	if (argc != 2)
		usage();
	seconds = strtod(argv[1], NULL);

	load(argv[0], rom, sizeof(rom), 1);
	if ((vt = vt525_new(rom, sizeof(rom))) == NULL)
		err(1, NULL);
	if (nvram != NULL && access(nvram, R_OK) == 0)
		load(nvram, vt525_nvram(vt), VT525_NVRAM_SIZE, 0);
	vt525_serial(vt, 0, &host);
	vt525_noskip(vt, noskip || tracefile != NULL);

	qsort(script, nscript, sizeof(script[0]), compare);
	end = seconds * 1000000;
	i = 0;
	while (vt525_time(vt) < end) {
		while (i < nscript && script[i].at * 1000000 <= vt525_time(vt)) {
			if (script[i].key < 0)
				queue(script[i].text);
			else
				vt525_key(vt, script[i].key, script[i].down);
			i++;
		}
		if (tracefile != NULL && !tracing &&
		    vt525_time(vt) >= tracestart * 1000000) {
			vt525_trace(vt, trace, NULL);
			tracing = 1;
		}
		vt525_run(vt, 1000);
	}
	putchar('\n');

	if (ppm != NULL)
		write_ppm(vt, ppm);
	if (cells != NULL)
		write_cells(vt, cells);
	if (memory != NULL) {
		FILE *f;
		uint32_t a;

		if ((f = fopen(memory, "wb")) == NULL)
			err(1, "%s", memory);
		for (a = 0; a < 0x200000; a++)
			fputc(vt525_peek(vt, a), f);
		for (a = 0; a < 0x100; a++)
			fputc(vt525_iram(vt, a), f);
		for (a = 0; a < 0x80; a++)
			fputc(vt525_reg(vt, a), f);
		for (a = 0; a < 0x300; a++)
			fputc(vt525_palette(vt, a / 3, a % 3), f);
		if (fclose(f) == EOF)
			err(1, "%s", memory);
	}
	if (nvram != NULL && vt525_nvram_dirty(vt)) {
		FILE *f;

		if ((f = fopen(nvram, "wb")) == NULL)
			err(1, "%s", nvram);
		fwrite(vt525_nvram(vt), 1, VT525_NVRAM_SIZE, f);
		if (fclose(f) == EOF)
			err(1, "%s", nvram);
	}
	vt525_free(vt);
	return 0;
}
