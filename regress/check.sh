#!/bin/sh
# Boot the firmware and compare what it answers and shows with what is expected.
# usage: check.sh rom
rom=${1:?usage: check.sh rom}
cd "$(dirname "$0")" || exit 1
./vtrun -c check.cells \
    -i '12:\e[c\e[>c\e[5n' \
    -i '13:\e[2J\e[HHello \e[1;31mred\e[m\r\n\e#6wide\r\n\e(0lqk\e(B \e(>abc\e(B' \
    -k 14:1c -k 14.3:32:1.0 \
    "$rom" 16 > check.out || exit 1
cat check.cells >> check.out
if cmp -s check.out expected.out; then
	echo ok
else
	diff -u expected.out check.out
	exit 1
fi
