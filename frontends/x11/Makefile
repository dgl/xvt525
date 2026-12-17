PROG=	xvt525
SRCS=	main.c x11.c pty.c filter.c keymap.c utf8.c soft.c font.c mux.c mcs51.c lk411.c vt525.c
MAN=	xvt525.1

.PATH:	${.CURDIR}/../../core

X11BASE?=	/usr/X11R6
BINDIR?=	/usr/local/bin
MANDIR?=	/usr/local/man/man

CFLAGS+=	-I${.CURDIR} -I${.CURDIR}/../../core -I${X11BASE}/include
CFLAGS+=	-I${X11BASE}/include/freetype2
CFLAGS+=	-Wall -Wextra -Wshadow -Wmissing-prototypes -Wstrict-prototypes
CFLAGS+=	-Wpointer-arith -Wsign-compare -Wcast-qual
LDADD+=		-L${X11BASE}/lib -lX11 -lfontconfig -lfreetype -lutil
DPADD+=		${LIBUTIL}

.include <bsd.prog.mk>
