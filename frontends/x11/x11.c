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
static int	 scale;
static int	 rawkeys;
static int	 rshift, gshift, bshift, rbits, gbits, bbits;
static int	 direct;		/* pixels are 0x00rrggbb as they are */
static uint32_t	*pix, *shown;		/* the screen now and as last drawn */
static uint32_t	*scaled;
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

void
x_open(int s, int raw)
{
	XSetWindowAttributes attr;
	XSizeHints *size;
	XClassHint *class;
	XWMHints *wm;
	Visual *visual;
	int screen, width, height;
	union {
		uint32_t	word;
		uint8_t		byte[4];
	} order = { 1 };

	scale = s;
	rawkeys = raw;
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
	scaled = calloc((size_t)width * height, sizeof(*scaled));
	if (pix == NULL || shown == NULL || scaled == NULL)
		err(1, NULL);
	image = XCreateImage(dpy, visual, DefaultDepth(dpy, screen), ZPixmap,
	    0, (char *)scaled, width, height, 32, 0);
	if (image == NULL || image->bits_per_pixel != 32)
		errx(1, "display does not have 32 bit pixels");
	image->byte_order = order.byte[0] ? LSBFirst : MSBFirst;

	memset(&attr, 0, sizeof(attr));
	attr.background_pixel = BlackPixel(dpy, screen);
	attr.event_mask = KeyPressMask | KeyReleaseMask | ExposureMask |
	    FocusChangeMask | StructureNotifyMask | ButtonPressMask |
	    ButtonReleaseMask | Button1MotionMask;
	attr.bit_gravity = NorthWestGravity;
	win = XCreateWindow(dpy, RootWindow(dpy, screen), 0, 0, width, height,
	    0, CopyFromParent, InputOutput, visual,
	    CWBackPixel | CWEventMask | CWBitGravity, &attr);
	gc = XCreateGC(dpy, win, 0, NULL);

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

	if ((size = XAllocSizeHints()) == NULL ||
	    (class = XAllocClassHint()) == NULL ||
	    (wm = XAllocWMHints()) == NULL)
		err(1, NULL);
	size->flags = PMinSize | PMaxSize;
	size->min_width = size->max_width = width;
	size->min_height = size->max_height = height;
	class->res_name = "xvt525";
	class->res_class = "XVT525";
	wm->flags = InputHint;
	wm->input = True;
	XSetWMProperties(dpy, win, NULL, NULL, NULL, 0, size, wm, class);
	XFree(size);
	XFree(class);
	XFree(wm);
	x_title("VT525", "VT525");

	/* A held key then gives presses only, not releases in between. */
	XkbSetDetectableAutoRepeat(dpy, True, NULL);
	keymap_init(dpy, keymap, rawkeys);

	XMapWindow(dpy, win);
	XFlush(dpy);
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

/* Send rows y0 to y1 of the screen to the window. */
static void
put(int y0, int y1)
{
	const uint32_t *src;
	uint32_t *dst, v;
	int x, y, i, width = VT525_WIDTH * scale;

	for (y = y0; y <= y1; y++) {
		src = &pix[y * VT525_WIDTH];
		dst = &scaled[(size_t)y * scale * width];
		for (x = 0; x < VT525_WIDTH; x++) {
			v = src[x];
			if (!direct)
				v = field(v >> 16, rshift, rbits) |
				    field(v >> 8, gshift, gbits) |
				    field(v, bshift, bbits);
			for (i = 0; i < scale; i++)
				*dst++ = v;
		}
		for (i = 1; i < scale; i++)
			memcpy(dst + (size_t)(i - 1) * width, dst - width,
			    width * sizeof(*dst));
	}
	XPutImage(dpy, win, gc, image, 0, y0 * scale, 0, y0 * scale, width,
	    (y1 - y0 + 1) * scale);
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
	x = x / scale - 1;
	y /= scale;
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
	if (press && (e->state & (ControlMask | ShiftMask)) ==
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
			if (!sel.dragging)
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
			if (!drawn)
				break;
			y0 = e.xexpose.y / scale;
			y1 = (e.xexpose.y + e.xexpose.height - 1) / scale;
			if (y0 < 0)
				y0 = 0;
			if (y1 >= VT525_HEIGHT)
				y1 = VT525_HEIGHT - 1;
			if (y0 <= y1)
				put(y0, y1);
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
