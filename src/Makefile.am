# src/Makefile.am - Build rules for portty source files

# Regenerate portty_version.h on every `make` so the embedded version string
# tracks the current git HEAD (including a -dirty suffix when the working tree
# has uncommitted changes). The recipe always runs, but the file is only
# rewritten when the version actually changes — so dependent .o files stay
# cached when nothing changed.
#
# The three numeric fields exist for the Windows version QUAD
# (src/portty.rc builds FILEVERSION/PRODUCTVERSION from them), which is why
# each is reduced to digits: a tag with fewer components than X.Y.Z leaves a
# field empty, and `FILEVERSION 1,0,,0` is not a resource windres can compile.
# A component that is not plain digits (a suffix surviving the base split)
# contributes its digits and nothing else — never an unexpanded macro, never
# an empty one.
BUILT_SOURCES = portty_version.h
CLEANFILES = portty_version.h portty-resources.o porttyw-resources.o

.PHONY: portty_version_force regen-shaders regen-icon
portty_version.h: portty_version_force
	@v=`"$(top_srcdir)/build-aux/git-version.sh" "$(top_srcdir)" 2>/dev/null`; \
	test -n "$$v" || v="$(PORTTY_VERSION)"; \
	test -n "$$v" || v="unknown"; \
	base=`echo "$$v" | sed 's/-.*//'`; \
	field() { \
	  f=`echo "$$1" | cut -d. -f"$$2" | tr -cd '0-9'`; \
	  test -n "$$f" || f=0; \
	  echo "$$f"; \
	}; \
	major=`field "$$base" 1`; \
	minor=`field "$$base" 2`; \
	patch=`field "$$base" 3`; \
	printf '/*\n * portty — Build-generated version header.\n *\n * SPDX-License-Identifier: MIT\n * Copyright (c) 2026 Thomas Christensen\n */\n/* The numeric fields are the Windows version quad src/portty.rc embeds;\n * tests/test_version.c pins them against PORTTY_VERSION. */\n#ifndef PORTTY_VERSION_H\n#define PORTTY_VERSION_H\n#define PORTTY_VERSION "%s"\n#define PORTTY_VERSION_MAJOR %s\n#define PORTTY_VERSION_MINOR %s\n#define PORTTY_VERSION_PATCH %s\n#endif\n' "$$v" "$$major" "$$minor" "$$patch" > $@.tmp; \
	if cmp -s $@.tmp $@ 2>/dev/null; then \
	  rm -f $@.tmp; \
	else \
	  mv $@.tmp $@; \
	  echo "  GEN      $@ ($$v)"; \
	fi
portty_version_force:

bin_PROGRAMS = portty

if HOST_WINDOWS
# porttyw.exe — the windowed launcher: a GUI-subsystem binary that starts the
# console-subsystem portty.exe with the same command line and hides the console
# Windows creates for it. Explorer double-clicks, the Start Menu shortcut and
# portty.cmd point here; shells and scripts call portty.exe, where the console
# subsystem is what makes cmd wait and report a real exit status. It carries no
# application code, so it links nothing but Win32.
bin_PROGRAMS += porttyw
porttyw_SOURCES = porttyw.c
porttyw_CFLAGS = -Wall -Wextra
porttyw_LDADD = -lkernel32 -luser32 -lshell32 $(porttyw_resources)
porttyw_LDFLAGS = -mwindows
endif

# Platform-specific implementations
if HOST_WINDOWS
PTY_SOURCE = pty_w32.c
FONT_RESOLVE_SOURCE = font_resolve_w32.c
else !HOST_WINDOWS
PTY_SOURCE = pty.c
if HOST_MACOS
FONT_RESOLVE_SOURCE = font_resolve_ct.c
else
FONT_RESOLVE_SOURCE = font_resolve_fc.c
endif
endif

# Shared sources
PORTTY_COMMON_SRC = \
    portty_app.c \
    portty_panel.c portty_panel.h \
    term.c term_cfr.c \
    $(PTY_SOURCE) \
    $(FONT_RESOLVE_SOURCE) \
    font_resolve.c font.c font_ft.c \
    colr.c base64.c \
    png_writer.c png_reader.c qoi_writer.c \
    portty_conf.c diag.c dump.c pager.c timer.c path_compat.c os_compat.c display_info.c \
    shell_quote.c uri_list.c \
    paste_sanitize.c paste_sanitize.h \
    clip_policy.c clip_policy.h \
    term_colors.c term_colors.h \
    embedded_term.c embedded_term.h \
    portty_bug.c heap_harden.c \
    rend_common.c rend_boxdraw.c lottie_raster.c lottie_raster.h \
    portty_script.c portty_frame_rec.c portty_pace_trace.c frame_pacer.c present_hold.c

