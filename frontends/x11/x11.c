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

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>

#include <err.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "extern.h"
#include "vt525.h"

static Display	*dpy;
static Window	 win;
static GC	 gc;
static XImage	*image;
static Atom	 wm_protocols, wm_delete, net_wm_name, net_wm_icon_name;
static Atom	 utf8_string, targets, text, clipboard, incr, paste_prop;
static int	 winw, winh;		/* the window */
static int	 dstw, dsth, dstx, dsty;	/* the screen's picture in it */
static int	*xsrc, *xwt, *ysrc, *ywt;
static uint32_t	*hrow[2];		/* rows made as wide as the picture */
static int	 hrow_y[2];
static int	 mapped;
static int	 rawkeys, authentic;
static int	 rshift, gshift, bshift, rbits, gbits, bbits;
static int	 direct;		/* pixels are 0x00rrggbb as they are */
static uint32_t	*pix, *shown;		/* the screen now and as last drawn */
static uint8_t	 keymap[256];
static uint8_t	 down[256];
static unsigned int generation;
static int	 drawn;
static int	 redraw;		/* the selection changed */
static int	 focused, is_urgent;

/*
 * The selection, as positions on the screen: lines of the display and
 * columns.  It is shown for as long as the characters under it stay as
 * they were; its text is kept from the moment the button comes up.
 */
static struct {
	int		shown;
	int		dragging;
	int		clicks;		/* 1 = characters, 2 = words, 3 = lines */
	int		line0, col0;	/* where the button went down */
	int		line1, col1;
	uint32_t	sum;
	Time		time;
} sel;
static char	*primary, *clip;	/* UTF-8 that other programs may ask for */

#define LK_CTRL		0x11		/* keys of the LK411 */
#define LK_3		0x26
#define CLICKTIME	400		/* ms between clicks of a multiple click */
#define PASTEMAX	65536

static int	error(Display *, XErrorEvent *);
static int	ioerror(Display *);
static void	mask(unsigned long, int *, int *);
static size_t	latin1_utf8(const char *, unsigned char *);
static void	urgent(int);
static uint32_t	field(uint32_t, int, int);
static void	resize(int, int);
static void	hints(int, int, int);
static const uint32_t *widen(int);
static void	put(int, int);
static void	locate(const struct vt525 *, int, int, int *, int *);
static int	sel_range(const struct vt525_screen *, int, int *, int *);
static int	blank(const struct vt525_cell *);
static void	sel_extend(const struct vt525 *);
static uint32_t	sel_sum(const struct vt525 *);
static void	sel_invert(const struct vt525 *);
static char	*sel_text(const struct vt525 *);
static void	sel_request(XSelectionRequestEvent *);
static void	sel_notify(XSelectionEvent *);
static void	button(struct vt525 *, XButtonEvent *);
static void	key(struct vt525 *, XKeyEvent *, int);
static void	escape(struct vt525 *, int);
static void	release(struct vt525 *);

/*
 * Xlib's own handlers read a message file, which the process is no longer
 * allowed to open.
 */
static int
error(Display *d, XErrorEvent *e)
{
	(void)d;
	errx(1, "X error %d, request %d.%d", e->error_code, e->request_code,
	    e->minor_code);
}

static int
ioerror(Display *d)
{
	(void)d;
	errx(1, "lost the X server");
}

static void
mask(unsigned long m, int *shift, int *bits)
{
	*shift = 0;
	*bits = 0;
	if (m == 0)
		return;
	while (!(m & 1)) {
		m >>= 1;
		(*shift)++;
	}
	while (m & 1) {
		m >>= 1;
		(*bits)++;
	}
}

/*
 * Open the window, at scale times the size of the terminal's screen.
 * With raw set keys are taken by position; with plain, the window does
 * nothing that a terminal's screen does not.
 */
