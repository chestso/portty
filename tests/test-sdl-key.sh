#!/bin/sh
# Press, autorepeat and release events reach the child.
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
emit \\e[>10u
sdl-key down a
sdl-key repeat a
sdl-key up a
emit \\e[<u
sdl-key down left
sdl-key repeat left
sdl-key up left
emit \\e[>2u
sdl-key down right
sdl-key repeat right
sdl-key up right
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

# Report all keys as escape codes: a plain text key becomes a key event,
# with its repeat and release tagged by Report event types.
grep -q '\^\[\[97u\^\[\[97;1:2u\^\[\[97;1:3u' "$tmp/out.txt" || fail "the report-all key sequence is wrong"

# With no flags, autorepeat is the press sequence again: a held arrow key
# keeps moving in a plain shell.
grep -q '\^\[\[D\^\[\[D' "$tmp/out.txt" || fail "the left-arrow repeat never reached the child as a press"

# With `Report event types` pushed the press keeps its legacy form, and the
# repeat and release carry the event sub-field.
grep -q '\^\[\[C\^\[\[1;1:2C\^\[\[1;1:3C' "$tmp/out.txt" || fail "the right-arrow press/repeat/release sequence is wrong"

# Only the child sees these, never portty's own stderr.
if grep -q '1;1:3' "$tmp/err.txt"; then
	fail "a key event went to stderr instead of the child"
fi

# The scrollback chord is the host's: press and autorepeat scroll the view,
# the release does not snap it back to the bottom, and no event of the chord
# reaches the child.
cat >"$tmp/scroll.sh" <<EOF
resize 80 10
wait 0.3
sendln for i in \$(seq 1 40); do echo line-\$i; done
wait-for line-40
sendln stty -icanon -echo min 1 time 0; cat -v
wait 0.4
sdl-key down up ctrl shift
sdl-key repeat up ctrl shift
sdl-key up up ctrl shift
wait 0.3
dumpstate $tmp/scroll.json
render visible
quit
EOF

SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/scroll.sh" >"$tmp/scroll-out.txt" 2>"$tmp/scroll-err.txt" || {
	cat "$tmp/scroll-err.txt" >&2
	cat "$tmp/scroll-out.txt" >&2
	exit 1
}

grep -q '"view_offset": [1-9]' "$tmp/scroll.json" ||
	fail "the scroll chord did not leave the view scrolled up"
if grep -q '1;6A' "$tmp/scroll-out.txt"; then
	fail "the scroll chord reached the child"
fi

# Report associated text (flags 0x19 = disambig + report-all + text): a
# shifted key carries the character it types as the third CSI-u
# parameter, so Shift+1 is `!` (33), not the base key `1`. A plain key
# carries its own codepoint; a release (flags 0x1b adds event types) is
# tagged and carries no text.
cat >"$tmp/text.sh" <<EOF
resize 80 24
wait 0.3
sendln stty -icanon -echo min 1 time 0; cat -v
wait 0.4
emit \\e[>25u
sdl-key down a
sdl-key down 1 shift
emit \\e[>27u
sdl-key up a shift
wait 0.4
send \\x03
wait 0.2
render visible
quit
EOF

SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/text.sh" >"$tmp/text-out.txt" 2>"$tmp/text-err.txt" || {
	cat "$tmp/text-err.txt" >&2
	cat "$tmp/text-out.txt" >&2
	exit 1
}

grep -q '\^\[\[49;2;33u' "$tmp/text-out.txt" ||
	fail "Shift+1 did not report its associated text '!' under flags 0x19"
grep -q '\^\[\[97;;97u' "$tmp/text-out.txt" ||
	fail "a plain key did not report its own codepoint as text"
grep -q '\^\[\[97;2:3u' "$tmp/text-out.txt" ||
	fail "a shifted release was not tagged (and textless) under event types"

# Report event types without Report-all: a plain text key's press stays
# text, but its release is forwarded and reported as a CSI-u key.
cat >"$tmp/rel.sh" <<EOF
resize 80 24
wait 0.3
sendln stty -icanon -echo min 1 time 0; cat -v
wait 0.4
emit \\e[>3u
sdl-key down a
sdl-key up a
wait 0.4
send \\x03
wait 0.2
render visible
quit
EOF

SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/rel.sh" >"$tmp/rel-out.txt" 2>"$tmp/rel-err.txt" || {
	cat "$tmp/rel-err.txt" >&2
	cat "$tmp/rel-out.txt" >&2
	exit 1
}

grep -q '\^\[\[97;1:3u' "$tmp/rel-out.txt" ||
	fail "a plain text key's release was not reported under event types"

# The legacy encoding folds the shifted form of a non-letter key into the
# ctrl table: Ctrl+Shift+minus is the Ctrl+_ byte 0x1f (`cat -v` shows
# `^_`), readline's undo, not a CSI-u escape code. Under the protocol's
# escape-code forms the same chord is the unshifted key with both
# modifier bits: `CSI 45;6u`.
cat >"$tmp/fold.sh" <<EOF
resize 80 24
wait 0.3
sendln stty -icanon -echo min 1 time 0; cat -v
wait 0.4
emit \\e[>25u
sdl-key down minus ctrl shift
sdl-key up minus ctrl shift
wait 0.3
send @KITTY
wait 0.3
emit \\e[<u
sdl-key down minus ctrl shift
sdl-key up minus ctrl shift
wait 0.3
send @LEGACY
wait 0.3
send \\x03
wait 0.2
render visible
quit
EOF

SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/fold.sh" >"$tmp/fold-out.txt" 2>"$tmp/fold-err.txt" || {
	cat "$tmp/fold-err.txt" >&2
	cat "$tmp/fold-out.txt" >&2
	exit 1
}

grep -q '\^\[\[45;6u@KITTY' "$tmp/fold-out.txt" ||
	fail "the report-all chord was not the unshifted key with both modifiers"
grep -q '\^_@LEGACY' "$tmp/fold-out.txt" ||
	fail "the legacy chord was not the Ctrl+_ byte 0x1f"
if grep -q '\^\[\[45;6u@LEGACY' "$tmp/fold-out.txt"; then
	fail "the legacy chord became a CSI-u escape code"
fi

# A bare modifier press is not input: without `Report all keys as escape
# codes` the engine encodes nothing for it, so a scrolled-up view stays put.
cat >"$tmp/mod.sh" <<EOF
resize 80 10
wait 0.3
sendln for i in \$(seq 1 40); do echo line-\$i; done
wait-for line-40
sendln stty -icanon -echo min 1 time 0; cat -v
wait 0.4
sdl-key down up ctrl shift
sdl-key up up ctrl shift
wait 0.2
dumpstate $tmp/mod-before.json
sdl-key down lctrl
sdl-key up lctrl
sdl-key down lshift
sdl-key up lshift
wait 0.2
dumpstate $tmp/mod-after.json
quit
EOF

SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/mod.sh" >"$tmp/mod-out.txt" 2>"$tmp/mod-err.txt" || {
	cat "$tmp/mod-err.txt" >&2
	cat "$tmp/mod-out.txt" >&2
	exit 1
}

grep -q '"view_offset": [1-9]' "$tmp/mod-before.json" ||
	fail "the scroll chord did not leave the view scrolled up"
grep -q '"view_offset": [1-9]' "$tmp/mod-after.json" ||
	fail "a bare modifier press snapped the scrollback view to the bottom"

# Under `Report all keys as escape codes` a bare modifier still reaches the
# child as a CSI-u key, but it is not input: a scrolled-up view stays put.
cat >"$tmp/modall.sh" <<EOF
resize 80 10
wait 0.3
sendln for i in \$(seq 1 40); do echo line-\$i; done
wait-for line-40
sendln stty -icanon -echo min 1 time 0; cat -v
wait 0.4
emit \\e[>8u
sdl-key down up ctrl shift
sdl-key up up ctrl shift
wait 0.2
dumpstate $tmp/modall-before.json
sdl-key down lctrl ctrl
sdl-key up lctrl ctrl
sdl-key down lshift shift
sdl-key up lshift shift
wait 0.2
dumpstate $tmp/modall-after.json
render visible
quit
EOF

SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/modall.sh" >"$tmp/modall-out.txt" 2>"$tmp/modall-err.txt" || {
	cat "$tmp/modall-err.txt" >&2
	cat "$tmp/modall-out.txt" >&2
	exit 1
}

grep -q '"view_offset": [1-9]' "$tmp/modall-before.json" ||
	fail "the scroll chord did not leave the view scrolled up"
grep -q '"view_offset": [1-9]' "$tmp/modall-after.json" ||
	fail "a report-all modifier press snapped the view to the bottom"
grep -q '57442' "$tmp/modall-out.txt" ||
	fail "the report-all modifier press never reached the child"

# A compose or IME commit is TEXT with no key event behind it — during a
# compose sequence SDL reports no key events at all, and the committed text
# is the only carrier there is. It reaches the child as plain UTF-8 under
# `Report all keys as escape codes` too (the bytes kitty sends for a compose
# commit under these flags), while the text that pairs with a reported key is
# the same press and is not sent twice. The push is decimal 25 — the 0x19 a
# TUI like nevermore leaves on.
cat >"$tmp/ime.sh" <<EOF
resize 80 24
wait 0.3
sendln stty -icanon -echo min 1 time 0; cat -v
wait 0.4
emit \\e[>25u
sdl-text "\\xc3\\xa6"
sdl-key down a
sdl-text "a"
sdl-text "\\xc3\\xa6"
emit \\e[<u
sdl-text "\\xc3\\xa6"
wait 0.4
send \\x03
wait 0.2
render visible
quit
EOF

SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/ime.sh" >"$tmp/ime-out.txt" 2>"$tmp/ime-err.txt" || {
	cat "$tmp/ime-err.txt" >&2
	cat "$tmp/ime-out.txt" >&2
	exit 1
}

# cat -v shows the C3 A6 of an ae-ligature as M-CM-& on GNU (and on BSD under
# a C locale, where every byte is non-printable); BSD cat -v under a UTF-8
# locale decodes the bytes and prints the printable ligature itself. One
# commit is either form: three commits — two under report-all, one after the
# pop — and never more, so the paired text did not leak through either.
n=$(grep -o -e 'M-CM-&' -e 'æ' "$tmp/ime-out.txt" | wc -l)
[ "$n" -eq 3 ] ||
	fail "a compose commit did not reach the child (or leaked twice)"
grep -q '\^\[\[97;;97u' "$tmp/ime-out.txt" ||
	fail "the report-all key event never reached the child"
if grep -q '\^\[\[97;;97ua' "$tmp/ime-out.txt"; then
	fail "the text paired with a reported key duplicated it"
fi

# On macOS Command is the host shortcut modifier: Cmd+V reaches the
# paste action instead of the child as text.
if [ "$(uname -s 2>/dev/null)" = Darwin ]; then
	cat >"$tmp/cmd.sh" <<EOF
resize 80 24
wait 0.3
sendln stty -icanon -echo min 1 time 0; cat -v
wait 0.4
clipboard-set CMDV-MARK
sdl-key down v super
sdl-key up v super
wait 0.4
send \\x03
wait 0.2
render visible
quit
EOF

	SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/cmd.sh" >"$tmp/cmd-out.txt" 2>"$tmp/cmd-err.txt" || {
		cat "$tmp/cmd-err.txt" >&2
		cat "$tmp/cmd-out.txt" >&2
		fail "the Cmd+V run failed"
	}
	grep -q 'CMDV-MARK' "$tmp/cmd-out.txt" ||
		fail "Cmd+V did not paste into the child"
fi

echo "PASS"
