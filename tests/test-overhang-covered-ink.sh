#!/bin/sh
# A colored row must not cover glyph ink that overhangs from the row above.
# Every row's background and the cursor are drawn before any glyph, so the
# overhang of a glyph stays visible above a filled background. Runs on SDL's
# dummy video driver because the software renderer uses the same row loop.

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

tmp=${TMPDIR:-/tmp}/portty-overhang.$$
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp" || exit 77

printf 'quit\n' >"$tmp/quit.sh"
SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/quit.sh" >/dev/null 2>&1 || exit 77

# U+06D1 and U+2320 have ink that reaches into the row below; the marker is
# only there to tell the script when the terminal has processed the drawing.
cat >"$tmp/emit.py" <<'PY'
import sys
import time

if sys.argv[1] == "1":
    sys.stdout.write("\x1b[?25l\x1b[2J\x1b[H\x1b[3;3H\u06d1   \u2320   \u06d1")
    sys.stdout.write("\x1b[4;1H\x1b[48;2;0;90;160m" + " " * 40 + "\x1b[0m")
else:
    sys.stdout.write("\x1b[?25l\x1b[2J\x1b[H\x1b[3;3H\u06d1   \u2320   \u06d1")
sys.stdout.write("\x1b[8;1HAA1")
sys.stdout.flush()
time.sleep(5)
PY

for colored in 0 1; do
	cat >"$tmp/c$colored.sh" <<EOF
wait-for AA1
renderdump $tmp/c$colored.png
quit
EOF
	SDL_VIDEODRIVER=dummy "$bin" -g 40x10 -S "$tmp/c$colored.sh" -- \
		python3 "$tmp/emit.py" "$colored" >"$tmp/log" 2>&1 || {
		cat "$tmp/log" >&2
		exit 1
	}
done

python3 - "$tmp/c0.png" "$tmp/c1.png" <<'PY'
import struct
import sys
import zlib


def decode_png(path):
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos = 8
    idat = b""
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", chunk[:10])
        elif kind == b"IDAT":
            idat += chunk
        elif kind == b"IEND":
            break
        pos += length + 12
    assert depth == 8 and ctype in (2, 6), (depth, ctype)
    bpp = 3 if ctype == 2 else 4
    raw = zlib.decompress(idat)
    stride = w * bpp
    prev = bytearray(stride)
    off = 0
    rows = []
    for _ in range(h):
        f = raw[off]
        off += 1
        line = bytearray(raw[off:off + stride])
        off += stride
        if f == 1:
            for i in range(bpp, stride):
                line[i] = (line[i] + line[i - bpp]) & 0xFF
        elif f == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif f == 3:
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + (a + prev[i]) // 2) & 0xFF
        elif f == 4:
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 0xFF
        rows.append(bytes(line))
        prev = line
    return w, h, bpp, rows


wa, ha, ba, ra = decode_png(sys.argv[1])
wb, hb, bb, rb = decode_png(sys.argv[2])
assert (wa, ha) == (wb, hb)
ch = ha // 10
if ch <= 0:
    print("INVALID: image is too small for ten rows")
    sys.exit(77)


def px(bpp, rows, x, y):
    return tuple(rows[y][x * bpp:x * bpp + 3])


bg = px(ba, ra, 0, 0)
colored_bg = (0, 90, 160)
ink = [(x, y) for y in range(3 * ch, 4 * ch) for x in range(wa)
       if px(ba, ra, x, y) != bg]
if not ink:
    print("INVALID: no overhang with this font and size")
    sys.exit(77)
lost = sum(px(bb, rb, x, y) == colored_bg for x, y in ink)
if lost:
    print("FAIL: covered-ink: %d of %d overhang pixels covered by the colored row"
          % (lost, len(ink)))
    sys.exit(1)
print("covered-ink: PASS (%d overhang pixels)" % len(ink))
PY
