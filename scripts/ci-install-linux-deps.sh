#!/bin/bash
# Install the AlmaLinux 8 build dependencies for the old-distro Linux bundle.
#
# Runs inside the pinned AlmaLinux 8 container (glibc 2.28) used by the Linux
# CI job. gcc-toolset-14 provides a modern compiler against the old glibc
# headers; libstdc++.a from that toolset is what the bundle links statically.
#
# Build-only tools are installed under /opt/portty-tools and never ship in the
# bundle:
#   - Wayland 1.18.0 headers, scanner and pkg-config files. The bundle compiles
#     against Wayland 1.18 (the floor SDL3 supports and Ubuntu 20.04/Debian 11
#     ship) so the generated wrappers do not require wl_proxy_marshal_flags
#     from Wayland 1.20.
#   - libdecor 0.2.2 headers/pkg-config/lib (SDL dlopens the system libdecor at
#     runtime; this only keeps the Wayland decoration support compiled in).
#   - ibus-1.0 headers from Ubuntu's libibus-1.0-dev package (SDL's X11 IME
#     support only checks the headers; the library is not linked).
#   - a Python 3.11 venv with meson/ninja, since Alma 8's meson is too old for
#     the pinned HarfBuzz.
#
# Runtime test tools (Xvfb, software Vulkan, ncurses) are installed too so the
# same container can run the baseline bundle smoke tests.
set -eu

TOOLS_PREFIX="${PORTTY_BUILD_TOOLS:-/opt/portty-tools}"
WAYLAND_VERSION="1.18.0"
LIBDECOR_VERSION="0.2.2"
IBUS_DEB_URL="https://archive.ubuntu.com/ubuntu/pool/main/i/ibus/libibus-1.0-dev_1.5.22-2ubuntu2_amd64.deb"
IBUS_DEB_SHA256="fc43e948e0e2cd4356cfe5ac196e35a65f2f91de5deb47d592443db95353784f"
MESON_VERSION="1.5.2"
NINJA_VERSION="1.11.1.4"

packages=(
	autoconf automake libtool make pkgconf-pkg-config binutils cmake
	gcc-toolset-14-gcc gcc-toolset-14-gcc-c++
	git curl ca-certificates tar xz gzip bzip2 patch diffutils findutils gawk sed file
	python3.11 python3.11-pip
	ncurses ncurses-devel fontconfig-devel wayland-protocols-devel
	libxkbcommon-devel libX11-devel libXext-devel libXrandr-devel libXrender-devel
	libXfixes-devel libXcursor-devel libXi-devel
	mesa-libGL-devel mesa-libEGL-devel libdrm-devel dbus-devel
	glib2-devel cairo-devel pango-devel libffi-devel expat-devel libxml2-devel
	mesa-vulkan-drivers vulkan-loader xorg-x11-server-Xvfb
	xorg-x11-xkb-utils xkeyboard-config
	dejavu-sans-mono-fonts liberation-mono-fonts
	google-noto-emoji-color-fonts thai-scalable-loma-fonts
)

echo "==> Installing AlmaLinux 8 build and test packages"
dnf -y -q install --setopt=install_weak_deps=False "${packages[@]}"

mkdir -p "$TOOLS_PREFIX" "$TOOLS_PREFIX/bin" "$TOOLS_PREFIX/lib/pkgconfig" \
	"$TOOLS_PREFIX/include" "$TOOLS_PREFIX/src"

VENV="$TOOLS_PREFIX/venv"
if [ ! -x "$VENV/bin/meson" ]; then
	echo "==> Creating Python 3.11 venv with meson $MESON_VERSION and ninja $NINJA_VERSION"
	python3.11 -m venv "$VENV"
	"$VENV/bin/pip" install --quiet --no-cache-dir \
		"meson==$MESON_VERSION" "ninja==$NINJA_VERSION"
fi

export PATH="$VENV/bin:$TOOLS_PREFIX/bin:/opt/rh/gcc-toolset-14/root/usr/bin:$PATH"
export PKG_CONFIG_PATH="$TOOLS_PREFIX/lib/pkgconfig:$TOOLS_PREFIX/lib64/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export CC="${CC:-gcc}"
export CXX="${CXX:-g++}"
echo "==> Compiler: $("$CC" --version | head -n1)"

fetch() {
	url="$1"
	dest="$2"
	if [ -f "$dest" ]; then
		return
	fi
	echo "==> Fetching $url"
	curl -fsSL --retry 3 "$url" -o "$dest.part"
	mv "$dest.part" "$dest"
}

# ── Wayland 1.18.0 (build-only floor: headers, scanner, pkg-config) ─────────
if [ ! -x "$TOOLS_PREFIX/bin/wayland-scanner" ]; then
	tarball="$TOOLS_PREFIX/src/wayland-$WAYLAND_VERSION.tar.gz"
	fetch "https://gitlab.freedesktop.org/wayland/wayland/-/archive/$WAYLAND_VERSION/wayland-$WAYLAND_VERSION.tar.gz" "$tarball"
	rm -rf "$TOOLS_PREFIX/src/wayland-$WAYLAND_VERSION" "$TOOLS_PREFIX/src/wayland-build"
	tar -xzf "$tarball" -C "$TOOLS_PREFIX/src"
	meson setup "$TOOLS_PREFIX/src/wayland-build" \
		"$TOOLS_PREFIX/src/wayland-$WAYLAND_VERSION" \
		--prefix="$TOOLS_PREFIX" --libdir=lib --buildtype=release \
		-Ddocumentation=false -Ddtd_validation=false
	ninja -C "$TOOLS_PREFIX/src/wayland-build" -j "${JOBS:-$(nproc)}"
	ninja -C "$TOOLS_PREFIX/src/wayland-build" install
