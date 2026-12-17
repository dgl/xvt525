#!/bin/sh
# Pictures of what the emulated terminal shows for each step of
# tools/vtshow.sh, to set beside a real terminal: dir/NN.ppm.  The
# terminal starts with xvt525's default settings unless a file of saved
# settings is given; that file is not changed.
# usage: show.sh rom dir [nvram]
rom=${1:?usage: show.sh rom dir [nvram]}
dir=${2:?usage: show.sh rom dir [nvram]}
cd "$(dirname "$0")" || exit 1
case $rom in /*) ;; *) rom=$OLDPWD/$rom ;; esac
case $dir in /*) ;; *) dir=$OLDPWD/$dir ;; esac
mkdir -p "$dir" || exit 1
nv=$dir/nvram.tmp
sh ../tools/vtshow.sh -l | while IFS='	' read -r n name; do
	if [ -n "$3" ]; then
		case $3 in /*) cp "$3" "$nv" ;; *) cp "$OLDPWD/$3" "$nv" ;; esac
	else
		# the bytes of nvdefault.h
		grep -o '0x[0-9a-f][0-9a-f]' ../frontends/x11/nvdefault.h |
		    while read -r b; do printf "\\$(printf '%o' "$b")"; done > "$nv"
	fi
	text=$(sh ../tools/vtshow.sh -n "$n" | ./vtfilter -n)
	out=$(printf '%s/%02d.ppm' "$dir" "$n")
	./vtrun -e "$nv" -i "14:$text" -p "$out" "$rom" 20 > /dev/null
	printf '%s\t%s\n' "$out" "$name"
done
rm -f "$nv"
