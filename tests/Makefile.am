TEST_COMMON = test_common.c
SDL_STUBS   = sdl_stubs.c
TERM_STUBS  = term_stubs.c
# term.h now includes <coffer/coffer.h>, so every test that pulls it
# in (directly or via term.c) needs the coffer include path.
TEST_CFLAGS = -I$(top_srcdir)/src $(COFFER_CFLAGS) -Wall -Wextra

# The coffer bridge plus the hardened allocator it installs when
# PORTTY_HARDEN_HEAP is set (sanitizer/debug builds): term_cfr.c pulls
# heap_harden.c in, and heap_harden.c reports through portty_bug.c.
TERM_SOURCES = ../src/term.c ../src/term_cfr.c ../src/base64.c \
    ../src/path_compat.c ../src/heap_harden.c ../src/portty_bug.c

EXTRA_DIST = test_helpers.h font_stubs.c test-pace-report.sh test-pty-sync.sh test-thai-clusters.sh test-lottie-render.sh test-lottie-arcade.sh test-sdl-key.sh test-drop.sh test-image-downscale.sh test-overhang-covered-ink.sh test-clipboard-seam.sh test-clipboard-read.sh

# The Thai-cluster regression test drives the built portty binary.
AM_TESTS_ENVIRONMENT = PORTTY_BIN='$(abs_top_builddir)/src/portty' PORTTY_LOTTIE='$(HAVE_THORVG)'

check_PROGRAMS = test_conf test_term_cfr test_osc52 test_sixel test_osc1337 test_kitty test_lottie test_lottie_raster test_lottie_cache test_diag test_dump test_clipboard_deferred test_paste_normalize test_paste_sanitize test_shell_quote test_uri_list test_altscreen_mouse test_path_compat test_boxdraw test_cursor_render test_scroll test_timer test_rend_common test_portty_app test_debug_script test_selection_extend test_selection_scroll test_vs15_routing test_dpi_scale test_content_scale test_mouse_scale test_panel test_link_hint test_version test_pace_trace test_frame_pacer test_present_hold test_clip_policy

# test_atlas — SDL3 GPU atlas packing. Requires SDL3 backend.
check_PROGRAMS += test_atlas
test_atlas_SOURCES = test_atlas.c $(TEST_COMMON) $(SDL_STUBS) $(TERM_STUBS) \
    ../src/rend_sdl3_atlas.c ../src/rend_common.c ../src/font.c font_stubs.c
test_atlas_CFLAGS = $(TEST_CFLAGS) $(SDL3_CFLAGS)
# rend_sdl3_atlas.c uses pow() for the sRGB->linear LUT.
test_atlas_LDADD = -lm

test_conf_SOURCES = test_conf.c $(TEST_COMMON) ../src/portty_conf.c ../src/clip_policy.c
test_conf_CFLAGS = $(TEST_CFLAGS)

# Clipboard read consent policy: fake clock and RNG, plus the OS random
# source smoke test.
test_clip_policy_SOURCES = test_clip_policy.c $(TEST_COMMON) \
    ../src/clip_policy.c ../src/os_compat.c
test_clip_policy_CFLAGS = $(TEST_CFLAGS)
if HOST_WINDOWS
test_clip_policy_LDADD = -lshell32 -lbcrypt
endif

# diag.c includes the generated portty_version.h (builddir/src), so add that path.
test_diag_SOURCES = test_diag.c $(TEST_COMMON) ../src/diag.c ../src/base64.c
test_diag_CFLAGS = $(TEST_CFLAGS) -I$(top_builddir)/src

# Deferred-clipboard-free linked list logic. Pure C, no SDL/coffer
# dependency — the list logic is replicated inline to test the invariant
# that entries survive CLIPBOARD_DEFERRED_MIN_AGE advances.
test_clipboard_deferred_SOURCES = test_clipboard_deferred.c $(TEST_COMMON)
test_clipboard_deferred_CFLAGS = $(TEST_CFLAGS)

