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
 * Which key of an LK411 each key of the X keyboard stands for.
 *
 * A key is the one its first symbol names: the key that X has been told
 * is Control is the terminal's Ctrl, wherever it is on the keyboard, and
 * a key that X gives to the window manager is not a key of the terminal.
 * What the keys then type is decided by the terminal's own keyboard
 * language setting, as with a real keyboard.
 *
 * Or keys are matched by position alone, using the names XKB gives them,
 * with the keys of a PC keyboard that an LK411 lacks taking the place of
 * the key in the same position, and any rearranging left to the terminal.
 */

#include <X11/Xlib.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>

#include <stdint.h>
#include <string.h>

#include "extern.h"

static const struct {
	const char	*name;		/* XKB key name */
	KeySym		 sym;
	uint8_t		 code;		/* LK411 scan code, set 3 */
} keys[] = {
	{ "TLDE", XK_grave,		0x08 },
	{ "AE01", XK_1,			0x16 },
	{ "AE02", XK_2,			0x1e },
	{ "AE03", XK_3,			0x26 },
	{ "AE04", XK_4,			0x25 },
	{ "AE05", XK_5,			0x2e },
	{ "AE06", XK_6,			0x36 },
	{ "AE07", XK_7,			0x3d },
	{ "AE08", XK_8,			0x3e },
	{ "AE09", XK_9,			0x46 },
	{ "AE10", XK_0,			0x45 },
	{ "AE11", XK_minus,		0x4e },
	{ "AE12", XK_equal,		0x55 },
	{ "BKSP", XK_BackSpace,		0x66 },		/* Delete */
	{ "TAB",  XK_Tab,		0x0d },
	{ "AD01", XK_q,			0x15 },
	{ "AD02", XK_w,			0x1d },
	{ "AD03", XK_e,			0x24 },
	{ "AD04", XK_r,			0x2d },
	{ "AD05", XK_t,			0x2c },
	{ "AD06", XK_y,			0x35 },
	{ "AD07", XK_u,			0x3c },
	{ "AD08", XK_i,			0x43 },
	{ "AD09", XK_o,			0x44 },
	{ "AD10", XK_p,			0x4d },
	{ "AD11", XK_bracketleft,	0x54 },
	{ "AD12", XK_bracketright,	0x5b },
	{ "BKSL", XK_backslash,		0x5c },
	{ "RTRN", XK_Return,		0x5a },
	{ "CAPS", XK_Caps_Lock,		0x14 },		/* Lock */
	{ "AC01", XK_a,			0x1c },
	{ "AC02", XK_s,			0x1b },
	{ "AC03", XK_d,			0x23 },
	{ "AC04", XK_f,			0x2b },
	{ "AC05", XK_g,			0x34 },
	{ "AC06", XK_h,			0x33 },
	{ "AC07", XK_j,			0x3b },
	{ "AC08", XK_k,			0x42 },
	{ "AC09", XK_l,			0x4b },
	{ "AC10", XK_semicolon,		0x4c },
	{ "AC11", XK_apostrophe,	0x52 },
	{ "LFSH", XK_Shift_L,		0x12 },
	{ "LSGT", XK_less,		0x0e },		/* < > */
	{ "AB01", XK_z,			0x1a },
	{ "AB02", XK_x,			0x22 },
	{ "AB03", XK_c,			0x21 },
	{ "AB04", XK_v,			0x2a },
	{ "AB05", XK_b,			0x32 },
	{ "AB06", XK_n,			0x31 },
	{ "AB07", XK_m,			0x3a },
	{ "AB08", XK_comma,		0x41 },
	{ "AB09", XK_period,		0x49 },
	{ "AB10", XK_slash,		0x4a },
	{ "RTSH", XK_Shift_R,		0x59 },
	{ "LCTL", XK_Control_L,		0x11 },
	{ "LALT", XK_Alt_L,		0x19 },
	{ "SPCE", XK_space,		0x29 },
	{ "RALT", XK_Alt_R,		0x39 },
	{ "LWIN", XK_Super_L,		0x28 },		/* Compose, left */
	{ "RWIN", XK_Super_R,		0x58 },		/* Compose, right */
	{ "RCTL", XK_Control_R,		0x58 },
	{ "COMP", XK_Menu,		0x0c },		/* Do */
	{ "MENU", XK_Menu,		0x0c },
	{ "ESC",  XK_Escape,		0x56 },		/* F11 */
	{ "FK01", XK_F1,		0x07 },
	{ "FK02", XK_F2,		0x0f },
	{ "FK03", XK_F3,		0x17 },
	{ "FK04", XK_F4,		0x1f },
	{ "FK05", XK_F5,		0x27 },
	{ "FK06", XK_F6,		0x2f },
	{ "FK07", XK_F7,		0x37 },
	{ "FK08", XK_F8,		0x3f },
	{ "FK09", XK_F9,		0x47 },
	{ "FK10", XK_F10,		0x4f },
	{ "FK11", XK_F11,		0x56 },
	{ "FK12", XK_F12,		0x5e },
	{ "FK13", XK_F13,		0x09 },
	{ "FK14", XK_F14,		0x0a },
	{ "FK15", XK_F15,		0x0b },		/* Help */
	{ "FK16", XK_F16,		0x0c },		/* Do */
	{ "FK17", XK_F17,		0x10 },
	{ "FK18", XK_F18,		0x57 },
	{ "FK19", XK_F19,		0x5f },
	{ "FK20", XK_F20,		0x62 },
	/*
	 * By where they are only.  By symbol they are no key: F13 to F20
	 * are the keys X has by those names, and these can be given one.
	 */
	{ "PRSC", NoSymbol,		0x09 },		/* F13 */
	{ "SCLK", NoSymbol,		0x0a },		/* F14 */
	{ "PAUS", NoSymbol,		0x0b },		/* Help */
	/*
	 * The six keys above the arrows, by where they are.  By symbol
	 * they are further on, as an LK411 has them in other places.
	 */
	{ "INS",  NoSymbol,		0x6e },		/* Find */
	{ "HOME", NoSymbol,		0x67 },		/* Insert Here */
	{ "PGUP", NoSymbol,		0x64 },		/* Remove */
	{ "DELE", NoSymbol,		0x65 },		/* Select */
	{ "END",  NoSymbol,		0x6f },		/* Prev */
	{ "PGDN", NoSymbol,		0x6d },		/* Next */
	{ "UP",   XK_Up,		0x63 },
	{ "LEFT", XK_Left,		0x61 },
	{ "DOWN", XK_Down,		0x60 },
	{ "RGHT", XK_Right,		0x6a },
	{ "NMLK", XK_Num_Lock,		0x76 },		/* PF1 */
	{ "KPDV", XK_KP_Divide,		0x77 },		/* PF2 */
	{ "KPMU", XK_KP_Multiply,	0x7e },		/* PF3 */
	{ "KPSU", XK_KP_Subtract,	0x84 },		/* PF4 */
	{ "KP7",  XK_KP_Home,		0x6c },
	{ "KP8",  XK_KP_Up,		0x75 },
	{ "KP9",  XK_KP_Prior,		0x7d },
	{ "KPAD", XK_KP_Add,		0x13 },		/* keypad minus */
	{ "KP4",  XK_KP_Left,		0x6b },
	{ "KP5",  XK_KP_Begin,		0x73 },
	{ "KP6",  XK_KP_Right,		0x74 },
	{ "KP1",  XK_KP_End,		0x69 },
	{ "KP2",  XK_KP_Down,		0x72 },
	{ "KP3",  XK_KP_Next,		0x7a },
	{ "KPEN", XK_KP_Enter,		0x79 },
	{ "KP0",  XK_KP_Insert,		0x70 },
	{ "KPDL", XK_KP_Delete,		0x71 },
	/*
	 * By symbol only.  The six editing keys are as an LK450, the
	 * keyboard of a VT520, has them printed in blue on the fronts of
	 * its keys: Home on Find, Ins on Insert Here, Del on Remove, End
	 * on Select, Pg Up on Prev and Pg Dn on Next.
	 */
	{ "",     XK_Home,		0x6e },		/* Find */
	{ "",     XK_Insert,		0x67 },		/* Insert Here */
	{ "",     XK_Delete,		0x64 },		/* Remove */
	{ "",     XK_End,		0x65 },		/* Select */
	{ "",     XK_Prior,		0x6f },		/* Prev */
	{ "",     XK_Next,		0x6d },		/* Next */
	{ "",     XK_Multi_key,		0x28 },		/* Compose */
	{ "",     XK_ISO_Level3_Shift,	0x39 },
	{ "",     XK_Meta_L,		0x19 },
	{ "",     XK_Meta_R,		0x39 },
	{ "",     XK_Linefeed,		0x0c },
	{ "",     XK_Help,		0x0b },
	{ "",     XK_Find,		0x6e },
	{ "",     XK_Select,		0x65 },
	{ "",     XK_KP_Decimal,	0x71 },
	{ "",     XK_KP_0,		0x70 },
	{ "",     XK_KP_1,		0x69 },
	{ "",     XK_KP_2,		0x72 },
	{ "",     XK_KP_3,		0x7a },
	{ "",     XK_KP_4,		0x6b },
	{ "",     XK_KP_5,		0x73 },
	{ "",     XK_KP_6,		0x74 },
	{ "",     XK_KP_7,		0x6c },
	{ "",     XK_KP_8,		0x75 },
	{ "",     XK_KP_9,		0x7d }
};