void
x_open(int scale, int raw, int plain)
{
	XSetWindowAttributes attr;
	XClassHint *class;
	XWMHints *wm;
	Visual *visual;
	int screen, width, height;

	rawkeys = raw;
	authentic = plain;
	width = VT525_WIDTH * scale;
	height = VT525_HEIGHT * scale;

	if ((dpy = XOpenDisplay(NULL)) == NULL)
		errx(1, "cannot open display");
	XSetErrorHandler(error);
	XSetIOErrorHandler(ioerror);
	screen = DefaultScreen(dpy);
	visual = DefaultVisual(dpy, screen);
	if (visual->class != TrueColor)
		errx(1, "display is not true colour");
	mask(visual->red_mask, &rshift, &rbits);
	mask(visual->green_mask, &gshift, &gbits);
	mask(visual->blue_mask, &bshift, &bbits);
	direct = visual->red_mask == 0xff0000 && visual->green_mask == 0xff00 &&
	    visual->blue_mask == 0xff;

	pix = calloc(VT525_WIDTH * VT525_HEIGHT, sizeof(*pix));
	shown = calloc(VT525_WIDTH * VT525_HEIGHT, sizeof(*shown));
	if (pix == NULL || shown == NULL)
		err(1, NULL);

	memset(&attr, 0, sizeof(attr));
	attr.background_pixel = BlackPixel(dpy, screen);
	attr.event_mask = KeyPressMask | KeyReleaseMask | ExposureMask |
	    FocusChangeMask | StructureNotifyMask | ButtonPressMask |
	    ButtonReleaseMask | Button1MotionMask;
	win = XCreateWindow(dpy, RootWindow(dpy, screen), 0, 0, width, height,
	    0, CopyFromParent, InputOutput, visual, CWBackPixel | CWEventMask,
	    &attr);
	gc = XCreateGC(dpy, win, 0, NULL);
	resize(width, height);

	wm_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
	wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	net_wm_name = XInternAtom(dpy, "_NET_WM_NAME", False);
	net_wm_icon_name = XInternAtom(dpy, "_NET_WM_ICON_NAME", False);
	utf8_string = XInternAtom(dpy, "UTF8_STRING", False);
	targets = XInternAtom(dpy, "TARGETS", False);
	text = XInternAtom(dpy, "TEXT", False);
	clipboard = XInternAtom(dpy, "CLIPBOARD", False);
	incr = XInternAtom(dpy, "INCR", False);
	paste_prop = XInternAtom(dpy, "VT525_PASTE", False);
	XSetWMProtocols(dpy, win, &wm_delete, 1);

	if ((class = XAllocClassHint()) == NULL ||
	    (wm = XAllocWMHints()) == NULL)
		err(1, NULL);
	class->res_name = "xvt525";
	class->res_class = "XVT525";
	wm->flags = InputHint;
	wm->input = True;
	XSetWMProperties(dpy, win, NULL, NULL, NULL, 0, NULL, wm, class);
	XFree(class);
	XFree(wm);
	/*
	 * The window starts as one of a fixed size, the terminal's, which
	 * has a window manager that arranges windows itself leave it be.
	 * Once it is on the screen it may be made any size.
	 */
	hints(width, height, 1);
	x_title("VT525", "VT525");

	/* A held key then gives presses only, not releases in between. */
	XkbSetDetectableAutoRepeat(dpy, True, NULL);
	keymap_init(dpy, keymap, rawkeys);

	XMapWindow(dpy, win);
	XFlush(dpy);
}

/*
 * Whether a key is held down.  The terminal repeats a key by its own
 * clock, which must then not run faster than the one the user goes by.
 */
int
x_keydown(void)
{
	int kc;

	for (kc = 0; kc < 256; kc++)
		if (down[kc])
			return 1;
	return 0;
}

int
x_fd(void)
{
	return ConnectionNumber(dpy);
}

/* Whether there are events that reading the connection would not show. */
int
x_pending(void)
{
	return XEventsQueued(dpy, QueuedAfterFlush) > 0;
}

/* Set or clear the hint that the window wants attention. */
static void
urgent(int on)
{
	XWMHints *wm;

	if (on == is_urgent)
		return;
	is_urgent = on;
	if ((wm = XGetWMHints(dpy, win)) == NULL &&
	    (wm = XAllocWMHints()) == NULL)
		return;
	if (on)
		wm->flags |= XUrgencyHint;
	else
		wm->flags &= ~XUrgencyHint;
	XSetWMHints(dpy, win, wm);
	XFree(wm);
}

