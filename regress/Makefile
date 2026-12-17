# Tests of the core that need no display.  Works with BSD and GNU make.
#
#	make check ROM=/path/to/23-011ed-00.e23

CORE=	../core
SRCS=	vtrun.c ${CORE}/mcs51.c ${CORE}/lk411.c ${CORE}/vt525.c
HDRS=	${CORE}/mcs51.h ${CORE}/lk411.h ${CORE}/vt525.h ${CORE}/glyphs.h

vtrun: ${SRCS} ${HDRS}
	${CC} ${CFLAGS} -O2 -Wall -Wextra -I${CORE} -o vtrun ${SRCS}

X11=	../frontends/x11

vtfilter: vtfilter.c ${X11}/filter.c ${X11}/extern.h
	${CC} ${CFLAGS} -O2 -Wall -Wextra -I${X11} -o vtfilter vtfilter.c \
	    ${X11}/filter.c

check: vtrun vtfilter
	sh check.sh ${ROM}
	sh filter.sh ${ROM}

clean:
	rm -f vtrun vtfilter check.out check.cells filter.out