# Clipboard line-ending normalization (the fix for blank lines after
# every pasted line on Windows CRLF clipboards). Pure byte transform —
# the logic is replicated inline, no SDL/coffer dependency.
test_paste_normalize_SOURCES = test_paste_normalize.c $(TEST_COMMON)
test_paste_normalize_CFLAGS = $(TEST_CFLAGS)

# Terminal-control sanitizing of pasted payloads. Pure byte transform —
# links the real module, no SDL/coffer dependency.
test_paste_sanitize_SOURCES = test_paste_sanitize.c $(TEST_COMMON) ../src/paste_sanitize.c
test_paste_sanitize_CFLAGS = $(TEST_CFLAGS)

# Shell quoting of dropped file paths. Pure string transform, links the
# real module — both quoting styles are tested on every platform.
test_shell_quote_SOURCES = test_shell_quote.c $(TEST_COMMON) ../src/shell_quote.c
test_shell_quote_CFLAGS = $(TEST_CFLAGS)

# text/uri-list parsing for dropped file paths. Pure string transform, links
# the real module.
test_uri_list_SOURCES = test_uri_list.c $(TEST_COMMON) ../src/uri_list.c
test_uri_list_CFLAGS = $(TEST_CFLAGS)

# libwayland-client runtime loader: fake SDL loadso functions cover the
# missing-library, missing-symbol, header-version and refcount paths.
if HAVE_WAYLAND_CLIENT
check_PROGRAMS += test_wayland_dyn
test_wayland_dyn_SOURCES = test_wayland_dyn.c $(TEST_COMMON) \
    ../src/native_input_wayland_dyn.c
test_wayland_dyn_CFLAGS = $(TEST_CFLAGS) $(WAYLAND_CLIENT_CFLAGS) $(SDL3_CFLAGS)
endif

# Altscreen + mouse-tracking mode state through the coffer bridge.
# Regression test for the on_mouse guard: altscreen without mouse_mode
# must not allow terminal-level selection without Shift.
test_altscreen_mouse_SOURCES = test_altscreen_mouse.c $(TEST_COMMON) \
    $(TERM_SOURCES)
test_altscreen_mouse_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_altscreen_mouse_LDADD = $(COFFER_LIBS)

test_term_cfr_SOURCES = test_term_cfr.c $(TEST_COMMON) \
    $(TERM_SOURCES)
test_term_cfr_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_term_cfr_LDADD = $(COFFER_LIBS)

# Terminal state dump (JSON) serializer. Dumps a coffer terminal to a
# tmpfile and asserts on the JSON. Needs the generated portty_version.h.
test_dump_SOURCES = test_dump.c $(TEST_COMMON) ../src/dump.c \
    $(TERM_SOURCES) \
    ../src/portty_conf.c ../src/clip_policy.c
test_dump_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS) -I$(top_builddir)/src
test_dump_LDADD = $(COFFER_LIBS)

test_osc52_SOURCES = test_osc52.c $(TEST_COMMON) \
    $(TERM_SOURCES)
test_osc52_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_osc52_LDADD = $(COFFER_LIBS)

# Sixel end-to-end through the host bridge: feed a DCS sequence via
# terminal_process_input and read images back via terminal_get_images.
test_sixel_SOURCES = test_sixel.c $(TEST_COMMON) \
    $(TERM_SOURCES)
test_sixel_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_sixel_LDADD = $(COFFER_LIBS)

# iTerm2 inline images (OSC 1337) end-to-end through the host bridge.
test_osc1337_SOURCES = test_osc1337.c $(TEST_COMMON) \
    $(TERM_SOURCES)
test_osc1337_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_osc1337_LDADD = $(COFFER_LIBS)

# kitty graphics (APC G) end-to-end through the host bridge.
test_kitty_SOURCES = test_kitty.c $(TEST_COMMON) \
    $(TERM_SOURCES)
test_kitty_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_kitty_LDADD = $(COFFER_LIBS)