/* The terminal's bell rang: ask for attention unless we have it. */
void
x_bell(void)
{
	if (!focused)
		urgent(1);
}

/* ISO Latin-1 as UTF-8; out has room for twice the length and a NUL. */
static size_t
latin1_utf8(const char *in, unsigned char *out)
{
	const unsigned char *p;
	size_t n = 0;

	for (p = (const unsigned char *)in; *p != '\0'; p++) {
		if (*p < 0x80)
			out[n++] = *p;
		else {
			out[n++] = 0xc0 | (*p >> 6);
			out[n++] = 0x80 | (*p & 0x3f);
		}
	}
	out[n] = '\0';
	return n;
}

/* Set the window's title and icon name, given as ISO Latin-1. */
void
x_title(const char *title, const char *icon)
{
	unsigned char utf8[2 * 128 + 1];
	size_t n;

	if (strlen(title) > 128 || strlen(icon) > 128)
		return;
	XChangeProperty(dpy, win, XA_WM_NAME, XA_STRING, 8, PropModeReplace,
	    (const unsigned char *)title, strlen(title));
	n = latin1_utf8(title, utf8);
	XChangeProperty(dpy, win, net_wm_name, utf8_string, 8, PropModeReplace,
	    utf8, n);
	XChangeProperty(dpy, win, XA_WM_ICON_NAME, XA_STRING, 8,
	    PropModeReplace, (const unsigned char *)icon, strlen(icon));
	n = latin1_utf8(icon, utf8);
	XChangeProperty(dpy, win, net_wm_icon_name, utf8_string, 8,
	    PropModeReplace, utf8, n);
}

/* Tell the window manager what sizes the window may be. */
static void
hints(int width, int height, int fixed)
{
	XSizeHints *size;

	if ((size = XAllocSizeHints()) == NULL)
		err(1, NULL);
	size->flags = PMinSize | PAspect;
	size->min_width = fixed ? width : VT525_WIDTH;
	size->min_height = fixed ? height : VT525_HEIGHT;
	size->min_aspect.x = size->max_aspect.x = VT525_WIDTH;
	size->min_aspect.y = size->max_aspect.y = VT525_HEIGHT;
	if (fixed) {
		size->flags |= PMaxSize;
		size->max_width = width;
		size->max_height = height;
	}
	XSetWMNormalHints(dpy, win, size);
	XFree(size);
}

/*
 * The window is w by h: work out where the terminal's screen goes in it,
 * as large as fits with its shape kept, and which of its pixels each
 * pixel of the window shows.  At other than a whole multiple of its size
 * a pixel is a mixture of two each way, in proportion to how much of each
 * it covers.
 */
