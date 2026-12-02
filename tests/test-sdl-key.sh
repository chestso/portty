#!/bin/sh
# A released key reaches the child as a kitty release event.
#
# The script's `sdl-key` command posts a real SDL key event, so the backend's
# own SDL_EVENT_KEY_DOWN / SDL_EVENT_KEY_UP case runs — the one link the unit
# tests cannot reach. The child is `cat -v`, so the bytes the terminal encoded
# come back on the grid.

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
		exit 77
	fi
fi
[ -x "$bin" ] || exit 77

tmp=${TMPDIR:-/tmp}/portty-sdl-key.$$
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp" || exit 77

printf 'quit\n' >"$tmp/quit.sh"
SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/quit.sh" >/dev/null 2>&1 || exit 77

cat >"$tmp/run.sh" <<EOF
resize 80 24
wait 0.3
sendln stty -icanon -echo min 1 time 0; cat -v
wait 0.4
emit \\e[>2u
sdl-key down left
sdl-key up left
wait 0.4
send \\x03
wait 0.2
render visible
quit
EOF

SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/run.sh" >"$tmp/out.txt" 2>"$tmp/err.txt" || {
	cat "$tmp/err.txt" >&2
	cat "$tmp/out.txt" >&2
	exit 1
}

fail() {
	cat "$tmp/err.txt" >&2
	cat "$tmp/out.txt" >&2
	echo "FAIL: $1" >&2
	exit 1
}

# The press keeps its legacy form and the release carries the event sub-field.
grep -q '\^\[\[D' "$tmp/out.txt" || fail "the left-arrow press never reached the child"
grep -q '\^\[\[1;1:3D' "$tmp/out.txt" || fail "the left-arrow release never reached the child"

# A press alone must not look like a release.
if grep -q '1;1:3D' "$tmp/err.txt"; then
	fail "the release went to stderr instead of the child"
fi

echo "PASS"
