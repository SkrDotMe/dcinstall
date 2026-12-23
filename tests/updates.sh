#!/bin/sh
# Tests of updates.sh, with servers that are directories.
cd "$(dirname "$0")/.." || exit 1
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
export HOME="$T" GIT_CONFIG_NOSYSTEM=1
unset XDG_CONFIG_HOME GIT_DIR GIT_WORK_TREE
git config --global user.name test
git config --global user.email test@example.com
git config --global init.defaultBranch main
bad=0

fail() { echo "$1"; bad=1; }
commit() { git -C "$1" add -A && git -C "$1" commit -qm "$2" --allow-empty; }
make_repo() { # NAME: a server, and a clone of it in work
	git init -q --bare "$T/$1.git"
	git clone -q "$T/$1.git" "$T/work/$1" 2> /dev/null
	printf '#define VERSION "1.2.3"\n' > "$T/work/$1/main.c"
	cp dckit.h "$T/work/$1/dckit.h"
	commit "$T/work/$1" one
	git -C "$T/work/$1" push -q origin main
}
newer() { # NAME: a commit on the server that the clone does not have
	git clone -q "$T/$1.git" "$T/other" && commit "$T/other" two &&
		git -C "$T/other" push -q origin main
	rm -rf "$T/other"
}
is() { # PROGRAM STATE
	got=$(awk -v p="$1" '$1 == p { sub(/^[^ ]+ +[^ ]+ +/, ""); print }' "$T/out")
	[ "$got" = "$2" ] || fail "$1: \"$got\", not \"$2\""
}

mkdir "$T/work"
make_repo dckit
cp updates.sh "$T/work/dckit"
commit "$T/work/dckit" script
git -C "$T/work/dckit" push -q origin main
make_repo dcmon
sh "$T/work/dckit/updates.sh" > "$T/out" || fail "failed though all is new"
is dckit "up to date"
is dcmon "up to date"
grep -q '^dcmon  *1\.2\.3 ' "$T/out" || fail "no version"
grep -q '^dckit  *[0-9]*\.' "$T/out" || fail "no version of dckit"
grep -q '^Not here: dcamp .*dcwar$' "$T/out" || fail "does not tell what is missing"

newer dcmon
make_repo dctop && commit "$T/work/dctop" mine
make_repo dcrss && newer dcrss && commit "$T/work/dcrss" mine
make_repo dcjson && echo old > "$T/work/dcjson/dckit.h"
make_repo dcwar && rm -rf "$T/dcwar.git"
make_repo dcedit && git -C "$T/work/dcedit" switch -qc work
make_repo dcamp && git -C "$T/work/dcamp" remote remove origin
make_repo dctick
git init -q --bare "$T/second.git"
git -C "$T/work/dctick" remote add second "$T/second.git"
git -C "$T/work/dctick" push -q second main
newer second
git init -q "$T/work/dcnotes"
before=$(git -C "$T/work/dcmon" rev-parse HEAD)
sh "$T/work/dckit/updates.sh" > "$T/out" && fail "did not fail though some are old"
is dcmon "origin: 1 newer there"
is dctop "origin: 1 only here"
is dcrss "origin: 1 newer there; origin: 1 only here"
is dcjson "dckit.h differs"
is dcedit "on work, not main"
is dcamp "no server"
is dcfolio "second: 1 newer there"
grep -q '^dcwar .*origin: cannot be asked' "$T/out" || fail "dcwar: no server was not noticed"
grep -q '^dcnotes .*cannot be read: no commits' "$T/out" || fail "dcnotes: empty repository"
grep -q '^Need a look: dcamp dcfolio dcjson dcmon dcnotes dcrss dcwar$' "$T/out" ||
	fail "$(tail -n 1 "$T/out")"
[ "$before" = "$(git -C "$T/work/dcmon" rev-parse HEAD)" ] || fail "changed a branch"
[ -z "$(git -C "$T/work/dcmon" status --porcelain)" ] || fail "changed files"

[ $bad = 0 ] && echo "updates.sh: all passed" || cat "$T/out"
exit $bad
