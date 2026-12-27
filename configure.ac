AC_INIT([portty],
        m4_esyscmd_s([cat version 2>/dev/null || echo "0.0.0-unknown"]))
AC_CONFIG_AUX_DIR([build-aux])
AC_CONFIG_MACRO_DIRS([m4])
AM_INIT_AUTOMAKE([1.14 foreign subdir-objects -Wall -Werror])
AM_SILENT_RULES([yes])
AC_CANONICAL_HOST

dnl Recompute the version at configure time so a rebuild after new commits
dnl picks up the current version without needing to re-run autoreconf. Falls
dnl back to PACKAGE_VERSION (set at autoreconf time via m4_esyscmd_s above)
dnl for tarball builds where build-aux/git-version.sh has nothing to read.
PORTTY_VERSION=`"$srcdir/build-aux/git-version.sh" "$srcdir" 2>/dev/null`
AS_IF([test -z "$PORTTY_VERSION"],
      [PORTTY_VERSION="$PACKAGE_VERSION"])
AC_SUBST([PORTTY_VERSION])
AC_MSG_NOTICE([portty version: $PORTTY_VERSION])

dnl Derive the automake VERSION (and thus the dist tarball name and the
dnl PACKAGE_VERSION/VERSION macros in config.h) from the version recomputed
dnl above, not the one baked into configure by autoreconf.  Without this,
dnl `make dist` after a tag still names the tarball with the autoreconf-time
dnl version, so shipping a new release requires re-running autogen.sh.
PACKAGE_VERSION="$PORTTY_VERSION"
VERSION="$PORTTY_VERSION"

# Check for programs
user_cflags="$CFLAGS"
AC_PROG_CC
AM_PROG_AR
LT_INIT([dlopen])
AC_PROG_INSTALL
AC_PROG_MAKE_SET

# glslangValidator is only needed to regenerate the committed GPU glyph-shader
# header (src/shaders/glyph_coverage_frag_spv.h) after editing the .glsl via
# `make regen-shaders`. Normal builds compile the committed header, so this is
# an optional maintainer tool, not a build dependency.
AC_PATH_PROG([GLSLANGVALIDATOR], [glslangValidator])
AM_CONDITIONAL([HAVE_GLSLANGVALIDATOR], [test -n "$GLSLANGVALIDATOR"])

# Detect cross-compilation target
case "$host_os" in
  mingw*|msys*) host_windows=yes; host_macos=no ;;
  darwin*)      host_windows=no;  host_macos=yes ;;
  *)            host_windows=no;  host_macos=no ;;
esac
AM_CONDITIONAL([HOST_WINDOWS], [test "x$host_windows" = "xyes"])
AM_CONDITIONAL([HOST_MACOS], [test "x$host_macos" = "xyes"])

# ConPTY bundle. The pinned Microsoft.Windows.Console.ConPTY package is the
# source of truth in data/conpty/conpty.lock, shared with coffer; the
# per-architecture binaries are fetched, never committed. A Windows build
# fetches its own architecture at configure time, while release tarballs carry
# all of them (see the dist-hook in Makefile.am) so they build offline.
CONPTY_ARCH=
CONPTY_VERSION=
if test "x$host_windows" = "xyes"; then
  case "$host_cpu" in
    x86_64|amd64)  CONPTY_ARCH=x64 ;;
    aarch64|arm64) CONPTY_ARCH=arm64 ;;
    i?86)          CONPTY_ARCH=x86 ;;
    *) AC_MSG_ERROR([unsupported Windows host CPU for ConPTY: $host_cpu]) ;;
  esac

  if test -f "$srcdir/data/conpty/conpty.lock"; then
    . "$srcdir/data/conpty/conpty.lock"
  fi

  if test ! -f "$srcdir/data/conpty/$CONPTY_ARCH/conpty.dll" || \
     test ! -f "$srcdir/data/conpty/$CONPTY_ARCH/OpenConsole.exe"; then
    AC_MSG_NOTICE([ConPTY bundle missing for $CONPTY_ARCH; running scripts/fetch_conpty.sh])
    if ! sh "$srcdir/scripts/fetch_conpty.sh" --arch "$CONPTY_ARCH"; then
      AC_MSG_ERROR([failed to fetch the ConPTY bundle; install unzip/bsdtar/7z/python or run scripts/fetch_conpty.sh manually])
    fi
  fi

  if test "n$CONPTY_VERSION" != "n"; then
    AC_DEFINE_UNQUOTED([PORTTY_CONPTY_VERSION], ["$CONPTY_VERSION"],
      [Pinned Microsoft.Windows.Console.ConPTY version])
  fi
