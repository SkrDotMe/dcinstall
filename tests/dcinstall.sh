#!/bin/sh
# Tests of dcinstall: servers that are directories, small programs that say their
# version, and a sudo that only notes that it was asked. Keys are pressed in tmux.
# The scenes have directories of their own, so they run side by side.
cd "$(dirname "$0")/.." || exit 1
bin=$(readlink -f "${1:-build/dcinstall}")
if [ -z "$2" ]; then
	pids= bad=0
	for s in options install careful root settings stop remove update self names scripts; do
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
"$bin" --update --list > /dev/null 2>&1; [ $? = 2 ] || fail "--update with --list"
"$bin" --install > /dev/null 2>&1; [ $? = 2 ] || fail "--install without a program"
"$bin" --install dcmon nonsense 2>&1 | grep -q 'no program nonsense. There are dcamp' || fail "--install of an unknown program"
"$bin" dcmon > /dev/null 2>&1; [ $? = 2 ] || fail "a program without --install"
"$bin" -t nonsense --list > /dev/null 2>&1; [ $? = 2 ] || fail "unknown theme"
"$bin" --list < /dev/null | grep -qE '^(dc96|dcgame) ' && fail "lists what it should not"
[ "$("$bin" --list | grep -c '^dc')" = 16 ] || fail "number of programs"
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
[ "\$1" = true ] && echo '[sudo] password'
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
key j j j j j j Space j Space g          # dcjson and dcmon
see 'dcmon .* built, not installed'
see 'dcjson .* built, not installed'
key i                              # only dcmon: Space does not move the bar
see 'dcmon +1\.0\.0 .* 1\.0\.0 .* up to date'
see "Source +$T/src/dcmon "; see "Installed +$T/usr/bin/dcmon "
[ -x "$T/usr/bin/dcmon" ] || fail "not installed"
[ -e "$T/usr/bin/dcjson" ] && fail "installed too much"
key End k i                        # dcwar cannot be built
see 'dcwar .* failed'
key l; see 'error:'; key Escape
# Something newer on the server.
release dcmon 1.1.0
key r; see 'dcmon +1\.0\.0 .* 1\.1\.0 .* update: 1 commit'
key Home j j j j j j j Enter; see 'dcmon 1\.0\.0  1 newer commit on the server, version 1\.1\.0 *$'
see '^ +[0-9]{4}-[0-9]{2}-[0-9]{2}  1\.1\.0 *$'
tm capture-pane -p | grep -qE '^ +[0-9-]{10}  1\.0\.0' && fail "shows a commit that is here already"
key Escape Up Enter; see 'the latest changes'; see '  1\.0\.0 *$'; key Enter
key Home Enter; see 'source of dcamp is not here yet'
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
key Home j j j j j j Space j Space End k k i
sleep 1
key g; see 'dctop .* failed'
key Home j j j j j j Space j Space g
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
	key End k k i; see '│ +Install to .*/root/bin\? +│'; see '│ +dctop +│'; see '┌─+┐'; see '└─+┘'
	[ -e "$T/sudo.log" ] && fail "sudo before the question"
	tm capture-pane -p | grep -q 'instead' && fail "offers a directory that is not there"
	key n; see '1 built, not installed'; see 'dctop .* built, not installed'
	[ -e "$T/sudo.log" ] && fail "sudo though the answer was no"
	key i; see '│ +Install to '; key Enter; see 'sudo did not give'
	see 'dctop .* failed'
	[ -e "$T/root/bin/dctop" ] && fail "installed without rights"
	rm "$T/refuse"
	key i; see '│ +Install to '; key y; see '1 installed to'; see 'dctop .* up to date'
	end
	grep -q "^make -C $T/src/dctop install PREFIX=$T/root$" "$T/sudo.log" || fail "sudo was not used as it should"
	[ "$(find "$T/root/bin" -type f | wc -l)" = 1 ] || fail "installed too much with sudo"

	# To the home directory instead: ~/bin gets the program only.
	rm "$T/sudo.log"; mkdir "$HOME/bin"
	start -d "$T/src" -p "$T/root" -s "$T/server"
	see 'dcmon .* not here'; key Home j j j j j j Space j Space i
	see 'dcjson, dcmon'; see 'To ~/bin instead.*not in PATH'; key h
	see 'Install to +~/bin *$'; see 'dcmon .* up to date'; see 'dcjson .* up to date'
	end
	[ "$(cd "$HOME" && find bin share 2> /dev/null | sort | tr '\n' ' ')" = "bin bin/dcjson bin/dcmon " ] || fail "wrong files in the home directory"
	# ~/.local goes first, and has the rest as well.
	mkdir -p "$HOME/.local/bin"
	start -d "$T/src" -p "$T/root" -s "$T/server"
	see 'dcmon .* built, not installed'; key Home j j j j j j j i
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
key t; see 'Theme shared \(default\)  1/'
key t t s; see 'Theme shared \(midnight\), saved for all'
grep -q '^theme = midnight$' "$HOME/.config/dc/config" || fail "the shared theme is not saved"
grep -q '^theme = ' "$C" && fail "a theme of its own though it is shared"
key t; echo 'theme = ember' > "$HOME/.config/dc/config"; key Escape t; see 'Theme shared \(ember\)'
key T Enter; see 'Theme .*, saved for this program'
grep -q '^theme = ember$' "$HOME/.config/dc/config" || fail "Enter changed the shared theme"
grep -q "^directory = $T/new$" "$C" || fail "directory not saved"
grep -q "^prefix = $T/u2$" "$C" || fail "prefix not saved"
grep -q '^theme = ' "$C" || fail "theme not saved"
key '?'; see '│ +u +select those that.* │'; see '└─+┘'; key Escape
rm -rf "$T/server/dcmon.git"
key Home j j j j j j j g; see 'dcmon .* failed'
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
see 'dcedit .* not here'; key j j j g; see 'dcedit .* building'
spin() { tm capture-pane -p | grep -oE ' Log (⠋|⠙|⠹|⠸|⠼|⠴|⠦|⠧|⠇|⠏) '; }
for i in 1 2 3 4; do spin; sleep 0.13; done | sort -u > "$T/spin"
[ "$(wc -l < "$T/spin")" -ge 2 ] || fail "nothing turns beside Log"
for i in 1 2 3 4; do tm capture-pane -p | grep -oE 'dcedit .* building (⠋|⠙|⠹|⠸|⠼|⠴|⠦|⠧|⠇|⠏)'; sleep 0.13; done | sort -u > "$T/spin"
[ "$(wc -l < "$T/spin")" -ge 2 ] || fail "nothing turns beside building"
key l; see '^ dcinstall  log (⠋|⠙|⠹|⠸|⠼|⠴|⠦|⠧|⠇|⠏)'; key Escape
key q; see 'Press q again'; key x; see 'Stopped'; spin && fail "still turns"; see 'dcedit .* not built *$'
key g; see 'dcedit .* building'; key q; end
sleep 0.3
pgrep -f 'sleep 77' > /dev/null && fail "left a process behind"
;;
remove)
# dctop can uninstall itself and has a manual; dcmon does not know how.
printf 'dctop:\n\tcp /bin/true dctop\ninstall: dctop\n\tinstall -D dctop $(PREFIX)/bin/dctop\n\tinstall -Dm644 Makefile $(PREFIX)/share/man/man1/dctop.1\nuninstall:\n\t@rm -f $(PREFIX)/bin/dctop $(PREFIX)/share/man/man1/dctop.1\n' > "$T/work/dctop/Makefile"
git -C "$T/work/dctop" commit -qam manual && git -C "$T/work/dctop" push -q origin main 2> /dev/null
start -d "$T/src" -p "$T/usr" -s "$T/server"
see 'dctop .* not here'; key Home j j j j j j Space j Space End k k Space i
see 'dctop .* up to date'; see 'dcmon .* up to date'; see 'dcjson .* up to date'
[ -e "$T/usr/share/man/man1/dctop.1" ] || fail "no manual to remove"
key Home DC; see 'Not in .*/usr/bin'
key End k k DC; see 'Remove from .*/usr/bin\?'; see 'source and your settings stay'; key Enter   # No goes first
see 'Nothing was removed'; [ -x "$T/usr/bin/dctop" ] || fail "removed though the answer was no"
key Home j j j j j j j Space End k k Space D; see 'dcmon, dctop'; key y
see 'dctop .* built, not installed'; see 'dcmon .* built, not installed'
[ "$(cd "$T/usr" && find . -type f)" = ./bin/dcjson ] || fail "wrong files removed: $(cd "$T/usr" && find . -type f)"
[ -d "$T/src/dcmon/.git" ] || fail "removed the source"
# The source is gone, but the program can still be removed.
rm -rf "$T/src/dcjson"
key r; see 'dcjson .* installed, no source'; key Home j j j j j j DC; see 'Remove from'; key Up Enter
see 'dcjson is removed'; [ -e "$T/usr/bin/dcjson" ] && fail "not removed without a source"
end
[ -e "$T/sudo.log" ] && fail "sudo where it was not needed"
if [ "$(id -u)" != 0 ]; then
	mkdir -p "$T/root/bin" && cp /bin/true "$T/root/bin/dcmon" && cp /bin/true "$T/root/bin/dcjson"
	chmod u-w "$T/root/bin" "$T/root"
	sed -i "s,chmod u+w \"$T/root\",chmod u+w $T/root $T/root/bin," "$T/bin/sudo"
	start -d "$T/src" -p "$T/root" -s "$T/server"
	see 'dcmon .* other build'; key Home j j j j j j j DC; see 'sudo asks for the password'; key y
	see '1 removed from'; see 'dcmon .* built, not installed'
	end
	[ "$(ls "$T/root/bin")" = dcjson ] || fail "wrong files removed with sudo"
	grep -q "^rm -f -- $T/root/bin/dcmon$" "$T/sudo.log" || fail "removed in another way with sudo"