static void
resize(int w, int h)
{
	union {
		uint32_t	word;
		uint8_t		byte[4];
	} order = { 1 };
	uint32_t *data;
	int i, first, last;

	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (w > 16384)
		w = 16384;
	if (h > 16384)
		h = 16384;
	if (image != NULL && w == winw && h == winh)
		return;
	if (image != NULL)
		XDestroyImage(image);		/* and its pixels */
	winw = w;
	winh = h;
	if ((long)w * VT525_HEIGHT <= (long)h * VT525_WIDTH) {
		dstw = w;
		dsth = (long)w * VT525_HEIGHT / VT525_WIDTH;
	} else {
		dsth = h;
		dstw = (long)h * VT525_WIDTH / VT525_HEIGHT;
	}
	if (dstw < 1)
		dstw = 1;
	if (dsth < 1)
		dsth = 1;
	dstx = (w - dstw) / 2;
	dsty = (h - dsth) / 2;

	data = calloc((size_t)w * h, sizeof(*data));
	xsrc = reallocarray(xsrc, dstw, sizeof(*xsrc));
	xwt = reallocarray(xwt, dstw, sizeof(*xwt));
	ysrc = reallocarray(ysrc, dsth, sizeof(*ysrc));
	ywt = reallocarray(ywt, dsth, sizeof(*ywt));
	hrow[0] = reallocarray(hrow[0], dstw, sizeof(**hrow));
	hrow[1] = reallocarray(hrow[1], dstw, sizeof(**hrow));
	if (data == NULL || xsrc == NULL || xwt == NULL || ysrc == NULL ||
	    ywt == NULL || hrow[0] == NULL || hrow[1] == NULL)
		err(1, NULL);
	image = XCreateImage(dpy, DefaultVisual(dpy, DefaultScreen(dpy)),
	    DefaultDepth(dpy, DefaultScreen(dpy)), ZPixmap, 0, (char *)data,
	    w, h, 32, 0);
	if (image == NULL || image->bits_per_pixel != 32)
		errx(1, "display does not have 32 bit pixels");
	image->byte_order = order.byte[0] ? LSBFirst : MSBFirst;

	/* pixel i of the picture covers i * W / dstw to (i + 1) * W / dstw */
	for (i = 0; i < dstw; i++) {
		first = (long)i * VT525_WIDTH / dstw;
		last = ((long)(i + 1) * VT525_WIDTH - 1) / dstw;
		xsrc[i] = first;
		xwt[i] = last == first ? 256 : (int)(((long)(first + 1) *
		    dstw - (long)i * VT525_WIDTH) * 256 / VT525_WIDTH);
	}
	for (i = 0; i < dsth; i++) {
		first = (long)i * VT525_HEIGHT / dsth;
		last = ((long)(i + 1) * VT525_HEIGHT - 1) / dsth;
		ysrc[i] = first;
		ywt[i] = last == first ? 256 : (int)(((long)(first + 1) *
		    dsth - (long)i * VT525_HEIGHT) * 256 / VT525_HEIGHT);
	}
	drawn = 0;
}

/* An 8 bit colour value as one field of a pixel. */
static uint32_t
field(uint32_t v, int shift, int bits)
{
	v &= 0xff;
	if (bits >= 8)
		v <<= bits - 8;
	else
		v >>= 8 - bits;
	return v << shift;
}

/* a * w + b * (256 - w), for each colour of 0x00rrggbb */
#define MIX(a, b, w)							\
	((((((a) & 0xff00ff) * (w) + ((b) & 0xff00ff) * (256 - (w))) >> 8) & \
	0xff00ff) | (((((a) & 0x00ff00) * (w) + ((b) & 0x00ff00) *	\
	(256 - (w))) >> 8) & 0x00ff00))

/* Row y of the screen at the width of the picture. */
static const uint32_t *
widen(int y)
{
	const uint32_t *src;
	uint32_t *dst;
	int x, w;

	if (y >= VT525_HEIGHT)
		y = VT525_HEIGHT - 1;
	dst = hrow[y & 1];
	if (hrow_y[y & 1] == y)
		return dst;
	hrow_y[y & 1] = y;
	src = &pix[y * VT525_WIDTH];
	for (x = 0; x < dstw; x++) {
		w = xwt[x];
		if (w == 256 || xsrc[x] + 1 >= VT525_WIDTH)
			dst[x] = src[xsrc[x]];
		else
			dst[x] = MIX(src[xsrc[x]], src[xsrc[x] + 1], w);
	}
	return dst;
}

/* Send rows y0 to y1 of the screen to the window. */
static void
put(int y0, int y1)
{
	const uint32_t *a, *b;
	uint32_t *dst, v;
	int x, y, w, first, last;

	/* the rows of the picture that have any of those rows in them */
	first = (long)y0 * dsth / VT525_HEIGHT - 1;
	last = ((long)(y1 + 1) * dsth + VT525_HEIGHT - 1) / VT525_HEIGHT;
	if (first < 0)
		first = 0;
	if (last >= dsth)
		last = dsth - 1;
	hrow_y[0] = hrow_y[1] = -1;

	for (y = first; y <= last; y++) {
		dst = (uint32_t *)(void *)image->data +
		    (size_t)(dsty + y) * winw + dstx;
		w = ywt[y];
		a = widen(ysrc[y]);
		b = w == 256 ? a : widen(ysrc[y] + 1);
		for (x = 0; x < dstw; x++) {
			v = w == 256 ? a[x] : MIX(a[x], b[x], w);
			if (!direct)
				v = field(v >> 16, rshift, rbits) |
				    field(v >> 8, gshift, gbits) |
				    field(v, bshift, bbits);
			dst[x] = v;
		}
	}
	XPutImage(dpy, win, gc, image, 0, dsty + first, 0, dsty + first,
	    winw, last - first + 1);
}

