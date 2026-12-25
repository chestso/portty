#!/bin/sh
# build-bundle-deps.sh — build the static third-party libraries for a portable
# bundle.
#
# --enable-bundle needs static archives for SDL3, ThorVG, FreeType, HarfBuzz,
# libpng (and coffer, which is always a static library). Distro packages often
# ship neither the right versions nor any .a files, so the bundle job builds
# them from pinned sources into one prefix. Only archives are installed: a
# stray .so in the prefix would win over its .a at link time.
#
# Works on Linux, macOS and Windows (MSYS2/UCRT64). Fontconfig, the display
# stack, the GPU driver and the platform frameworks/runtime stay system
# libraries (see --enable-bundle in configure.ac).
#
# Usage: scripts/build-bundle-deps.sh --prefix DIR [--work DIR] [--jobs N]
#
# After this, build coffer into the same prefix and configure portty with:
#   PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig:$PREFIX/lib64/pkgconfig" \
#     ../configure --enable-release --enable-bundle

set -eu

ZLIB_VERSION="1.3.2"
LIBPNG_VERSION="1.6.58"
FREETYPE_VERSION="2.14.3"
HARFBUZZ_VERSION="11.5.1"
SDL3_VERSION="3.4.22"
THORVG_VERSION="1.0.6"

usage() {
	echo "Usage: $0 --prefix DIR [--work DIR] [--jobs N]" >&2
	exit 2
}

PREFIX=""
WORK=""
JOBS=""
while [ $# -gt 0 ]; do
	case "$1" in
	--prefix)
		[ $# -ge 2 ] || usage
		PREFIX="$2"
		shift 2
		;;
	--work)
		[ $# -ge 2 ] || usage
		WORK="$2"
		shift 2
		;;
	--jobs)
		[ $# -ge 2 ] || usage
		JOBS="$2"
		shift 2
		;;
	-h | --help) usage ;;
	*)
		echo "ERROR: unknown argument: $1" >&2
		usage
		;;
	esac
done

[ -n "$PREFIX" ] || usage
if [ -z "$JOBS" ]; then
	if command -v nproc >/dev/null 2>&1; then
		JOBS="$(nproc)"
	else
		JOBS="4"
	fi
fi
if [ -z "$WORK" ]; then
	WORK="$(mktemp -d "${TMPDIR:-/tmp}/portty-bundle-deps.XXXXXX")"
fi
mkdir -p "$PREFIX" "$WORK"
PREFIX="$(cd "$PREFIX" && pwd)"
WORK="$(cd "$WORK" && pwd)"

case "$(uname -s)" in
Darwin) BUNDLE_OS=macos ;;
MINGW* | MSYS* | CYGWIN*) BUNDLE_OS=windows ;;
*) BUNDLE_OS=linux ;;
esac

tools="curl tar make pkg-config ninja cmake git"
if [ "$BUNDLE_OS" != "windows" ]; then
	tools="$tools meson"
fi
for tool in $tools; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "ERROR: $tool is required to build the bundle dependencies" >&2
		exit 1
	fi
done
if [ "$BUNDLE_OS" = "windows" ]; then
	python3 -c 'import mesonbuild' >/dev/null 2>&1 || {
		echo "ERROR: meson is required in the MinGW Python (pip install meson)" >&2
		exit 1
	}
fi

run_meson() {
	if [ "$BUNDLE_OS" = "windows" ]; then
		python3 -m mesonbuild.mesonmain "$@"
	else
		meson "$@"
	fi
}

# Position-independent objects: portty is linked as a PIE on most distros.
if [ "$BUNDLE_OS" = "windows" ]; then
	CFLAGS="-O2"
	CXXFLAGS="-O2"
else
	CFLAGS="-O2 -fPIC"
	CXXFLAGS="-O2 -fPIC"
fi
CC="${CC:-gcc}"
CXX="${CXX:-g++}"
export CC CXX CFLAGS CXXFLAGS
echo "==> Compiler: $("$CC" --version | head -n1)"

PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig:$PREFIX/lib64/pkgconfig:$PREFIX/share/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export PKG_CONFIG_PATH