fi
pkg-config --modversion wayland-client | grep -qx "$WAYLAND_VERSION" || {
	echo "ERROR: expected wayland-client $WAYLAND_VERSION in $TOOLS_PREFIX, got $(pkg-config --modversion wayland-client)" >&2
	exit 1
}

# ── libdecor 0.2.2 (build-only headers/SONAME for SDL's runtime dlopen) ─────
if [ ! -f "$TOOLS_PREFIX/lib/pkgconfig/libdecor-0.pc" ]; then
	tarball="$TOOLS_PREFIX/src/libdecor-$LIBDECOR_VERSION.tar.gz"
	fetch "https://gitlab.freedesktop.org/libdecor/libdecor/-/archive/$LIBDECOR_VERSION/libdecor-$LIBDECOR_VERSION.tar.gz" "$tarball"
	rm -rf "$TOOLS_PREFIX/src/libdecor-$LIBDECOR_VERSION" "$TOOLS_PREFIX/src/libdecor-build"
	tar -xzf "$tarball" -C "$TOOLS_PREFIX/src"
	meson setup "$TOOLS_PREFIX/src/libdecor-build" \
		"$TOOLS_PREFIX/src/libdecor-$LIBDECOR_VERSION" \
		--prefix="$TOOLS_PREFIX" --libdir=lib --buildtype=release \
		-Ddemo=false -Dgtk=disabled -Ddbus=enabled
	ninja -C "$TOOLS_PREFIX/src/libdecor-build" -j "${JOBS:-$(nproc)}"
	ninja -C "$TOOLS_PREFIX/src/libdecor-build" install
fi
pkg-config --exists libdecor-0 || {
	echo "ERROR: libdecor-0 pkg-config file missing from $TOOLS_PREFIX" >&2
	exit 1
}

# ── IBus headers (build-only; SDL's X11 IME support only needs the headers) ─
if [ ! -f "$TOOLS_PREFIX/include/ibus-1.0/ibus.h" ]; then
	deb="$TOOLS_PREFIX/src/ibus-dev.deb"
	fetch "$IBUS_DEB_URL" "$deb"
	got_sha256="$(sha256sum "$deb" | awk '{ print $1 }')"
	if [ "$got_sha256" != "$IBUS_DEB_SHA256" ]; then
		echo "ERROR: ibus-dev checksum mismatch: got $got_sha256, expected $IBUS_DEB_SHA256" >&2
		exit 1
	fi
	tmp="$(mktemp -d)"
	trap 'rm -rf "$tmp"' EXIT
	(cd "$tmp" && ar x "$deb")
	data_member="$(ls "$tmp"/data.tar.* | head -n1)"
	tar -xf "$data_member" -C "$tmp"
	mkdir -p "$TOOLS_PREFIX/include/ibus-1.0"
	cp -a "$tmp/usr/include/ibus-1.0/." "$TOOLS_PREFIX/include/ibus-1.0/"
	rm -rf "$tmp"
	trap - EXIT
	cat >"$TOOLS_PREFIX/lib/pkgconfig/ibus-1.0.pc" <<EOF
prefix=$TOOLS_PREFIX
includedir=\${prefix}/include

Name: IBus
Description: IBus Library (build-time headers only)
Version: 1.5.22
Requires: gobject-2.0 gio-2.0
Cflags: -I\${includedir}/ibus-1.0
EOF
fi
pkg-config --exists ibus-1.0 || {
	echo "ERROR: ibus-1.0 pkg-config file missing from $TOOLS_PREFIX" >&2
	exit 1
}

cat >"$TOOLS_PREFIX/env.sh" <<EOF
export PATH="$VENV/bin:$TOOLS_PREFIX/bin:/opt/rh/gcc-toolset-14/root/usr/bin:\$PATH"
export PKG_CONFIG_PATH="$TOOLS_PREFIX/lib/pkgconfig:$TOOLS_PREFIX/lib64/pkgconfig\${PKG_CONFIG_PATH:+:\$PKG_CONFIG_PATH}"
export CC=gcc
export CXX=g++
EOF

# GitHub Actions container jobs: make the toolchain and tools visible to the
# following steps.
if [ -n "${GITHUB_PATH:-}" ]; then
	{
		echo "$VENV/bin"
		echo "$TOOLS_PREFIX/bin"
		echo "/opt/rh/gcc-toolset-14/root/usr/bin"
	} >>"$GITHUB_PATH"
fi
if [ -n "${GITHUB_ENV:-}" ]; then
	# github.workspace in an env expression is the host path, so build the
	# bundle-deps path from the container's GITHUB_WORKSPACE here.
	workspace="${GITHUB_WORKSPACE:-$PWD}"
	{
		echo "PKG_CONFIG_PATH=$TOOLS_PREFIX/lib/pkgconfig:$TOOLS_PREFIX/lib64/pkgconfig:$workspace/bundle-deps/lib/pkgconfig:$workspace/bundle-deps/lib64/pkgconfig"
		echo "CC=gcc"
		echo "CXX=g++"
	} >>"$GITHUB_ENV"
fi

echo "==> Build tools ready in $TOOLS_PREFIX"
