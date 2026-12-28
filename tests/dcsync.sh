#!/bin/sh
# Tests of scripts/dcsync: machines are home directories, the server is a folder, and
# the programs are small scripts. What needs dcboard itself is tried if it is in PATH.
cd "$(dirname "$0")/.." || exit 1
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
trap 'exit 1' HUP INT TERM
unset XDG_CONFIG_HOME XDG_DATA_HOME XDG_STATE_HOME GIT_DIR GIT_WORK_TREE
real=$(command -v dcboard)
bad=0
fail() { echo "FAIL dcsync: $1"; bad=1; }
mkdir -p "$T/bin" "$T/A" "$T/B" "$T/C"
cp scripts/dcsync "$T/bin/dcsync"
for p in dcfolio dcboard dcrss dcnotes; do printf '#!/bin/sh\neval "$DO"\n' > "$T/bin/$p"; chmod +x "$T/bin/$p"; done
on() { m=$1; shift; HOME="$T/$m" PATH="$T/bin:$PATH" "$@" 2>> "$T/said"; }
sync() { on "$1" dcsync --sync "$2" || fail "--sync $2 on $1 ended with $?"; }
both() { sync A "$1"; sync B "$1"; sync A "$1"; }
away() { mv "$T/hub" "$T/gone"; }
back() { mv "$T/gone" "$T/hub"; }
has() { [ "$(cat "$T/$1" 2> /dev/null)" = "$2" ] || fail "$3: $1 has \"$(cat "$T/$1" 2> /dev/null)\", not \"$2\""; }

on A dcsync --help | grep -q 'GETTING STARTED' || fail "--help"
on A dcsync --version | grep -q '^dcsync [0-9]' || fail "--version"
on A dcsync dcnotes && fail "runs without a server"
on A dcsync nonsense && fail "an unknown program"
for m in A B C; do on $m dcsync --setup "$T/hub" > /dev/null || fail "--setup"; done
on A dcsync --setup "$T/hub;x" > /dev/null && fail "--setup with ;"

# From one to another, also what is removed.
N=.local/share/dcnotes
DO="mkdir -p ~/$N; printf '1\n2\n3\n4\n5\n6\n' > ~/$N/a.md; echo x > ~/$N/ä\ b.md" on A dcsync dcnotes
DO="rm ~/$N/ä\ b.md" on B dcsync dcnotes
sync A dcnotes
[ -e "$T/A/$N/ä b.md" ] && fail "what was removed came back"
DO='exit 7' on A dcsync dcnotes; [ $? = 7 ] || fail "the exit status of the program is lost"
# Without a connection; then both have changed: other lines, the same line, a new
# note with the same name, and one that was removed on one of them.
echo keep > "$T/A/$N/c.md"; both dcnotes
away
DO="sed -i s/1/one/ ~/$N/a.md; echo A > ~/$N/d.md; rm ~/$N/c.md" on A dcsync dcnotes
DO="sed -i s/6/six/ ~/$N/a.md; echo B > ~/$N/d.md; echo more >> ~/$N/c.md" on B dcsync dcnotes
grep -q 'no connection' "$T/said" || fail "does not tell that there is no connection"
back; both dcnotes
has "A/$N/a.md" "$(printf 'one\n2\n3\n4\n5\nsix')" "other lines"
has "A/$N/d.md" B "same name"; cat "$T/A/$N/d (other "*.md 2> /dev/null | grep -q '^A$' || fail "the other note is lost"
has "A/$N/c.md" "$(printf 'keep\nmore')" "removed and changed"
diff -r "$T/A/$N" "$T/B/$N" > /dev/null || fail "the machines are not the same"

# Old data of a new machine is put aside.
mkdir -p "$T/C/$N"; echo old > "$T/C/$N/old.md"; sync C dcnotes
[ -e "$T/C/$N/old.md" ] && fail "old data is mixed with the new"
find "$T/C/.local/share/dcsync" -name old.md | grep -q . || fail "old data is lost"

