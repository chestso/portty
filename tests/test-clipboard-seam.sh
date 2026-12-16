#!/bin/sh
# Clipboard test seam: clipboard-set / clipboard-image / clipboard-clear
# and the paste action through the debug script, against a real shell.
# Proves text pastes at a prompt, a cleared clipboard pastes nothing, and
# an image-only clipboard pastes no text (the text path reads the text
# clipboard, which is empty; master P1 will flip that deliberately).

case "$(uname -s 2>/dev/null)" in
MSYS* | MINGW* | CYGWIN*) exit 77 ;;
esac

srcdir=${srcdir:-.}
bin=${PORTTY_BIN:-}
if [ -z "$bin" ]; then
	if [ -x "$srcdir/../src/portty" ]; then
		bin=$srcdir/../src/portty
	elif [ -x src/portty ]; then
		bin=src/portty
	elif [ -x ../src/portty ]; then
		bin=../src/portty
	else
		echo "FAIL: portty binary not found (set PORTTY_BIN)" >&2
		exit 77
	fi
fi
[ -x "$bin" ] || exit 77

tmp=/tmp/portty-clipboard.$$
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp" || exit 77

printf 'quit\n' >"$tmp/quit.sh"
SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/quit.sh" >/dev/null 2>&1 || exit 77

if ! command -v bash >/dev/null 2>&1; then
	exit 77
fi
shell_bin=$(command -v bash)

# The image bytes are not decoded by the seam; any file works.
printf '\211PNG\r\n\032\n' >"$tmp/clip.png"

fail=0
cat >"$tmp/seam.sh" <<EOF
sendln export PS1='> '
wait 0.3
clipboard-set hello world
paste
wait-for "hello world" 10
raw 03
wait 0.3
clipboard-set SHOULD-NOT-PASTE
clipboard-clear
paste
wait 0.5
assert-not-contains "SHOULD-NOT-PASTE"
raw 03
wait 0.3
clipboard-image $tmp/clip.png
paste
wait 0.5
sendln echo IMG''-CLEAN
wait-for "IMG-CLEAN" 10
quit
EOF
SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/seam.sh" -- "$shell_bin" --norc --noprofile \
	>"$tmp/seam.log" 2>&1 || {
	echo "FAIL: clipboard seam run failed" >&2
	cat "$tmp/seam.log" >&2
	fail=1
}

if grep -q "SDL_SetClipboardData failed" "$tmp/seam.log"; then
	echo "FAIL: the script clipboard setter failed" >&2
	cat "$tmp/seam.log" >&2
	fail=1
fi

[ $fail -eq 0 ] && echo "PASS"
exit $fail