/* Bring the window up to date with the terminal's screen. */
void
x_draw(const struct vt525 *vt)
{
	int y, y0 = -1, y1 = -1;

	if (drawn && !redraw && vt525_generation(vt) == generation)
		return;
	generation = vt525_generation(vt);
	redraw = 0;
	vt525_render(vt, pix);
	if (sel.shown) {
		if (!sel.dragging && sel_sum(vt) != sel.sum)
			sel.shown = 0;
		else
			sel_invert(vt);
	}
	for (y = 0; y < VT525_HEIGHT; y++) {
		if (drawn && memcmp(&pix[y * VT525_WIDTH],
		    &shown[y * VT525_WIDTH], VT525_WIDTH * sizeof(*pix)) == 0)
			continue;
		if (y0 < 0)
			y0 = y;
		y1 = y;
	}
	drawn = 1;
	if (y0 < 0)
		return;
	memcpy(&shown[y0 * VT525_WIDTH], &pix[y0 * VT525_WIDTH],
	    (size_t)(y1 - y0 + 1) * VT525_WIDTH * sizeof(*pix));
	put(y0, y1);
	XFlush(dpy);
}

/* The line and column of the display at a place in the window. */
static void
locate(const struct vt525 *vt, int x, int y, int *line, int *col)
{
	struct vt525_screen s;
	int l;

	vt525_screen(vt, &s);
	x = (long)(x - dstx) * VT525_WIDTH / dstw - 1;
	y = (long)(y - dsty) * VT525_HEIGHT / dsth;
	*col = x < 0 ? 0 : x / s.cellwidth;
	if (*col >= s.columns)
		*col = s.columns - 1;
	*line = 0;
	for (l = 0; l < s.nlines; l++)
		if (y >= s.lines[l].y)
			*line = l;
}

/* The columns of a line that are selected; returns 0 if none are. */
static int
sel_range(const struct vt525_screen *s, int line, int *first, int *last)
{
	int l0 = sel.line0, c0 = sel.col0, l1 = sel.line1, c1 = sel.col1;
	int t;

	if (l0 > l1 || (l0 == l1 && c0 > c1)) {
		t = l0, l0 = l1, l1 = t;
		t = c0, c0 = c1, c1 = t;
	}
	if (line < l0 || line > l1 || line >= s->nlines)
		return 0;
	*first = line == l0 && sel.clicks < 3 ? c0 : 0;
	*last = line == l1 && sel.clicks < 3 ? c1 : s->columns - 1;
	if (*last >= s->columns)
		*last = s->columns - 1;
	return *first <= *last;
}

static int
blank(const struct vt525_cell *cell)
{
	return cell->page == 0 && (cell->attr & 0x03) == 0 &&
	    (cell->ch == 0 || cell->ch == ' ');
}

/* After a double click: take in the whole of the words at both ends. */
static void
sel_extend(const struct vt525 *vt)
{
	struct vt525_screen s;
	struct vt525_cell cell;
	int *lo, *hi, llo, lhi;

	vt525_screen(vt, &s);
	if (sel.line0 >= s.nlines || sel.line1 >= s.nlines)
		return;
	if (sel.line0 < sel.line1 ||
	    (sel.line0 == sel.line1 && sel.col0 <= sel.col1)) {
		lo = &sel.col0, llo = sel.line0;
		hi = &sel.col1, lhi = sel.line1;
	} else {
		lo = &sel.col1, llo = sel.line1;
		hi = &sel.col0, lhi = sel.line0;
	}
	vt525_cell(vt, s.lines[llo].row, *lo, &cell);
	while (!blank(&cell) && *lo > 0) {
		vt525_cell(vt, s.lines[llo].row, *lo - 1, &cell);
		if (!blank(&cell))
			(*lo)--;
	}
	vt525_cell(vt, s.lines[lhi].row, *hi, &cell);
	while (!blank(&cell) && *hi < s.columns - 1) {
		vt525_cell(vt, s.lines[lhi].row, *hi + 1, &cell);
		if (!blank(&cell))
			(*hi)++;
	}
}

