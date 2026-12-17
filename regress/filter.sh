#!/bin/sh
# What xvt525's filter lets through, and what the firmware then does: each
# line of filter.in is sent to the terminal as it is and through the filter,
# and F6, Return and A are pressed after it.  The terminal's answers are
# compared with what is expected.
# usage: filter.sh rom
rom=${1:?usage: filter.sh rom}
cd "$(dirname "$0")" || exit 1
while IFS='	' read -r name text; do
	case $name in
	''|'#'*) continue ;;
	esac
	asis=$(printf "$text" | ./vtfilter -n)
	sent=$(printf "$text" | ./vtfilter)
	printf '%s\n  through: %s\n' "$name" "$sent"
	printf '  as it is: '
	./vtrun -i "13:$asis" -k 14:2f -k 14.3:5a -k 14.6:1c "$rom" 16 |
	    cut -c5-
	printf '  filtered: '
	./vtrun -i "13:$sent" -k 14:2f -k 14.3:5a -k 14.6:1c "$rom" 16 |
	    cut -c5-
done < filter.in > filter.out
if cmp -s filter.out filter.expected; then
	echo ok
else
	diff -u filter.expected filter.out
	exit 1
fi
