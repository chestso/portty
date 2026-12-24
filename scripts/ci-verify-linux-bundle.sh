#!/bin/bash
# Verify a Linux bundle archive or extracted directory.
set -eu
input="${1:?usage: $0 ARCHIVE_OR_STAGE [EXPECTED_VERSION]}"
expected="${2:-}"

tmp=""
if [ -d "$input" ]; then
	stage="$input"
else
	tmp="$(mktemp -d)"
	trap 'rm -rf "$tmp"' EXIT
	tar -xzf "$input" -C "$tmp"
	stages=("$tmp"/portty-*/)
	[ "${#stages[@]}" -eq 1 ] || {
		echo "ERROR: expected one bundle directory in $input" >&2
		exit 1
	}
	stage="${stages[0]}"
fi

for file in \
	bin/portty bin/portty.real README-PORTABLE.txt COPYING \
	share/terminfo/p/portty-256color share/applications/portty.desktop; do
	test -e "$stage/$file" || {
		echo "ERROR: bundle is missing $file" >&2
		exit 1
	}
done
if find "$stage" -name '*.so*' -print -quit | grep -q .; then
	echo "ERROR: the Linux bundle ships shared libraries" >&2
	find "$stage" -name '*.so*' >&2
	exit 1
fi

needed=$(readelf -d "$stage/bin/portty.real" |
	sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
if printf '%s\n' "$needed" |
	grep -E '^(libSDL3|libthorvg|libharfbuzz|libfreetype|libpng|libz\.so|libcoffer|libstdc\+\+|libgcc_s|libatomic)'; then
	echo "ERROR: the Linux bundle links bundled libraries dynamically" >&2
	exit 1
fi

out=$("$stage/bin/portty" --version)
echo "  $out"
if [ -n "$expected" ]; then
	printf '%s\n' "$out" | grep -q "$expected" || {
		echo "ERROR: the bundle does not report $expected" >&2
		exit 1
	}
fi
TERMINFO_DIRS="$stage/share/terminfo" infocmp portty-256color >/dev/null

smoke_dir="$(mktemp -d)"
trap 'rm -rf "$smoke_dir" ${tmp:+"$tmp"}' EXIT
cat >"$smoke_dir/smoke.script" <<'EOF'
assert-contains "Hello Linux"
quit
EOF
SDL_VIDEODRIVER=dummy "$stage/bin/portty" -g 80x24 -d "Hello Linux" \
	-S "$smoke_dir/smoke.script"
