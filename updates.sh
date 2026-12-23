#!/bin/sh
# Tells which dc programs beside this directory are not the newest ones, by
# comparing the commits here with those on the servers they came from. It asks
# the servers (git fetch), but never changes the files or the branches here.
# Ends with 1 if something is old or could not be checked.

case $1 in
'') ;;
-h | --help) echo "Usage: updates.sh
Show which dc programs have something newer on their servers."; exit 0 ;;
*) echo "updates.sh: unknown option $1" >&2; exit 2 ;;
esac
cd "$(dirname "$0")" || exit 1
command -v git > /dev/null || { echo "updates.sh: git is not installed" >&2; exit 1; }

# Nobody is there to answer questions about passwords.
export GIT_TERMINAL_PROMPT=0 GCM_INTERACTIVE=never
export GIT_SSH_COMMAND="${GIT_SSH_COMMAND:-ssh -o BatchMode=yes}"
limit=
command -v timeout > /dev/null && limit='timeout 30'

tmp=$(mktemp -d) || exit 1
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT PIPE TERM

row() { printf '%-10s %-9s %s\n' "$@"; }

version() { # DIRECTORY
	cat "$1"/Makefile "$1"/*.[ch] "$1"/src/*.[ch] 2> /dev/null | tr -d '\r' |
		sed -n -e '/DCKIT_VERSION/d' -e 's/^#define[ 	][ 	]*[A-Z_]*VERSION[ 	][ 	]*"\([0-9][0-9.]*\)".*/\1/p' \
		    -e 's/^VERSION[ 	]*[:?]*=[ 	]*\([0-9][0-9.]*\).*/\1/p' | head -n 1
}

# Writes the state of a program, one thing on a line. A line that begins with !
# is something to do.
state() { # DIRECTORY
	if ! head=$(git -C "$1" rev-parse --verify -q HEAD 2> "$tmp/err.$2"); then
		why=$(head -n 1 "$tmp/err.$2")
		echo "!cannot be read: ${why:-no commits}"
		return
	fi
	branch=$(git -C "$1" symbolic-ref -q --short HEAD)
	[ "$branch" = main ] || echo "on ${branch:-no branch}, not main"
	remotes=$(git -C "$1" remote)
	[ -n "$remotes" ] || echo "!no server"
	for r in $remotes; do
		if ! $limit git -C "$1" fetch -q "$r" \
		     "+refs/heads/main:refs/remotes/$r/main" \
		     < /dev/null 2> "$tmp/err.$2"; then
			why=$(sed -n 's/^fatal: //p' "$tmp/err.$2" | head -n 1)
			echo "!$r: cannot be asked${why:+: $why}"
			continue
		fi
		old=$(git -C "$1" rev-list --count "$head..refs/remotes/$r/main")
		new=$(git -C "$1" rev-list --count "refs/remotes/$r/main..$head")
		[ "$old" = 0 ] || echo "!$r: $old newer there"
		[ "$new" = 0 ] || echo "$r: $new only here"
	done
	for copy in "$1/dckit.h" "$1/src/dckit.h"; do
		[ -f "$copy" ] && [ "$1" != . ] || continue
		tr -d '\r' < "$copy" | cmp -s "$tmp/dckit.h" - ||
			echo "!dckit.h differs"
	done
}

tr -d '\r' < dckit.h > "$tmp/dckit.h"
programs='dckit dcamp dcdocker dcedit dcfolio dcjson dcmon dcnotes dcos dcprobe dcrss dcsaver dctop dcwar'
for p in $programs; do
	dir=../$p
	[ $p = dckit ] && dir=.
	# dcfolio was dctick, and its directory may still be.
	[ $p = dcfolio ] && [ ! -e ../dcfolio ] && dir=../dctick
	[ -e "$dir/.git" ] || continue
	if [ $p = dckit ]; then
		sed -n 's/.*DCKIT_VERSION "\(.*\)".*/\1/p' "$tmp/dckit.h"
	else
		version "$dir"
	fi > "$tmp/version.$p"
	state "$dir" $p > "$tmp/state.$p" &
done
wait

old= missing=
row PROGRAM VERSION STATE
for p in $programs; do
	if [ ! -f "$tmp/state.$p" ]; then
		missing="$missing $p"
		continue
	fi
	grep -q '^!' "$tmp/state.$p" && old="$old $p"
	text=$(sed 's/^!//' "$tmp/state.$p" | awk '{ s = s (NR > 1 ? "; " : "") $0 } END { print s }')
	v=$(cat "$tmp/version.$p")
	row $p "${v:--}" "${text:-up to date}"
done
echo
[ -z "$missing" ] || echo "Not here:$missing"
echo "Need a look:${old:- none}"
[ -z "$old" ]
