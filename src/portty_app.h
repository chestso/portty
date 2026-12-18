/*
 * portty — Application-level glue interface
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef PORTTY_APP_H
#define PORTTY_APP_H

#include "font_resolve.h"
#include "portty_backend.h"
#include "portty_conf.h"
#include "portty_pty.h"
#include "term.h"
#include <stdbool.h>
#include <stdint.h>

struct Pager;
typedef struct Pager Pager;

// Shared application state used by the SDL3 backend.
// Backends call the portty_app_handle_*() functions when input arrives;
// those handlers call back into the backend via app->backend.
//
// Field layout note: the first fields are ordered to match the legacy
// MainContext struct in main.c so that `typedef PorttyApp MainContext`
// remains binary-compatible during the transition.
typedef struct PorttyApp
{
    TerminalBackend *term;
    PtyContext *pty;
    const PorttyConf *conf;
    const char *font_source;
    Pager *pager;
    bool drag_pending;
    int drag_start_row;
    int drag_start_col;
    int drag_last_pixel_x;
    int drag_last_pixel_y;
    bool autoscroll_active;
    int autoscroll_direction;
    bool pointer_outside;
    bool drag_in_progress;
    bool cursor_visible;
    int hovered_panel_id; // panel whose close button is hovered (0 = none)

    // Last pointer position (device pixels) and whether the pointer is over
    // the grid. Terminal output can rewrite the cells under the pointer, so
    // the hover is re-resolved after output at this position — the one the
    // hover was last resolved at, which is also what the script harness's
    // synthetic mouse moves set.
    int hover_x;
    int hover_y;
    bool hover_inside;

    // Kitty keyboard protocol recovery. `kb_flags_seen` is the flag mask
    // last observed in the terminal, `kb_flags_owner_pgrp` the foreground
    // process group that was in the foreground when those flags appeared.
    // When the foreground group changes and the owner is gone, the
    // program that pushed the flags died without popping them.
    uint32_t kb_flags_seen;
    int kb_flags_owner_pgrp;

    PorttyBackend *backend;           // selected backend (filled by entry point)
    FontResolveBackend *font_resolve; // platform-specific via #ifdef

    // Command-line launch configuration.
    const char *demo_text;   // -d TEXT, NULL if none
    char **exec_argv;        // fully-resolved command for pty_create
    float font_size;         // default 12.0f, not in PorttyConf
    const char *font_name;   // -f FONT or config file font
    const char *script_path; // -S FILE, NULL if none
    float dpi_scale;         // --dpi-scale multiplier (default 1.0f)
    bool borderless;         // --borderless or borderless=true in config

    // Whether the app holds the backend's PTY pause on behalf of the
    // selection. The backend pause is a refcount and selection_changed is an
    // edge, so the app tracks its own edge: a key press releases the pause
    // while the selection stays up, and a duplicate `true` must not take a
    // second pause that no `false` will ever release.
    bool selection_paused;

    // --record-offscreen: the window stays hidden and each recorded frame is
    // rendered into an offscreen texture at the full grid resolution instead
    // of being read back from the window backbuffer. Decouples the recording
    // size from the windowing system (which clamps window sizes to the
    // screen).
    bool record_offscreen;

    // OSC 5522 clipboard read consent policy (mode, one-time passwords).
    PorttyClipPolicy clip_policy;
} PorttyApp;

// Terminal output callbacks (registered with coffer).
void portty_app_term_output_to_pty(const char *data, size_t len, void *user_data);
// Install the OSC 5522 clipboard read hooks on the primary terminal: the
// policy comes from `conf->clipboard_read`; `off` leaves the engine without
// the callbacks (DECRQM ?5522 answers 0). Embedded terminals never install.
void portty_app_install_clipboard_read(PorttyApp *app);
void portty_app_selection_change(bool active, void *user_data);
void portty_app_clipboard_set(const char *text, size_t len, void *user_data);
void portty_app_cwd_change(const char *dir, void *user_data);
// BEL from the child: shown as a notification panel.
void portty_app_bell(void *user_data);

// Host copy/paste shortcut classification. Ctrl+Shift+C and Ctrl+Shift+V
// work everywhere; when `macos` is true, Cmd+C and Cmd+V (Super without
// Ctrl or Alt) match as well. `codepoint` is the unshifted key code and
// `shifted` its shifted form.
typedef enum
{
    PORTTY_HOST_SHORTCUT_NONE = 0,
    PORTTY_HOST_SHORTCUT_COPY,
    PORTTY_HOST_SHORTCUT_PASTE,
} PorttyHostShortcut;
PorttyHostShortcut portty_host_shortcut(uint32_t codepoint, uint32_t shifted,
                                        int mod, bool macos);

// Input handlers called by backends.
KeyboardResult portty_app_handle_key(PorttyApp *app, int term_key,
                                     int mod, uint32_t codepoint);
// A press, repeat or release. `codepoint` is the unshifted key code and
// `shifted` its shifted form (0 when the layout has none); a release must
// not fire a second Ctrl+Shift+C copy or pop the keyboard stack again, and
// the pager treats a repeat as more of the same key.
KeyboardResult portty_app_handle_key_event(PorttyApp *app, int term_key,
                                           int mod, uint32_t codepoint,
                                           uint32_t shifted,
                                           CfrKeyEvent event);
KeyboardResult portty_app_handle_text(PorttyApp *app, const char *text);
// Paste the clipboard into the PTY, bracketed when the child enabled
// bracketed paste. Ignored while the pager overlay is up.
void portty_app_paste_clipboard(PorttyApp *app);
// A file drop: paste the paths as quoted shell words, space-joined,
// with no trailing newline. Ignored while the pager overlay is up.
void portty_app_handle_drop(PorttyApp *app, const char *const *paths, size_t n);
// Dropped text pastes like clipboard text (line endings normalized).
void portty_app_handle_drop_text(PorttyApp *app, const char *text);
// Pointer input. Motion is reported separately from buttons because motion
// carries no button identity — only whether a button (the left one) is held —
// and the windowing layer may report motion and buttons from different sources
// (see docs/native-input.md).
bool portty_app_handle_pointer_motion(PorttyApp *app, int px, int py,
                                      bool left_down, int mod);
bool portty_app_handle_pointer_button(PorttyApp *app, int px, int py,
                                      int button, bool pressed, int clicks, int mod);
void portty_app_handle_scroll(PorttyApp *app, int delta);
void portty_app_handle_resize(PorttyApp *app, int pixel_w, int pixel_h);
// The window moved to a display with another scale factor: the fonts are
// re-rasterized for the new DPI and the grid is derived from the new cell
// size. Returns true when the grid was re-derived.
bool portty_app_handle_display_scale_changed(PorttyApp *app, int pixel_w, int pixel_h);
void portty_app_handle_mouse_leave(PorttyApp *app, int px, int py);
void portty_app_handle_mouse_enter(PorttyApp *app);
bool portty_app_revalidate_hover(PorttyApp *app, int px, int py);
// Re-resolve the hover after terminal output: the cells under the pointer may
// have changed. Uses the position recorded by the last mouse event.
bool portty_app_revalidate_hover_after_output(PorttyApp *app);
void portty_app_clear_hover(PorttyApp *app);
void portty_app_handle_autoscroll_tick(PorttyApp *app);
void portty_app_feed_terminal(void *app, const char *data, size_t len);
void portty_app_handle_pty_closed(PorttyApp *app);
void portty_app_handle_child_exit(PorttyApp *app, int status);

// Pop the kitty keyboard protocol flags when the program that pushed
// them has died without popping them. Call after PTY output is fed to
// the terminal.
void portty_app_check_kb_protocol_owner(PorttyApp *app);

// Pixel-to-cell conversion (used by both backends' mouse handlers).
bool portty_app_pixel_to_cell(PorttyApp *app, int px, int py,
                              int *row, int *col);

// Display row to unified row (scrollback rows are negative).
int portty_app_display_row_to_unified(PorttyApp *app, int display_row);

// Diagnostics report
void portty_app_show_diagnostics(PorttyApp *app);

// Outcome of a terminal-state dump.
typedef struct
{
    bool ok;         // the dump was written
    char path[1024]; // resolved destination, when ok
    char error[256]; // reason for the failure, when not ok
} PorttyDumpResult;

// Dump the entire terminal state to a JSON file for debugging. `path` NULL
// selects the default location; "-" writes to stdout. `res` (when non-NULL)
// receives the outcome. Returns true on success.
bool portty_app_dump_state(PorttyApp *app, const char *path,
                           PorttyDumpResult *res);

// Lifecycle helpers.
void portty_app_set_autoscroll(PorttyApp *app, bool enabled);

// Content scale calculation (unified for all backends).
float portty_compute_content_scale(float system_scale, float user_scale);

#endif // PORTTY_APP_H
