#!/bin/bash
# Install Ubuntu CI packages for the normal test build or the static bundle.
set -eu
mode="${1:?usage: $0 test|bundle}"
packages=(
	build-essential autoconf automake libtool make pkg-config
	curl ca-certificates git
)
case "$mode" in
test)
	packages+=(
		libfreetype6-dev libharfbuzz-dev libpng-dev libfontconfig1-dev
		libx11-dev libxi-dev libxcursor-dev libgl-dev libncurses-dev
		libsdl3-dev meson ninja-build
	)
	;;
bundle)
	packages+=(
		meson ninja-build cmake xz-utils tar gzip libncurses-dev python3
		libfontconfig1-dev libwayland-dev wayland-protocols
		libx11-dev libxext-dev libxrandr-dev libxrender-dev libxfixes-dev
		libxcursor-dev libxi-dev libxkbcommon-dev libgl-dev libegl-dev
		libdrm-dev libdecor-0-dev libdbus-1-dev libibus-1.0-dev
	)
	;;
*)
	echo "ERROR: unknown mode: $mode" >&2
	exit 2
	;;
esac
sudo apt-get update
sudo apt-get install -y "${packages[@]}"
