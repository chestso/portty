#!/bin/bash
# Check that every release artifact is stamped with the tag's version.
set -eu
tag="${1:?usage: $0 TAG [ARTIFACTS_DIR]}"
dir="${2:-artifacts}"
v="${tag#v}"
echo "tag $tag -> version $v"
ls -l "$dir/linux-x86_64-sdl3" "$dir/macos-arm64-sdl3" \
	"$dir/windows-x86_64-sdl3" "$dir/tarball"
test -f "$dir/tarball/portty-$v.tar.gz" || {
	echo "ERROR: no portty-$v.tar.gz in the tarball artifact" >&2
	exit 1
}
test -n "$(ls "$dir"/macos-arm64-sdl3/portty-"$v"-macos-*.zip 2>/dev/null)" || {
	echo "ERROR: the macOS ZIP is not stamped $v" >&2
	exit 1
}
test -n "$(ls "$dir"/windows-x86_64-sdl3/portty-"$v"-windows-*.zip 2>/dev/null)" || {
	echo "ERROR: the Windows ZIP is not stamped $v" >&2
	exit 1
}
test -n "$(ls "$dir"/linux-x86_64-sdl3/portty-"$v"-linux-*-sdl3.tar.gz 2>/dev/null)" || {
	echo "ERROR: the Linux tarball is not stamped $v" >&2
	exit 1
}
stamped=$(tar xzf "$dir/tarball/portty-$v.tar.gz" -O "portty-$v/version" |
	tr -d '[:space:]')
test "$stamped" = "$v" || {
	echo "ERROR: the tarball's version file says '$stamped', the tag says '$v'" >&2
	exit 1
}
echo "  every artifact is stamped $v"
