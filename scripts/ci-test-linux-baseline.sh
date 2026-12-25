#!/bin/bash
# Run the old-distro smoke tests against a Linux bundle in this container.
#
# Used inside the AlmaLinux 8 baseline (glibc 2.28) and the Ubuntu 20.04
# Wayland floor (libwayland-client 1.18, weston 8). The tests are selected by
# what the container provides:
#   - LD_BIND_NOW=1 --version, terminfo check and a headless SDL dummy smoke
#     always run;
#   - when Xvfb exists, an X11 GUI smoke runs, checking that SDL's X11 video
#     driver is used and native Wayland input stays off; in a root container
#     libwayland-client is hidden for that run, proving X11 does not need it;
#   - when weston and Xvfb exist, a Wayland GUI smoke runs under weston's X11
#     backend in pixman mode, checking that native input loads
#     (Native input: available), that a frame is captured, and, when xdotool
#     exists, that a real pointer click reaches portty's wl_pointer
#     (Native input: left button down/up).
#
# Usage: scripts/ci-test-linux-baseline.sh ARCHIVE [EXPECTED_VERSION]
set -eu

archive="${1:?usage: $0 ARCHIVE [EXPECTED_VERSION]}"
expected="${2:-}"

work="$(mktemp -d "${TMPDIR:-/tmp}/portty-baseline.XXXXXX")"
pids=()
hidden_libs=()
restore_hidden_libs() {
	for lib in "${hidden_libs[@]:-}"; do
		[ -n "$lib" ] && mv "$lib.portty-hidden" "$lib" 2>/dev/null || true
	done
	hidden_libs=()
}
cleanup() {
	restore_hidden_libs
	for pid in "${pids[@]:-}"; do
		kill "$pid" 2>/dev/null || true
	done
	wait 2>/dev/null || true
	rm -rf "$work"
}
trap cleanup EXIT

fail() {
	echo "ERROR: $*" >&2
	for f in "$work"/*.log; do
		[ -f "$f" ] || continue
		echo "--- $f ---" >&2
		tail -n 40 "$f" >&2 || true
	done
	exit 1
}

tar -xzf "$archive" -C "$work"
shopt -s nullglob
stages=("$work"/portty-*/)
[ "${#stages[@]}" -eq 1 ] || fail "expected one bundle directory in $archive"
stage="${stages[0]}"
exe="$stage/bin/portty"

echo "==> Baseline smoke: glibc $(ldd --version 2>/dev/null | head -n1 | grep -oE '[0-9]+\.[0-9]+$' || echo unknown)"

# ── Load against the container's libc with all relocations forced ───────────
out="$(LD_BIND_NOW=1 timeout 30 "$exe" --version)" || fail "portty --version failed with LD_BIND_NOW=1"
echo "  $out"
if [ -n "$expected" ]; then
	printf '%s\n' "$out" | grep -q "$expected" || fail "bundle does not report $expected"
fi

if command -v infocmp >/dev/null 2>&1; then
	TERMINFO_DIRS="$stage/share/terminfo" infocmp portty-256color >/dev/null ||
		fail "compiled terminfo is not usable"
	echo "  terminfo ok"
fi

# ── Headless SDL dummy smoke ────────────────────────────────────────────────
cat >"$work/dummy.script" <<'EOF'
assert-contains "Hello Linux"
quit
EOF
LD_BIND_NOW=1 SDL_VIDEODRIVER=dummy timeout 30 "$exe" -g 80x24 -d "Hello Linux" \
	-S "$work/dummy.script" >"$work/dummy.log" 2>&1 ||
	fail "headless dummy smoke failed"
echo "  headless dummy smoke ok"

# ── Xvfb setup shared by the X11 and Weston tests ──────────────────────────
xdisplay=""
if command -v Xvfb >/dev/null 2>&1; then
	xnum=$((90 + ($$ % 9)))
	xdisplay=":$xnum"
	Xvfb "$xdisplay" -screen 0 1280x800x24 -nolisten tcp -ac >"$work/xvfb.log" 2>&1 &
	pids+=("$!")
	for _ in $(seq 1 50); do
		[ -S "/tmp/.X11-unix/X$xnum" ] && break
		sleep 0.1
	done
	[ -S "/tmp/.X11-unix/X$xnum" ] || fail "Xvfb did not start on $xdisplay"
fi

# ── X11 smoke: no native Wayland input and no libwayland-client load ────────
if [ -n "$xdisplay" ]; then
	cat >"$work/x11.script" <<EOF
