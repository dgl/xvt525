#!/bin/sh
# Copyright (c) 2026 David Leadbeater
#
# Permission to use, copy, modify, and distribute this software for any
# purpose with or without fee is hereby granted, provided that the above
# copyright notice and this permission notice appear in all copies.
#
# THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
# WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
# MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
# ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
# WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
# ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
# OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
#
# Show what a VT520 or VT525 does with its display, a screen at a time, so
# that a real terminal can be set beside the emulator: run it on each and
# compare, or photograph the one and compare with regress/show.sh's
# pictures of the other.
#
# usage: vtshow.sh [-l | -n step]
#	-l	list the steps
#	-n	write what one step sends and nothing more; it is not undone
#
# Without options every step is shown in turn; Return goes on to the next
# and q and Return stops.  The first line of each screen says which it is.

LAST=18

# Back to where every step starts from.  DECSTR leaves the width, the
# reversed screen, the number of lines and the status line as they are.
start() {
	printf '\033[!p\033[?5l\033[24t\033[r\033[24*|\033[1$~\033[1 q\033[?25h'
	printf '\033(B\033)B\033*<\033+>\033[m\033[2J\033[H'
}

name() {
	case $1 in
	1)	echo 'renditions' ;;
	2)	echo 'renditions, screen reversed (DECSCNM)' ;;
	3)	echo 'colours' ;;
	4)	echo 'colours, screen reversed (DECSCNM)' ;;
	5)	echo 'double width and double height lines' ;;
	6)	echo 'line drawing, and where lines meet' ;;
	7)	echo 'character sets: Latin-1, technical, special graphics' ;;
	8)	echo '132 columns (DECCOLM)' ;;
	9)	echo '36 lines to the screen (DECSNLS), 24 to the page' ;;
	10)	echo '36 lines to the screen and to the page' ;;
	11)	echo '48 lines to the screen and to the page' ;;
	12)	echo '25 lines to the page' ;;
	13)	echo 'no status line (DECSSDT 0)' ;;
	14)	echo 'status line written by the host (DECSSDT 2, DECSASD)' ;;
	15)	echo 'cursor: blinking block (DECSCUSR 1)' ;;
	16)	echo 'cursor: steady underline (DECSCUSR 4)' ;;
	17)	echo 'erasing in colour, and what is left by scrolling' ;;
	18)	echo '36 lines to the page, margins not set again' ;;
	esac
}

title() {
	printf '%2d/%d  %s\r\n\r\n' "$1" "$LAST" "$(name "$1")"
}

# The renditions, alone and together.
renditions() {
	printf 'normal  \033[1mbold\033[m  \033[4munderline\033[m  '
	printf '\033[5mblink\033[m  \033[7mreverse\033[m  '
	printf '\033[8minvisible\033[m(invisible)\r\n\r\n'
	printf '\033[1;4mbold underline\033[m  \033[1;7mbold reverse\033[m  '
	printf '\033[4;7munderline reverse\033[m  \033[1;5mbold blink\033[m  '
	printf '\033[5;7mblink reverse\033[m\r\n\r\n'
	printf '\033[1;4;5;7mall four\033[m  '
	printf '\033[1mbold \033[22mnot\033[m  \033[4munder \033[24mnot\033[m  '
	printf '\033[7mrev \033[27mnot\033[m\r\n'
}

# Sixteen foregrounds on eight backgrounds.
colours() {
	printf '      '
	for f in 0 1 2 3 4 5 6 7; do printf ' 3%d 1;3%d' $f $f; done
	printf '\r\n'
	for b in 0 1 2 3 4 5 6 7; do
		printf '  4%d  ' $b
		for f in 0 1 2 3 4 5 6 7; do
			printf '\033[3%d;4%dm ab \033[1m ab \033[m' $f $b
		done
		printf '\r\n'
	done
	printf '\r\n  default \033[31mred \033[39mdefault \033[44mon blue'
	printf '\033[49m default\033[m\r\n'
}

ruler() {
	i=1
	while [ $i -le "$1" ]; do
		printf '%d' $((i % 10))
		i=$((i + 1))
	done
	printf '\r\n'
}

# Number the lines from one to another, the cursor being on the first.
numbered() {
	i=$1
	while [ $i -le "$2" ]; do
		printf 'line %d' $i
		[ $i -lt "$2" ] && printf '\r\n'
		i=$((i + 1))
	done
}