fi
AC_SUBST([CONPTY_ARCH])
AC_SUBST([CONPTY_VERSION])

# Windows resource compiler (windres) for embedding the app icon in the .exe.
# Automake recognizes the RC variable and auto-generates .rc → .o build rules.
AC_CHECK_TOOL([RC], [windres], [])
AM_CONDITIONAL([HAVE_RC], [test -n "$RC" && test "x$host_windows" = "xyes"])

# dlopen support and threads (POSIX only)
if test "x$host_windows" = "xno"; then
  AC_SEARCH_LIBS([dlopen], [dl])
  AC_SEARCH_LIBS([pthread_create], [pthread])
fi

# Build mode selection (--enable-release > --enable-debug > default ASan)
AC_ARG_ENABLE([debug],
  [AS_HELP_STRING([--enable-debug],
    [unsanitized debug build (-O0 -g3, no ASan)])],
  [enable_debug=$enableval],
  [enable_debug=no])

AC_ARG_ENABLE([release],
  [AS_HELP_STRING([--enable-release],
    [optimized release build (-O3 -DNDEBUG)])],
  [enable_release=$enableval],
  [enable_release=no])

dnl Bundle mode is for the distributed binaries: it links the libraries whose
dnl licenses permit static linking and whose exact version a target system
dnl cannot be relied on to provide, leaving only the system contract (glibc,
dnl the GPU driver and display stack, fontconfig's data files, and the C
dnl runtime on macOS) dynamic. See CONTRIBUTING.md.
AC_ARG_ENABLE([bundle],
  [AS_HELP_STRING([--enable-bundle],
    [statically link SDL3, ThorVG, FreeType, HarfBuzz, libpng and coffer for a self-contained bundle])],
  [enable_bundle=$enableval],
  [enable_bundle=no])

if test "x$enable_release" = "xyes"; then
  CFLAGS="-O3 -DNDEBUG"
  AC_MSG_NOTICE([Release mode: CFLAGS set to -O3 -DNDEBUG])
elif test "x$enable_debug" = "xyes"; then
  CFLAGS="-O0 -g3"
  AC_MSG_NOTICE([Debug mode: CFLAGS set to -O0 -g3])
elif test "x$user_cflags" = "x"; then
  dnl ASan/UBSan is not available on Windows/MinGW. Fall back to
  dnl unsanitized debug when cross-compiling or building natively on
  dnl Windows (MinGW does not ship libasan/libubsan).
  if test "x$host_windows" = "xyes"; then
    CFLAGS="-O1 -g3 -fno-omit-frame-pointer -fno-common"
    AC_MSG_NOTICE([Debug mode (no ASan on Windows): CFLAGS=$CFLAGS])
  else
    CFLAGS="-O1 -g3 -fno-omit-frame-pointer -fno-common -fsanitize=address,undefined -fno-sanitize-recover=undefined"
    LDFLAGS="-fsanitize=address,undefined $LDFLAGS"
    AC_MSG_NOTICE([ASan+UBSan mode (default): CFLAGS=$CFLAGS])
  fi
fi

# PORTTY_HARDEN_HEAP — install the hardened CfrAllocator wrapper that
# catches heap corruption at the corrupting allocation rather than at
# the next unrelated calloc. Auto-on under --enable-debug or when the
# user has passed -fsanitize=address (the wrapper layers usefully with
# ASan and is cheap), off in plain release builds.
have_hardened_heap=no
if test "x$enable_debug" = "xyes"; then
  have_hardened_heap=yes
fi
case "$CFLAGS" in
  *-fsanitize=address*) have_hardened_heap=yes ;;
esac
if test "x$have_hardened_heap" = "xyes"; then
  AC_DEFINE([PORTTY_HARDEN_HEAP], [1],
            [Wrap the cfr allocator with magic + canary + poison-on-free])
  AC_MSG_NOTICE([Hardened heap allocator enabled (catches UAF / overflow at the source)])