/* A sum over the selected characters, to tell when they change. */
static uint32_t
sel_sum(const struct vt525 *vt)
{
	struct vt525_screen s;
	struct vt525_cell cell;
	uint32_t sum = 2166136261U;
	int l, c, first, last;

	vt525_screen(vt, &s);
	for (l = 0; l < s.nlines; l++) {
		if (!sel_range(&s, l, &first, &last))
			continue;
		for (c = first; c <= last; c++) {
			vt525_cell(vt, s.lines[l].row, c, &cell);
			sum = (sum ^ cell.ch) * 16777619U;
			sum = (sum ^ cell.attr) * 16777619U;
		}
	}
	return sum;
}

/* Show the selection by inverting it in the picture of the screen. */
static void
sel_invert(const struct vt525 *vt)
{
	struct vt525_screen s;
	uint32_t *p;
	int l, y, x, first, last;

	vt525_screen(vt, &s);
	for (l = 0; l < s.nlines; l++) {
		if (!sel_range(&s, l, &first, &last))
			continue;
		for (y = s.lines[l].y; y < s.lines[l].y + s.lines[l].height &&
		    y < VT525_HEIGHT; y++) {
			p = &pix[y * VT525_WIDTH + 1 + first * s.cellwidth];
			for (x = (last - first + 1) * s.cellwidth; x > 0; x--)
				*p++ ^= 0xffffff;
		}
	}
}

/*
 * The selected text as UTF-8.  Blanks at the ends of lines are left out,
 * and a line filled to its last column is taken to run on into the next.
 */
static char *
sel_text(const struct vt525 *vt)
{
	struct vt525_screen s;
	struct vt525_cell cell;
	uint32_t u;
	char *buf;
	size_t n = 0;
	int l, c, first, last, end, more, second;

	vt525_screen(vt, &s);
	/* four bytes a character at most, and a newline a line */
	buf = calloc((size_t)s.nlines + 1, VT525_MAXCOLS * 4 + 1);
	if (buf == NULL)
		return NULL;
	for (l = 0; l < s.nlines; l++) {
		if (!sel_range(&s, l, &first, &last))
			continue;
		more = sel_range(&s, l + 1, &c, &end);
		for (end = last; end >= first; end--) {
			vt525_cell(vt, s.lines[l].row, end, &cell);
			if (!blank(&cell))
				break;
		}
		for (c = first; c <= end; c++) {
			vt525_cell(vt, s.lines[l].row, c, &cell);
			if (cell.half)
				continue;	/* a double width character */
			if (cell.page != 0) {
				u = soft_unicode(&cell, s.cellwidth, &second);
				if (second)
					continue;
				if (u == 0)
					u = 0xfffd;
			} else
				u = blank(&cell) ? ' ' : vt525_unicode(&cell);
			if (u < 0x80)
				buf[n++] = u;
			else if (u < 0x800) {
				buf[n++] = 0xc0 | (u >> 6);
				buf[n++] = 0x80 | (u & 0x3f);
			} else if (u < 0x10000) {
				buf[n++] = 0xe0 | (u >> 12);
				buf[n++] = 0x80 | ((u >> 6) & 0x3f);
				buf[n++] = 0x80 | (u & 0x3f);
			} else {
				buf[n++] = 0xf0 | (u >> 18);
				buf[n++] = 0x80 | ((u >> 12) & 0x3f);
				buf[n++] = 0x80 | ((u >> 6) & 0x3f);
				buf[n++] = 0x80 | (u & 0x3f);
			}
		}
		if (more && !(last == s.columns - 1 && end == last))
			buf[n++] = '\n';
	}
	buf[n] = '\0';
	return buf;
}