# Lottie end-to-end through the host bridge: feed an APC sequence via
# terminal_process_input and read animations back via terminal_get_lotties.
test_lottie_SOURCES = test_lottie.c $(TEST_COMMON) \
    $(TERM_SOURCES)
test_lottie_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_lottie_LDADD = $(COFFER_LIBS)

# Host-side ThorVG software rasterization: real pixels without SDL or a GPU.
test_lottie_raster_SOURCES = test_lottie_raster.c $(TEST_COMMON) \
    $(TERM_SOURCES) ../src/lottie_raster.c
test_lottie_raster_CFLAGS = $(TEST_CFLAGS) $(THORVG_CFLAGS)
test_lottie_raster_LDADD = $(COFFER_LIBS) $(THORVG_LIBS) $(PORTTY_BUNDLE_LIBS)
if HOST_WINDOWS
test_lottie_raster_LDADD += $(WINPTHREAD_LIBS)
endif

# test_pty_pause depends on POSIX PTY APIs.
if !HOST_WINDOWS
check_PROGRAMS += test_pty_pause test_pty_winsize test_pty_reap test_pty_sigdefault
test_pty_pause_SOURCES = test_pty_pause.c $(TEST_COMMON) \
    $(TERM_SOURCES)
test_pty_pause_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_pty_pause_LDADD = $(COFFER_LIBS)

# The PTY's winsize pixel report (device pixels) — needs a real PTY.
test_pty_winsize_SOURCES = test_pty_winsize.c $(TEST_COMMON) ../src/pty.c
test_pty_winsize_CFLAGS = $(TEST_CFLAGS)
if !HOST_MACOS
test_pty_winsize_LDADD = -lutil
endif

# SIGCHLD reaping of the non-PTY children os_compat forks — needs real forks.
test_pty_reap_SOURCES = test_pty_reap.c $(TEST_COMMON) ../src/pty.c
test_pty_reap_CFLAGS = $(TEST_CFLAGS)
if !HOST_MACOS
test_pty_reap_LDADD = -lutil
endif

# The child's signal dispositions at spawn (default SIGPIPE/SIGXFSZ).
test_pty_sigdefault_SOURCES = test_pty_sigdefault.c $(TEST_COMMON) ../src/pty.c
test_pty_sigdefault_CFLAGS = $(TEST_CFLAGS)
if !HOST_MACOS
test_pty_sigdefault_LDADD = -lutil
endif
endif

# Lottie cache logic (pure C, no GPU dependency). Tests cache lookup,
# version/size change detection, and stale entry reconciliation.
test_lottie_cache_SOURCES = test_lottie_cache.c $(TEST_COMMON) $(TERM_STUBS)
test_lottie_cache_CFLAGS = $(TEST_CFLAGS)

# Shift+Click selection extension. Uses a mock TerminalBackend (no coffer
# or SDL dependency). Compiles term.c for the selection logic.
# Shift+Click selection extension. Links term.c + term_cfr.c for the
# coffer-backed selection logic.
test_selection_extend_SOURCES = test_selection_extend.c $(TEST_COMMON) \
    $(TERM_SOURCES)
test_selection_extend_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_selection_extend_LDADD = $(COFFER_LIBS)

# Selection scroll adjustment and damage-aware clearing.
test_selection_scroll_SOURCES = test_selection_scroll.c $(TEST_COMMON) \
    $(TERM_SOURCES)
test_selection_scroll_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_selection_scroll_LDADD = $(COFFER_LIBS)

test_dpi_scale_SOURCES = test_dpi_scale.c $(TEST_COMMON)
test_dpi_scale_CFLAGS = $(TEST_CFLAGS)

test_content_scale_SOURCES = test_content_scale.c $(TEST_COMMON)
test_content_scale_CFLAGS = $(TEST_CFLAGS)

# Mouse coordinate scaling: SDL input converts with the compositor's
# window_scale; cells are sized by content_scale. Pure inline math.
test_mouse_scale_SOURCES = test_mouse_scale.c $(TEST_COMMON)
test_mouse_scale_CFLAGS = $(TEST_CFLAGS)