fetch() {
	url="$1"
	dest="$2"
	if [ -f "$dest" ]; then
		echo "==> Using cached $(basename "$dest")"
		return
	fi
	echo "==> Fetching $url"
	curl -fsSL "$url" -o "$dest.part"
	mv "$dest.part" "$dest"
}

echo "==> Bundle dependency prefix: $PREFIX"
echo "==> Work directory: $WORK"
echo "==> Host: $BUNDLE_OS"

# ── zlib ────────────────────────────────────────────────────────────
fetch "https://github.com/madler/zlib/releases/download/v${ZLIB_VERSION}/zlib-${ZLIB_VERSION}.tar.gz" \
	"$WORK/zlib-${ZLIB_VERSION}.tar.gz"
[ -d "$WORK/zlib-${ZLIB_VERSION}" ] || tar -xf "$WORK/zlib-${ZLIB_VERSION}.tar.gz" -C "$WORK"
(
	cd "$WORK/zlib-${ZLIB_VERSION}"
	./configure --prefix="$PREFIX" --static
	make -j"$JOBS"
	make install
)

# ── libpng ──────────────────────────────────────────────────────────
fetch "https://download.sourceforge.net/libpng/libpng-${LIBPNG_VERSION}.tar.xz" \
	"$WORK/libpng-${LIBPNG_VERSION}.tar.xz"
[ -d "$WORK/libpng-${LIBPNG_VERSION}" ] || tar -xf "$WORK/libpng-${LIBPNG_VERSION}.tar.xz" -C "$WORK"
(
	cd "$WORK/libpng-${LIBPNG_VERSION}"
	CPPFLAGS="-I$PREFIX/include" LDFLAGS="-L$PREFIX/lib" \
		./configure --prefix="$PREFIX" --enable-static --disable-shared
	make -j"$JOBS"
	make install
)

# ── FreeType ────────────────────────────────────────────────────────
# PNG and zlib stay enabled: portty renders bitmap color fonts (sbix/CBDT,
# Noto Color Emoji) through FreeType's PNG path. bzip2, Brotli and HarfBuzz
# are optional codecs/features FreeType can leave out.
fetch "https://download.savannah.gnu.org/releases/freetype/freetype-${FREETYPE_VERSION}.tar.xz" \
	"$WORK/freetype-${FREETYPE_VERSION}.tar.xz"
[ -d "$WORK/freetype-${FREETYPE_VERSION}" ] || tar -xf "$WORK/freetype-${FREETYPE_VERSION}.tar.xz" -C "$WORK"
(
	cd "$WORK/freetype-${FREETYPE_VERSION}"
	CPPFLAGS="-I$PREFIX/include" LDFLAGS="-L$PREFIX/lib" \
		./configure --prefix="$PREFIX" --enable-static --disable-shared \
		--with-zlib=yes --with-png=yes \
		--without-bzip2 --without-harfbuzz --without-brotli
	make -j"$JOBS"
	make install
)

# ── HarfBuzz (minimal: FreeType shaping only) ───────────────────────
fetch "https://github.com/harfbuzz/harfbuzz/releases/download/${HARFBUZZ_VERSION}/harfbuzz-${HARFBUZZ_VERSION}.tar.xz" \
	"$WORK/harfbuzz-${HARFBUZZ_VERSION}.tar.xz"
[ -d "$WORK/harfbuzz-${HARFBUZZ_VERSION}" ] || tar -xf "$WORK/harfbuzz-${HARFBUZZ_VERSION}.tar.xz" -C "$WORK"
rm -rf "$WORK/harfbuzz-build"
run_meson setup "$WORK/harfbuzz-build" "$WORK/harfbuzz-${HARFBUZZ_VERSION}" \
	--prefix="$PREFIX" --libdir=lib --buildtype=release --default-library=static \
	--wrap-mode=nodownload \
	-Dfreetype=enabled -Dglib=disabled -Dgobject=disabled -Dcairo=disabled \
	-Dchafa=disabled -Dicu=disabled -Dgraphite2=disabled \
	-Dtests=disabled -Dbenchmark=disabled -Ddocs=disabled \
	-Dutilities=disabled -Dintrospection=disabled -Dfontations=disabled
ninja -C "$WORK/harfbuzz-build" -j "$JOBS"
ninja -C "$WORK/harfbuzz-build" install

