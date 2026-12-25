#!/bin/sh
# Tests of dcinstall: servers that are directories, small programs that say their
# version, and a sudo that only notes that it was asked. Keys are pressed in tmux.
# The scenes have directories of their own, so they run side by side.
cd "$(dirname "$0")/.." || exit 1
bin=$(readlink -f "${1:-build/dcinstall}")
if [ -z "$2" ]; then
	pids= bad=0
	for s in options install careful root settings stop; do
		sh tests/dcinstall.sh "$bin" $s & pids="$pids $!"
	done
	for p in $pids; do wait $p || bad=1; done
	[ $bad = 0 ] && echo "dcinstall: all passed"
	exit $bad
fi
T=$(mktemp -d) || exit 1
S=dcinstall-$$-$2
trap 'tmux -L $S kill-server 2> /dev/null; chmod -R u+w "$T"; rm -rf "$T"' EXIT
trap 'exit 1' HUP INT TERM
export HOME="$T/home" GIT_CONFIG_NOSYSTEM=1 ASAN_OPTIONS=detect_leaks=0
unset XDG_CONFIG_HOME GIT_DIR GIT_WORK_TREE MAKEFLAGS MAKELEVEL MFLAGS CC CFLAGS
mkdir -p "$HOME" "$T/server" "$T/bin" "$T/work"
git config --global user.name test
git config --global user.email test@example.com
git config --global init.defaultBranch main
bad=0 scene=$2
C=$HOME/.config/dcinstall/config

fail() { echo "FAIL dcinstall $scene: $1"; bad=1; }
release() { # NAME VERSION: a new commit on the server
	w=$T/work/$1
	[ -d "$w" ] || { git init -q --bare "$T/server/$1.git"; git clone -q "$T/server/$1.git" "$w" 2> /dev/null; }
	printf '#include <stdio.h>\n#define VERSION "%s"\nint main(void) { puts("%s " VERSION); return 0; }\n' "$2" "$1" > "$w/$1.c"
	printf '%s: %s.c\n\t$(CC) -o $@ %s.c\ninstall: %s\n\tinstall -Dm755 %s $(DESTDIR)$(PREFIX)/bin/%s\n' $1 $1 $1 $1 $1 $1 > "$w/Makefile"
	echo "$1" > "$w/.gitignore"
	git -C "$w" add -A && git -C "$w" commit -qm "$2" && git -C "$w" push -q origin main 2> /dev/null
}
row() { "$bin" --list -d "$T/src" -p "${2:-$T/usr}" -s "$T/server" | awk -v p="$1" '$1 == p { $3 = $5 = $6 = ""; print }' | tr -s ' '; }
is() { # PROGRAM TEXT
	got=$(row "$1" "$3")
	[ "$got" = "$1 $2" ] || fail "row \"$got\", not \"$1 $2\""
}

if [ $scene = options ]; then
"$bin" --version | grep -q '^dcinstall [0-9]' || fail "--version"
"$bin" --help | grep -q '^Usage' || fail "--help"
"$bin" --nonsense > /dev/null 2>&1; [ $? = 2 ] || fail "unknown option"
"$bin" -p 'a b' --list > /dev/null 2>&1; [ $? = 2 ] || fail "relative prefix"
"$bin" -p '/a;b' --list > /dev/null 2>&1; [ $? = 2 ] || fail "prefix with ;"
"$bin" -p /bin --list > /dev/null 2>&1; [ $? = 2 ] || fail "prefix /bin"
"$bin" -s '--upload-pack=x' --list > /dev/null 2>&1; [ $? = 2 ] || fail "server that is an option"
"$bin" -t nonsense --list > /dev/null 2>&1; [ $? = 2 ] || fail "unknown theme"
"$bin" --list < /dev/null | grep -qE '^(dcrss|dcos|dc96|dcgame) ' && fail "lists what it should not"
[ "$("$bin" --list | grep -c '^dc')" = 11 ] || fail "number of programs"
# The settings of dcinst, as it was before.
mkdir -p "$HOME/.config/dcinst" && echo 'prefix = /opt/old' > "$HOME/.config/dcinst/config"
"$bin" --json | grep -q '"prefix": "/opt/old"' || fail "old settings are not used"
[ -f "$C" ] || fail "old settings were not moved"
exit $bad
fi
command -v tmux > /dev/null || { echo "dcinstall: tmux is not here, so no keys were tried"; exit 0; }

for p in dcjson dcmon dctop dcwar dcfolio; do release $p 1.0.0; done
echo 'syntax error' >> "$T/work/dcwar/dcwar.c"
git -C "$T/work/dcwar" commit -qam broken && git -C "$T/work/dcwar" push -q origin main 2> /dev/null

