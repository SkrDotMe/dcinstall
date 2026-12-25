#!/bin/sh
# Tests of dcinstall --check, with servers that are directories.
cd "$(dirname "$0")/.." || exit 1
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
export HOME="$T" GIT_CONFIG_NOSYSTEM=1
bin=$(readlink -f "${1:-build/dcinstall}")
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
	got=$(awk -v p="$1" '$1 == p { for (i = 0; i < 7; i++) sub(/^[^ ]+ +/, ""); print }' "$T/out")
	[ "$got" = "$2" ] || fail "$1: \"$got\", not \"$2\""
}

mkdir "$T/work"
make_repo dcinstall
echo x > "$T/work/dcinstall/script"
commit "$T/work/dcinstall" script
git -C "$T/work/dcinstall" push -q origin main
make_repo dcmon
"$bin" --check -d "$T/work" -p "$T/none" > "$T/out" || fail "failed though all is new"
is dcinstall "not built"
is dcmon "not built"
grep -q '^dcmon  *1\.2\.3 ' "$T/out" || fail "no version"
grep -q '^dcinstall  *[0-9]*\.' "$T/out" || fail "no version of dcinstall"
is dcwar "not here"
grep -q '^dcos ' "$T/out" && fail "lists dcos though it is not here"
grep -q '^Need a look: none$' "$T/out" || fail "something needs a look"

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
"$bin" --check -d "$T/work" -p "$T/none" > "$T/out" && fail "did not fail though some are old"
is dcmon "origin: 1 newer there"
is dctop "origin: 1 only here"
is dcrss "origin: 1 newer there; origin: 1 only here"
is dcjson "dckit.h differs"
is dcedit "on work, not main"
is dcamp "no server"
is dcfolio "second: 1 newer there"
grep -q '^dcwar .*origin: cannot be asked' "$T/out" || fail "dcwar: no server was not noticed"
grep -q '^dcnotes .*cannot be read: no commits' "$T/out" || fail "dcnotes: empty repository"
grep -q '^Need a look: dcamp dcfolio dcjson dcmon dcnotes dcwar dcrss$' "$T/out" ||
	fail "$(tail -n 1 "$T/out")"
[ "$before" = "$(git -C "$T/work/dcmon" rev-parse HEAD)" ] || fail "changed a branch"
[ -z "$(git -C "$T/work/dcmon" status --porcelain)" ] || fail "changed files"

# The same as JSON, and without asking.
"$bin" --check --json -d "$T/work" -p "$T/none" > "$T/json" && fail "JSON: did not fail"
"$bin" --json -d "$T/work" -p "$T/none" > "$T/json0" || fail "--json failed"
grep -q '"servers_asked": false' "$T/json0" || fail "--json asked"
if command -v python3 > /dev/null; then
	python3 - "$T/json" "$T/json0" <<'X' || fail "JSON is not as it should"
import json, sys
a, b = (json.load(open(f, encoding="utf-8")) for f in sys.argv[1:])
p = {x["name"]: x for x in a["programs"]}
assert p["dcmon"]["servers"][0]["newer"] == 1 and p["dcmon"]["needs_a_look"]
assert p["dcmon"]["version"] == "1.2.3" and p["dcmon"]["installed"] is None
assert p["dcwar"]["servers"][0]["answered"] is False and p["dcwar"]["servers"][0]["error"]
assert p["dcjson"]["dckit_differs"] and not p["dcmon"]["dckit_differs"]
assert p["dcedit"]["branch"] == "work" and not p["dcedit"]["needs_a_look"]
assert p["dcrss"]["servers"][0]["only_here"] == 1 and "dcos" not in p
assert len(p["dcfolio"]["servers"]) == 2
assert all(s["answered"] is None for x in b["programs"] for s in x["servers"])
X
fi

# --sync copies dckit.h, and touches nothing else.
sed 's/$/\r/' dckit.h > "$T/work/dcmon/dckit.h"
mkdir "$T/work/dcedit/src" && mv "$T/work/dcedit/dckit.h" "$T/work/dcedit/src" && echo old > "$T/work/dcedit/src/dckit.h"
rm "$T/work/dctop/dckit.h"
cp "$T/work/dcmon/dckit.h" "$T/crlf"
"$bin" --sync -d "$T/work" > "$T/sync" || fail "--sync failed"
grep -q "^updated  $T/work/dcjson/dckit.h$" "$T/sync" || fail "--sync: dcjson"
grep -q "^updated  $T/work/dcedit/src/dckit.h$" "$T/sync" || fail "--sync: dcedit"
grep -q "^same     $T/work/dcmon/dckit.h$" "$T/sync" || fail "--sync: other line ends"
grep -q "^same     $T/work/dctick/dckit.h$" "$T/sync" || fail "--sync: dcfolio in dctick"
[ "$(grep -c ^updated "$T/sync")" = 2 ] || fail "--sync updated too much"
cmp -s dckit.h "$T/work/dcjson/dckit.h" && cmp -s dckit.h "$T/work/dcedit/src/dckit.h" || fail "--sync: wrong copy"
cmp -s "$T/crlf" "$T/work/dcmon/dckit.h" || fail "--sync changed line ends"
[ -e "$T/work/dctop/dckit.h" ] && fail "--sync made a file"
mv "$T/work/dcinstall" "$T/work/dckit" # the old name of the directory
"$bin" --sync -d "$T/work" | grep -q '^same .*dcjson' || fail "--sync: dcinstall in dckit"
"$bin" --sync -d "$T/none" > /dev/null 2>&1 && fail "--sync without dckit.h"
"$bin" --sync --list > /dev/null 2>&1; [ $? = 2 ] || fail "--sync --list"

[ $bad = 0 ] && echo "check: all passed" || cat "$T/out"
exit $bad
