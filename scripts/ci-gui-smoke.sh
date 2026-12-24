#!/bin/bash
# Capture a frame from a packaged portty and check the PNG.
set -eu
exe="${1:?usage: $0 EXE [IMAGE] [TITLE]}"
image="${2:-/tmp/portty-gui-smoke.png}"
title="${3:-Hello}"
script="$(mktemp "${TMPDIR:-/tmp}/portty-gui-smoke.XXXXXX")"
trap 'rm -f "$script"' EXIT
cat >"$script" <<EOF
wait 1.5
screendump $image
wait 0.5
quit
EOF
"$exe" -v -g 80x24 -d "$title" -S "$script"
test -s "$image"
file "$image"
