# For systems other than OpenBSD, which is served by Makefile.

PROG=	xvt525
CORE=	../../core
OBJS=	main.o x11.o pty.o filter.o keymap.o utf8.o soft.o font.o mux.o mcs51.o lk411.o vt525.o compat.o

CFLAGS?=	-O2 -g
CFLAGS+=	-std=c99 -D_GNU_SOURCE -include compat/compat.h
CFLAGS+=	-I. -Icompat -I$(CORE) $(shell pkg-config --cflags x11 fontconfig freetype2)
CFLAGS+=	-Wall -Wextra -Wshadow -Wmissing-prototypes -Wstrict-prototypes
CFLAGS+=	-Wpointer-arith -Wsign-compare -Wcast-qual
LDLIBS=		$(shell pkg-config --libs x11 fontconfig freetype2) -lutil

vpath %.c $(CORE) compat

$(PROG): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

$(OBJS): compat/compat.h extern.h $(wildcard $(CORE)/*.h) utf8tab.h boxtab.h nvdefault.h

clean:
	rm -f $(PROG) $(OBJS)

.PHONY: clean