#define NKEYS	(sizeof(keys) / sizeof(keys[0]))

static uint8_t	by_symbol(KeySym);

static uint8_t
by_symbol(KeySym sym)
{
	size_t i;

	/* these are the window manager's, as a rule */
	if (sym == NoSymbol || sym == XK_Super_L || sym == XK_Super_R ||
	    sym == XK_Hyper_L || sym == XK_Hyper_R)
		return 0;
	/* an LK411 has no such key; see x11.c for what is done about it */
	if (sym == XK_Escape)
		return KEY_ESCAPE;
	if (sym >= XK_A && sym <= XK_Z)
		sym += XK_a - XK_A;
	for (i = 0; i < NKEYS; i++)
		if (keys[i].sym == sym)
			return keys[i].code;
	return 0;
}

/*
 * Fill in the LK411 key for each X key code, 0 for none; by position if
 * raw is set.
 */
void
keymap_init(void *display, uint8_t map[256], int raw)
{
	Display *dpy = display;
	XkbDescPtr xkb;
	KeySym sym;
	char name[XkbKeyNameLength + 1];
	uint8_t named[256];
	size_t i;
	int kc, min, max, group, found = 0;

	memset(map, 0, 256);
	memset(named, 0, sizeof(named));
	XDisplayKeycodes(dpy, &min, &max);
	if (min < 0)
		min = 0;
	if (max > 255)
		max = 255;

	xkb = XkbGetMap(dpy, 0, XkbUseCoreKbd);
	if (xkb != NULL &&
	    XkbGetNames(dpy, XkbKeyNamesMask, xkb) == Success &&
	    xkb->names != NULL && xkb->names->keys != NULL) {
		for (kc = min; kc <= max; kc++) {
			if (kc < xkb->min_key_code || kc > xkb->max_key_code)
				continue;
			memcpy(name, xkb->names->keys[kc].name,
			    XkbKeyNameLength);
			name[XkbKeyNameLength] = '\0';
			if (name[0] == '\0')
				continue;
			for (i = 0; i < NKEYS; i++) {
				if (strcmp(name, keys[i].name) == 0) {
					named[kc] = keys[i].code;
					found++;
					break;
				}
			}
		}
	}
	if (xkb != NULL)
		XkbFreeKeyboard(xkb, 0, True);

	/* Enough of the alphanumeric keys named to trust the names? */
	if (raw && found >= 40) {
		memcpy(map, named, 256);
		return;
	}

	for (kc = min; kc <= max; kc++) {
		sym = XkbKeycodeToKeysym(dpy, kc, 0, 0);
		map[kc] = by_symbol(sym);
		if (map[kc] != 0 || raw)
			continue;
		/*
		 * A key for letters of another alphabet may have Latin
		 * ones in a second group; failing that it is the key in
		 * its position.
		 */
		if (sym != NoSymbol && sym < 0xfd00) {
			for (group = 1; group < 4 && map[kc] == 0; group++)
				map[kc] = by_symbol(XkbKeycodeToKeysym(dpy,
				    kc, group, 0));
			if (map[kc] == 0 && found >= 40)
				map[kc] = named[kc];
		}
	}
}
