# Tests of the core that need no display.  Works with BSD and GNU make.
#
#	make check ROM=/path/to/23-011ed-00.e23

CORE=	../core
SRCS=	vtrun.c ${CORE}/mcs51.c ${CORE}/lk411.c ${CORE}/vt525.c
HDRS=	${CORE}/mcs51.h ${CORE}/lk411.h ${CORE}/vt525.h ${CORE}/glyphs.h

vtrun: ${SRCS} ${HDRS}
	${CC} ${CFLAGS} -O2 -Wall -Wextra -I${CORE} -o vtrun ${SRCS}

check: vtrun
	sh check.sh ${ROM}

clean:
	rm -f vtrun check.out check.cells
