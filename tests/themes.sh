#!/bin/sh
# Tests of the themes in dcinstall --list, with a home directory of their own.
cd "$(dirname "$0")/.." || exit 1
bin=$(readlink -f "${1:-build/dcinstall}")
unset XDG_CONFIG_HOME XDG_STATE_HOME DCSAVER_OPTS
HOME=$(mktemp -d) && export HOME || exit 1
trap 'rm -rf "$HOME"' EXIT
C=$HOME/.config bad=0

put() { mkdir -p "$(dirname "$1")" && printf -- "$2" > "$1"; }
list() { "$bin" --list -d "$HOME/none" -p "$HOME/none"; }
is() { # PROGRAM THEME SET, where the set is - if it is not told
	got=$(list | awk -v p="$1" '$1 == p { print $6, ($7 ~ /^(own|last|unknown)$/ ? $7 : "-") }')
	[ "$got" = "$2 $3" ] || { echo "$1: \"$got\", not \"$2 $3\""; bad=1; }
}
says() { list | grep -qF -- "$1" || { echo "does not say: $1"; bad=1; }; }

is dcmon default -
says "Shared theme: none"
says "of their own: none"
[ -z "$(ls -A "$HOME")" ] || { echo "made files"; bad=1; }

put "$HOME/.local/state/dcamp/state" 'theme=nord\nvolume=70\n'
is dcamp nord last

put $C/dc/config '# theme = ember\ntheme = gruvbox # mine\nbackground = theme\n'
is dcmon gruvbox -
is dcamp gruvbox -
is dcsaver gruvbox -
says "of their own: none"

put "$HOME/.local/state/dcamp/state" 'own_theme=nord\n'
is dcamp nord own
put "$HOME/.local/state/dcamp/state" 'own_theme=shared\n'
is dcamp gruvbox -
put "$HOME/.local/state/dcamp/state" 'theme=nord\nvolume=70\n'

put $C/dcmon/config '--theme = "Tokyo Night"\r\n'
is dcmon tokyo-night own
put $C/dcjson/config 'theme = nord\nthemes = x\ntheme=DRACULA\n'
is dcjson dracula own
put $C/dcfolio/config 'coin = btc\n'
is dcfolio gruvbox -
put $C/dctop/config 'theme = blue\n'
is dctop midnight own
put $C/dcedit/config 'theme = blue\n'
is dcedit blue own
put $C/dcedit/config 'theme = dark\n'
is dcedit gruvbox -
put $C/dcrss/config 'theme = shared\n'
is dcrss gruvbox -
put $C/dcwar/config 'theme = nosuch\n'
is dcwar nosuch unknown
put $C/dc/themes/mine.theme 'text = #ffffff\n'
put $C/dcdocker/config 'theme = mine\n'
is dcdocker mine own
export DCSAVER_OPTS='-t life --palette "ember"'
is dcsaver ember own
DCSAVER_OPTS='-t life'
is dcsaver gruvbox -
says "of their own: dcdocker dcjson dcmon dctop dcwar"

put $C/dc/config 'theme = nosuch\n'
is dcnotes default -
is dcamp nord last
says "nosuch, but there is no such theme"

export XDG_CONFIG_HOME="$HOME/with space"
put "$XDG_CONFIG_HOME/dcnotes/config" 'theme = nord\n'
put $C/dcprobe/config 'theme = paper\n'
is dcnotes nord own
is dcmon default -
is dcprobe paper own

[ $bad = 0 ] && echo "themes: all passed"
exit $bad
