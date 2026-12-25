#!/bin/sh
# Tells which theme each dc program uses, and which ones have a theme of their
# own in place of the shared one. Only reads files, and changes nothing. What is
# given on the command line of a program (-t) is not known here.
here=$(dirname "$0")

case $1 in
'') ;;
-h | --help) echo "Usage: themes.sh
Show the theme of each dc program and where it is set."; exit 0 ;;
*) echo "themes.sh: unknown option $1" >&2; exit 2 ;;
esac
[ -n "$HOME" ] || { echo "themes.sh: HOME is not set" >&2; exit 1; }
[ -r "$here/dckit.h" ] || { echo "themes.sh: dckit.h must be beside it" >&2; exit 1; }

# As in dckit.h, a path that is not absolute does not count.
case $XDG_CONFIG_HOME in /*) config=$XDG_CONFIG_HOME ;; *) config=$HOME/.config ;; esac
case $XDG_STATE_HOME in /*) state=$XDG_STATE_HOME ;; *) state=$HOME/.local/state ;; esac
shared=$config/dc/config

# The last theme in a file, read by the rules of dk_line() in dckit.h.
theme_in() {
	[ -f "$1" ] && [ -r "$1" ] || return 0
	awk '{
		sub(/\r$/, ""); sub(/^[ \t]+/, ""); sub(/^--/, "")
		if ($0 !~ /^theme[ \t]*=/) next
		sub(/^theme[ \t]*=[ \t]*/, "")
		if (match(substr($0, 2), /[ \t]#/)) $0 = substr($0, 1, RSTART)
		sub(/[ \t]+$/, "")
		q = substr($0, 1, 1)
		if (length($0) > 1 && (q == "\"" || q == "\047") && substr($0, length($0)) == q)
			$0 = substr($0, 2, length($0) - 2)
		name = $0
	} END { print name }' "$1"
}

# The palette in DCSAVER_OPTS, where dcsaver has its options.
palette() {
	printf '%s\n' "$DCSAVER_OPTS" | tr -d "\"'" | awk '{
		for (i = 1; i <= NF; i++)
			if ($i ~ /^--palette=/) name = substr($i, 11)
			else if ($i == "--palette") name = $(i + 1)
	} END { print name }'
}

# The present name of a theme, which may be given by an old one. Fails if there
# is no such theme.
known() { # PROGRAM NAME
	case $1:$2 in
	dcedit:blue) echo blue; return ;; # of its own
	dcedit:dark) echo default; return ;;
	esac
	{
		for f in "$config/dc/themes"/*.theme; do
			[ -f "$f" ] && basename "$f" .theme
		done
		[ "$1" = dcamp ] && for f in "$config/dcamp/themes"/*.theme; do
			[ -f "$f" ] && basename "$f" .theme
		done
		sed -n 's/^	{ "\([^"]*\)", DK_[A-Z]*, {.*/\1/p' "$here/dckit.h"
		sed -n '/dk_alias\[\]/,/^};/p' "$here/dckit.h" | tr '{' '\n' |
			sed -n 's/^ "\([^"]*\)", "\([^"]*\)".*/\1=\2/p'
	} | WANT=$2 awk -F= '
		tolower($1) == tolower(ENVIRON["WANT"]) { print $NF; ok = 1; exit }
		END { exit !ok }'
}

short() {
	case $1 in
	"$HOME"/*) printf '~%s' "${1#"$HOME"}" ;;
	*) printf %s "$1" ;;
	esac
}

row() { printf "%-10s %-14s %-8s %s\n" "$@" | sed "s/ *$//"; }

all=$(theme_in "$shared")
own=
row PROGRAM THEME SET FILE
for p in dcamp dcdocker dcedit dcfolio dcinst dcjson dcmon dcnotes dcos dcprobe dcrss dcsaver dctop dcwar; do
	file=$config/$p/config
	from=own
	case $p in
	dcprobe) file=$HOME/.config/dcprobe/config ;; # whatever XDG_CONFIG_HOME is
	dcamp) file=$state/dcamp/state ;;
	esac
	if [ $p = dcsaver ]; then
		name=$(palette)
		file=DCSAVER_OPTS
	else
		name=$(theme_in "$file")
	fi
	if [ $p != dcsaver ] && [ -f "$file" ] && [ ! -r "$file" ]; then
		row $p '?' '?' "$(short "$file") cannot be read"
		continue
	fi
	# Older versions of dcedit wrote "dark" unasked, so it is passed over.
	[ $p:"$name" = dcedit:dark ] && name=
	# dcamp has no setting for this. It remembers the last theme, and uses that
	# only when nothing is shared.
	if [ $p = dcamp ] && [ -n "$name" ]; then
		from=last
		[ -n "$all" ] && known $p "$all" > /dev/null && name=
	fi
	if [ -z "$name" ]; then
		name=$all from=shared file=$shared
		# A mistake in the shared file is passed over.
		[ -n "$name" ] && known $p "$name" > /dev/null || name=
	fi
	if [ -z "$name" ]; then
		row $p default - ''
	elif real=$(known $p "$name"); then
		row $p "$real" $from "$(short "$file")"
	else
		row $p "$name" $from "$(short "$file"): no such theme"
	fi
	[ "$from" = own ] && own="$own $p"
done

echo
if [ ! -f "$shared" ]; then
	echo "Shared settings are not in use: there is no $(short "$shared")"
elif [ -z "$all" ]; then
	echo "The shared settings have no theme: $(short "$shared")"
elif real=$(known dc "$all"); then
	echo "Shared theme: $real"
else
	echo "Shared theme: $all, but there is no such theme"
fi
echo "With a theme of their own:${own:- none}"