fi
;;
update)
up() { PATH="$T/bin:$PATH" "$bin" --update -d "$T/src" -p "${1:-$T/usr}" -s "$T/server" > "$T/out" 2>&1; rc=$?; }
said() { grep -qE -- "$1" "$T/out" || { fail "--update did not say: $1"; cat "$T/out"; }; }
up; [ "$rc" = 0 ] || fail "--update with nothing here"
[ -e "$T/src" ] && fail "--update gets what is not here"
for p in dcjson dcmon dctop dcfolio; do git clone -q "$T/server/$p.git" "$T/src/$p"; done
make -s -C "$T/src/dcmon" install PREFIX="$T/usr"
make -s -C "$T/src/dcjson" install PREFIX="$T/usr"
for p in dcjson dcmon dctop dcfolio; do release $p 1.1.0; done
echo '/* mine */' >> "$T/src/dcjson/dcjson.c"
# A compiler that has no OpenSSL.
printf '#!/bin/sh\ncase "$*" in *openssl*) exit 1;; esac\nexec %s "$@"\n' "$(command -v cc)" > "$T/bin/cc"; chmod +x "$T/bin/cc"
up; [ "$rc" = 1 ] || fail "--update ended with $rc"
said '^dcmon +1\.0\.0 to 1\.1\.0, 1 commit, installed$'
said '^dctop +1\.0\.0 to 1\.1\.0, 1 commit, built, not installed$'
said '^dcjson +left as it is: has changes of your own$'
said '^dcfolio +needs OpenSSL files: .*(libssl-dev|openssl-devel)'
grep -q '\$ ' "$T/out" && fail "--update shows the log though it went well"
[ "$("$T/usr/bin/dcmon")" = "dcmon 1.1.0" ] || fail "--update did not install"
[ -e "$T/usr/bin/dctop" ] && fail "--update installed what was not installed"
start -d "$T/src" -p "$T/usr" -s "$T/server"
see 'dcfolio .* update'; key j j j j i; see 'dcfolio needs OpenSSL files: '; see 'Missing +OpenSSL files'
end
git -C "$T/src/dcjson" checkout -q .; rm "$T/bin/cc"; up
[ "$rc" = 0 ] || { fail "--update ended with $rc"; cat "$T/out"; }
said '^dcmon +up to date$'
echo 'syntax error' >> "$T/work/dctop/dctop.c"
git -C "$T/work/dctop" commit -qam broken && git -C "$T/work/dctop" push -q origin main 2> /dev/null
up; [ "$rc" = 1 ] || fail "--update of a broken one ended with $rc"
said 'error:'; said '^dctop +failed$'
if [ "$(id -u)" != 0 ]; then
	mkdir -p "$T/root/bin" && cp "$T/usr/bin/dcmon" "$T/usr/bin/dcjson" "$T/root/bin" && chmod u-w "$T/root"
	release dcmon 1.2.0; release dcjson 1.2.0; touch "$T/refuse"
	up "$T/root"; said '^dcmon +built, but not installed: no root rights'
	grep -B1 '^\[sudo\] password$' "$T/out" | grep -qE "^Installing to $T/root/bin needs root rights: (dcmon, dcjson|dcjson, dcmon)\$" ||
		{ fail "--update did not tell what sudo is for"; cat "$T/out"; }
	rm "$T/refuse"; up "$T/root"; said '^dcmon +1\.2\.0, installed$'; said '^dcjson +1\.2\.0, installed$'
	[ "$("$T/root/bin/dcmon")" = "dcmon 1.2.0" ] || fail "--update with sudo did not install"