# Panel state management. Pure C, no SDL/coffer dependency.
test_panel_SOURCES = test_panel.c $(TEST_COMMON) ../src/portty_panel.c
test_panel_CFLAGS = $(TEST_CFLAGS)

# MSYS2/Unix → Windows path conversion. Pure C, no SDL/coffer dependency.
test_path_compat_SOURCES = test_path_compat.c $(TEST_COMMON) ../src/path_compat.c
test_path_compat_CFLAGS = $(TEST_CFLAGS)

# Procedural box-drawing alignment test.  Renders to a CPU pixel buffer
# (GlyphBitmap) and inspects pixels directly — no SDL or GPU required.
test_boxdraw_SOURCES = test_boxdraw.c $(TEST_COMMON) $(TERM_STUBS) ../src/rend_boxdraw.c ../src/rend_common.c ../src/font.c font_stubs.c
test_boxdraw_CFLAGS = $(TEST_CFLAGS)
test_boxdraw_LDADD = -lm

# Cursor-only render regression test. Pure C.
test_cursor_render_SOURCES = test_cursor_render.c $(TEST_COMMON)
test_cursor_render_CFLAGS = $(TEST_CFLAGS)

# Mouse-wheel scroll logic: sub-tick accumulation and consolidated
# dispatch decision tree. Pure C, no SDL/coffer dependency.
test_scroll_SOURCES = test_scroll.c $(TEST_COMMON)
test_scroll_CFLAGS = $(TEST_CFLAGS)
test_scroll_LDADD = -lm

# Poll-based timer manager. Pure C, no SDL/coffer dependency.
test_timer_SOURCES = test_timer.c $(TEST_COMMON) ../src/timer.c
test_timer_CFLAGS = $(TEST_CFLAGS)
test_timer_LDADD =

# Shared GPU-agnostic renderer helpers (Nerd Font map, sRGB helpers).
test_rend_common_SOURCES = test_rend_common.c $(TEST_COMMON) $(TERM_STUBS) ../src/rend_common.c ../src/font.c font_stubs.c
test_rend_common_CFLAGS = $(TEST_CFLAGS)
test_rend_common_LDADD = -lm

# PorttyApp terminal callbacks. Uses a stub PorttyBackend to verify the
# callback wiring without SDL or a real PTY. It still needs term.c and
# coffer for the full handler implementations.
test_portty_app_SOURCES = test_portty_app.c $(TEST_COMMON) \
    ../src/portty_app.c $(TERM_SOURCES) \
    ../src/pager.c ../src/embedded_term.c ../src/rend_common.c \
    ../src/portty_panel.c ../src/shell_quote.c ../src/uri_list.c \
    ../src/paste_sanitize.c \
    ../src/portty_conf.c ../src/clip_policy.c ../src/os_compat.c \
    ../src/diag.c ../src/dump.c ../src/font.c \
    ../src/lottie_raster.c font_stubs.c
# Build the app test with macOS Command bindings enabled, so the Cmd+C/V
# host shortcut path is exercised on every host (the SDL3 backend only
# resolves Command keys on macOS).
test_portty_app_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS) $(THORVG_CFLAGS) -I$(top_builddir)/src \
    -DPORTTY_HOST_SHORTCUT_MACOS=1
if HOST_WINDOWS
test_portty_app_LDADD = $(COFFER_LIBS) $(THORVG_LIBS) $(PORTTY_BUNDLE_LIBS) -lshell32 -lbcrypt $(WINPTHREAD_LIBS)
else !HOST_WINDOWS
test_portty_app_LDADD = $(COFFER_LIBS) $(THORVG_LIBS) $(PORTTY_BUNDLE_LIBS)
endif