PORTTY_COMMON_CFLAGS = $(FREETYPE_CFLAGS) $(HARFBUZZ_CFLAGS) \
    $(LIBPNG_CFLAGS) $(COFFER_CFLAGS) $(THORVG_CFLAGS) \
    -I$(top_srcdir)/third_party/qoi
PORTTY_COMMON_LDADD = $(FREETYPE_LIBS) $(HARFBUZZ_LIBS) \
    $(LIBPNG_LIBS) $(COFFER_LIBS) $(THORVG_LIBS) $(PORTTY_BUNDLE_LIBS) -lm

portty_SOURCES = main.c $(PORTTY_COMMON_SRC) \
    backend_sdl3.c rend_sdl3.c rend_sdl3_atlas.c \
    rend_sdl3_shader.c rend_sdl3_upload.c \
    $(NATIVE_INPUT_SOURCE) native_input.h
portty_CFLAGS = $(PORTTY_COMMON_CFLAGS) $(SDL3_CFLAGS) \
    -DPORTTY_DATADIR='"$(datadir)"' -Wall -Wextra
portty_LDADD = $(PORTTY_COMMON_LDADD) $(SDL3_LIBS)

if HAVE_RC
portty_resources = portty-resources.o
porttyw_resources = porttyw-resources.o
else
portty_resources =
porttyw_resources =
endif

portty_LDADD += $(portty_resources)

# Fontconfig is Linux-only (not on macOS or Windows)
if !HOST_WINDOWS
if !HOST_MACOS
PORTTY_COMMON_CFLAGS += $(FONTCONFIG_CFLAGS)
PORTTY_COMMON_LDADD += $(FONTCONFIG_LIBS)
PORTTY_COMMON_LDADD += -lutil
endif
endif

# Native input beyond SDL3 (docs/native-input.md). Wayland is the one platform
# where SDL cannot report a drag's button release, so the module talks to the
# compositor directly; everywhere else a stub is enough. The Wayland client
# library is looked up at runtime through SDL_LoadObject; only the headers
# come from pkg-config, so there is no link dependency on libwayland-client.
if HAVE_WAYLAND_CLIENT
NATIVE_INPUT_SOURCE = native_input_wayland.c native_input_wayland_dyn.c
portty_CFLAGS += $(WAYLAND_CLIENT_CFLAGS)
else
NATIVE_INPUT_SOURCE = native_input_none.c
endif

# GPU shaders. The compiled SPIR-V is committed as a C header
# (shaders/*_frag_spv.h, generated by build-aux/bin2c.sh), so glslang is NOT a
# build dependency — the normal build just compiles the headers. After editing
# a .glsl, run `make regen-shaders` (needs glslangValidator) to refresh the
# committed header, then commit it.
EXTRA_DIST = native_input_wayland.c native_input_wayland_dyn.c \
    native_input_wayland_dyn.h native_input_none.c \
    shaders/glyph_coverage.frag.glsl shaders/glyph_coverage_frag_spv.h \
    shaders/srgb8_decode.frag.glsl shaders/srgb8_decode_frag_spv.h \
    portty.rc portty_icon_png.h portty_logo_png.h porttyw.c \
    backend_sdl3.h base64.h common.h diag.h display_info.h \
    dump.h \
    embedded_term.h \
    font_ft.h font_ft_internal.h font.h font_resolve_ct.h font_resolve_fc.h \
    font_resolve.h font_resolve_w32.h heap_harden.h os_compat.h pager.h \
    path_compat.h png_reader.h png_writer.h qoi_writer.h portty_app.h \
    portty_appmodel.h portty_backend.h \
    portty_bug.h portty_conf.h portty_script.h portty_frame_rec.h portty_pace_trace.h frame_pacer.h present_hold.h portty_pty.h \
    rend_common.h rend_sdl3_atlas.h rend_sdl3.h rend_sdl3_shader.h \
    rend_sdl3_upload.h \
    shell_quote.h \
    paste_sanitize.h \
    uri_list.h \
    clip_policy.h \
    term_cfr.h term.h term_colors.h timer.h \
    portty_panel.h

if HAVE_GLSLANGVALIDATOR
regen-shaders:
	@$(MKDIR_P) shaders
	$(GLSLANGVALIDATOR) -V -S frag \
	    $(srcdir)/shaders/glyph_coverage.frag.glsl \
	    -o shaders/glyph_coverage.frag.spv
	$(SHELL) $(top_srcdir)/build-aux/bin2c.sh \
	    shaders/glyph_coverage.frag.spv glyph_coverage_frag_spv \
	    > $(srcdir)/shaders/glyph_coverage_frag_spv.h
	@echo "  GEN      shaders/glyph_coverage_frag_spv.h"
	$(GLSLANGVALIDATOR) -V -S frag \
	    $(srcdir)/shaders/srgb8_decode.frag.glsl \
	    -o shaders/srgb8_decode.frag.spv
	$(SHELL) $(top_srcdir)/build-aux/bin2c.sh \
	    shaders/srgb8_decode.frag.spv srgb8_decode_frag_spv \
	    > $(srcdir)/shaders/srgb8_decode_frag_spv.h
	@echo "  GEN      shaders/srgb8_decode_frag_spv.h"