step() {
	case $1 in
	1)	title 1
		renditions ;;
	2)	printf '\033[?5h'
		title 2
		renditions ;;
	3)	title 3
		colours ;;
	4)	printf '\033[?5h'
		title 4
		colours ;;
	5)	title 5
		printf '\033#6double width\r\n\r\n'
		printf '\033#3double height\r\n\033#4double height\r\n\r\n'
		printf '\033#6\033[1mbold \033[4munder\033[m \033[7mrev\033[m'
		printf ' \033[31;44mcolour\033[m\r\n\r\n'
		printf '\033#3\033[4munderline\033[m \033(0lqqk\033(B\r\n'
		printf '\033#4\033[4munderline\033[m \033(0lqqk\033(B\r\n\r\n'
		printf 'single width again\r\n' ;;
	6)	title 6
		printf '\033(0'
		printf 'lqqqwqqqk   lqqqqqqqqk\r\n'
		printf 'x   x   x   x\033(B box    \033(0 x\r\n'
		printf 'tqqqnqqqu   mqqqqqqqqj\r\n'
		printf 'x   x   x\r\n'
		printf 'mqqqvqqqj   opqrs  `afg{|}~  yz\r\n\r\n'
		printf '\033[7mlqqqwqqqk\033[m  \033[1mlqqqwqqqk\033[m  '
		printf '\033[4mlqqqwqqqk\033[m\r\n'
		printf '\033(B' ;;
	7)	title 7
		printf 'Latin-1 right half:\r\n'
		c=160
		while [ $c -le 255 ]; do
			printf "\\$(printf '%o' $c) "
			[ $((c % 32)) -eq 31 ] && printf '\r\n'
			c=$((c + 1))
		done
		printf '\r\nDEC technical:\r\n\033(>'
		c=33
		while [ $c -le 126 ]; do
			printf "\\$(printf '%o' $c) "
			[ $((c % 32)) -eq 0 ] && printf '\r\n'
			c=$((c + 1))
		done
		printf '\033(B\r\n\r\nDEC special graphics:\r\n\033(0'
		c=95
		while [ $c -le 126 ]; do
			printf "\\$(printf '%o' $c) "
			c=$((c + 1))
		done
		printf '\033(B\r\n' ;;
	8)	printf '\033[?3h'
		title 8
		ruler 132
		printf '\033[1mbold\033[m \033[4munderline\033[m \033[7mreverse'
		printf '\033[m \033[31;44mcolour\033[m \033(0lqqwqqk\033(B\r\n'
		printf '\033#6double width at 132 columns\r\n'
		printf '\033[24;1Hline 24' ;;
	9)	printf '\033[36*|'
		title 9
		ruler 80
		numbered 4 24 ;;
	10)	printf '\033[36t\033[r\033[36*|'
		title 10
		ruler 80
		printf '\033[1mbold\033[m \033[4munderline\033[m \033[7mreverse'
		printf '\033[m \033(0lqqwqqk\033(B\r\n'
		numbered 5 36 ;;
	11)	printf '\033[48t\033[r\033[48*|'
		title 11
		ruler 80
		printf '\033[1mbold\033[m \033[4munderline\033[m \033[7mreverse'
		printf '\033[m \033(0lqqwqqk\033(B\r\n'
		numbered 5 48 ;;
	12)	printf '\033[25t\033[r'
		title 12
		ruler 80
		numbered 4 25 ;;
	13)	printf '\033[0$~'
		title 13
		printf 'The line under the window should be empty.\r\n' ;;
	14)	printf '\033[2$~\033[1$}'
		printf 'host status \033[1mbold\033[m \033[7mreverse\033[m \033[5m'
		printf 'blink\033[m \033[4munderline\033[m\033[0$}'
		title 14
		printf 'The status line has text in four renditions.\r\n' ;;
	15)	title 15
		printf 'The cursor is after the colon: ' ;;
	16)	printf '\033[4 q'
		title 16
		printf 'The cursor is after the colon: \r\n\r\n'
		printf 'and over a reversed letter here: \033[7mX\033[m\033[D' ;;
	17)	title 17
		printf '\033[44m\033[K erased to end of line on blue\r\n'
		printf '\033[41m\033[2K\033[42m\r\n\033[5X five green, erased'
		printf '\033[m\r\n\r\n'
		printf '\033[10;15r\033[10;1H\033[43m'
		printf 'region 10-15\r\n\n\n\n\n\n\n\nscrolled on yellow'
		printf '\033[m\033[r\033[20;1H'
		printf '\033[7m\033[K reverse, erased to end of line\033[m' ;;
	18)	printf '\033[36t\033[36*|'
		title 18
		printf 'The emulated terminal keeps the bottom margin at line 24'
		printf ' here,\r\nso this is scrolled away and lines 25 to 36 '
		printf 'stay empty.\r\n'
		numbered 5 36 ;;
	*)	return 1 ;;
	esac
}

names() {
	n=1
	while [ $n -le $LAST ]; do
		printf '%d\t%s\n' $n "$(name $n)"
		n=$((n + 1))
	done
}

case $1 in
-l)	names
	exit 0 ;;
-n)	[ -n "$2" ] || { echo "usage: vtshow.sh [-l | -n step]" >&2; exit 1; }
	start
	step "$2" || { echo "vtshow.sh: no step $2" >&2; exit 1; }
	exit 0 ;;
'')	;;
*)	echo "usage: vtshow.sh [-l | -n step]" >&2
	exit 1 ;;
esac

n=1
while [ $n -le $LAST ]; do
	start
	# the width is put back only when it was changed: doing so clears
	printf '\033[?3l'
	start
	step $n
	read -r answer || break
	[ "$answer" = q ] && break
	n=$((n + 1))
done
start
printf '\033[?3l'
start