# Script parser. Pure string parsing — no SDL/coffer dependency for
# the parser itself, but portty_script.h includes term.h which pulls
# in coffer, and the step helper calls rend_display_row_to_unified.
test_debug_script_SOURCES = test_debug_script.c $(TEST_COMMON) $(TERM_STUBS) \
    ../src/portty_script.c ../src/portty_frame_rec.c ../src/rend_common.c ../src/font.c font_stubs.c
test_debug_script_CFLAGS = $(TEST_CFLAGS) $(COFFER_CFLAGS)
test_debug_script_LDADD = $(COFFER_LIBS) -lm

# VS15 emoji routing regression test. Tests rend_should_use_emoji() and
# unicode_cell_has_vs15() — pure logic, no SDL/coffer dependency, but
# rend_common.c pulls in font.c (needs font_stubs.c).
test_vs15_routing_SOURCES = test_vs15_routing.c $(TEST_COMMON) $(TERM_STUBS) \
    ../src/rend_common.c ../src/font.c font_stubs.c
test_vs15_routing_CFLAGS = $(TEST_CFLAGS)
test_vs15_routing_LDADD = -lm

test_frame_pacer_SOURCES = test_frame_pacer.c $(TEST_COMMON) ../src/frame_pacer.c
test_frame_pacer_CFLAGS = $(TEST_CFLAGS)

test_present_hold_SOURCES = test_present_hold.c $(TEST_COMMON) ../src/present_hold.c
test_present_hold_CFLAGS = $(TEST_CFLAGS)

test_pace_trace_SOURCES = test_pace_trace.c $(TEST_COMMON) ../src/portty_pace_trace.c
test_pace_trace_CFLAGS = $(TEST_CFLAGS)

# Link hint panel geometry tests. Pulls in portty_panel.c; no SDL/coffer link dependency.
test_link_hint_SOURCES = test_link_hint.c $(TEST_COMMON) ../src/portty_panel.c
test_link_hint_CFLAGS = $(TEST_CFLAGS)

# The generated version header (portty_version.h): the version string and the
# numeric quad src/portty.rc embeds as the .exe's FILEVERSION/PRODUCTVERSION
# must agree. The header is generated in the src subdir's build dir (on the
# include path below), and this rule builds it when it is missing — which is
# the case when the tests subdir is the only thing built (`make -j
# check-programs`, so no `make all` ever reached src). The object keeps its
# default name on purpose: per-target CFLAGS would rename it and the
# prerequisite below would miss.
test_version_SOURCES = test_version.c $(TEST_COMMON)
test_version_CFLAGS = $(TEST_CFLAGS) -I$(top_builddir)/src

test_version.$(OBJEXT): $(top_builddir)/src/portty_version.h
$(top_builddir)/src/portty_version.h:
	$(MAKE) -C $(top_builddir)/src portty_version.h

TESTS = $(check_PROGRAMS)

# The arcade check drives the game in headless portty on every host: its
# Windows path is a third of what it tests. It skips itself when python3 is
# missing.
TESTS += test-lottie-arcade.sh

# The pace-report.sh awk script has no C counterpart; it runs from the source
# tree (srcdir) and is skipped on Windows, where there is no awk by default.
if !HOST_WINDOWS
TESTS += test-pace-report.sh
TESTS += test-pty-sync.sh
TESTS += test-thai-clusters.sh
TESTS += test-lottie-render.sh
TESTS += test-sdl-key.sh
TESTS += test-image-downscale.sh
TESTS += test-overhang-covered-ink.sh
TESTS += test-drop.sh
TESTS += test-clipboard-seam.sh
TESTS += test-clipboard-read.sh
endif

# Build the test binaries WITHOUT running them. CI uses this in the
# parallel Build step (make -j ... check-programs) so the timed Run
# tests step is pure execution — `make check` in the serial harness
# would otherwise compile all 30 binaries one-by-one inside it.
# (There is no built-in `make check_PROGRAMS`: the serial harness
# only expands that variable inside its own recursive rule.)
.PHONY: check-programs
check-programs: $(check_PROGRAMS)
