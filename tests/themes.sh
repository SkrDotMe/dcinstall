#!/bin/sh
# Tests of themes.sh, with a home directory of their own.
cd "$(dirname "$0")/.." || exit 1
unset XDG_CONFIG_HOME XDG_STATE_HOME DCSAVER_OPTS
HOME=$(mktemp -d) && export HOME || exit 1
trap 'rm -rf "$HOME"' EXIT
C=$HOME/.config bad=0

put() { mkdir -p "$(dirname "$1")" && printf -- "$2" > "$1"; }
is() { # PROGRAM THEME SET
	got=$(sh ./themes.sh | awk -v p="$1" '$1 == p { print $2, $3 }')
	[ "$got" = "$2 $3" ] || { echo "$1: \"$got\", not \"$2 $3\""; bad=1; }
}
says() { sh ./themes.sh | grep -qF -- "$1" || { echo "does not say: $1"; bad=1; }; }

is dcmon default -
says "there is no ~/.config/dc/config"
says "of their own: none"
[ -z "$(ls -A "$HOME")" ] || { echo "made files"; bad=1; }

put "$HOME/.local/state/dcamp/state" 'theme=nord\nvolume=70\n'
is dcamp nord last

put $C/dc/config '# theme = ember\ntheme = gruvbox # mine\nbackground = theme\n'
is dcmon gruvbox shared
is dcos gruvbox shared
is dcamp gruvbox shared
is dcsaver gruvbox shared
says "of their own: none"

put $C/dcmon/config '--theme = "Tokyo Night"\r\n'
is dcmon tokyo-night own
put $C/dcjson/config 'theme = nord\nthemes = x\ntheme=DRACULA\n'
is dcjson dracula own
put $C/dcfolio/config 'coin = btc\n'
is dcfolio gruvbox shared
put $C/dctop/config 'theme = blue\n'
is dctop midnight own
put $C/dcedit/config 'theme = blue\n'
is dcedit blue own
put $C/dcedit/config 'theme = dark\n'
is dcedit gruvbox shared
put $C/dcwar/config 'theme = nosuch\n'
says "~/.config/dcwar/config: no such theme"
put $C/dc/themes/mine.theme 'text = #ffffff\n'
put $C/dcrss/config 'theme = mine\n'
is dcrss mine own
export DCSAVER_OPTS='-t life --palette "ember"'
is dcsaver ember own
DCSAVER_OPTS='-t life'
is dcsaver gruvbox shared
says "of their own: dcjson dcmon dcrss dctop dcwar"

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

[ $bad = 0 ] && echo "themes.sh: all passed"
exit $bad