/* Another program wants a selection that is ours. */
static void
sel_request(XSelectionRequestEvent *req)
{
	XSelectionEvent ev;
	Atom list[4];
	const char *data;
	unsigned char *latin1;
	size_t i, n, len;
	Atom prop;

	data = req->selection == clipboard ? clip : primary;
	prop = req->property != None ? req->property : req->target;

	memset(&ev, 0, sizeof(ev));
	ev.type = SelectionNotify;
	ev.requestor = req->requestor;
	ev.selection = req->selection;
	ev.target = req->target;
	ev.time = req->time;
	ev.property = None;

	if (data == NULL)
		;
	else if (req->target == targets) {
		list[0] = targets;
		list[1] = utf8_string;
		list[2] = XA_STRING;
		list[3] = text;
		XChangeProperty(dpy, req->requestor, prop, XA_ATOM, 32,
		    PropModeReplace, (unsigned char *)list, 4);
		ev.property = prop;
	} else if (req->target == utf8_string || req->target == text) {
		XChangeProperty(dpy, req->requestor, prop, utf8_string, 8,
		    PropModeReplace, (const unsigned char *)data,
		    strlen(data));
		ev.property = prop;
	} else if (req->target == XA_STRING) {
		/* ISO Latin-1; anything else becomes a question mark */
		len = strlen(data);
		if ((latin1 = malloc(len + 1)) != NULL) {
			for (i = n = 0; i < len; i++) {
				unsigned char b = data[i];

				if (b < 0x80)
					latin1[n++] = b;
				else if ((b & 0xfc) == 0xc0 && i + 1 < len)
					latin1[n++] = (b << 6) |
					    (data[++i] & 0x3f);
				else if ((b & 0xc0) == 0xc0)
					latin1[n++] = '?';
			}
			XChangeProperty(dpy, req->requestor, prop, XA_STRING,
			    8, PropModeReplace, latin1, n);
			free(latin1);
			ev.property = prop;
		}
	}
	XSendEvent(dpy, req->requestor, False, 0, (XEvent *)&ev);
}

/* A selection asked for with XConvertSelection has arrived, or has not. */
static void
sel_notify(XSelectionEvent *e)
{
	unsigned char *data = NULL;
	unsigned long nitems, left;
	Atom type;
	int format;

	if (e->property == None)
		return;
	if (XGetWindowProperty(dpy, win, e->property, 0, PASTEMAX / 4, True,
	    AnyPropertyType, &type, &format, &nitems, &left, &data) != Success)
		return;
	/* too long to come in one piece is too long to paste */
	if (data != NULL && type != incr && format == 8 && left == 0)
		host_paste(data, nitems, type == utf8_string);
	if (data != NULL)
		XFree(data);
}

static void
button(struct vt525 *vt, XButtonEvent *e)
{
	int line, col;

	if (authentic)
		return;
	locate(vt, e->x, e->y, &line, &col);
	if (e->type == ButtonPress && e->button == Button1) {
		if (sel.clicks > 0 && sel.clicks < 3 &&
		    e->time - sel.time < CLICKTIME &&
		    line == sel.line0 && col == sel.col0)
			sel.clicks++;
		else
			sel.clicks = 1;
		sel.time = e->time;
		sel.line0 = sel.line1 = line;
		sel.col0 = sel.col1 = col;
		sel.dragging = 1;
		sel.shown = sel.clicks > 1;
		if (sel.clicks == 2)
			sel_extend(vt);
		redraw = 1;
	} else if (e->type == ButtonRelease && e->button == Button1 &&
	    sel.dragging) {
		sel.dragging = 0;
		redraw = 1;
		if (!sel.shown)
			return;
		free(primary);
		primary = sel_text(vt);
		sel.sum = sel_sum(vt);
		if (primary != NULL)
			XSetSelectionOwner(dpy, XA_PRIMARY, win, e->time);
	} else if (e->type == ButtonPress && e->button == Button2)
		XConvertSelection(dpy, XA_PRIMARY, utf8_string, paste_prop,
		    win, e->time);
}