cat > "$T/bin/sudo" <<X
#!/bin/sh
echo "\$*" >> "$T/sudo.log"
[ -e "$T/refuse" ] && exit 1
[ "\$1" = -v ] && exit 0
chmod u+w "$T/root" && "\$@"; r=\$?; chmod u-w "$T/root"; exit \$r
X
chmod +x "$T/bin/sudo"

tm() { tmux -L $S "$@"; }
start() { # arguments
	tm kill-server 2> /dev/null
	rm -f "$T/rc"
	tm -f /dev/null new-session -d -x ${W:-100} -y ${H:-40} "env LANG=C.UTF-8 PATH='$T/bin:$PATH' '$bin' $* 2> '$T/err'; echo \$? > '$T/rc'; sleep 60"
}
key() { for k; do tm send-keys "$k"; sleep 0.1; done; }
see() {
	i=0
	until tm capture-pane -p | grep -qE -- "$1"; do
		i=$((i + 1))
		[ $i -lt 100 ] || { fail "not seen: $1"; tm capture-pane -p; return; }
		sleep 0.1
	done
}
end() {
	key q
	i=0
	until [ -s "$T/rc" ]; do i=$((i + 1)); [ $i -lt 50 ] || break; sleep 0.1; done
	[ "$(cat "$T/rc" 2> /dev/null)" = 0 ] || { fail "did not end well"; cat "$T/err"; }
	[ -s "$T/err" ] && { fail "errors"; cat "$T/err"; }
}

case $scene in
install)
# Get, build and install two programs at the same time.
start -d "$T/src" -p "$T/usr" -s "$T/server"
see 'dcjson .* not here'
key j j j j Space j Space g          # dcjson and dcmon
see 'dcmon .* built, not installed'
see 'dcjson .* built, not installed'
key i                              # only dcmon: Space does not move the bar
see 'dcmon +1\.0\.0 .* 1\.0\.0 .* up to date'
see "Source +$T/src/dcmon *\$"; see "Installed +$T/usr/bin/dcmon *\$"
[ -x "$T/usr/bin/dcmon" ] || fail "not installed"
[ -e "$T/usr/bin/dcjson" ] && fail "installed too much"
key End i                          # dcwar cannot be built
see 'dcwar .* failed'
key l; see 'error:'; key Escape
# Something newer on the server.
release dcmon 1.1.0
key r; see 'dcmon +1\.0\.0 .* 1\.1\.0 .* update: 1 commit'
key u i; see 'dcmon +1\.1\.0 .* 1\.1\.0 .* up to date'
end
is dcmon "1.1.0 1.1.0 installed"
is dcjson "1.0.0 - built, not installed"
is dctop "- - not here"
;;
careful)
# Work of the user is left alone.
for p in dcjson dcmon; do git clone -q "$T/server/$p.git" "$T/src/$p"; done
echo mine > "$T/src/dcjson/mine"
git -C "$T/src/dcjson" switch -qc work
release dcjson 2.0.0
git -C "$T/src/dcmon" commit -qm mine --allow-empty
release dcmon 2.0.0
before=$(git -C "$T/src/dcmon" rev-parse HEAD)
mkdir -p "$T/src/dctop" && echo x > "$T/src/dctop/file"
git clone -q "$T/server/dcfolio.git" "$T/src/dctick"
start -d "$T/src" -p "$T/usr" -s "$T/server"
see 'dctop .* not a git clone'
see 'dcfolio +1\.0\.0'
see 'dcjson .* update'
key Home j j j j Space j Space End k i
sleep 1
key g; see 'dctop .* failed'
key Home j j j j Space j Space g
see 'dcjson .* failed'; see 'dcmon .* failed'
end
[ "$(git -C "$T/src/dcjson" symbolic-ref --short HEAD)" = work ] || fail "changed the branch"
[ -e "$T/src/dcjson/mine" ] || fail "lost a file"
[ "$(git -C "$T/src/dcmon" rev-parse HEAD)" = "$before" ] || fail "changed commits of the user"
[ "$(cat "$T/src/dctop/file")" = x ] || fail "touched a directory that is not a clone"
git -C "$T/src/dcmon" status | grep -q 'merging' && fail "left a merge"
;;
root)
# A place that needs root rights: first refused, then given.
mkdir "$T/root" && chmod u-w "$T/root"
if [ "$(id -u)" != 0 ]; then
	touch "$T/refuse"
	start -d "$T/src" -p "$T/root" -s "$T/server"
	see 'needs root rights'; see 'dctop .* not here'
	key End k i; see 'Install to .*/root/bin\?'; see '^ *dctop *$'
	[ -e "$T/sudo.log" ] && fail "sudo before the question"
	tm capture-pane -p | grep -q 'instead' && fail "offers a directory that is not there"
	key n; see '1 built, not installed'; see 'dctop .* built, not installed'
	[ -e "$T/sudo.log" ] && fail "sudo though the answer was no"
	key i; see 'Install to'; key Enter; see 'sudo did not give'
	see 'dctop .* failed'
	[ -e "$T/root/bin/dctop" ] && fail "installed without rights"
	rm "$T/refuse"
	key i; see 'Install to'; key y; see '1 installed to'; see 'dctop .* up to date'
	end
	grep -q "^make -C $T/src/dctop install PREFIX=$T/root$" "$T/sudo.log" || fail "sudo was not used as it should"
	[ "$(find "$T/root/bin" -type f | wc -l)" = 1 ] || fail "installed too much with sudo"

	# To the home directory instead: ~/bin gets the program only.
	rm "$T/sudo.log"; mkdir "$HOME/bin"
	start -d "$T/src" -p "$T/root" -s "$T/server"
	see 'dcmon .* not here'; key Home j j j j Space j Space i
	see 'dcjson, dcmon'; see 'To ~/bin instead.*not in PATH'; key h
	see 'Install to +~/bin *$'; see 'dcmon .* up to date'; see 'dcjson .* up to date'
	end
	[ "$(cd "$HOME" && find bin share 2> /dev/null | sort | tr '\n' ' ')" = "bin bin/dcjson bin/dcmon " ] || fail "wrong files in the home directory"
	# ~/.local goes first, and has the rest as well.
	mkdir -p "$HOME/.local/bin"
	start -d "$T/src" -p "$T/root" -s "$T/server"
	see 'dcmon .* built, not installed'; key Home j j j j j i
	see 'To ~/.local/bin instead'; key Down Enter; see 'dcmon .* up to date'
	end
	[ -x "$HOME/.local/bin/dcmon" ] || fail "not in ~/.local/bin"
	grep -q "^prefix = $HOME/.local$" "$C" || fail "the new place is not saved"
	[ -e "$T/sudo.log" ] && fail "sudo for the home directory"
