#!/bin/sh
# OSC 5522 clipboard read policy end-to-end: paste events, one-time
# passwords, the off and always policies, and a large image transfer
# (the output-write deadlock check). The child is a Python program that
# drives the wire protocol on its tty; the script uses the clipboard test
# seam and waits on the child's rendered output.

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
case "$bin" in
/*) ;;
*) bin="$(cd "$(dirname "$bin")" && pwd)/$(basename "$bin")" ;;
esac

if ! command -v python3 >/dev/null 2>&1; then
	exit 77
fi
if command -v sha256sum >/dev/null 2>&1; then
	sha256() { sha256sum "$1" | awk '{print $1}'; }
elif command -v shasum >/dev/null 2>&1; then
	sha256() { shasum -a 256 "$1" | awk '{print $1}'; }
else
	exit 77
fi

tmp=/tmp/portty-clipread.$$
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp" || exit 77

printf 'quit\n' >"$tmp/quit.sh"
mkdir -p "$tmp/xdg-empty" "$tmp/xdg-off/portty" "$tmp/xdg-always/portty"
(cd "$tmp" && SDL_VIDEODRIVER=dummy "$bin" -S "$tmp/quit.sh" \
	>/dev/null 2>&1) || exit 77
printf 'clipboard_read = off\n' >"$tmp/xdg-off/portty/portty.conf"
printf 'clipboard_read = always\n' >"$tmp/xdg-always/portty/portty.conf"

python3 - "$tmp/img3" 3145728 <<'EOF'
import os, sys
with open(sys.argv[1], "wb") as f:
    f.write(os.urandom(int(sys.argv[2])))
EOF
python3 - "$tmp/img8" 8388608 <<'EOF'
import os, sys
with open(sys.argv[1], "wb") as f:
    f.write(os.urandom(int(sys.argv[2])))
EOF
sha3=$(sha256 "$tmp/img3")
sha8=$(sha256 "$tmp/img8")
sha_hello=2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824

cat >"$tmp/child.py" <<'EOF'
import base64
import hashlib
import os
import select
import sys
import time
import tty

buf = b""


def send(data):
    if isinstance(data, str):
        data = data.encode()
    os.write(1, data)


def say(line):
    send(line + "\r\n")


def read_more(timeout):
    global buf
    r, _, _ = select.select([0], [], [], max(0.0, timeout))
    if not r:
        return False
    data = os.read(0, 65536)
    if not data:
        raise SystemExit(1)
    buf += data
    return True


def read_packet(timeout):
    global buf
    end = time.time() + timeout
    while True:
        idx = buf.find(b"\x1b\\")
        if idx >= 0:
            pkt = buf[:idx]
            buf = buf[idx + 2:]
            return pkt
        if time.time() >= end:
            return None
        if not read_more(end - time.time()):
            return None


def parse_packet(pkt):
    if not pkt.startswith(b"\x1b]5522;"):
        return None, None
    body = pkt[7:]
    if b";" in body:
        meta, payload = body.split(b";", 1)
    else:
        meta, payload = body, None
    fields = {}
    for tok in meta.split(b":"):
        if b"=" in tok:
            k, v = tok.split(b"=", 1)
            fields[k.decode("ascii", "replace")] = v.decode("ascii", "replace")
    return fields, payload


def read_paste_event(timeout):
    end = time.time() + timeout
    pw = None
    types = None
    while True:
        pkt = read_packet(max(0.0, end - time.time()))
        if pkt is None:
            return None, None
        fields, payload = parse_packet(pkt)
        if not fields:
            continue
        st = fields.get("status")
        if st == "OK":
            pw = fields.get("pw")
        elif st == "DATA" and fields.get("mime") == "Lg==":
            types = base64.b64decode(payload) if payload else b""
        elif st == "DONE":
            break
        elif st in ("EPERM", "ENOSYS", "EBUSY"):
            return None, None
    if pw is None or types is None:
        return None, None
    return types.decode("utf-8", "replace").strip(), base64.b64decode(pw)


def send_request(mime, pw_field):
    meta = "type=read"
    if pw_field is not None:
        meta += ":pw=" + pw_field
    meta += ":name=" + base64.b64encode(b"Paste event").decode()
    payload = base64.b64encode(mime.encode()).decode()
    send("\x1b]5522;" + meta + ";" + payload + "\x1b\\")


def read_reply(timeout):
    end = time.time() + timeout
    parts = []
    while True:
        pkt = read_packet(max(0.0, end - time.time()))
        if pkt is None:
            return None, "TIMEOUT"
        fields, payload = parse_packet(pkt)
        if not fields:
            continue
        st = fields.get("status")
        if st == "DATA":
            parts.append(base64.b64decode(payload) if payload else b"")
        elif st in ("EPERM", "ENOSYS", "EBUSY"):
            return None, st
        elif st == "DONE":
            return b"".join(parts), "DONE"


def main():
    global buf
    mode = sys.argv[1]
    mime = sys.argv[2] if len(sys.argv) > 2 else ""
    tty.setraw(0)

    if mode == "off":
        send("\x1b[?5522$p")
        end = time.time() + 10
        while b"$y" not in buf:
            if not read_more(end - time.time()):
                return 1
        idx = buf.find(b"$y")
        reply = buf[:idx + 2].decode("latin1")
        buf = buf[idx + 2:]
        ps = reply.split(";")[-1].split("$")[0] if ";" in reply else "?"
        say("DECRPM " + ps)
        end = time.time() + 15
        while time.time() < end:
            r, _, _ = select.select([0], [], [], 0.2)
            if not r:
                continue
            data = os.read(0, 4096)
            if not data:
                break
            text = data.decode("utf-8", "replace")
            say("STDIN " + text.replace("\r", "").replace("\n", ""))
        return 0

    send("\x1b[?5522h")
    say("READY")
    if mode == "paste":
        types, otp = read_paste_event(20)
        if otp is None:
            say("ERROR no-event")
            return 1
        pw_field = base64.b64encode(otp).decode()
        send_request(mime, pw_field)
        data, status = read_reply(30)
        if data is None:
            say("ERROR " + status)
            return 1
        say("GOT %d %s" % (len(data), hashlib.sha256(data).hexdigest()))
        wrong = base64.b64encode(b"not-the-otp").decode()
        send_request(mime, wrong)
        _data, status = read_reply(10)
        say("SECOND " + status)
    elif mode == "always":
        send_request(mime, None)
        data, status = read_reply(30)
        if data is None:
            say("ERROR " + status)
            return 1
        say("GOT %d %s" % (len(data), hashlib.sha256(data).hexdigest()))
    send("\x1b[?5522l")
    return 0


sys.exit(main())
EOF

fail=0
# run_case <xdg-dir> <script> <child args...>
run_case() {
	xdg=$1
	script=$2
	shift 2
	(
		cd "$tmp" &&
			XDG_CONFIG_HOME="$xdg" SDL_VIDEODRIVER=dummy \
				"$bin" -S "$script" -- "$@" \
				>"$tmp/last.log" 2>&1
	) || {
		echo "FAIL: run failed: $*" >&2
		cat "$tmp/last.log" >&2
		fail=1
	}
}

# 1. Paste events: an image/png paste is fetched with the OTP, hashed,
# and a second request with a wrong password gets EPERM.
cat >"$tmp/paste-image.script" <<EOF
clipboard-image $tmp/img3
wait-for "READY" 10
paste
wait-for "GOT 3145728 $sha3" 30
wait-for "SECOND EPERM" 10
quit
EOF
run_case "$tmp/xdg-empty" "$tmp/paste-image.script" \
	python3 "$tmp/child.py" paste image/png

# 2. Text via the paste event.
cat >"$tmp/paste-text.script" <<EOF
clipboard-set hello
wait-for "READY" 10
paste
wait-for "GOT 5 $sha_hello" 10
wait-for "SECOND EPERM" 10
quit
EOF
run_case "$tmp/xdg-empty" "$tmp/paste-text.script" \
	python3 "$tmp/child.py" paste "text/plain;charset=utf-8"

# 3. clipboard_read = off: DECRQM answers 0 and paste uses the text path.
cat >"$tmp/off.script" <<'EOF'
clipboard-set hello
wait-for "DECRPM 0" 10
paste
wait-for "STDIN hello" 10
quit
EOF
run_case "$tmp/xdg-off" "$tmp/off.script" python3 "$tmp/child.py" off

# 4. clipboard_read = always: the child reads without a paste event.
cat >"$tmp/always.script" <<EOF
clipboard-image $tmp/img3
wait-for "READY" 10
wait-for "GOT 3145728 $sha3" 30
quit
EOF
run_case "$tmp/xdg-always" "$tmp/always.script" \
	python3 "$tmp/child.py" always image/png

# 5. Stress: the 8 MiB transfer must finish well inside the timeout.
cat >"$tmp/stress.script" <<EOF
clipboard-image $tmp/img8
wait-for "READY" 10
paste
wait-for "GOT 8388608 $sha8" 30
wait-for "SECOND EPERM" 10
quit
EOF
run_case "$tmp/xdg-empty" "$tmp/stress.script" \
	python3 "$tmp/child.py" paste image/png

[ $fail -eq 0 ] && echo "PASS"
exit $fail