static void
key(struct vt525 *vt, XKeyEvent *e, int press)
{
	unsigned int kc = e->keycode & 0xff;

	if (keymap[kc] == 0)
		return;
	/*
	 * Control, Shift and C or V copy to and paste from the clipboard;
	 * the terminal sees the modifiers but not the letter.
	 */
	if (press && !authentic && (e->state & (ControlMask | ShiftMask)) ==
	    (ControlMask | ShiftMask)) {
		if (keymap[kc] == 0x21) {
			if (primary != NULL) {
				free(clip);
				clip = strdup(primary);
				XSetSelectionOwner(dpy, clipboard, win,
				    e->time);
			}
			return;
		}
		if (keymap[kc] == 0x2a) {
			XConvertSelection(dpy, clipboard, utf8_string,
			    paste_prop, win, e->time);
			return;
		}
	}
	down[kc] = press;
	if (keymap[kc] == KEY_ESCAPE) {
		escape(vt, press);
		return;
	}
	vt525_key(vt, keymap[kc], press);
}

/*
 * The key marked Esc.  Where it is on a PC keyboard an LK411 has F11,
 * which sends an escape sequence in all but the VT100 mode; the Escape
 * character is typed on it as Ctrl and 3.  Do that.
 */
static void
escape(struct vt525 *vt, int press)
{
	static int ours;
	int kc, ctrl = 0;

	for (kc = 0; kc < 256; kc++)
		if (down[kc] && keymap[kc] == LK_CTRL)
			ctrl = 1;
	if (press) {
		if (!ctrl) {
			vt525_key(vt, LK_CTRL, 1);
			ours = 1;
		}
		vt525_key(vt, LK_3, 1);
	} else {
		vt525_key(vt, LK_3, 0);
		if (ours && !ctrl)
			vt525_key(vt, LK_CTRL, 0);
		ours = 0;
	}
}

/* Let go of every key, as the window will not see them come up. */
static void
release(struct vt525 *vt)
{
	int kc;

	for (kc = 0; kc < 256; kc++) {
		if (!down[kc])
			continue;
		if (keymap[kc] == KEY_ESCAPE) {
			escape(vt, 0);
			down[kc] = 0;
			continue;
		}
		down[kc] = 0;
		vt525_key(vt, keymap[kc], 0);
	}
}

/* Handle what the X server has sent.  Returns 0 when it is time to quit. */
int
x_events(struct vt525 *vt)
{
	XEvent e;
	int y0, y1;

	while (XPending(dpy) > 0) {
		XNextEvent(dpy, &e);
		switch (e.type) {
		case KeyPress:
			key(vt, &e.xkey, 1);
			break;
		case KeyRelease:
			key(vt, &e.xkey, 0);
			break;
		case FocusIn:
			focused = 1;
			urgent(0);
			break;
		case FocusOut:
			focused = 0;
			release(vt);
			break;
		case ButtonPress:
		case ButtonRelease:
			button(vt, &e.xbutton);
			break;
		case MotionNotify:
			if (!sel.dragging || authentic)
				break;
			locate(vt, e.xmotion.x, e.xmotion.y, &y0, &y1);
			if (y0 == sel.line1 && y1 == sel.col1)
				break;
			sel.line1 = y0;
			sel.col1 = y1;
			if (sel.clicks == 2)
				sel_extend(vt);
			sel.shown = 1;
			redraw = 1;
			break;
		case SelectionRequest:
			sel_request(&e.xselectionrequest);
			break;
		case SelectionNotify:
			sel_notify(&e.xselection);
			break;
		case SelectionClear:
			if (e.xselectionclear.selection == XA_PRIMARY) {
				sel.shown = 0;
				redraw = 1;
			}
			break;
		case Expose:
			if (drawn && e.xexpose.count == 0)
				put(0, VT525_HEIGHT - 1);
			break;
		case MapNotify:
			if (!mapped) {
				mapped = 1;
				hints(0, 0, 0);
			}
			break;
		case ConfigureNotify:
			if (e.xconfigure.width != winw ||
			    e.xconfigure.height != winh) {
				resize(e.xconfigure.width,
				    e.xconfigure.height);
				XClearWindow(dpy, win);
			}
			break;
		case MappingNotify:
			if (e.xmapping.request == MappingKeyboard) {
				release(vt);
				keymap_init(dpy, keymap, rawkeys);
			}
			break;
		case ClientMessage:
			if (e.xclient.message_type == wm_protocols &&
			    (Atom)e.xclient.data.l[0] == wm_delete)
				return 0;
			break;
		}
	}
	XFlush(dpy);
	return 1;
}