fi
;;
names)
put_in() { PATH="$T/bin:$PATH" "$bin" -d "$T/src" -p "$P" -s "$T/server" --install "$@" > "$T/out" 2>&1; rc=$?; }
said() { grep -qE -- "$1" "$T/out" || { fail "--install did not say: $1"; cat "$T/out"; }; }
P=$T/usr
put_in dcmon dcjson; [ "$rc" = 0 ] || { fail "--install ended with $rc"; cat "$T/out"; }
said '^dcmon +1\.0\.0, installed$'; said '^dcjson +1\.0\.0, installed$'
[ "$(ls "$T/usr/bin" "$T/src" | tr '\n' ' ')" = "$T/src: dcjson dcmon  $T/usr/bin: dcjson dcmon " ] || fail "--install: wrong programs"
release dcmon 1.1.0; release dcjson 1.1.0
put_in dcmon dcwar; [ "$rc" = 1 ] || fail "--install with a broken one ended with $rc"
said '^dcmon +1\.0\.0 to 1\.1\.0, 1 commit, installed$'; said '^dcwar +failed$'
grep -q '^dcjson' "$T/out" && fail "--install touched another program"
put_in dcmon; said '^dcmon +up to date$'
mkdir -p "$T/src/dctop" && echo x > "$T/src/dctop/file"
put_in dctop; [ "$rc" = 1 ] || fail "--install over a directory ended with $rc"; said 'is not a git clone'
rm -r "$T/src/dctop"
if [ "$(id -u)" != 0 ]; then
	mkdir "$T/root" && chmod u-w "$T/root"; P=$T/root
	put_in dctop; [ "$rc" = 0 ] || fail "--install with sudo ended with $rc"; said '^dctop +1\.0\.0, installed$'
	[ -x "$T/root/bin/dctop" ] || fail "--install with sudo did not install"
