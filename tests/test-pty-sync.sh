#!/bin/sh
# Synchronized output (DECSET 2026) end to end: while a program holds a
# frame open, nothing presents, whatever else asks for a redraw; the end
# marker presents the frame; a program that never ends its frame is cut
# off; a program that dies mid-frame leaves nothing withheld.
#
# The child counts the presents in the pace trace while it runs, so the
# assertions do not depend on how fast the machine is.

case "$(uname -s 2>/dev/null)" in
MSYS* | MINGW* | CYGWIN*) exit 77 ;;
esac
command -v python3 >/dev/null 2>&1 || exit 77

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

tmp=${TMPDIR:-/tmp}/portty-sync.$$
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp" || exit 77

printf 'quit\n' >"$tmp/quit.sh"
SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/quit.sh" >/dev/null 2>&1 || exit 77

fail=0

# The child. argv: mode, pace trace, result file.
cat >"$tmp/child.py" <<'PY'
import os, sys, time

mode, trace, result = sys.argv[1], sys.argv[2], sys.argv[3]


def presents():
    with open(trace) as f:
        return sum(1 for line in f if line.startswith("P "))


def out(s):
    os.write(1, s.encode())


def wait_script():
    # Read one line the script sends to the child's stdin.
    line = b""
    while not line.endswith(b"\n"):
        b = os.read(0, 1)
        if not b:
            break
        line += b


out("\x1b[2J\x1b[H\x1b[?12l")
time.sleep(0.3)  # the clear presents and settles
before = presents()
out("\x1b[?2026h")

if mode == "frame":
    # A frame in pieces further apart than any settle window, with the
    # script forcing redraws all the while. The script sends the line that
    # closes the frame once its redraws are done, so the frame is never
    # held long enough for the watchdog to cut it off.
    out("GO\r\n")
    for i in range(6):
        out("row %02d\r\n" % i)
        time.sleep(0.02)
    wait_script()
    held = presents() - before
    out("\x1b[?2026l")
    time.sleep(0.3)
    ended = presents() - before - held
    with open(result, "w") as f:
        f.write("%d %d\n" % (held, ended))
    out("SYNCDONE\r\n")
elif mode == "hung":
    # A frame that is never ended: held at first, cut off after the
    # watchdog.
    out("GO\r\n")
    time.sleep(0.4)
    early = presents() - before
    time.sleep(2.0)
    late = presents() - before
    with open(result, "w") as f:
        f.write("%d %d\n" % (early, late))
    # No trailing newline: wait-for matching the text then means the cursor
    # is right after it, whatever chunking the PTY delivered.
    out("SYNCDONE")
elif mode == "dies":
    out("ABANDONED")
PY

# Forced redraws: a panel opening and closing marks the screen dirty.
redraws() {
	n=0
	while [ "$n" -lt "$1" ]; do
		printf 'panel 1 0 0 12 3 "t" "b"\nwait 0.02\npanel_hide 1\nwait 0.02\n'
		n=$((n + 1))
	done
}

run() {
	# run <name> <script> <child args...>
	name=$1
	script=$2
	shift 2
	rm -f "$tmp/$name.trace" "$tmp/$name.result"
	SDL_VIDEODRIVER=dummy PORTTY_PACE_TRACE="$tmp/$name.trace" \
		"$bin" -S "$script" python3 "$tmp/child.py" "$@" \
		"$tmp/$name.trace" "$tmp/$name.result" >"$tmp/$name.log" 2>&1
	rc=$?
	if [ "$rc" -ne 0 ]; then
		echo "FAIL: $name: portty exited $rc"
		cat "$tmp/$name.log"
		fail=1
		return 1
	fi
	return 0
}

# --- A frame in pieces: nothing presents inside it, one present closes it.
{
	echo 'wait-for GO 10'
	redraws 4
	echo 'sendln FRAMESENT'
	echo 'wait-for SYNCDONE 10'
	echo 'quit'
} >"$tmp/frame.sh"
if run frame "$tmp/frame.sh" frame; then
	read -r held ended <"$tmp/frame.result"
	if [ "$held" != 0 ]; then
		echo "FAIL: $held presents inside a synchronized frame (want 0)"
		fail=1
	fi
	if [ "$ended" -lt 1 ]; then
		echo "FAIL: the end marker presented nothing"
		fail=1
	fi
fi

# --- A frame never ended: held, then released by the watchdog.
{
	echo 'wait-for GO 10'
	redraws 4
	echo 'wait-for SYNCDONE 10'
	echo "screendump $tmp/hung.png"
	echo 'quit'
} >"$tmp/hung.sh"
if run hung "$tmp/hung.sh" hung; then
	read -r early late <"$tmp/hung.result"
	if [ "$early" != 0 ]; then
		echo "FAIL: $early presents while a frame was held open (want 0)"
		fail=1
	fi
	if [ "$late" -lt 1 ]; then
		echo "FAIL: a frame that never ended was never released"
		fail=1
	fi
fi

# --- What an abandoned frame leaves on screen. A capture bypasses the present
# hold, so it shows whether the engine still withholds the frame: the picture
# must equal the one from a program that drew the same text with no 2026.
# Both sides disable cursor blink (?12l) and stop the text at the needle
# without a trailing newline, so the capture does not depend on the blink
# phase or on a newline still in transit when wait-for matches.
plain() {
	# plain <name> <text> <needle>
	printf 'wait-for %s 10\nscreendump %s/%s.png\nquit\n' "$3" "$tmp" "$1" \
		>"$tmp/$1.sh"
	cat >"$tmp/$1.py" <<PY
import os
os.write(1, b"\x1b[2J\x1b[H\x1b[?12l$2")
PY
	SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/$1.sh" python3 "$tmp/$1.py" \
		>"$tmp/$1.log" 2>&1
}

# The watchdog's frame shows the text the program drew.
plain hung-plain 'GO\r\nSYNCDONE' SYNCDONE
if ! cmp -s "$tmp/hung.png" "$tmp/hung-plain.png"; then
	echo "FAIL: a frame cut off by the watchdog is not shown"
	fail=1
fi

# A program that dies mid-frame: the script after await-exit sees it.
printf 'await-exit 10\nwait-for ABANDONED 10\nscreendump %s/dies.png\nquit\n' \
	"$tmp" >"$tmp/dies.sh"
if run dies "$tmp/dies.sh" dies; then
	plain dies-plain 'ABANDONED' ABANDONED
	if ! cmp -s "$tmp/dies.png" "$tmp/dies-plain.png"; then
		echo "FAIL: a frame left open by a dead program is not shown"
		fail=1
	fi
fi

[ "$fail" -eq 0 ] && echo "PASS: pty sync"
exit "$fail"
