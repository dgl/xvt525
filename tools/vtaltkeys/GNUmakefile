# For systems other than OpenBSD, which is served by Makefile.

PROG=	vtaltkeys
COMPAT=	../../frontends/x11/compat

CFLAGS?=	-O2 -g
CFLAGS+=	-std=c99 -D_GNU_SOURCE -include $(COMPAT)/compat.h
CFLAGS+=	-Wall -Wextra -Wshadow -Wmissing-prototypes -Wstrict-prototypes
CFLAGS+=	-Wpointer-arith -Wsign-compare -Wcast-qual

$(PROG): vtaltkeys.c $(COMPAT)/compat.c $(COMPAT)/compat.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ vtaltkeys.c $(COMPAT)/compat.c

clean:
	rm -f $(PROG)

.PHONY: clean