fi
# What it takes: the source, the program and what it keeps.
mkdir -p "$HOME/.cache/dcmon/a" "$HOME/.config/dcmon"
head -c 2500000 /dev/zero > "$HOME/.cache/dcmon/a/b"; printf 'theme = nord\n' > "$HOME/.config/dcmon/config"
ln -s "$T/usr" "$HOME/.cache/dcmon/link"
start -d "$T/src" -p "$T/usr" -s "$T/server"
key Home j j j j j j j; see 'Keeps +~/.cache/dcmon 2\.5 MB, ~/.config/dcmon 13 B *$'
see "Source +$T/src/dcmon  [0-9]+ kB *\$"; see "Installed +$T/usr/bin/dcmon  [0-9]+ kB *\$"
end
"$bin" --json -d "$T/src" -p "$T/usr" | grep -q "\"keeps\": \[{ \"path\": \"$HOME/.cache/dcmon\", \"size\": 2500000 }, " || fail "sizes in JSON"
;;
self)
release dcinstall 9.0.0
git clone -q "$T/server/dcinstall.git" "$T/src/dcinstall"
start -d "$T/src" -p "$T/usr" -s "$T/server"
see 'dctop .* not here'; sleep 0.5
tm capture-pane -p | grep -q 'press U' && fail "tells of an update that is not there"
key U; see 'Nothing newer is known of dcinstall'
release dcinstall 9.1.0
key r; see 'dcinstall  has an update itself: press U'; see 'dcinstall +9\.0\.0 .* update: 1 commit'
key U; see 'is updated: start it again'
end
[ "$("$T/src/dcinstall/dcinstall")" = "dcinstall 9.1.0" ] || fail "was not built"
[ -e "$T/usr/bin/dcinstall" ] && fail "installed though it was not before"
# The same from the list, and removing it is not an update.
release dcinstall 9.2.0
start -d "$T/src" -p "$T/usr" -s "$T/server"
see 'dcinstall +9\.1\.0 .* update: 1 commit'; key u i; see 'is updated: start it again'
see 'dcinstall +9\.2\.0 .* up to date'; end
[ "$("$T/usr/bin/dcinstall")" = "dcinstall 9.2.0" ] || fail "not installed from the list"
start -d "$T/src" -p "$T/usr" -s "$T/server"
see 'dcinstall +9\.2\.0 .* up to date'; key Home j j j j j D; see 'Remove from'; key y; see 'dcinstall is removed'
tm capture-pane -p | grep -q 'start it again' && fail "tells of an update after it was removed"
end
[ -e "$T/usr/bin/dcinstall" ] && fail "was not removed"
;;
scripts)
# dcsync is in dcinstall: no server and no source is needed.
start -d "$T/src" -p "$T/usr" -s "$T/none"
see '^ +SCRIPTS *$'; see 'dcsync +[0-9.]+ .* not installed'
key End; see 'Begin with: dcsync --setup'; key Enter; see 'GETTING STARTED'; see 'how to use it'
key End; see 'The data of the programs stays'; key Escape
key i; see 'dcsync .* up to date'; see "Installed +$T/usr/bin/dcsync "
end
cmp -s scripts/dcsync "$T/usr/bin/dcsync" || fail "another script was installed"
[ -x "$T/usr/bin/dcsync" ] || fail "cannot be run"
is dcsync "$("$T/usr/bin/dcsync" --version | cut -d' ' -f2) $("$T/usr/bin/dcsync" --version | cut -d' ' -f2) up to date"
# An older one is updated, a newer one is not.
sed -i 's/^VERSION=.*/VERSION=0.0.1/' "$T/usr/bin/dcsync"
start -d "$T/src" -p "$T/usr" -s "$T/none"
see 'dcsync .* 0\.0\.1 .* update'; key u; see '\[✓\] +dcsync'; end
up() { PATH="$T/bin:$PATH" "$bin" "$@" -d "$T/src" -p "${P:-$T/usr}" -s "$T/none" > "$T/out" 2>&1; rc=$?; }
up --update; grep -qE '^dcsync +0\.0\.1 to [0-9.]+, installed$' "$T/out" || { fail "--update of a script"; cat "$T/out"; }
[ $rc = 0 ] || fail "--update of a script ended with $rc"
up --update; grep -qE '^dcsync +up to date$' "$T/out" || fail "--update of a script twice"
sed -i 's/^VERSION=.*/VERSION=99.0.0/' "$T/usr/bin/dcsync"
up --update; grep -qE '^dcsync +left as it is: a newer one' "$T/out" || fail "--update of a newer script"
grep -q '^VERSION=99' "$T/usr/bin/dcsync" || fail "a newer script was replaced"
start -d "$T/src" -p "$T/usr" -s "$T/none"
see 'newer one installed'; key End DC; see 'Remove from'; key y; see 'dcsync .* not installed'; end
[ -e "$T/usr/bin/dcsync" ] && fail "the script was not removed"
up --install dcsync; [ $rc = 0 ] && [ -x "$T/usr/bin/dcsync" ] || { fail "--install of a script"; cat "$T/out"; }
# A low window: every row can be reached, also with the heading between them.
H=20 start -d "$T/src" -p "$T/usr" -s "$T/none"
see 'dcamp'; key End; see '^ +SCRIPTS'; see 'dcsync .* up to date'; key Home; see 'dcamp'; end
if [ "$(id -u)" != 0 ]; then
	mkdir "$T/root" && chmod u-w "$T/root"
	P=$T/root; up --install dcsync; [ $rc = 0 ] && [ -x "$T/root/bin/dcsync" ] || { fail "--install of a script with sudo"; cat "$T/out"; }
	start -d "$T/src" -p "$T/root" -s "$T/none"
	see 'dcsync .* up to date'; key End D; see 'Remove from'; key y; see '1 removed'; see 'dcsync .* not installed'
	key i; see 'Install to'; key y; see '1 installed to'; see 'dcsync .* up to date'; end
fi
;;
esac
exit $bad