fi

# Backend selection (SDL3 is the default).
AC_ARG_WITH([backend],
  [AS_HELP_STRING([--with-backend=sdl3],
    [Windowing+GPU backend @<:@default=sdl3@:>@])],
  [portty_backend="$withval"],
  [portty_backend="sdl3"])

AS_CASE([$portty_backend],
  [sdl3], [
    dnl 3.4.0 for SDL_GetGPURendererDevice and SDL_GPURenderState, which the
    dnl glyph-curve and Lottie sRGB8 decode shaders ride.
    PKG_CHECK_MODULES([SDL3], [sdl3 >= 3.4.0])
    AC_DEFINE([PORTTY_BACKEND_SDL3], [1], [Use SDL3 backend])
  ],
  [AC_MSG_ERROR([Unknown backend: $portty_backend])])

AM_CONDITIONAL([BACKEND_SDL3], [test "x$portty_backend" = xsdl3])
AC_SUBST([portty_backend])

# Native input beyond SDL3 (docs/native-input.md). Wayland keeps the pointer
# grabbed to the surface that took the press, so the button release is
# delivered even when the pointer is outside the window — but SDL drops it and
# fabricates a release instead, so the drag never ends. With wayland-client
# headers we can follow wl_pointer.button ourselves. The library is loaded at
# runtime with SDL_LoadObject (the same SONAME SDL's Wayland driver opens), so
# there is no link-time dependency and X11-only systems never load it.
# Optional: without headers, or when the runtime load fails, portty falls
# back to SDL's button state, as on every other platform.
have_wayland_client=no
AS_IF([test "x$host_windows" = "xno" && test "x$host_macos" = "xno"], [
  PKG_CHECK_MODULES([WAYLAND_CLIENT], [wayland-client], [
    have_wayland_client=yes
    AC_DEFINE([PORTTY_HAVE_WAYLAND_CLIENT], [1],
              [Define when the native input module talks to Wayland directly])
  ], [
    AC_MSG_NOTICE([wayland-client headers not found — native Wayland pointer input disabled])
  ])
])
AM_CONDITIONAL([HAVE_WAYLAND_CLIENT], [test "x$have_wayland_client" = "xyes"])

# The QOI single-header library (used by the frame recorder's qoi_writer.c)
# lives in third_party/qoi/qoi.h. It is fetched by scripts/fetch-qoi.sh and
# is required by both backends. Auto-fetch it at configure time if missing
# so a fresh checkout builds without a manual fetch step; the header is
# gitignored but listed in EXTRA_DIST, so a release tarball already carries
# it and configure there never needs the network.
AS_IF([test ! -f "$srcdir/third_party/qoi/qoi.h"],
  [AC_MSG_NOTICE([QOI header not found, fetching via scripts/fetch-qoi.sh])
   AS_IF([$srcdir/scripts/fetch-qoi.sh "$srcdir/third_party/qoi"],
     [AC_MSG_NOTICE([QOI header fetched successfully])],
     [AC_MSG_ERROR([Failed to fetch QOI header. Run scripts/fetch-qoi.sh manually or check network access.])])])

if test "x$host_windows" = "xno" && test "x$host_macos" = "xno"; then
  PKG_CHECK_MODULES([FONTCONFIG], [fontconfig])
