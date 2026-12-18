# For systems other than OpenBSD, which is served by Makefile.

PROG=	xvt525
CORE=	../../core
OBJS=	main.o x11.o pty.o filter.o keymap.o utf8.o soft.o font.o mux.o mcs51.o lk411.o vt525.o compat.o

UNAME:=	$(shell uname -s)

ifeq ($(UNAME),Darwin)
# macOS has <util.h> itself, and X, fontconfig and FreeType where XQuartz
# puts them.  X11BASE may name another place that has all three.
X11BASE?=	/opt/X11
X11CFLAGS=	-I$(X11BASE)/include -I$(X11BASE)/include/freetype2
X11LIBS=	-L$(X11BASE)/lib -lX11 -lfontconfig -lfreetype
else
X11CFLAGS=	-Icompat $(shell pkg-config --cflags x11 fontconfig freetype2)
X11LIBS=	$(shell pkg-config --libs x11 fontconfig freetype2) -lutil
endif

CFLAGS?=	-O2 -g
CFLAGS+=	-std=c99 -D_GNU_SOURCE -include compat/compat.h
CFLAGS+=	-I. -I$(CORE) $(X11CFLAGS)
CFLAGS+=	-Wall -Wextra -Wshadow -Wmissing-prototypes -Wstrict-prototypes
CFLAGS+=	-Wpointer-arith -Wsign-compare -Wcast-qual
LDLIBS=		$(X11LIBS)

vpath %.c $(CORE) compat

$(PROG): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

$(OBJS): compat/compat.h extern.h $(wildcard $(CORE)/*.h) utf8tab.h boxtab.h nvdefault.h

clean:
	rm -f $(PROG) $(OBJS)

.PHONY: clean
