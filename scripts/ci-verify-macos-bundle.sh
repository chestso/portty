#!/bin/bash
# Verify a macOS bundle archive or Portty.app and print the app path.
set -eu
input="${1:?usage: $0 ARCHIVE_OR_APP [DEST] [EXPECTED_VERSION]}"
dest="${2:-}"
expected="${3:-}"

if [ -d "$input" ]; then
	if [ -d "$input/Portty.app" ]; then
		app="$input/Portty.app"
	else
		app="$input"
	fi
else
	if [ -z "$dest" ]; then
		dest="$(mktemp -d)"
		trap 'rm -rf "$dest"' EXIT
	fi
	mkdir -p "$dest"
	ditto -x -k "$input" "$dest"
	apps=("$dest"/*/Portty.app)
	[ "${#apps[@]}" -eq 1 ] || {
		echo "ERROR: expected one Portty.app in $input" >&2
		exit 1
	}
	app="${apps[0]}"
fi

binaries=("$app/Contents/MacOS/portty.real")
while IFS= read -r -d '' binary; do
	binaries+=("$binary")
done < <(find "$app/Contents/Frameworks" -type f -print0 2>/dev/null || true)
if find "$app/Contents/Frameworks" -type f -print -quit | grep -q .; then
	echo "ERROR: the bundle ships shared libraries despite --enable-bundle:" >&2
	find "$app/Contents/Frameworks" -type f >&2
	exit 1
fi

for binary in "${binaries[@]}"; do
	codesign --verify --strict "$binary"
	bad=$(otool -l "$binary" |
		awk '$1 == "cmd" { want = ($2 ~ /^LC_(LOAD|LOAD_WEAK|REEXPORT|LOAD_UPWARD|LAZY_LOAD)_DYLIB$/) }
             want && $1 == "name" { sub(/^[[:space:]]*name /, ""); sub(/ \(offset [0-9]+\)$/, ""); print; want = 0 }' |
		grep -vE '^(/usr/lib/|/System/Library/|@loader_path/)' || true)
	if [ -n "$bad" ]; then
		echo "ERROR: $binary keeps build-machine references:" >&2
		printf '%s\n' "$bad" >&2
		exit 1
	fi
done

terminfo_dir="$app/Contents/Resources/share/terminfo"
entry=$(find "$terminfo_dir" -type f -name portty-256color -print -quit)
if [ -z "$entry" ]; then
	echo "ERROR: the bundle carries no portty-256color entry; it contains:" >&2
	find "$terminfo_dir" -print >&2
	exit 1
fi
TERMINFO_DIRS="$terminfo_dir" infocmp portty-256color >/dev/null

out=$("$app/Contents/MacOS/portty" --version)
echo "  $out" >&2
if [ -n "$expected" ]; then
	printf '%s\n' "$out" | grep -q "$expected" || {
		echo "ERROR: the bundle does not report $expected" >&2
		exit 1
	}
fi
printf '%s\n' "$app"