# dcfolio: coins of both, the last value otherwise.
S=.local/state/dcfolio
DO="mkdir -p ~/$S; echo 1 > ~/$S/x.base; echo +SOL > ~/$S/coins" on A dcsync dcfolio; sync B dcfolio
away
DO="echo 2 > ~/$S/x.base; echo +ADA >> ~/$S/coins" on A dcsync dcfolio
DO="echo 3 > ~/$S/x.base; echo +DOT >> ~/$S/coins" on B dcsync dcfolio
back; both dcfolio
has "A/$S/x.base" 3 "dcfolio"
[ "$(sort "$T/A/$S/coins" | tr '\n' ' ')" = "+ADA +DOT +SOL " ] || fail "coins are lost"
[ "$(stat -c %a "$T/A/$S/coins")" = 600 ] || fail "others can read the coins"

# dcrss: read and starred on both, and the articles of both.
if command -v python3 > /dev/null; then
cat > "$T/feed.py" <<'P'
import struct, sys
path, checked = sys.argv[1], int(sys.argv[2])
if len(sys.argv) == 3:
    d = open(path, 'rb').read()
    for i in range(struct.unpack_from('=I', d, 12)[0]):
        r = struct.unpack_from('=Qq6I', d, 160 + 40 * i)
        t = lambda at: d[at:d.index(b'\0', at)].decode()
        print('%d:%d:%s:%s' % (r[0], r[2], t(r[3]), t(r[6])), end=' ')
    sys.exit()
items = [list(map(int, a.split(':'))) for a in sys.argv[3:]] # id:flags, the newest first
out = bytearray(160 + 40 * len(items) + 1)
empty = len(out) - 1
def add(s):
    at = len(out); out.extend(s.encode() + b'\0'); return at
for i, (id_, flags) in enumerate(items):
    struct.pack_into('=Qq6I', out, 160 + 40 * i, id_, id_, flags, add('t%d' % id_), empty, empty, add('b%d' % id_), 0)
struct.pack_into('=8sII qqQ 6I 80s qq', out, 0, b'dcrss 1', 0x01020304, len(items), checked, 0, 0, *[empty] * 6, b'', 0, 0)
open(path, 'wb').write(out)
P
	F=.local/share/dcrss/0123456789abcdef.feed
	mkdir -p "$T/A/.local/share/dcrss"
	feed() { python3 "$T/feed.py" "$@"; }
	feed "$T/A/$F" 100 5:0 4:2 3:1 2:0 1:0; sync A dcrss; sync B dcrss
	feed "$T/A/$F" 200 5:1 4:0 3:1 2:2 1:0        # read 5, no star on 4, starred 2
	feed "$T/B/$F" 300 6:0 5:0 4:2 3:0 2:1        # 6 is new, 3 unread, 2 read, 1 dropped
	both dcrss
	[ "$(feed "$T/A/$F" 0)" = "6:0:t6:b6 5:1:t5:b5 4:0:t4:b4 3:0:t3:b3 2:3:t2:b2 " ] || fail "articles: $(feed "$T/A/$F" 0)"
	cmp -s "$T/A/$F" "$T/B/$F" || fail "articles are not the same"
	echo broken > "$T/A/$F"; feed "$T/B/$F" 400 7:0; sync A dcrss; sync B dcrss
	[ "$(feed "$T/B/$F" 0)" = "7:0:t7:b7 " ] || fail "a broken file replaced a good one"
fi

# dcos: added once, and what is there is not changed.
mkdir -p "$T/A/.config/dcos"; printf '[dcnotes]\ncommand = mine\n' > "$T/A/.config/dcos/apps"
on A dcsync --dcos | grep -q 'dcnotes has settings of its own' || fail "--dcos does not tell"
on A dcsync --dcos > /dev/null
[ "$(grep -c '^command' "$T/A/.config/dcos/apps")" = 4 ] && grep -q '^command = mine$' "$T/A/.config/dcos/apps" || fail "--dcos"

# Two new tasks with the same number.
if [ -n "$real" ]; then
	ln -sf "$real" "$T/bin/dcboard"
	{ on A dcsync dcboard project GARDEN Garden; on A dcsync dcboard add one; sync B dcboard
	away; on A dcsync dcboard add fromA; on B dcsync dcboard add fromB; back; both dcboard; } > /dev/null
	[ "$(on A dcboard list | grep -cE 'GARDEN-2 .*fromA|GARDEN-3 .*fromB')" = 2 ] || fail "tasks with the same number"
	on A dcboard check > /dev/null || fail "the board has problems"
fi
[ $bad = 0 ] && echo "dcsync: all passed"
exit $bad
