#!/bin/sh
# Copies dckit.h into the programs that use it, or with --check tells which
# copies differ. Programs are looked for beside this directory.
cd "$(dirname "$0")" || exit 1
status=0
for copy in ../dc*/dckit.h ../dc*/src/dckit.h; do
	[ -f "$copy" ] || continue
	case $copy in ../dckit/*) continue ;; esac
	# Git on Windows may have changed the line ends of a copy.
	if tr -d "\r" < "$copy" | cmp -s dckit.h -; then
		echo "same     $copy"
	elif [ "$1" = --check ]; then
		echo "differs  $copy"
		status=1
	else
		cp dckit.h "$copy" && echo "updated  $copy"
	fi
done
exit $status