fi
;;
settings)
# Settings, the theme, a small window, no server.
start -s "$T/server"
see 'dcinstall'; key d C-u; key "$T/new" Enter; see 'Directory: '
key p C-u; key 'x;y' Enter; see 'must begin'; key C-u; key "$T/u2/bin/" Enter; see 'Install to: .*/u2/bin *$'
key t t t Enter; see 'Theme .* saved'
grep -q "^directory = $T/new$" "$C" || fail "directory not saved"
grep -q "^prefix = $T/u2$" "$C" || fail "prefix not saved"
grep -q '^theme = ' "$C" || fail "theme not saved"
key '?'; see 'select those that'; key Escape
rm -rf "$T/server/dcmon.git"
key Home j j j j j g; see 'dcmon .* failed'
tm resize-window -x 60 -y 14; see 'PROGRAM'
tm resize-window -x 30 -y 5; sleep 0.3
tm resize-window -x 200 -y 60; see 'Processes by program'
end
;;
stop)
release dcedit 1.0.0
printf 'dcedit:\n\t@echo working; sleep 77\n' > "$T/work/dcedit/Makefile"
git -C "$T/work/dcedit" commit -qam slow && git -C "$T/work/dcedit" push -q origin main 2> /dev/null
start -s "$T/server"
see 'dcedit .* not here'; key j j g; see 'dcedit .* building'
spin() { tm capture-pane -p | grep -oE ' Log (⠋|⠙|⠹|⠸|⠼|⠴|⠦|⠧|⠇|⠏) '; }
for i in 1 2 3 4; do spin; sleep 0.13; done | sort -u > "$T/spin"
[ "$(wc -l < "$T/spin")" -ge 2 ] || fail "nothing turns beside Log"
key l; see '^ dcinstall  log (⠋|⠙|⠹|⠸|⠼|⠴|⠦|⠧|⠇|⠏)'; key Escape
key q; see 'Press q again'; key x; see 'Stopped'; spin && fail "still turns"; see 'dcedit .* not built'
key g; see 'dcedit .* building'; key q; end
sleep 0.3
pgrep -f 'sleep 77' > /dev/null && fail "left a process behind"
;;
esac
exit $bad