wait 2
screendump $work/x11.png
wait 1
quit
EOF
	# Prove the X11 path does not need libwayland-client: in a disposable
	# root container hide every soname entry, run on X11, then restore it for
	# the Wayland test below. (System components such as some Vulkan loaders
	# may open the library opportunistically, so LD_DEBUG cannot attribute
	# the load to portty.)
	if [ "$(id -u)" -eq 0 ] && command -v ldconfig >/dev/null 2>&1; then
		while IFS= read -r lib; do
			[ -e "$lib" ] || continue
			mv "$lib" "$lib.portty-hidden"
			hidden_libs+=("$lib")
		done < <(ldconfig -p 2>/dev/null |
			awk '/libwayland-client\.so\.0 / { print $NF }' | sort -u)
	fi
	DISPLAY="$xdisplay" SDL_VIDEODRIVER=x11 LD_BIND_NOW=1 \
		timeout 40 "$exe" -v -g 80x24 -d "Hello X11" \
		-S "$work/x11.script" >"$work/x11.log" 2>&1 ||
		fail "X11 smoke failed (libwayland-client hidden=${#hidden_libs[@]} entries)"
	grep -q "Native input: not used" "$work/x11.log" ||
		fail "X11 run did not leave native Wayland input unused"
	[ -s "$work/x11.png" ] || fail "X11 run produced no screendump"
	if [ "${#hidden_libs[@]}" -gt 0 ]; then
		echo "  X11 smoke ok (started with libwayland-client hidden)"
	else
		echo "  X11 smoke ok"
	fi
	restore_hidden_libs
fi

# ── Wayland smoke under weston (X11 backend, pixman) ────────────────────────
if command -v weston >/dev/null 2>&1 && [ -n "$xdisplay" ]; then
	xdg="$work/xdg"
	mkdir -p "$xdg"
	chmod 700 "$xdg"
	socket="portty-wayland"
	DISPLAY="$xdisplay" XDG_RUNTIME_DIR="$xdg" weston \
		--backend=x11-backend.so --use-pixman --socket="$socket" --no-config \
		--idle-time=0 >"$work/weston.log" 2>&1 &
	weston_pid=$!
	pids+=("$weston_pid")
	for _ in $(seq 1 100); do
		[ -S "$xdg/$socket" ] && break
		sleep 0.1
	done
	[ -S "$xdg/$socket" ] || fail "weston did not create $xdg/$socket"

	cat >"$work/wayland.script" <<EOF
wait 2
screendump $work/wayland.png
wait 2
quit
EOF
	WAYLAND_DISPLAY="$socket" XDG_RUNTIME_DIR="$xdg" SDL_VIDEODRIVER=wayland \
		LD_BIND_NOW=1 timeout 40 "$exe" -v -g 80x24 -d "Hello Wayland" \
		-S "$work/wayland.script" >"$work/wayland.log" 2>&1 &
	portty_pid=$!
	pids+=("$portty_pid")

	if command -v xdotool >/dev/null 2>&1; then
		sleep 1.2
		# weston's X11 window covers 1024x600 in the 1280x800 Xvfb screen at
		# 0,0. Move out of it and back in so weston sees a fresh enter
		# (pointer focus is set on EnterNotify) before clicking the middle of
		# the wayland output.
		DISPLAY="$xdisplay" xdotool mousemove 1200 700 >/dev/null 2>&1 || true
		sleep 0.1
		DISPLAY="$xdisplay" xdotool mousemove 512 300 >/dev/null 2>&1 || true
		sleep 0.1
		DISPLAY="$xdisplay" xdotool click 1 >/dev/null 2>&1 || true
		sleep 0.3
	fi

	wait "$portty_pid" || fail "Wayland smoke failed"
	grep -q "Native input: available" "$work/wayland.log" ||
		fail "Wayland native input did not become available"
	[ -s "$work/wayland.png" ] || fail "Wayland run produced no screendump"
	if command -v xdotool >/dev/null 2>&1; then
		grep -q "Native input: left button down" "$work/wayland.log" ||
			fail "xdotool click did not reach portty's wl_pointer (down)"
		grep -q "Native input: left button up" "$work/wayland.log" ||
			fail "xdotool click did not reach portty's wl_pointer (up)"
		echo "  Wayland smoke ok (native input available, click down+up)"
	else
		echo "  Wayland smoke ok (native input available)"
	fi
	kill "$weston_pid" 2>/dev/null || true
fi

echo "==> Baseline smoke passed"