# ── SDL3 (static library; its own dlopen deps stay shared) ──────────
fetch "https://github.com/libsdl-org/SDL/releases/download/release-${SDL3_VERSION}/SDL3-${SDL3_VERSION}.tar.gz" \
	"$WORK/SDL3-${SDL3_VERSION}.tar.gz"
[ -d "$WORK/SDL3-${SDL3_VERSION}" ] || tar -xf "$WORK/SDL3-${SDL3_VERSION}.tar.gz" -C "$WORK"
rm -rf "$WORK/sdl3-build"
sdl3_extra=""
if [ "$BUNDLE_OS" = "linux" ]; then
	# Keep SDL's display stack dlopened: no display library may enter the
	# static archive's pkg-config link line or the bundle would gain a NEEDED
	# entry (and Wayland would stop sharing one instance with native input).
	sdl3_extra="-DSDL_X11_XSCRNSAVER=OFF -DSDL_X11_XTEST=OFF \
		-DSDL_DEPS_SHARED=ON -DSDL_WAYLAND=ON -DSDL_WAYLAND_SHARED=ON \
		-DSDL_X11=ON -DSDL_X11_SHARED=ON \
		-DSDL_WAYLAND_LIBDECOR=ON -DSDL_WAYLAND_LIBDECOR_SHARED=ON \
		-DSDL_DBUS=ON -DSDL_IBUS=ON"
fi
cmake -G Ninja -S "$WORK/SDL3-${SDL3_VERSION}" -B "$WORK/sdl3-build" \
	-DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
	-DCMAKE_BUILD_TYPE=Release \
	-DCMAKE_POSITION_INDEPENDENT_CODE=ON \
	-DSDL_SHARED=OFF -DSDL_STATIC=ON \
	-DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_INSTALL_TESTS=OFF \
	-DSDL_EXAMPLES=OFF -DSDL_INSTALL_DOCS=OFF \
	-DSDL_AUDIO=OFF -DSDL_JOYSTICK=OFF -DSDL_HAPTIC=OFF \
	-DSDL_HIDAPI=OFF -DSDL_CAMERA=OFF -DSDL_SENSOR=OFF \
	-DSDL_POWER=OFF -DSDL_DIALOG=OFF -DSDL_TRAY=OFF \
	-DSDL_NOTIFICATION=OFF $sdl3_extra
cmake --build "$WORK/sdl3-build" --parallel "$JOBS"
cmake --install "$WORK/sdl3-build"
if [ "$BUNDLE_OS" = "linux" ]; then
	for tok in $(pkg-config --static --libs sdl3); do
		case "$tok" in
		-lwayland* | -lX* | -ldecor* | -lxkbcommon*)
			echo "ERROR: static SDL3's pkg-config libs pull in display library $tok (SDL_WAYLAND_SHARED/SDL_X11_SHARED failed)" >&2
			exit 1
			;;
		esac
	done
fi

# ── ThorVG (static C API with the Lottie loader, no OpenMP) ─────────
if [ ! -d "$WORK/thorvg" ]; then
	git clone --depth 1 --branch "v${THORVG_VERSION}" \
		https://github.com/thorvg/thorvg.git "$WORK/thorvg"
fi
rm -rf "$WORK/thorvg-build"
run_meson setup "$WORK/thorvg-build" "$WORK/thorvg" \
	--prefix="$PREFIX" --libdir=lib --buildtype=release --default-library=static \
	-Dbindings=capi -Dtests=false -Dloaders=lottie -Dextra=lottie_exp
ninja -C "$WORK/thorvg-build" -j "$JOBS"
ninja -C "$WORK/thorvg-build" install

# A shared object in the prefix would make the bundle non-static.
shared="$(find "$PREFIX/lib" "$PREFIX/lib64" -type f \( -name '*.so' -o -name '*.so.*' -o -name '*.dylib' -o -name '*.dll' \) 2>/dev/null || true)"
if [ -n "$shared" ]; then
	echo "ERROR: shared libraries were installed into the static prefix:" >&2
	printf '%s\n' "$shared" >&2
	exit 1
fi

echo "==> Static bundle dependencies installed under $PREFIX"
