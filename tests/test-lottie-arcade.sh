#!/bin/sh
# The Lottie arcade runs inside portty: its vector arena rasterizes and its
# text HUD lands on the grid.

command -v python3 >/dev/null 2>&1 || exit 77
[ "${PORTTY_LOTTIE:-yes}" = yes ] || exit 77

srcdir=${srcdir:-.}
bin=${PORTTY_BIN:-}
if [ -z "$bin" ]; then
	for candidate in \
		"$srcdir/../src/portty" "$srcdir/../src/portty.exe" \
		src/portty src/portty.exe \
		../src/portty ../src/portty.exe; do
		if [ -x "$candidate" ]; then
			bin=$candidate
			break
		fi
	done
fi
[ -n "$bin" ] || exit 77
# make check names the binary without an extension.
[ -x "$bin" ] || { [ -x "$bin.exe" ] && bin=$bin.exe; }
[ -x "$bin" ] || exit 77

src=
for candidate in \
	"$srcdir/../contrib/lottie-arcade/src" \
	"$srcdir/contrib/lottie-arcade/src" \
	"contrib/lottie-arcade/src"; do
	if [ -d "$candidate/lottie_arcade" ]; then
		src=$(cd "$candidate" && pwd)
		break
	fi
done
[ -n "$src" ] || exit 77

tmp=${TMPDIR:-/tmp}/portty-arcade.$$
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp" || exit 77

# The script harness is a Windows binary on MSYS, so a path it writes to must
# be a Windows path.
shot=$tmp/shot.png
case "$(uname -s 2>/dev/null)" in
MSYS* | MINGW* | CYGWIN*)
	shot_win=$(cygpath -w "$shot" 2>/dev/null || echo "$shot")
	;;
*)
	shot_win=$shot
	;;
esac

printf 'quit\n' >"$tmp/quit.sh"
SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/quit.sh" >/dev/null 2>&1 || exit 77

cat >"$tmp/run.sh" <<EOF
resize 90 28
wait 0.3
sendln env PYTHONPATH=$src python3 -m lottie_arcade --auto
# Wait for the title rather than a fixed delay: the game is a fresh Python
# process, and a cold runner can take seconds to start it. The title is the
# first thing it draws, and the echoed command line does not contain it.
wait-for "LOTTIE ARCADE" 30
wait 1.0
render visible
screendump $shot_win
send q
wait 0.5
quit
EOF

SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/run.sh" >"$tmp/out.txt" 2>"$tmp/err.txt" || {
	cat "$tmp/err.txt" >&2
	cat "$tmp/out.txt" >&2
	exit 1
}

# The HUD is ordinary terminal text, so the grid dump must show it.
grep -q 'SCORE 000' "$tmp/out.txt" || {
	cat "$tmp/err.txt" >&2
	cat "$tmp/out.txt" >&2
	echo "FAIL: the arcade HUD never reached the grid" >&2
	exit 1
}
grep -q 'LEVEL 1' "$tmp/out.txt" || {
	echo "FAIL: the status line lost the level counter" >&2
	exit 1
}

# The arena is Lottie: bricks are a warm rose that only the vector layer draws.
python3 - "$tmp/shot.png" <<'PY'
import struct
import sys
import zlib

data = open(sys.argv[1], "rb").read()
assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
pos = 8
idat = b""
while pos < len(data):
    length, kind = struct.unpack(">I4s", data[pos:pos + 8])
    chunk = data[pos + 8:pos + 8 + length]
    if kind == b"IHDR":
        width, height, depth, ctype = struct.unpack(">IIBB", chunk[:10])
    elif kind == b"IDAT":
        idat += chunk
    elif kind == b"IEND":
        break
    pos += length + 12
assert depth == 8 and ctype in (2, 6), "unexpected PNG format"
bpp = 3 if ctype == 2 else 4
raw = zlib.decompress(idat)
stride = width * bpp
prev = bytearray(stride)
offset = 0
warm = 0
for _y in range(height):
    filt = raw[offset]
    offset += 1
    line = bytearray(raw[offset:offset + stride])
    offset += stride
    if filt == 1:
        for i in range(bpp, stride):
            line[i] = (line[i] + line[i - bpp]) & 255
    elif filt == 2:
        for i in range(stride):
            line[i] = (line[i] + prev[i]) & 255
    elif filt == 3:
        for i in range(stride):
            left = line[i - bpp] if i >= bpp else 0
            line[i] = (line[i] + (left + prev[i]) // 2) & 255
    elif filt == 4:
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            p = a + b - c
            pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
            pred = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
            line[i] = (line[i] + pred) & 255
    for x in range(width):
        r, g, b = line[x * bpp:x * bpp + 3]
        if r > 150 and r > g + 60 and r > b + 40:
            warm += 1
    prev = line

if warm < 2000:
    raise SystemExit(f"FAIL: only {warm} brick pixels in the arena")
print("PASS", warm)
PY
