#!/bin/bash
# Install Ubuntu CI packages for the static bundle build and tests.
set -eu
packages=(
	build-essential autoconf automake libtool make pkg-config
	curl ca-certificates git
	meson ninja-build cmake xz-utils tar gzip libncurses-dev python3
	libfontconfig1-dev libwayland-dev wayland-protocols
	libx11-dev libxext-dev libxrandr-dev libxrender-dev libxfixes-dev
	libxcursor-dev libxi-dev libxkbcommon-dev libgl-dev libegl-dev
	libdrm-dev libdecor-0-dev libdbus-1-dev libibus-1.0-dev
)
sudo apt-get update
sudo apt-get install -y "${packages[@]}"