fi
PKG_CHECK_MODULES([FREETYPE], [freetype2])
PKG_CHECK_MODULES([HARFBUZZ], [harfbuzz >= 2.0])
PKG_CHECK_MODULES([LIBPNG], [libpng])
dnl 0.21.0 splits image damage from grid damage (CfrCallbacks.image_damage);
dnl 0.23.0 adds the printable-key and full-modifier key entry points;
dnl 0.24.0 encodes all five kitty keyboard enhancements, including the
dnl associated text and the tagged release the backend forwards;
dnl 0.25.0 folds a shifted non-letter through the legacy ctrl table;
dnl 0.26.0 adds the OSC 5522 clipboard read callbacks, mode and paste event;
dnl 0.26.1 replaces aborted UTF-8 prefixes with U+FFFD at the point they abort;
dnl 0.26.2 computes script wait deadlines in 64-bit nanoseconds, not double
dnl seconds, and shares the ConPTY 1.25.261218001 pin;
dnl 0.26.3 advertises direct 24-bit color in terminfo (RGB, colors#0x1000000,
dnl CO#0x100, custom setaf/setab) and drops the coffer-vty-256color alias;
dnl 0.26.4 reduces image-upload and parser-string overhead.
PKG_CHECK_MODULES([COFFER], [coffer >= 0.26.4])

dnl Lottie vector rasterization belongs to the host. coffer supplies the
dnl JSON, frame and placement; portty rasterizes it with ThorVG's CPU canvas.
AC_ARG_ENABLE([lottie],
  [AS_HELP_STRING([--disable-lottie],
    [build without ThorVG Lottie rasterization])],
  [enable_lottie="$enableval"],
  [enable_lottie=auto])
HAVE_THORVG=no
AS_IF([test "x$enable_lottie" != xno], [
  PKG_CHECK_MODULES([THORVG], [thorvg-1 >= 1.0], [
    HAVE_THORVG=yes
    AC_DEFINE([HAVE_THORVG], [1], [Define when ThorVG software rasterization is available])
  ], [
    AS_IF([test "x$enable_lottie" = xyes], [
      AC_MSG_ERROR([Lottie was explicitly requested but thorvg-1 >= 1.0 was not found])
    ])
    AC_MSG_NOTICE([thorvg-1 not found — Lottie rasterization disabled])
  ])
])
AM_CONDITIONAL([HAVE_THORVG], [test "x$HAVE_THORVG" = xyes])
AC_SUBST([HAVE_THORVG])

DEP_SDL3_VER=$($PKG_CONFIG --modversion sdl3 2>/dev/null || echo "unknown")
AC_DEFINE_UNQUOTED([DEP_SDL3_VERSION], ["$DEP_SDL3_VER"], [SDL3 version])

# Capture dependency versions and build info for --help output
BUILD_CC_VERSION=$($CC --version 2>/dev/null | head -1 || echo "$CC")
AC_DEFINE_UNQUOTED([BUILD_CC], ["$BUILD_CC_VERSION"], [C compiler version string])
DEP_FREETYPE_VER=$($PKG_CONFIG --modversion freetype2 2>/dev/null || echo "unknown")
AC_DEFINE_UNQUOTED([DEP_FREETYPE_VERSION], ["$DEP_FREETYPE_VER"], [FreeType version])
DEP_HARFBUZZ_VER=$($PKG_CONFIG --modversion harfbuzz 2>/dev/null || echo "unknown")
AC_DEFINE_UNQUOTED([DEP_HARFBUZZ_VERSION], ["$DEP_HARFBUZZ_VER"], [HarfBuzz version])
DEP_LIBPNG_VER=$($PKG_CONFIG --modversion libpng 2>/dev/null || echo "unknown")
AC_DEFINE_UNQUOTED([DEP_LIBPNG_VERSION], ["$DEP_LIBPNG_VER"], [libpng version])
DEP_COFFER_VER=$($PKG_CONFIG --modversion coffer 2>/dev/null || echo "unknown")
AC_DEFINE_UNQUOTED([DEP_COFFER_VERSION], ["$DEP_COFFER_VER"], [coffer version])
if test "x$host_windows" = "xno" && test "x$host_macos" = "xno"; then
  DEP_FONTCONFIG_VER=$($PKG_CONFIG --modversion fontconfig 2>/dev/null || echo "unknown")
  AC_DEFINE_UNQUOTED([DEP_FONTCONFIG_VERSION], ["$DEP_FONTCONFIG_VER"], [Fontconfig version])
fi

# Bundle mode: swap the pkg-config libraries that travel with the bundle for
# their static archives. Fontconfig, wayland-client (which shares its
# libwayland objects with the copy SDL dlopens) and the platform libraries stay
# dynamic; glibc is never linked statically.
PORTTY_BUNDLE_LIBS=
WINPTHREAD_LIBS="-lwinpthread"
AM_CONDITIONAL([BUNDLE], [test "x$enable_bundle" = "xyes"])
if test "x$enable_bundle" = "xyes"; then
  AC_MSG_NOTICE([Bundle mode: static linking for SDL3, ThorVG, FreeType, HarfBuzz, libpng and coffer])

  dnl Rewrite a module's LIBS to reference static archives by absolute path.
  dnl Only archives found in the package's own libdir (or a -L it reports)
  dnl are swapped; system libraries such as -lm, -lpthread and -ldl stay
  dnl dynamic because glibc's static variants are not part of the contract.
  portty_bundle_pkg() {
    portty_pkg="$1"
    portty_module="$2"
    portty_search=""
    portty_libdir=`$PKG_CONFIG --variable=libdir "$portty_pkg" 2>/dev/null || true`
    portty_prefix=`$PKG_CONFIG --variable=prefix "$portty_pkg" 2>/dev/null || true`
    test -n "$portty_libdir" && portty_search="$portty_search $portty_libdir"
    test -n "$portty_prefix" && portty_search="$portty_search $portty_prefix/lib $portty_prefix/lib64"
    poflag_l=`$PKG_CONFIG --libs-only-L "$portty_pkg" 2>/dev/null || true`
    for potoken in $poflag_l; do
      case "$potoken" in
        -L*) portty_search="$portty_search ${potoken#-L}" ;;
      esac
    done
    portty_libs=`$PKG_CONFIG --static --libs "$portty_pkg" 2>/dev/null` || \
      AC_MSG_ERROR([--enable-bundle: pkg-config cannot report static libraries for $portty_pkg])
    portty_out=""
    portty_static_found=0
    for potoken in $portty_libs; do
      case "$potoken" in
        -l*)
          portty_name=${potoken#-l}
          portty_archive=""
          for portty_dir in $portty_search; do
            if test -f "$portty_dir/lib$portty_name.a"; then
              portty_archive="$portty_dir/lib$portty_name.a"
              break
            fi
          done
          if test -n "$portty_archive"; then
            portty_out="$portty_out $portty_archive"
            portty_static_found=1
          else
            portty_out="$portty_out $potoken"
          fi
          ;;
        *)
          portty_out="$portty_out $potoken"
          ;;
      esac
    done
    if test "$portty_static_found" = 0; then
      AC_MSG_ERROR([--enable-bundle: no static archive found for $portty_pkg (build it with static support and point PKG_CONFIG_PATH at that prefix)])
    fi
    AC_MSG_NOTICE([bundle: $portty_pkg ->$portty_out])
    eval "${portty_module}_LIBS=\"\$portty_out\""
  }

  portty_bundle_pkg sdl3 SDL3
  portty_bundle_pkg freetype2 FREETYPE
  portty_bundle_pkg harfbuzz HARFBUZZ
  portty_bundle_pkg libpng LIBPNG
  portty_bundle_pkg coffer COFFER
  if test "x$HAVE_THORVG" = "xyes"; then
    portty_bundle_pkg thorvg-1 THORVG
    dnl The ThorVG C API marks symbols dllimport on Windows unless TVG_STATIC
    dnl is defined; the bundle links the static archive.
    THORVG_CFLAGS="$THORVG_CFLAGS -DTVG_STATIC"
  fi

  if test "x$host_macos" = "xyes"; then
    dnl ThorVG/HarfBuzz are C++ inside their C APIs; macOS links the system
    dnl libc++ (part of the OS contract), so name it explicitly because the
    dnl C compiler driver does not add it for a C main.
    PORTTY_BUNDLE_LIBS="-lc++"
  elif test "x$host_windows" = "xyes"; then
    dnl MinGW's libstdc++.a and libgcc.a travel inside the exe. Resolve the
    dnl archive paths rather than using -lstdc++, which would pick the
    dll import library when both exist.
    portty_libstdcpp=`$CC -print-file-name=libstdc++.a 2>/dev/null || true`
    portty_winpthread=`$CC -print-file-name=libwinpthread.a 2>/dev/null || true`
    if test -z "$portty_libstdcpp" || test ! -f "$portty_libstdcpp"; then
      AC_MSG_ERROR([--enable-bundle needs a static libstdc++ (libstdc++.a) from the MinGW toolchain])
    fi
    if test -z "$portty_winpthread" || test ! -f "$portty_winpthread"; then
      portty_ccpath=`command -v "$CC" 2>/dev/null || true`
      if test -n "$portty_ccpath"; then
        portty_ccdir=`dirname "$portty_ccpath"`
        for portty_candidate in \
          "$portty_ccdir/../lib/libwinpthread.a" \
          "$portty_ccdir/../x86_64-w64-mingw32/lib/libwinpthread.a" \
          "$portty_ccdir"/../lib/gcc/x86_64-w64-mingw32/*/libwinpthread.a; do
          if test -f "$portty_candidate"; then
            portty_winpthread="$portty_candidate"
            break
          fi
        done
      fi
    fi
    if test -z "$portty_winpthread" || test ! -f "$portty_winpthread"; then
      AC_MSG_ERROR([--enable-bundle needs a static libwinpthread (libwinpthread.a) from the MinGW toolchain])
    fi
    AC_MSG_NOTICE([bundle: libstdc++ -> $portty_libstdcpp])
    AC_MSG_NOTICE([bundle: libwinpthread -> $portty_winpthread])
    PORTTY_BUNDLE_LIBS="$portty_libstdcpp -static-libgcc"
    WINPTHREAD_LIBS="$portty_winpthread"
    AC_MSG_CHECKING([whether $CC links $portty_libstdcpp statically])
    portty_save_libs="$LIBS"
    LIBS="$LIBS $PORTTY_BUNDLE_LIBS"
    AC_LINK_IFELSE([AC_LANG_PROGRAM([], [])],
      [AC_MSG_RESULT([yes])],
      [AC_MSG_RESULT([no])
       AC_MSG_ERROR([--enable-bundle cannot link libstdc++ statically])])
    LIBS="$portty_save_libs"
  else
    dnl ThorVG/HarfBuzz are C++ inside their C APIs; link the C++ runtime
    dnl statically so the bundle does not need the build host's libstdc++ ABI.
    dnl Resolve the archive path rather than using -lstdc++: a shared
    dnl libstdc++.so in the default search path would otherwise win when
    dnl libstdc++.a is missing.
    portty_libstdcpp=`$CC -print-file-name=libstdc++.a 2>/dev/null || true`
    case "$portty_libstdcpp" in
      /*) ;;
      *) portty_libstdcpp="" ;;
    esac
    if test -z "$portty_libstdcpp" || test ! -f "$portty_libstdcpp"; then
      AC_MSG_ERROR([--enable-bundle needs a static libstdc++ (install libstdc++-static on Fedora, or libstdc++-dev on Debian/Ubuntu)])
    fi
    AC_MSG_NOTICE([bundle: libstdc++ -> $portty_libstdcpp])
    PORTTY_BUNDLE_LIBS="$portty_libstdcpp -static-libgcc"
    AC_MSG_CHECKING([whether $CC links $portty_libstdcpp statically])
    portty_save_libs="$LIBS"
    LIBS="$LIBS $PORTTY_BUNDLE_LIBS"
    AC_LINK_IFELSE([AC_LANG_PROGRAM([], [])],
      [AC_MSG_RESULT([yes])],
      [AC_MSG_RESULT([no])
       AC_MSG_ERROR([--enable-bundle cannot link libstdc++ statically])])
    LIBS="$portty_save_libs"
  fi

  if test "x$host_windows" = "xno" && test "x$host_macos" = "xno"; then
    dnl Do not export symbols from the static archives: system fontconfig may
    dnl load its own libfreetype, and the two copies must not interpose.
    LDFLAGS="$LDFLAGS -Wl,--exclude-libs,ALL"
  fi
fi
AC_SUBST([PORTTY_BUNDLE_LIBS])
AC_SUBST([WINPTHREAD_LIBS])

# Generate config.h header
AC_CONFIG_HEADERS([config.h])
dnl PORTTY_VERSION is intentionally NOT defined in config.h.
dnl src/Makefile.am regenerates src/portty_version.h on every `make` so the
dnl version reflects the current git HEAD without needing reconfigure.

# Check for header files
AC_CHECK_HEADERS([stdio.h stdlib.h string.h])

# Check for functions
AC_CHECK_FUNCS([memset])

# Configuration files
AC_CONFIG_FILES([
Makefile
src/Makefile
data/Makefile
tests/Makefile
])

AC_OUTPUT