CLEANFILES += shaders/glyph_coverage.frag.spv shaders/srgb8_decode.frag.spv
endif

# Embedded PNGs compiled into the binary as C headers via build-aux/bin2c.sh:
# the 256x256 window icon, and the 128x128 diagnostics header badge (displayed
# at roughly 90 px, so the smaller source keeps the report's escape payload
# down). After changing the source SVG, run `make regen-icon` (needs
# rsvg-convert) to refresh the committed headers, then commit them. The
# rasterized PNGs are intermediates and stay in the build tree.
regen-icon:
	rsvg-convert -w 256 -h 256 -f png \
	    $(top_srcdir)/data/icons/hicolor/scalable/apps/portty.svg \
	    -o portty_icon_256.png
	$(SHELL) $(top_srcdir)/build-aux/bin2c.sh \
	    portty_icon_256.png portty_icon_png \
	    > $(srcdir)/portty_icon_png.h
	rsvg-convert -w 128 -h 128 -f png \
	    $(top_srcdir)/data/icons/hicolor/scalable/apps/portty.svg \
	    -o portty_logo_128.png
	$(SHELL) $(top_srcdir)/build-aux/bin2c.sh \
	    portty_logo_128.png portty_logo_png \
	    > $(srcdir)/portty_logo_png.h
	@echo "  GEN      portty_icon_png.h portty_logo_png.h"
CLEANFILES += portty_icon_256.png portty_logo_128.png

if HAVE_RC
# Compile the Windows resource file (portty.rc) with windres to embed the app
# icon and version metadata into each Windows binary. Automake has no built-in
# .rc → .o build rule, so we provide an explicit one and link the resulting
# object into portty. The .rc takes its version fields from the build-generated
# portty_version.h, so the header's directory is on windres's include path and
# the rule waits for the header (BUILT_SOURCES orders `make all`; the explicit
# prerequisite covers a parallel build and `make -C src portty-resources.o`).
#
# The launcher compiles the same script with its own module name, passed as a
# macro. The backslashes around the value are load-bearing: windres re-quotes
# -D values on the way to the preprocessor, so a bare "portty.exe" reaches it
# unquoted and the OriginalFilename line fails to parse.
portty-resources.o: $(srcdir)/portty.rc $(top_srcdir)/data/icons/portty.ico \
    portty_version.h
	$(AM_V_GEN)$(RC) $(RCFLAGS) -I$(top_builddir)/src -I$(srcdir) \
	    -I$(top_srcdir)/data/icons \
	    -DPORTTY_ORIGINAL_FILENAME='\"portty.exe\"' -i $< -o $@

porttyw-resources.o: $(srcdir)/portty.rc $(top_srcdir)/data/icons/portty.ico \
    portty_version.h
	$(AM_V_GEN)$(RC) $(RCFLAGS) -I$(top_builddir)/src -I$(srcdir) \
	    -I$(top_srcdir)/data/icons \
	    -DPORTTY_ORIGINAL_FILENAME='\"porttyw.exe\"' -i $< -o $@
endif HAVE_RC

if HOST_WINDOWS
# -lole32 is COM for the window's AppUserModel property store and -luuid the
# PKEY_AppUserModel_* keys that propkey.h only defines through INITGUID or this
# library (backend_sdl3.c); both are how a taskbar pin learns to run porttyw.exe.
portty_LDADD += -ladvapi32 -lshell32 -ldwmapi -lgdi32 -ldwrite \
    $(WINPTHREAD_LIBS) -lole32 -luuid -lbcrypt
# Console subsystem, explicitly: `pkg-config --libs sdl3` expands to
# `-lSDL3 -mwindows`, so leaving -mwindows off the link line is not enough —
# the dependency puts it back through portty_LDADD. -mconsole wins wherever it
# appears on the line, and libtool places portty_LDFLAGS before portty_LDADD.
# The result is what makes cmd wait for portty.exe and report its exit status,
# and what keeps a pipe or redirect handle intact; the windowed entry point is
# porttyw.exe. .github/workflows/windows.yml asserts the subsystem.
portty_LDFLAGS = -mconsole
else !HOST_WINDOWS
if HOST_MACOS
portty_LDFLAGS = -framework CoreText -framework CoreFoundation \
    -framework GameController -framework CoreHaptics \
    -framework CoreMotion -framework CoreMedia \
    -framework ApplicationServices
else
portty_LDFLAGS =
endif
endif

AM_CFLAGS = -I$(top_srcdir) -DPKGLIBDIR='"$(pkglibdir)"'
