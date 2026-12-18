/*
 * portty — PorttyApp terminal callback tests
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "test_helpers.h"
#include "../src/portty_app.h"
#include "../src/portty_backend.h"
#include "../src/pager.h"
#include "../src/portty_panel.h"
#include "../src/common.h"
#include "../src/term.h"
#include "../src/term_cfr.h"
#include "../src/portty_pty.h"
#include "../src/shell_quote.h"
#include "base64.h"
#include <coffer/coffer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

float portty_text_gamma = 1.0f;
float portty_text_contrast = 0.0f;
float portty_dim_opacity = 0.6f;
bool portty_notification_transparent = false;

/* PTY seam: the app links without pty.c/pty_w32.c; pty_write captures the
 * bytes that reach the child's stdin (paste results), and the remaining
 * PTY hooks answer as they do for an unavailable PTY. */
static char g_pty_write_buf[2048];
static size_t g_pty_write_len;

static void clear_pty_write(void)
{
    g_pty_write_len = 0;
    g_pty_write_buf[0] = '\0';
}

ssize_t pty_write(PtyContext *ctx, const char *data, size_t len)
{
    (void)ctx;
    if (g_pty_write_len + len >= sizeof(g_pty_write_buf))
        len = sizeof(g_pty_write_buf) - g_pty_write_len - 1;
    memcpy(g_pty_write_buf + g_pty_write_len, data, len);
    g_pty_write_len += len;
    g_pty_write_buf[g_pty_write_len] = '\0';
    return (ssize_t)len;
}

bool pty_reset_termios(PtyContext *ctx)
{
    (void)ctx;
    return false;
}

int pty_get_fg_pgrp(PtyContext *ctx)
{
    (void)ctx;
    return -1;
}

bool pty_pgrp_alive(int pgrp)
{
    (void)pgrp;
    return false;
}

int pty_resize(PtyContext *ctx, int rows, int cols, int width_px, int height_px)
{
    (void)ctx;
    (void)rows;
    (void)cols;
    (void)width_px;
    (void)height_px;
    return -1;
}

#ifdef _WIN32
bool pty_conpty_dcs_passthrough(void)
{
    return false;
}

const char *pty_conpty_host_name(void)
{
    return NULL;
}

const char *pty_conpty_version(void)
{
    return NULL;
}
#endif

// Stub implementations for the backend functions called by the extracted
// callbacks. Avoids linking platform.c/pty.c and their heavy dependencies.
typedef struct
{
    bool pause_called;
    bool resume_called;
    char clipboard_text[64];
    char primary_text[64];
    char clipboard_mimes_list[128];
    char clipboard_data_buf[64];
    char clipboard_uri_list[256];
    char clipboard_gnome_files[256];
    int clipboard_mimes_calls;
    int clipboard_data_calls;
    int clipboard_release_calls;
    const char *working_dir;
    // Hover tracking
    bool panel_show_called;
    int panel_show_id;
    char panel_show_body[256];
    bool panel_hide_called;
    int panel_hide_id;
    bool set_cursor_called;
    PorttyCursor set_cursor_shape;
    int set_cursor_call_count;
    // Panel close-button hover tracking
    int hit_test_id;      // id returned by panel_hit_test (0 = none)
    bool hit_test_close;  // whether hit test reports close button
    int hover_set_id;     // last id passed to panel_set_hover
    bool hover_set_value; // last value passed to panel_set_hover
    int panel_set_hover_calls;
    // Notification tracking
    bool notify_called;
    char notification_title[128];
    char notification_body[512];
    PorttyPanelLevel notification_level;
    unsigned int notification_flags;
    unsigned int notify_ttl_ms;
    bool notify_showing; // a message is on screen (notify_active)
    bool focused;        // window keyboard focus (has_focus)
    // Display-scale change (the window moved to another display)
    float display_scale; // compositor scale (get_display_scale)
    bool reload_called;  // reload_fonts was asked for a new scale
    float reload_scale;  // the content scale it was given
    bool reload_result;  // what reload_fonts reported back
    bool resize_called;  // the grid was re-derived
    // Scroll routing (pager overlay vs. the shell's terminal)
    int scroll_calls;             // times backend->scroll was asked to scroll
    int scroll_delta;             // last delta it was given
    TerminalBackend *scroll_term; // terminal it was asked to scroll
    TerminalBackend *overlay;     // overlay currently handed to the renderer
    bool spawn_called;            // Ctrl+Shift+N asked for a new window
} StubPlatState;

static StubPlatState g_state = { 0 };
static PorttyBackend g_stub_backend = { 0 };

static void backend_pause_pty(PorttyBackend *self)
{
    (void)self;
    g_state.pause_called = true;
}

static void backend_resume_pty(PorttyBackend *self)
{
    (void)self;
    g_state.resume_called = true;
}

static bool backend_clipboard_set(PorttyBackend *self, const char *text)
{
    (void)self;
    strncpy(g_state.clipboard_text, text, sizeof(g_state.clipboard_text) - 1);
    g_state.clipboard_text[sizeof(g_state.clipboard_text) - 1] = '\0';
    return true;
}

static char *backend_clipboard_get(PorttyBackend *self)
{
    (void)self;
    return strdup(g_state.clipboard_text);
}

static void backend_clipboard_free(PorttyBackend *self, char *text)
{
    (void)self;
    free(text);
}

static char *backend_clipboard_mimes(PorttyBackend *self, bool primary)
{
    (void)self;
    (void)primary;
    g_state.clipboard_mimes_calls++;
    if (g_state.clipboard_mimes_list[0] == '\0')
        return NULL;
    return strdup(g_state.clipboard_mimes_list);
}

static void *backend_clipboard_data(PorttyBackend *self, const char *mime,
                                    bool primary, size_t *len)
{
    (void)self;
    (void)primary;
    g_state.clipboard_data_calls++;
    /* The SDL3 backend refuses a type over 16 MiB by returning NULL. */
    if (strcmp(mime, "oversized/type") == 0)
        return NULL;
    const char *src = NULL;
    if (primary) {
        if (strcmp(mime, "text/plain;charset=utf-8") != 0 &&
            strcmp(mime, "text/plain") != 0)
            return NULL;
        if (g_state.primary_text[0] == '\0')
            return NULL;
        src = g_state.primary_text;
    } else if (strcmp(mime, "text/uri-list") == 0) {
        if (g_state.clipboard_uri_list[0] == '\0')
            return NULL;
        src = g_state.clipboard_uri_list;
    } else if (strcmp(mime, "x-special/gnome-copied-files") == 0) {
        if (g_state.clipboard_gnome_files[0] == '\0')
            return NULL;
        src = g_state.clipboard_gnome_files;
    } else if (strcmp(mime, "text/plain;charset=utf-8") == 0 ||
               strcmp(mime, "text/plain") == 0) {
        src = g_state.clipboard_data_buf;
    } else {
        return NULL;
    }
    size_t n = strlen(src);
    char *copy = malloc(n ? n : 1);
    if (!copy)
        return NULL;
    if (n)
        memcpy(copy, src, n);
    *len = n;
    return copy;
}

static void backend_clipboard_release(PorttyBackend *self, void *p)
{
    (void)self;
    g_state.clipboard_release_calls++;
    free(p);
}

static void backend_set_working_dir(PorttyBackend *self, const char *dir)
{
    (void)self;
    g_state.working_dir = dir;
}

static void backend_panel_show(PorttyBackend *self, int id, int col, int row,
                               int cols, int rows, const char *title,
                               const char *body, PorttyPanelLevel level,
                               unsigned int flags)
{
    (void)self;
    (void)col;
    (void)row;
    (void)cols;
    (void)rows;
    (void)title;
    (void)level;
    (void)flags;
    g_state.panel_show_called = true;
    g_state.panel_show_id = id;
    snprintf(g_state.panel_show_body, sizeof(g_state.panel_show_body), "%s",
             body ? body : "");
}

static void backend_panel_hide(PorttyBackend *self, int id)
{
    (void)self;
    g_state.panel_hide_called = true;
    g_state.panel_hide_id = id;
}

static int backend_panel_hit_test(PorttyBackend *self, int px, int py,
                                  bool *close_btn)
{
    (void)self;
    (void)px;
    (void)py;
    if (close_btn)
        *close_btn = g_state.hit_test_close;
    return g_state.hit_test_id;
}

static int backend_get_scroll_offset(PorttyBackend *self)
{
    (void)self;
    return 0;
}

static void backend_scroll(PorttyBackend *self, TerminalBackend *term, int delta)
{
    (void)self;
    g_state.scroll_calls++;
    g_state.scroll_delta = delta;
    g_state.scroll_term = term;
}

static bool backend_spawn_new_terminal(PorttyBackend *self)
{
    (void)self;
    g_state.spawn_called = true;
    return true;
}

static void backend_set_overlay(PorttyBackend *self, TerminalBackend *overlay)
{
    (void)self;
    g_state.overlay = overlay;
}

static void backend_clear_overlay(PorttyBackend *self)
{
    (void)self;
    g_state.overlay = NULL;
}

static bool backend_get_cell_size(PorttyBackend *self, int *cw, int *ch)
{
    (void)self;
    *cw = 10;
    *ch = 6;
    return true;
}

static void backend_panel_set_hover(PorttyBackend *self, int id, bool hovered)
{
    (void)self;
    g_state.panel_set_hover_calls++;
    g_state.hover_set_id = id;
    g_state.hover_set_value = hovered;
}

static void backend_set_cursor(PorttyBackend *self, PorttyCursor shape)
{
    (void)self;
    g_state.set_cursor_called = true;
    g_state.set_cursor_shape = shape;
    g_state.set_cursor_call_count++;
}

static void backend_notify(PorttyBackend *self, const char *title,
                           const char *body, PorttyPanelLevel level,
                           unsigned int flags, unsigned int ttl_ms)
{
    (void)self;
    g_state.notify_called = true;
    g_state.notify_showing = true;
    snprintf(g_state.notification_title, sizeof(g_state.notification_title), "%s",
             title ? title : "");
    snprintf(g_state.notification_body, sizeof(g_state.notification_body), "%s",
             body ? body : "");
    g_state.notification_level = level;
    g_state.notification_flags = flags;
    g_state.notify_ttl_ms = ttl_ms;
}

static bool backend_notify_active(PorttyBackend *self)
{
    (void)self;
    return g_state.notify_showing;
}

static bool backend_has_focus(PorttyBackend *self)
{
    (void)self;
    return g_state.focused;
}

static float backend_get_display_scale(PorttyBackend *self)
{
    (void)self;
    return g_state.display_scale;
}

static bool backend_reload_fonts(PorttyBackend *self, float content_scale)
{
    (void)self;
    g_state.reload_called = true;
    g_state.reload_scale = content_scale;
    return g_state.reload_result;
}

static void backend_resize(PorttyBackend *self, int w, int h)
{
    (void)self;
    (void)w;
    (void)h;
    g_state.resize_called = true;
}

static void reset_state(void)
{
    g_state = (StubPlatState){ 0 };
    g_stub_backend = (PorttyBackend){
        .pause_pty = backend_pause_pty,
        .resume_pty = backend_resume_pty,
        .clipboard_get = backend_clipboard_get,
        .clipboard_set = backend_clipboard_set,
        .clipboard_free = backend_clipboard_free,
        .clipboard_mimes = backend_clipboard_mimes,
        .clipboard_data = backend_clipboard_data,
        .clipboard_release = backend_clipboard_release,
        .set_working_dir = backend_set_working_dir,
        .panel_show = backend_panel_show,
        .panel_hide = backend_panel_hide,
        .panel_hit_test = backend_panel_hit_test,
        .panel_set_hover = backend_panel_set_hover,
        .get_scroll_offset = backend_get_scroll_offset,
        .scroll = backend_scroll,
        .set_overlay = backend_set_overlay,
        .clear_overlay = backend_clear_overlay,
        .get_cell_size = backend_get_cell_size,
        .set_cursor = backend_set_cursor,
        .notify = backend_notify,
        .notify_active = backend_notify_active,
        .has_focus = backend_has_focus,
        .get_display_scale = backend_get_display_scale,
        .reload_fonts = backend_reload_fonts,
        .resize = backend_resize,
        .spawn_new_terminal = backend_spawn_new_terminal,
    };
}

static void test_selection_change_pauses_and_resumes(void)
{
    reset_state();
    PorttyApp app = { 0 };
    app.backend = &g_stub_backend;

    portty_app_selection_change(true, &app);
    ASSERT_TRUE(g_state.pause_called);
    ASSERT_FALSE(g_state.resume_called);

    portty_app_selection_change(false, &app);
    ASSERT_TRUE(g_state.resume_called);
}

// A duplicate active edge must not take a second pause: the backend pause is
// a refcount, so the single `false` on clear would leave the PTY paused with
// no owner and the reader would never drain it again.
static void test_selection_change_ignores_duplicate_active(void)
{
    reset_state();
    PorttyApp app = { 0 };
    app.backend = &g_stub_backend;

    portty_app_selection_change(true, &app);
    ASSERT_TRUE(g_state.pause_called);

    g_state.pause_called = false;
    portty_app_selection_change(true, &app);
    ASSERT_FALSE(g_state.pause_called);

    portty_app_selection_change(false, &app);
    ASSERT_TRUE(g_state.resume_called);

    // Balanced again: a new selection pauses once more.
    g_state.pause_called = false;
    portty_app_selection_change(true, &app);
    ASSERT_TRUE(g_state.pause_called);
}

static void test_clipboard_set_forwards_text(void)
{
    reset_state();
    PorttyApp app = { 0 };
    app.backend = &g_stub_backend;

    portty_app_clipboard_set("hello", 5, &app);
    ASSERT_STR_EQ(g_state.clipboard_text, "hello");
}

static void test_cwd_change_forwards_dir(void)
{
    reset_state();
    PorttyApp app = { 0 };
    app.backend = &g_stub_backend;

    portty_app_cwd_change("/tmp", &app);
    ASSERT_STR_EQ(g_state.working_dir, "/tmp");
}

static void test_term_output_to_pty_writes(void)
{
    reset_state();
    // NULL app/pty should not crash.
    portty_app_term_output_to_pty("x", 1, NULL);

    PorttyApp app = { 0 };
    portty_app_term_output_to_pty("x", 1, &app);
    ASSERT_TRUE(true);
}

static void test_clear_hover_when_active(void)
{
    reset_state();
    TerminalBackend term = { 0 };
    term.hovered_hyperlink_key = 42;
    PorttyApp app = { .term = &term, .backend = &g_stub_backend };

    portty_app_clear_hover(&app);

    ASSERT_EQ(terminal_hovered_hyperlink(&term), 0);
    ASSERT_TRUE(g_state.panel_hide_called);
    ASSERT_EQ(g_state.panel_hide_id, PANEL_ID_LINK_HINT);
    ASSERT_TRUE(g_state.set_cursor_called);
    ASSERT_EQ(g_state.set_cursor_shape, PORTTY_CURSOR_TEXT);
}

static void test_clear_hover_always_resets_cursor(void)
{
    reset_state();
    TerminalBackend term = { 0 };
    PorttyApp app = { .term = &term, .backend = &g_stub_backend };

    portty_app_clear_hover(&app);

    ASSERT_EQ(terminal_hovered_hyperlink(&term), 0);
    ASSERT_TRUE(g_state.panel_hide_called);
    // The key being zero does not mean the cursor is text: it can be zero
    // because something else cleared it. The backend caches the shape, so
    // restoring it unconditionally costs nothing and can never leave the
    // pointer cursor stuck.
    ASSERT_TRUE(g_state.set_cursor_called);
    ASSERT_EQ(g_state.set_cursor_shape, PORTTY_CURSOR_TEXT);
}

static TerminalBackend *create_key_mock_term(void);
static void destroy_key_mock_term(TerminalBackend *term);

/* The pointer sits on an OSC-8 link; terminal output repaints the row without
 * scrolling. The revalidation after output must take the hint panel down and
 * restore the text cursor, not just zero a key. */
static void test_output_revalidation_clears_stale_hint(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    ASSERT_NOT_NULL(term);
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    static const char link[] =
        "\x1b]8;;https://example.com/x\x1b\\LINK\x1b]8;;\x1b\\";
    terminal_process_input(term, link, strlen(link));
    portty_app_handle_pointer_motion(&app, 5, 3, false, 0);
    ASSERT_TRUE(terminal_hovered_hyperlink(term) != 0);
    ASSERT_TRUE(g_state.panel_show_called);
    ASSERT_EQ(g_state.panel_show_id, PANEL_ID_LINK_HINT);
    ASSERT_STR_EQ(g_state.panel_show_body, "https://example.com/x");
    ASSERT_EQ(g_state.set_cursor_shape, PORTTY_CURSOR_POINTER);

    // Output clears the row in place (no scrollback push).
    static const char plain[] = "\x1b[H\x1b[2Kplain";
    g_state.panel_hide_called = false;
    g_state.set_cursor_called = false;
    terminal_process_input(term, plain, strlen(plain));
    ASSERT_TRUE(portty_app_revalidate_hover_after_output(&app));

    ASSERT_EQ(terminal_hovered_hyperlink(term), (uint64_t)0);
    ASSERT_TRUE(g_state.panel_hide_called);
    ASSERT_EQ(g_state.panel_hide_id, PANEL_ID_LINK_HINT);
    ASSERT_TRUE(g_state.set_cursor_called);
    ASSERT_EQ(g_state.set_cursor_shape, PORTTY_CURSOR_TEXT);

    // A second pass at the same (link-free) position changes nothing.
    g_state.panel_hide_called = false;
    g_state.set_cursor_called = false;
    ASSERT_FALSE(portty_app_revalidate_hover_after_output(&app));
    ASSERT_FALSE(g_state.panel_hide_called);
    ASSERT_FALSE(g_state.set_cursor_called);

    destroy_key_mock_term(term);
}

/* Output pushes the link into scrollback: the backend clears the hover in the
 * same pass. The cursor reset must not depend on the key still being set —
 * terminal_process_input() used to zero it, leaving the pointer cursor on. */
static void test_clear_hover_after_scrolling_output(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    ASSERT_NOT_NULL(term);
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    static const char link[] =
        "\x1b]8;;https://example.com/x\x1b\\LINK\x1b]8;;\x1b\\";
    terminal_process_input(term, link, strlen(link));
    portty_app_handle_pointer_motion(&app, 5, 3, false, 0);
    ASSERT_TRUE(terminal_hovered_hyperlink(term) != 0);
    ASSERT_EQ(g_state.set_cursor_shape, PORTTY_CURSOR_POINTER);

    // Scrolling output (the link moves out from under the pointer).
    for (int i = 0; i < 30; i++)
        terminal_process_input(term, "line\r\n", 6);

    g_state.panel_hide_called = false;
    g_state.set_cursor_called = false;
    portty_app_clear_hover(&app);
    ASSERT_EQ(terminal_hovered_hyperlink(term), (uint64_t)0);
    ASSERT_TRUE(g_state.panel_hide_called);
    ASSERT_TRUE(g_state.set_cursor_called);
    ASSERT_EQ(g_state.set_cursor_shape, PORTTY_CURSOR_TEXT);

    destroy_key_mock_term(term);
}

/* The script harness feeds output straight into the terminal: it has to take
 * the same post-output hover step as the PTY path. */
static void test_feed_terminal_revalidates_after_output(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    ASSERT_NOT_NULL(term);
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    static const char link[] =
        "\x1b]8;;https://example.com/x\x1b\\LINK\x1b]8;;\x1b\\";
    portty_app_feed_terminal(&app, link, strlen(link));
    portty_app_handle_pointer_motion(&app, 5, 3, false, 0);
    ASSERT_TRUE(terminal_hovered_hyperlink(term) != 0);

    static const char plain[] = "\x1b[H\x1b[2Kplain";
    g_state.panel_hide_called = false;
    g_state.set_cursor_called = false;
    portty_app_feed_terminal(&app, plain, strlen(plain));

    ASSERT_EQ(terminal_hovered_hyperlink(term), (uint64_t)0);
    ASSERT_TRUE(g_state.panel_hide_called);
    ASSERT_TRUE(g_state.set_cursor_called);
    ASSERT_EQ(g_state.set_cursor_shape, PORTTY_CURSOR_TEXT);

    destroy_key_mock_term(term);
}

/* A resize changes the cell size, so the row the hint sits on and the cell
 * under the pointer are both stale. */
static void test_resize_clears_link_hover(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    ASSERT_NOT_NULL(term);
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    static const char link[] =
        "\x1b]8;;https://example.com/x\x1b\\LINK\x1b]8;;\x1b\\";
    terminal_process_input(term, link, strlen(link));
    portty_app_handle_pointer_motion(&app, 5, 3, false, 0);
    ASSERT_TRUE(terminal_hovered_hyperlink(term) != 0);

    g_state.panel_hide_called = false;
    g_state.set_cursor_called = false;
    portty_app_handle_resize(&app, 800, 480);

    ASSERT_EQ(terminal_hovered_hyperlink(term), (uint64_t)0);
    ASSERT_TRUE(g_state.panel_hide_called);
    ASSERT_TRUE(g_state.set_cursor_called);
    ASSERT_EQ(g_state.set_cursor_shape, PORTTY_CURSOR_TEXT);

    destroy_key_mock_term(term);
}

/* A child that enables mouse tracking owns the mouse: a hint resolved before
 * that must not keep following the pointer. */
static void test_mouse_mode_clears_link_hover(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    ASSERT_NOT_NULL(term);
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    static const char link[] =
        "\x1b]8;;https://example.com/x\x1b\\LINK\x1b]8;;\x1b\\";
    terminal_process_input(term, link, strlen(link));
    portty_app_handle_pointer_motion(&app, 5, 3, false, 0);
    ASSERT_TRUE(terminal_hovered_hyperlink(term) != 0);

    // The child turns on "any-event" mouse reporting.
    static const char tracking[] = "\x1b[?1003h";
    terminal_process_input(term, tracking, strlen(tracking));

    g_state.panel_hide_called = false;
    g_state.set_cursor_called = false;
    ASSERT_TRUE(portty_app_revalidate_hover_after_output(&app));

    ASSERT_EQ(terminal_hovered_hyperlink(term), (uint64_t)0);
    ASSERT_TRUE(g_state.panel_hide_called);
    ASSERT_TRUE(g_state.set_cursor_called);
    ASSERT_EQ(g_state.set_cursor_shape, PORTTY_CURSOR_TEXT);

    destroy_key_mock_term(term);
}

static void test_clear_hover_null_safety(void)
{
    reset_state();
    // Should not crash with NULL app or NULL term.
    portty_app_clear_hover(NULL);
    ASSERT_TRUE(true);
}

static void test_clear_then_revalidate_no_link(void)
{
    // Simulates scroll: clear hover, then revalidate at a position with no link.
    // The revalidation should NOT re-show the panel or set the pointer cursor.
    reset_state();
    TerminalBackend term = { 0 };
    term.hovered_hyperlink_key = 42;
    PorttyApp app = { .term = &term, .backend = &g_stub_backend };

    // Step 1: clear hover (simulates scroll-induced clear)
    portty_app_clear_hover(&app);
    ASSERT_EQ(terminal_hovered_hyperlink(&term), 0);
    ASSERT_TRUE(g_state.panel_hide_called);

    // Step 2: revalidate at invalid position (no link under cursor)
    g_state.panel_hide_called = false;
    g_state.set_cursor_called = false;
    bool changed = portty_app_revalidate_hover(&app, -1, -1);
    ASSERT_FALSE(changed);
    ASSERT_FALSE(g_state.panel_hide_called);
    ASSERT_FALSE(g_state.set_cursor_called);
}

// ---- Real coffer terminal for keypress-during-selection tests ----

static char g_emit_buf[1024];
static size_t g_emit_len = 0;

static void on_emit(const char *data, size_t len, void *user)
{
    (void)user;
    if (g_emit_len + len >= sizeof(g_emit_buf))
        return;
    memcpy(g_emit_buf + g_emit_len, data, len);
    g_emit_len += len;
    g_emit_buf[g_emit_len] = '\0';
}

static void clear_emit(void)
{
    g_emit_len = 0;
    g_emit_buf[0] = '\0';
}

static void feed_str(TerminalBackend *term, const char *s)
{
    terminal_process_input(term, s, strlen(s));
}

static TerminalBackend *create_emit_term(void);

/* ── OSC 5522 clipboard read policy ── */

static void test_clipboard_read_paste_policy(void)
{
    reset_state();
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s",
             "text/plain;charset=utf-8");
    snprintf(g_state.clipboard_data_buf,
             sizeof(g_state.clipboard_data_buf), "%s", "hello");
    PorttyConf conf = { 0 };
    conf.clipboard_read = PORTTY_CLIP_READ_PASTE;
    TerminalBackend *term = create_emit_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend, .conf = &conf };
    portty_app_install_clipboard_read(&app);
    ASSERT_EQ(app.clip_policy.mode, PORTTY_CLIP_READ_PASTE);

    /* A type-list request is always answered. */
    clear_emit();
    feed_str(term, "\x1b]5522;type=read;Lg==\x1b\\");
    ASSERT_STR_EQ(g_emit_buf,
                  "\x1b]5522;type=read:status=OK\x1b\\"
                  "\x1b]5522;type=read:status=DATA:mime=Lg==;"
                  "dGV4dC9wbGFpbjtjaGFyc2V0PXV0Zi04Cg==\x1b\\"
                  "\x1b]5522;type=read:status=DONE\x1b\\");
    ASSERT_EQ(g_state.clipboard_mimes_calls, 1);
    ASSERT_EQ(g_state.clipboard_data_calls, 0);
    ASSERT_EQ(g_state.clipboard_release_calls, 1);

    /* A data request without a password gets exactly EPERM; the backend is
     * never asked for the bytes. */
    clear_emit();
    feed_str(term,
             "\x1b]5522;type=read;"
             "dGV4dC9wbGFpbjtjaGFyc2V0PXV0Zi04\x1b\\");
    ASSERT_STR_EQ(g_emit_buf, "\x1b]5522;type=read:status=EPERM\x1b\\");
    ASSERT_EQ(g_state.clipboard_data_calls, 0);
    ASSERT_EQ(g_state.clipboard_mimes_calls, 1);

    /* The paste event's OTP authorizes one data request (with pw and
     * name), answered with the backend's bytes; a second identical request
     * is refused. */
    const char *otp = portty_clip_policy_issue(&app.clip_policy);
    ASSERT_NOT_NULL(otp);
    char *pw_b64 = base64_encode((const uint8_t *)otp, strlen(otp));
    ASSERT_NOT_NULL(pw_b64);
    char request[256];
    snprintf(request, sizeof(request),
             "\x1b]5522;type=read:pw=%s:name=UGFzdGUgZXZlbnQ=;"
             "dGV4dC9wbGFpbjtjaGFyc2V0PXV0Zi04\x1b\\",
             pw_b64);
    char expected[512];
    snprintf(expected, sizeof(expected),
             "\x1b]5522;type=read:status=OK:pw=%s\x1b\\"
             "\x1b]5522;type=read:status=DATA:"
             "mime=dGV4dC9wbGFpbjtjaGFyc2V0PXV0Zi04:pw=%s;"
             "aGVsbG8=\x1b\\"
             "\x1b]5522;type=read:status=DONE:pw=%s\x1b\\",
             pw_b64, pw_b64, pw_b64);
    clear_emit();
    feed_str(term, request);
    ASSERT_STR_EQ(g_emit_buf, expected);
    ASSERT_EQ(g_state.clipboard_data_calls, 1);
    ASSERT_EQ(g_state.clipboard_mimes_calls, 2);
    ASSERT_EQ(g_state.clipboard_release_calls, 3);

    clear_emit();
    feed_str(term, request);
    char eperm_expected[256];
    snprintf(eperm_expected, sizeof(eperm_expected),
             "\x1b]5522;type=read:status=EPERM:pw=%s\x1b\\", pw_b64);
    ASSERT_STR_EQ(g_emit_buf, eperm_expected);
    ASSERT_EQ(g_state.clipboard_data_calls, 1);
    free(pw_b64);

    terminal_destroy(term);
    free(term);
}

static void test_clipboard_read_off_policy(void)
{
    reset_state();
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s",
             "text/plain;charset=utf-8");
    PorttyConf conf = { 0 };
    conf.clipboard_read = PORTTY_CLIP_READ_OFF;
    TerminalBackend *term = create_emit_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend, .conf = &conf };
    portty_app_install_clipboard_read(&app);
    ASSERT_EQ(app.clip_policy.mode, PORTTY_CLIP_READ_OFF);

    clear_emit();
    feed_str(term, "\x1b[?5522$p");
    ASSERT_STR_EQ(g_emit_buf, "\x1b[?5522;0$y");
    clear_emit();
    feed_str(term, "\x1b]5522;type=read;Lg==\x1b\\");
    ASSERT_STR_EQ(g_emit_buf, "");
    ASSERT_EQ(g_state.clipboard_mimes_calls, 0);
    ASSERT_EQ(g_state.clipboard_data_calls, 0);

    terminal_destroy(term);
    free(term);
}

static void test_paste_event_when_mode_on(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_text, sizeof(g_state.clipboard_text), "%s",
             "hello");
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s",
             "text/plain;charset=utf-8");
    snprintf(g_state.clipboard_data_buf,
             sizeof(g_state.clipboard_data_buf), "%s", "hello");
    PorttyConf conf = { 0 };
    conf.clipboard_read = PORTTY_CLIP_READ_PASTE;
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .conf = &conf,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    portty_app_install_clipboard_read(&app);
    feed_str(term, "\x1b[?5522h");
    ASSERT_TRUE(terminal_clipboard_events_active(term));

    /* A selection pause is released by the paste action itself. */
    terminal_selection_start(term, 0, 0, TERM_SELECT_CHAR);
    terminal_selection_update(term, 0, 2);
    ASSERT_TRUE(terminal_selection_active(term));
    app.selection_paused = true;
    g_state.resume_called = false;

    clear_emit();
    clear_pty_write();
    portty_app_paste_clipboard(&app);

    /* The paste event went to the terminal, no text reached the PTY. */
    ASSERT_EQ(g_pty_write_len, (size_t)0);
    ASSERT_TRUE(strstr(g_emit_buf, "type=read:status=OK:pw=") != NULL);
    ASSERT_TRUE(strstr(g_emit_buf, ":status=DATA:mime=Lg==:pw=") != NULL);
    ASSERT_TRUE(strstr(g_emit_buf, ":status=DONE:pw=") != NULL);
    ASSERT_TRUE(app.clip_policy.otp[0] != '\0');
    ASSERT_TRUE(g_state.resume_called);

    terminal_destroy(term);
    free(term);
}

static void test_paste_text_when_mode_off(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_text, sizeof(g_state.clipboard_text), "%s",
             "hello");
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s",
             "text/plain;charset=utf-8");
    PorttyConf conf = { 0 };
    conf.clipboard_read = PORTTY_CLIP_READ_PASTE;
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .conf = &conf,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    portty_app_install_clipboard_read(&app);
    ASSERT_FALSE(terminal_clipboard_events_active(term));

    clear_emit();
    clear_pty_write();
    portty_app_paste_clipboard(&app);

    ASSERT_STR_EQ(g_pty_write_buf, "hello");
    ASSERT_STR_EQ(g_emit_buf, "");
    ASSERT_EQ(app.clip_policy.otp[0], '\0');

    terminal_destroy(term);
    free(term);
}

/* With the `off` policy the paste action never takes the event branch,
 * even if the terminal mode is somehow on: the text path runs. */
static void test_paste_text_when_policy_off_and_mode_on(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_text, sizeof(g_state.clipboard_text), "%s",
             "hello");
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s",
             "text/plain;charset=utf-8");
    PorttyConf conf = { 0 };
    conf.clipboard_read = PORTTY_CLIP_READ_PASTE;
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .conf = &conf,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    portty_app_install_clipboard_read(&app);
    feed_str(term, "\x1b[?5522h");
    ASSERT_TRUE(terminal_clipboard_events_active(term));
    app.clip_policy.mode = PORTTY_CLIP_READ_OFF;

    clear_emit();
    clear_pty_write();
    portty_app_paste_clipboard(&app);

    ASSERT_STR_EQ(g_pty_write_buf, "hello");
    ASSERT_STR_EQ(g_emit_buf, "");

    terminal_destroy(term);
    free(term);
}

/* An empty clipboard with an image advertised is an image-only paste:
 * the child receives an empty bracketed paste (no text), not nothing.
 * Non-image empty clipboards stay silent, and bracketed paste off stays
 * silent too. */
static void test_paste_empty_paste_for_image_clipboard(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s", "image/png");
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    feed_str(term, "\x1b[?2004h");
    ASSERT_TRUE(terminal_get_mode(term, CFR_MODE_BRACKETED_PASTE));

    portty_app_paste_clipboard(&app);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[200~\x1b[201~");
    ASSERT_EQ(g_pty_write_len, (size_t)0);
    ASSERT_EQ(g_state.clipboard_mimes_calls, 1);

    /* The empty paste releases an active selection's PTY pause. */
    terminal_process_input(term, "sel text\r\n", 10);
    terminal_selection_start(term, 0, 0, TERM_SELECT_WORD);
    ASSERT_TRUE(terminal_selection_active(term));
    app.selection_paused = true;
    g_state.resume_called = false;
    clear_emit();
    clear_pty_write();
    portty_app_paste_clipboard(&app);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[200~\x1b[201~");
    ASSERT_TRUE(g_state.resume_called);

    /* Bracketed paste off: nothing may be written. */
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s", "image/png");
    TerminalBackend *plain_term = create_emit_term();
    PorttyApp plain_app = {
        .term = plain_term,
        .backend = &g_stub_backend,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    portty_app_paste_clipboard(&plain_app);
    ASSERT_STR_EQ(g_emit_buf, "");
    ASSERT_EQ(g_pty_write_len, (size_t)0);

    /* An empty clipboard advertising no image (or a non-image type) emits
     * nothing. */
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s",
             "text/plain;charset=utf-8 application/octet-stream");
    TerminalBackend *other_term = create_emit_term();
    PorttyApp other_app = {
        .term = other_term,
        .backend = &g_stub_backend,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    feed_str(other_term, "\x1b[?2004h");
    portty_app_paste_clipboard(&other_app);
    ASSERT_STR_EQ(g_emit_buf, "");
    ASSERT_EQ(g_pty_write_len, (size_t)0);

    terminal_destroy(term);
    free(term);
    terminal_destroy(plain_term);
    free(plain_term);
    terminal_destroy(other_term);
    free(other_term);
}

/* A file manager copy is a text/uri-list (with no text): pasting it sends
 * the local paths through the drop path as shell-quoted words, even when
 * the clipboard also advertises an image type — the uri-list is not an
 * image-only clipboard. */
static void test_paste_uri_list_pastes_like_drop(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s",
             "text/uri-list image/png");
    snprintf(g_state.clipboard_uri_list,
             sizeof(g_state.clipboard_uri_list), "%s",
             "# comment\r\nfile:///tmp/a%20b.txt\r\nfile:///tmp/c.txt\r\n");
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    feed_str(term, "\x1b[?2004h");

    clear_emit();
    clear_pty_write();
    portty_app_paste_clipboard(&app);

    const char *paths[] = { "/tmp/a b.txt", "/tmp/c.txt" };
    char *expected = shell_quote_join(paths, 2);
    ASSERT_NOT_NULL(expected);
    ASSERT_STR_EQ(g_pty_write_buf, expected);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[200~\x1b[201~");
    ASSERT_EQ(g_state.clipboard_data_calls, 1);
    ASSERT_EQ(g_state.clipboard_release_calls, 1);
    ASSERT_EQ(g_state.clipboard_mimes_calls, 0);
    free(expected);

    terminal_destroy(term);
    free(term);
}

/* GNOME's x-special/gnome-copied-files carries a copy/cut first line
 * before the URIs; it is a fallback when text/uri-list is unavailable. */
static void test_paste_gnome_copied_files_as_drop(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s",
             "x-special/gnome-copied-files");
    snprintf(g_state.clipboard_gnome_files,
             sizeof(g_state.clipboard_gnome_files), "%s",
             "copy\nfile:///tmp/hello%20world.txt\n");
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .pty = (PtyContext *)&fake_pty_storage,
    };

    portty_app_paste_clipboard(&app);

    const char *paths[] = { "/tmp/hello world.txt" };
    char *expected = shell_quote_join(paths, 1);
    ASSERT_NOT_NULL(expected);
    ASSERT_STR_EQ(g_pty_write_buf, expected);
    ASSERT_EQ(g_state.clipboard_data_calls, 2);
    ASSERT_EQ(g_state.clipboard_release_calls, 1);
    ASSERT_EQ(g_state.clipboard_mimes_calls, 0);
    free(expected);

    terminal_destroy(term);
    free(term);
}

/* A uri-list carrying no local file falls through: an image-only
 * clipboard still gets the empty bracketed paste, not a bogus path. */
static void test_paste_nonlocal_uri_list_falls_through(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s",
             "text/uri-list image/png");
    snprintf(g_state.clipboard_uri_list,
             sizeof(g_state.clipboard_uri_list), "%s",
             "https://example.com/a\n#comment\n");
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    feed_str(term, "\x1b[?2004h");

    portty_app_paste_clipboard(&app);

    ASSERT_STR_EQ(g_pty_write_buf, "");
    ASSERT_STR_EQ(g_emit_buf, "\x1b[200~\x1b[201~");
    ASSERT_EQ(g_state.clipboard_data_calls, 2);
    ASSERT_EQ(g_state.clipboard_mimes_calls, 1);

    terminal_destroy(term);
    free(term);
}

/* Middle-click pastes the primary selection, not the clipboard, through
 * the same bracketed/sanitized writer; it also works on the alternate
 * screen when the child does not own the pointer. An empty primary
 * selection pastes nothing (no clipboard fallback). */
static void test_middle_click_pastes_primary_selection(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_text, sizeof(g_state.clipboard_text), "%s",
             "clipboard text");
    snprintf(g_state.primary_text, sizeof(g_state.primary_text), "%s",
             "primary text");
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    feed_str(term, "\x1b[?2004h");

    ASSERT_TRUE(
        portty_app_handle_pointer_button(&app, 10, 10, 2, true, 1, 0));
    ASSERT_STR_EQ(g_pty_write_buf, "primary text");
    ASSERT_STR_EQ(g_emit_buf, "\x1b[200~\x1b[201~");
    ASSERT_EQ(g_state.clipboard_data_calls, 1);
    ASSERT_EQ(g_state.clipboard_release_calls, 1);

    /* Alternate screen without mouse tracking: the host still handles
     * middle click. */
    feed_str(term, "\x1b[?1049h");
    ASSERT_TRUE(terminal_is_altscreen(term));
    clear_emit();
    clear_pty_write();
    ASSERT_TRUE(
        portty_app_handle_pointer_button(&app, 10, 10, 2, true, 1, 0));
    ASSERT_STR_EQ(g_pty_write_buf, "primary text");
    ASSERT_STR_EQ(g_emit_buf, "\x1b[200~\x1b[201~");

    /* Empty primary selection: nothing is pasted; the clipboard is not a
     * fallback. */
    snprintf(g_state.primary_text, sizeof(g_state.primary_text), "%s", "");
    clear_emit();
    clear_pty_write();
    ASSERT_TRUE(
        portty_app_handle_pointer_button(&app, 10, 10, 2, true, 1, 0));
    ASSERT_EQ(g_pty_write_len, (size_t)0);
    ASSERT_STR_EQ(g_emit_buf, "");

    /* Mouse tracking owns the pointer: the click is forwarded to the
     * child instead of pasting the primary selection. */
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.primary_text, sizeof(g_state.primary_text), "%s",
             "primary text");
    TerminalBackend *track_term = create_emit_term();
    PorttyApp track_app = {
        .term = track_term,
        .backend = &g_stub_backend,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    feed_str(track_term, "\x1b[?1000h");
    ASSERT_TRUE(terminal_get_mouse_mode(track_term) > 0);
    ASSERT_TRUE(portty_app_handle_pointer_button(&track_app, 10, 10, 2, true,
                                                 1, 0));
    ASSERT_EQ(g_pty_write_len, (size_t)0);
    ASSERT_TRUE(g_emit_buf[0] != '\0');

    terminal_destroy(term);
    free(term);
    terminal_destroy(track_term);
    free(track_term);
}

/* A dropped filename or clipboard payload carrying its own bracketed-paste
 * end marker must not split the paste: the ESC and other terminal controls
 * are stripped before the payload reaches the PTY, and the paste markers
 * stay intact. */
static void test_paste_payload_strips_terminal_controls(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    feed_str(term, "\x1b[?2004h");
    ASSERT_TRUE(terminal_get_mode(term, CFR_MODE_BRACKETED_PASTE));

    /* File drop: the path's ESC[201~ loses its ESC and stays one quoted
     * word inside the terminal's own paste markers. */
    const char *paths[] = { "/tmp/evil-\x1b[201~; echo PWNED #" };
    const char *sanitized[] = { "/tmp/evil-[201~; echo PWNED #" };
    char *expected = shell_quote_join(sanitized, 1);
    ASSERT_NOT_NULL(expected);
    clear_emit();
    clear_pty_write();
    portty_app_handle_drop(&app, paths, 1);
    ASSERT_STR_EQ(g_pty_write_buf, expected);
    free(expected);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[200~\x1b[201~");
    ASSERT_NULL(strchr(g_pty_write_buf, '\x1b'));

    /* Clipboard text goes through the same writer; BEL disappears too. */
    snprintf(g_state.clipboard_text, sizeof(g_state.clipboard_text), "%s",
             "evil-\x1b[201~; echo PWNED #\x07");
    clear_emit();
    clear_pty_write();
    portty_app_paste_clipboard(&app);
    ASSERT_STR_EQ(g_pty_write_buf, "evil-[201~; echo PWNED #");
    ASSERT_STR_EQ(g_emit_buf, "\x1b[200~\x1b[201~");
    ASSERT_NULL(strchr(g_pty_write_buf, '\x1b'));

    terminal_destroy(term);
    free(term);
}

/* A failed paste event (no clipboard to list) revokes the OTP and falls
 * back to the text path. */
static void test_paste_event_failure_falls_back(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    snprintf(g_state.clipboard_text, sizeof(g_state.clipboard_text), "%s",
             "hello");
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s", "");
    PorttyConf conf = { 0 };
    conf.clipboard_read = PORTTY_CLIP_READ_PASTE;
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .conf = &conf,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    portty_app_install_clipboard_read(&app);
    feed_str(term, "\x1b[?5522h");
    ASSERT_TRUE(terminal_clipboard_events_active(term));

    const char *pre = portty_clip_policy_issue(&app.clip_policy);
    ASSERT_NOT_NULL(pre);
    char pre_otp[33];
    memcpy(pre_otp, pre, sizeof(pre_otp));

    clear_emit();
    clear_pty_write();
    portty_app_paste_clipboard(&app);

    ASSERT_STR_EQ(g_pty_write_buf, "hello");
    ASSERT_EQ(app.clip_policy.otp[0], '\0');
    ASSERT_EQ(g_state.clipboard_data_calls, 0);

    /* A follow-up data request with the earlier password is denied. */
    char *pw_b64 = base64_encode((const uint8_t *)pre_otp, strlen(pre_otp));
    ASSERT_NOT_NULL(pw_b64);
    char request[256];
    snprintf(request, sizeof(request),
             "\x1b]5522;type=read:pw=%s:name=UGFzdGUgZXZlbnQ=;"
             "dGV4dC9wbGFpbjtjaGFyc2V0PXV0Zi04\x1b\\",
             pw_b64);
    clear_emit();
    feed_str(term, request);
    ASSERT_TRUE(strstr(g_emit_buf, "type=read:status=EPERM") != NULL);
    ASSERT_EQ(g_state.clipboard_data_calls, 0);
    free(pw_b64);

    terminal_destroy(term);
    free(term);
}

static void test_clipboard_read_always_policy(void)
{
    reset_state();
    snprintf(g_state.clipboard_mimes_list,
             sizeof(g_state.clipboard_mimes_list), "%s",
             "text/plain;charset=utf-8 oversized/type");
    snprintf(g_state.clipboard_data_buf,
             sizeof(g_state.clipboard_data_buf), "%s", "hi");
    PorttyConf conf = { 0 };
    conf.clipboard_read = PORTTY_CLIP_READ_ALWAYS;
    TerminalBackend *term = create_emit_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend, .conf = &conf };
    portty_app_install_clipboard_read(&app);
    ASSERT_EQ(app.clip_policy.mode, PORTTY_CLIP_READ_ALWAYS);

    /* No password needed. */
    clear_emit();
    feed_str(term,
             "\x1b]5522;type=read;"
             "dGV4dC9wbGFpbjtjaGFyc2V0PXV0Zi04\x1b\\");
    ASSERT_STR_EQ(g_emit_buf,
                  "\x1b]5522;type=read:status=OK\x1b\\"
                  "\x1b]5522;type=read:status=DATA:"
                  "mime=dGV4dC9wbGFpbjtjaGFyc2V0PXV0Zi04;aGk=\x1b\\"
                  "\x1b]5522;type=read:status=DONE\x1b\\");
    ASSERT_EQ(g_state.clipboard_data_calls, 1);

    /* A type the backend refuses (over its cap -> NULL) is simply absent
     * from the reply. */
    clear_emit();
    feed_str(term,
             "\x1b]5522;type=read;"
             "dGV4dC9wbGFpbjtjaGFyc2V0PXV0Zi04IG92ZXJzaXplZC90eXBl\x1b\\");
    ASSERT_STR_EQ(g_emit_buf,
                  "\x1b]5522;type=read:status=OK\x1b\\"
                  "\x1b]5522;type=read:status=DATA:"
                  "mime=dGV4dC9wbGFpbjtjaGFyc2V0PXV0Zi04;aGk=\x1b\\"
                  "\x1b]5522;type=read:status=DONE\x1b\\");
    ASSERT_EQ(g_state.clipboard_data_calls, 3);

    terminal_destroy(term);
    free(term);
}

/* A terminal with no key mock: what the engine actually writes goes into
 * g_emit_buf, so the wire format can be asserted. */
static TerminalBackend *create_emit_term(void)
{
    CfrConfig cfg = CFR_CONFIG_DEFAULTS;
    cfg.rows = 24;
    cfg.cols = 80;
    cfg.cell_w_px = 10;
    cfg.cell_h_px = 6;
    TerminalBackend *term = term_cfr_new(&cfg);
    if (term)
        terminal_set_output_callback(term, on_emit, NULL);
    clear_emit();
    return term;
}

static int mock_send_key_call_count = 0;
static int mock_last_key_sent = 0;
static int mock_last_mod_sent = 0;
static CfrKeyEvent mock_last_key_event = CFR_KEY_PRESS;

static void mock_send_key_event(TerminalBackend *term, int key, int mod,
                                CfrKeyEvent event)
{
    (void)term;
    mock_send_key_call_count++;
    mock_last_key_sent = key;
    mock_last_mod_sent = mod;
    mock_last_key_event = event;
}

static TerminalBackend *create_key_mock_term(void)
{
    CfrConfig cfg = CFR_CONFIG_DEFAULTS;
    cfg.rows = 24;
    cfg.cols = 80;
    cfg.cell_w_px = 10;
    cfg.cell_h_px = 6;
    TerminalBackend *term = term_cfr_new(&cfg);
    if (term)
        term->send_key_event = mock_send_key_event;
    return term;
}

static void destroy_key_mock_term(TerminalBackend *term)
{
    terminal_destroy(term);
    free(term);
}

/* BEL shows a notification panel — portty has no audible bell. With no title
 * set there is no detail line. */
static void test_bell_notifies_panel(void)
{
    reset_state();
    PorttyApp app = { 0 };
    app.backend = &g_stub_backend;

    portty_app_bell(&app);
    ASSERT_TRUE(g_state.notify_called);
    ASSERT_STR_EQ(g_state.notification_title, "Bell");
    ASSERT_STR_EQ(g_state.notification_body, "");
    ASSERT_EQ(g_state.notification_level, PORTTY_PANEL_LEVEL_INFO);
    ASSERT_EQ(g_state.notification_flags, 0u);
    ASSERT_TRUE(g_state.notify_ttl_ms > 0);

    // With no config the default is `unfocused`: a focused window stays quiet.
    g_state.notify_called = false;
    g_state.focused = true;
    portty_app_bell(&app);
    ASSERT_FALSE(g_state.notify_called);

    // A NULL app must be inert.
    g_state.notify_called = false;
    portty_app_bell(NULL);
    ASSERT_FALSE(g_state.notify_called);
}

/* The detail line is the window title: the one piece of context portty has
 * about which program rang. */
static void test_bell_body_carries_window_title(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    const char *osc = "\x1b]2;make -j8\a";
    terminal_process_input(term, osc, strlen(osc));
    ASSERT_STR_EQ(terminal_get_title(term), "make -j8");

    portty_app_bell(&app);
    ASSERT_TRUE(g_state.notify_called);
    ASSERT_STR_EQ(g_state.notification_title, "Bell");
    ASSERT_STR_EQ(g_state.notification_body, "make -j8");

    destroy_key_mock_term(term);
}

/* `bell` decides when the panel shows: `none` never, `unfocused` only while
 * the window lacks focus, `always` regardless. */
static void test_bell_respects_config_modes(void)
{
    reset_state();
    PorttyApp app = { 0 };
    app.backend = &g_stub_backend;
    PorttyConf conf = { 0 };
    app.conf = &conf;

    conf.bell = PORTTY_BELL_NONE;
    g_state.focused = true;
    portty_app_bell(&app);
    ASSERT_FALSE(g_state.notify_called);

    conf.bell = PORTTY_BELL_UNFOCUSED;
    portty_app_bell(&app);
    ASSERT_FALSE(g_state.notify_called); // focused: silent

    g_state.focused = false;
    portty_app_bell(&app);
    ASSERT_TRUE(g_state.notify_called);

    reset_state();
    conf.bell = PORTTY_BELL_ALWAYS;
    g_state.focused = true;
    portty_app_bell(&app);
    ASSERT_TRUE(g_state.notify_called);
}

/* One panel slot: a BEL arriving while a message is still up is dropped
 * instead of restacking the slot, so a program ringing in a loop cannot pin
 * the panel there. */
static void test_bell_does_not_restack_message(void)
{
    reset_state();
    PorttyApp app = { 0 };
    app.backend = &g_stub_backend;

    g_state.notify_showing = true;
    portty_app_bell(&app);
    ASSERT_FALSE(g_state.notify_called);
}

static void test_keypress_does_not_clear_selection(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    // Start a selection
    terminal_selection_start(term, 5, 10, TERM_SELECT_CHAR);
    ASSERT_TRUE(terminal_selection_active(term));

    // Press arrow down — should NOT clear selection
    KeyboardResult r = portty_app_handle_key(&app, TERM_KEY_DOWN,
                                             TERM_MOD_NONE, 0);
    ASSERT_TRUE(terminal_selection_active(term));
    ASSERT_TRUE(r.handled);
    ASSERT_EQ(mock_send_key_call_count, 1);
    ASSERT_EQ(mock_last_key_sent, TERM_KEY_DOWN);

    destroy_key_mock_term(term);
}

static void test_keypress_resumes_pty_during_selection(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    // Start selection → callback would pause PTY
    terminal_selection_start(term, 5, 10, TERM_SELECT_CHAR);
    portty_app_selection_change(true, &app);
    ASSERT_TRUE(g_state.pause_called);
    ASSERT_FALSE(g_state.resume_called);

    // Reset resume flag to detect the resume from keypress
    g_state.resume_called = false;
    g_state.pause_called = false;

    // Press a key — should resume PTY so the app can respond
    portty_app_handle_key(&app, TERM_KEY_DOWN, TERM_MOD_NONE, 0);
    ASSERT_TRUE(g_state.resume_called);

    destroy_key_mock_term(term);
}

static void test_ctrl_c_still_copies_and_clears(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    // Use word selection so there's actual text to copy
    terminal_selection_start(term, 5, 10, TERM_SELECT_WORD);
    ASSERT_TRUE(terminal_selection_active(term));

    // Ctrl+C should copy and clear
    KeyboardResult r = portty_app_handle_key(&app, TERM_KEY_NONE,
                                             TERM_MOD_CTRL, 'c');
    ASSERT_FALSE(terminal_selection_active(term));
    ASSERT_TRUE(r.handled);

    destroy_key_mock_term(term);
}

static void test_text_input_does_not_clear_selection(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    terminal_selection_start(term, 5, 10, TERM_SELECT_CHAR);
    ASSERT_TRUE(terminal_selection_active(term));

    // Text input should NOT clear selection
    KeyboardResult r = portty_app_handle_text(&app, "a");
    ASSERT_TRUE(terminal_selection_active(term));
    ASSERT_EQ(r.len, 1);

    destroy_key_mock_term(term);
}

// ---- Panel close-button hover (motion wiring) ----

static void test_panel_hover_on_motion(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    // Motion over a panel close button: hover is set and reported changed.
    g_state.hit_test_id = 3;
    g_state.hit_test_close = true;
    bool changed = portty_app_handle_pointer_motion(&app, 100, 50, false, 0);
    ASSERT_TRUE(changed);
    ASSERT_EQ(app.hovered_panel_id, 3);
    ASSERT_EQ(g_state.panel_set_hover_calls, 1);
    ASSERT_EQ(g_state.hover_set_id, 3);
    ASSERT_TRUE(g_state.hover_set_value);

    // Motion off the close button: hover is cleared.
    g_state.hit_test_close = false;
    changed = portty_app_handle_pointer_motion(&app, 100, 50, false, 0);
    ASSERT_TRUE(changed);
    ASSERT_EQ(app.hovered_panel_id, 0);
    ASSERT_EQ(g_state.panel_set_hover_calls, 2);
    ASSERT_EQ(g_state.hover_set_id, 3);
    ASSERT_FALSE(g_state.hover_set_value);

    // Motion with no change: no redundant backend calls.
    changed = portty_app_handle_pointer_motion(&app, 100, 50, false, 0);
    ASSERT_FALSE(changed);
    ASSERT_EQ(g_state.panel_set_hover_calls, 2);

    destroy_key_mock_term(term);
}

static void test_panel_hover_click_hides_and_resets(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    // Hover the close button...
    g_state.hit_test_id = 3;
    g_state.hit_test_close = true;
    portty_app_handle_pointer_motion(&app, 100, 50, false, 0);
    ASSERT_EQ(app.hovered_panel_id, 3);

    // ...then click it: panel hides and hover state resets.
    bool changed = portty_app_handle_pointer_button(&app, 100, 50, 1, true, 1, 0);
    ASSERT_TRUE(changed);
    ASSERT_TRUE(g_state.panel_hide_called);
    ASSERT_EQ(g_state.panel_hide_id, 3);
    ASSERT_EQ(app.hovered_panel_id, 0);

    destroy_key_mock_term(term);
}

/* A selection drag that leaves the window and comes back must keep following
 * the pointer. The compositor stops sending coordinates while the pointer is
 * physically outside the surface, so the drag has to survive that gap; only
 * the button release may end it. */
static void test_drag_survives_leaving_the_window(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    ASSERT_NOT_NULL(term);
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    // Press on row 1, column 2 (the stub reports 10x6 px cells), drag to 6.
    portty_app_handle_pointer_button(&app, 25, 9, 1, true, 1, 0);
    ASSERT_TRUE(app.drag_in_progress);
    portty_app_handle_pointer_motion(&app, 65, 9, true, 0);
    ASSERT_TRUE(terminal_selection_active(term));
    ASSERT_EQ(cfr_selection_get(term_cfr_get_cfr_term(term))->end.col, 6);

    // The pointer leaves the window: no motion arrives and the leave must not
    // end the drag.
    portty_app_handle_mouse_leave(&app, 799, 9);
    ASSERT_TRUE(app.drag_in_progress);
    ASSERT_TRUE(terminal_selection_active(term));

    // Back inside: the selection follows the pointer again.
    portty_app_handle_mouse_enter(&app);
    portty_app_handle_pointer_motion(&app, 115, 9, true, 0);
    ASSERT_EQ(cfr_selection_get(term_cfr_get_cfr_term(term))->end.col, 11);

    // Only the release ends the drag; motion afterwards leaves it alone.
    portty_app_handle_pointer_button(&app, 115, 9, 1, false, 0, 0);
    ASSERT_FALSE(app.drag_in_progress);
    portty_app_handle_pointer_motion(&app, 205, 9, false, 0);
    ASSERT_EQ(cfr_selection_get(term_cfr_get_cfr_term(term))->end.col, 11);

    destroy_key_mock_term(term);
}

static void test_clear_hover_clears_panel_hover(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    g_state.hit_test_id = 3;
    g_state.hit_test_close = true;
    portty_app_handle_pointer_motion(&app, 100, 50, false, 0);
    ASSERT_EQ(app.hovered_panel_id, 3);

    // clear_hover (focus lost, scroll, leave) must also drop panel hover.
    portty_app_clear_hover(&app);
    ASSERT_EQ(app.hovered_panel_id, 0);
    ASSERT_EQ(g_state.hover_set_id, 3);
    ASSERT_FALSE(g_state.hover_set_value);

    destroy_key_mock_term(term);
}

// ---- State dump notification ----

// The path separator the dump uses when it joins a directory and a file
// name.
#ifdef _WIN32
#define DUMP_SEP '\\'
#else
#define DUMP_SEP '/'
#endif

// The last path separator in `s`, of either kind: a path can carry both
// (a Windows temp path handed to the test by the environment, say).
static const char *last_sep(const char *s)
{
    const char *last = NULL;
    for (const char *p = s; *p; p++)
        if (*p == '/' || *p == '\\')
            last = p;
    return last;
}

// Create a scratch directory for the dump test. Returns a malloc'd path the
// caller must free, or NULL on failure.
static char *make_temp_dir(void)
{
#ifdef _WIN32
    char base[MAX_PATH];
    if (GetTempPathA(MAX_PATH, base) == 0)
        return NULL;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%sportty_test_dump_%lu", base,
             (unsigned long)GetCurrentProcessId());
    if (CreateDirectoryA(path, NULL) == 0 &&
        GetLastError() != ERROR_ALREADY_EXISTS)
        return NULL;
    return strdup(path);
#else
    char tmpl[] = "/tmp/portty_test_dump_XXXXXX";
    if (!mkdtemp(tmpl))
        return NULL;
    return strdup(tmpl);
#endif
}

// Create a regular file inside `dir`; the caller must free the path.
static char *make_blocker_file(const char *dir)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/blocker", dir);
    FILE *f = fopen(path, "wb");
    if (!f)
        return NULL;
    fputs("x", f);
    fclose(f);
    return strdup(path);
}

static void remove_temp_dir(const char *dir)
{
#ifdef _WIN32
    _rmdir(dir);
#else
    rmdir(dir);
#endif
}

static void test_ctrl_shift_f7_notifies_dump_result(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    char *dir = make_temp_dir();
    ASSERT_NOT_NULL(dir);

    PorttyConf conf = { 0 };
    conf.dump_dir = dir; // keep the dump out of the user's state directory
    PorttyApp app = { .term = term, .backend = &g_stub_backend, .conf = &conf };

    KeyboardResult r = portty_app_handle_key(&app, TERM_KEY_F7,
                                             TERM_MOD_CTRL | TERM_MOD_SHIFT, 0);
    ASSERT_TRUE(r.handled);
    ASSERT_TRUE(g_state.notify_called);
    ASSERT_EQ(g_state.notification_level, PORTTY_PANEL_LEVEL_INFO);
    ASSERT_EQ(g_state.notification_flags, 0u);
    ASSERT_TRUE(g_state.notify_ttl_ms > 0);
    ASSERT_STR_EQ(g_state.notification_title, "State dump written");

    // The panel shows the path elided to the grid width, so it keeps the
    // tail: the file name stays visible however long the path is.
    const char *sep = last_sep(g_state.notification_body);
    ASSERT_NOT_NULL(sep);
    const char *name = sep + 1;
    ASSERT_TRUE(strncmp(name, "portty-state-", 13) == 0);
    ASSERT_TRUE(strstr(name, ".json") != NULL);

    // The dump landed in the scratch directory, under the name the panel
    // shows.
    char full[1024];
    snprintf(full, sizeof(full), "%s%c%s", dir, DUMP_SEP, name);
    FILE *f = fopen(full, "rb");
    ASSERT_NOT_NULL(f);
    if (f)
        fclose(f);

    remove(full);
    remove_temp_dir(dir);
    free(dir);
    destroy_key_mock_term(term);
}

/* Ctrl+Delete resets the input-protocol state. A program that pushed
 * the kitty keyboard protocol and died without popping it leaves every
 * Ctrl+key encoded as CSI-u, which a shell cannot read. */
static void test_ctrl_delete_resets_input_state(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    terminal_process_input(term, "\x1b[>1u", 6);
    ASSERT_EQ(terminal_get_kitty_kb_flags(term), 1);

    int keys_before = mock_send_key_call_count;
    KeyboardResult r = portty_app_handle_key(&app, TERM_KEY_DEL,
                                             TERM_MOD_CTRL, 0);
    ASSERT_TRUE(r.handled);
    ASSERT_EQ(terminal_get_kitty_kb_flags(term), 0);

    /* The chord is consumed by portty — it never reaches the app. */
    ASSERT_EQ(mock_send_key_call_count, keys_before);
    ASSERT_TRUE(g_state.notify_called);
    ASSERT_EQ(g_state.notification_level, PORTTY_PANEL_LEVEL_INFO);
    ASSERT_STR_EQ(g_state.notification_title, "Terminal reset");

    destroy_key_mock_term(term);
}

/* Ctrl+Shift+F8 does the full reset: the screen is cleared, like the
 * shell command `reset` does. */
static void test_ctrl_shift_f8_resets_terminal(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    terminal_process_input(term, "hello", 5);
    TerminalCell cell;
    ASSERT_EQ(terminal_get_cell(term, 0, 0, &cell), 0);
    ASSERT_EQ(cell.cp, (uint32_t)'h');

    KeyboardResult r = portty_app_handle_key(&app, TERM_KEY_F8,
                                             TERM_MOD_CTRL | TERM_MOD_SHIFT, 0);
    ASSERT_TRUE(r.handled);
    ASSERT_EQ(terminal_get_cell(term, 0, 0, &cell), 0);
    ASSERT_EQ(cell.cp, 0);
    ASSERT_TRUE(g_state.notify_called);
    ASSERT_STR_EQ(g_state.notification_title, "Terminal fully reset");

    destroy_key_mock_term(term);
}

/* A release or repeat only ever reaches the child: the host's own chords
 * fire once, on the press. */

/* Releasing Ctrl+Shift+C must not copy again, and must not consume the
 * selection the press left behind. */
static void test_release_does_not_repeat_the_copy(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    terminal_selection_start(term, 5, 10, TERM_SELECT_WORD);
    ASSERT_TRUE(terminal_selection_active(term));

    KeyboardResult r = portty_app_handle_key_event(
        &app, TERM_KEY_NONE, TERM_MOD_CTRL | TERM_MOD_SHIFT, 'C',
        0, CFR_KEY_RELEASE);
    ASSERT_TRUE(r.handled);
    ASSERT_TRUE(terminal_selection_active(term));
    ASSERT_STR_EQ(g_state.clipboard_text, ""); // nothing copied on release

    destroy_key_mock_term(term);
}

/* Releasing Ctrl+Delete must not pop the keyboard stack a second time. */
static void test_release_does_not_reset_input_state(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    terminal_process_input(term, "\x1b[>1u", 6);
    ASSERT_EQ(terminal_get_kitty_kb_flags(term), 1);

    KeyboardResult r = portty_app_handle_key_event(
        &app, TERM_KEY_DEL, TERM_MOD_CTRL, 0, 0, CFR_KEY_RELEASE);
    ASSERT_TRUE(r.handled);
    ASSERT_EQ(terminal_get_kitty_kb_flags(term), 1); // still pushed
    ASSERT_FALSE(g_state.notify_called);

    destroy_key_mock_term(term);
}

/* Releasing Ctrl+Shift+F8 must not clear the screen. */
static void test_release_does_not_reset_the_terminal(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    terminal_process_input(term, "hello", 5);
    KeyboardResult r = portty_app_handle_key_event(
        &app, TERM_KEY_F8, TERM_MOD_CTRL | TERM_MOD_SHIFT, 0, 0, CFR_KEY_RELEASE);
    ASSERT_TRUE(r.handled);

    TerminalCell cell;
    ASSERT_EQ(terminal_get_cell(term, 0, 0, &cell), 0);
    ASSERT_EQ(cell.cp, (uint32_t)'h');
    ASSERT_FALSE(g_state.notify_called);

    destroy_key_mock_term(term);
}

/* With `CSI > 2 u` pushed by the child, a release and a repeat carry the
 * kitty event sub-field in their modifier parameter. */
static void test_key_events_carry_the_event_subfield(void)
{
    reset_state();
    TerminalBackend *term = create_emit_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    terminal_process_input(term, "\x1b[>2u", 6);

    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_UP, TERM_MOD_NONE, 0,
                                0, CFR_KEY_PRESS);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[A");

    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_UP, TERM_MOD_NONE, 0,
                                0, CFR_KEY_REPEAT);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[1;1:2A");

    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_UP, TERM_MOD_NONE, 0,
                                0, CFR_KEY_RELEASE);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[1;1:3A");

    destroy_key_mock_term(term);
}

/* Without the flag the child never sees a release. With Report event
 * types a release is a CSI-u key even for a text key: the press was text,
 * but the release has no text, so the event type needs the key form. */
static void test_release_silent_without_flag_csi_u_with_it(void)
{
    reset_state();
    TerminalBackend *term = create_emit_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_UP, TERM_MOD_NONE, 0,
                                0, CFR_KEY_RELEASE);
    ASSERT_EQ(g_emit_len, (size_t)0);

    terminal_process_input(term, "\x1b[>2u", 6);
    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_NONE, TERM_MOD_NONE, 'q',
                                0, CFR_KEY_RELEASE);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[113;1:3u");

    destroy_key_mock_term(term);
}

/* Autorepeat is a press when the child has not asked for event types: the
 * legacy protocol has no other way to report it, so holding Backspace or an
 * arrow key keeps working in a plain shell. */
static void test_repeat_without_the_flag_is_a_press(void)
{
    reset_state();
    TerminalBackend *term = create_emit_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_LEFT, TERM_MOD_NONE, 0,
                                0, CFR_KEY_REPEAT);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[D");

    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_BACKSPACE, TERM_MOD_NONE, 0,
                                0, CFR_KEY_REPEAT);
    ASSERT_STR_EQ(g_emit_buf, "\x7f");

    /* Ctrl+W is a control byte, not an escape code: same rule. */
    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_NONE, TERM_MOD_CTRL, 'w',
                                0, CFR_KEY_REPEAT);
    ASSERT_STR_EQ(g_emit_buf, "\x17");

    destroy_key_mock_term(term);
}

/* The key code is the unshifted codepoint and Shift travels in the
 * modifier mask: Ctrl+Shift+1 is CSI 49;6u, not the shifted '!'. The
 * legacy encoder folds Shift into non-letters for Shift+Alt instead. */
static void test_shifted_key_keeps_the_unshifted_code(void)
{
    reset_state();
    TerminalBackend *term = create_emit_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    terminal_process_input(term, "\x1b[>1u", 6);
    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_NONE,
                                TERM_MOD_CTRL | TERM_MOD_SHIFT, '1', '!',
                                CFR_KEY_PRESS);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[49;6u");

    terminal_reset_input_state(term);
    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_NONE,
                                TERM_MOD_ALT | TERM_MOD_SHIFT, '1', '!',
                                CFR_KEY_PRESS);
    ASSERT_STR_EQ(g_emit_buf, "\x1b!");

    destroy_key_mock_term(term);
}

/* The backend forwards a text key as its unshifted code point, with Shift
 * in the modifier mask and the shifted form alongside. The host shortcuts
 * name the shifted form, so they must match that identity — Ctrl+Shift+N
 * with code point 'n' and shifted 'N' still spawns a window, and
 * Ctrl+Shift+C still copies. */
static void test_host_shortcuts_match_the_shifted_form(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    KeyboardResult r = portty_app_handle_key_event(
        &app, TERM_KEY_NONE, TERM_MOD_CTRL | TERM_MOD_SHIFT, 'n', 'N',
        CFR_KEY_PRESS);
    ASSERT_TRUE(r.handled);
    ASSERT_TRUE(g_state.spawn_called);

    terminal_process_input(term, "copy me\r\n", 9);
    terminal_selection_start(term, 0, 0, TERM_SELECT_WORD);
    ASSERT_TRUE(terminal_selection_active(term));
    r = portty_app_handle_key_event(&app, TERM_KEY_NONE,
                                    TERM_MOD_CTRL | TERM_MOD_SHIFT, 'c', 'C',
                                    CFR_KEY_PRESS);
    ASSERT_TRUE(r.handled);
    ASSERT_STR_EQ(g_state.clipboard_text, "copy");

    destroy_key_mock_term(term);
}

/* Host copy/paste classification: Ctrl+Shift works everywhere, Cmd+C/V
 * (Super without Ctrl or Alt) only when macOS is the host. */
static void test_host_shortcut_classification(void)
{
    ASSERT_EQ(portty_host_shortcut('c', 'C', TERM_MOD_CTRL | TERM_MOD_SHIFT,
                                   false),
              PORTTY_HOST_SHORTCUT_COPY);
    ASSERT_EQ(portty_host_shortcut('v', 'V', TERM_MOD_CTRL | TERM_MOD_SHIFT,
                                   true),
              PORTTY_HOST_SHORTCUT_PASTE);

    ASSERT_EQ(portty_host_shortcut('c', 'C', TERM_MOD_SUPER, false),
              PORTTY_HOST_SHORTCUT_NONE);
    ASSERT_EQ(portty_host_shortcut('v', 'V', TERM_MOD_SUPER, false),
              PORTTY_HOST_SHORTCUT_NONE);

    ASSERT_EQ(portty_host_shortcut('c', 'C', TERM_MOD_SUPER, true),
              PORTTY_HOST_SHORTCUT_COPY);
    ASSERT_EQ(portty_host_shortcut('v', 'V', TERM_MOD_SUPER, true),
              PORTTY_HOST_SHORTCUT_PASTE);
    ASSERT_EQ(portty_host_shortcut('C', 0, TERM_MOD_SUPER, true),
              PORTTY_HOST_SHORTCUT_COPY);
    ASSERT_EQ(portty_host_shortcut('c', 'C',
                                   TERM_MOD_SUPER | TERM_MOD_SHIFT, true),
              PORTTY_HOST_SHORTCUT_COPY);
    ASSERT_EQ(portty_host_shortcut('v', 'V',
                                   TERM_MOD_SUPER | TERM_MOD_SHIFT, true),
              PORTTY_HOST_SHORTCUT_PASTE);

    ASSERT_EQ(portty_host_shortcut('c', 'C',
                                   TERM_MOD_SUPER | TERM_MOD_CTRL, true),
              PORTTY_HOST_SHORTCUT_NONE);
    ASSERT_EQ(portty_host_shortcut('c', 'C',
                                   TERM_MOD_SUPER | TERM_MOD_ALT, true),
              PORTTY_HOST_SHORTCUT_NONE);
    ASSERT_EQ(portty_host_shortcut('x', 'X', TERM_MOD_SUPER, true),
              PORTTY_HOST_SHORTCUT_NONE);
    ASSERT_EQ(portty_host_shortcut('c', 'C', TERM_MOD_NONE, true),
              PORTTY_HOST_SHORTCUT_NONE);

    /* Ctrl+Shift keeps its previous matching (extra Alt/Super do not
     * remove it). */
    ASSERT_EQ(portty_host_shortcut(
                  'c', 'C', TERM_MOD_CTRL | TERM_MOD_SHIFT | TERM_MOD_ALT,
                  false),
              PORTTY_HOST_SHORTCUT_COPY);
}

/* On macOS Cmd+C copies the selection and Cmd+V pastes the clipboard, the
 * same actions as Ctrl+Shift+C/V. The unit target builds the app with
 * PORTTY_HOST_SHORTCUT_MACOS=1 so the bindings are also exercised on
 * every host (the SDL3 backend resolves Cmd+C/V only on macOS). */
static void test_cmd_copy_and_paste_shortcuts(void)
{
    reset_state();
    clear_emit();
    clear_pty_write();
    TerminalBackend *term = create_emit_term();
    static int fake_pty_storage;
    PorttyApp app = {
        .term = term,
        .backend = &g_stub_backend,
        .pty = (PtyContext *)&fake_pty_storage,
    };
    terminal_process_input(term, "copy me\r\n", 9);
    terminal_selection_start(term, 0, 0, TERM_SELECT_WORD);
    ASSERT_TRUE(terminal_selection_active(term));

    KeyboardResult r = portty_app_handle_key_event(
        &app, TERM_KEY_NONE, TERM_MOD_SUPER, 'c', 'C', CFR_KEY_PRESS);
    ASSERT_TRUE(r.handled);
    ASSERT_STR_EQ(g_state.clipboard_text, "copy");
    ASSERT_FALSE(terminal_selection_active(term));

    snprintf(g_state.clipboard_text, sizeof(g_state.clipboard_text), "%s",
             "hello");
    clear_pty_write();
    r = portty_app_handle_key_event(&app, TERM_KEY_NONE, TERM_MOD_SUPER, 'v',
                                    'V', CFR_KEY_PRESS);
    ASSERT_TRUE(r.handled);
    ASSERT_STR_EQ(g_pty_write_buf, "hello");

    terminal_destroy(term);
    free(term);
}

/* A held scrollback chord keeps scrolling: the repeat is the host's, and
 * the release neither scrolls nor fires any other host action. */
static void test_scroll_chord_repeat_keeps_scrolling(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    KeyboardResult r = portty_app_handle_key_event(
        &app, TERM_KEY_UP, TERM_MOD_CTRL | TERM_MOD_SHIFT, 0, 0,
        CFR_KEY_PRESS);
    ASSERT_TRUE(r.handled);
    ASSERT_EQ(g_state.scroll_calls, 1);
    ASSERT_EQ(g_state.scroll_delta, 1);

    r = portty_app_handle_key_event(&app, TERM_KEY_UP,
                                    TERM_MOD_CTRL | TERM_MOD_SHIFT, 0, 0,
                                    CFR_KEY_REPEAT);
    ASSERT_TRUE(r.handled);
    ASSERT_EQ(g_state.scroll_calls, 2);
    ASSERT_EQ(g_state.scroll_delta, 1);

    r = portty_app_handle_key_event(&app, TERM_KEY_UP,
                                    TERM_MOD_CTRL | TERM_MOD_SHIFT, 0, 0,
                                    CFR_KEY_RELEASE);
    ASSERT_TRUE(r.handled);
    ASSERT_EQ(g_state.scroll_calls, 2); // the release does not scroll

    destroy_key_mock_term(term);
}

/* Under Report all keys as escape codes a plain text key is forwarded as
 * a key event, repeats and releases included. */
static void test_report_all_forwards_text_keys(void)
{
    reset_state();
    TerminalBackend *term = create_emit_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };

    terminal_process_input(term, "\x1b[>10u", 6);
    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_NONE, TERM_MOD_NONE, 'a', 'A',
                                CFR_KEY_PRESS);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[97u");

    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_NONE, TERM_MOD_SHIFT, 'a', 'A',
                                CFR_KEY_REPEAT);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[97;2:2u");

    clear_emit();
    portty_app_handle_key_event(&app, TERM_KEY_NONE, TERM_MOD_SHIFT, 'a', 'A',
                                CFR_KEY_RELEASE);
    ASSERT_STR_EQ(g_emit_buf, "\x1b[97;2:3u");

    destroy_key_mock_term(term);
}

static void test_ctrl_shift_f7_notifies_dump_failure(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    char *dir = make_temp_dir();
    ASSERT_NOT_NULL(dir);
    // A regular file where the dump directory should be: the write fails.
    char *blocker = make_blocker_file(dir);
    ASSERT_NOT_NULL(blocker);

    PorttyConf conf = { 0 };
    conf.dump_dir = blocker;
    PorttyApp app = { .term = term, .backend = &g_stub_backend, .conf = &conf };

    KeyboardResult r = portty_app_handle_key(&app, TERM_KEY_F7,
                                             TERM_MOD_CTRL | TERM_MOD_SHIFT, 0);
    ASSERT_TRUE(r.handled);
    ASSERT_TRUE(g_state.notify_called);
    ASSERT_EQ(g_state.notification_level, PORTTY_PANEL_LEVEL_ERROR);
    ASSERT_STR_EQ(g_state.notification_title, "State dump failed");
    ASSERT_TRUE(strlen(g_state.notification_body) > 0);

    remove(blocker);
    free(blocker);
    remove_temp_dir(dir);
    free(dir);
    destroy_key_mock_term(term);
}

/* The window moved to a display with another scale factor: the fonts are
 * re-rasterized for the new DPI, and the grid is derived from the new
 * cell size. */
static void test_display_scale_change_reloads_fonts(void)
{
    reset_state();
    g_state.display_scale = 2.0f;
    g_state.reload_result = true;

    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend, .dpi_scale = 1.0f };

    bool changed = portty_app_handle_display_scale_changed(&app, 800, 600);

    ASSERT_TRUE(changed);
    ASSERT_TRUE(g_state.reload_called);
    ASSERT_FLOAT_NEAR(g_state.reload_scale, 2.0f, 0.01f);
    ASSERT_TRUE(g_state.resize_called);

    // The grid follows the new cell size (the stub reports 10x6 px).
    int rows = 0, cols = 0;
    terminal_get_dimensions(term, &rows, &cols);
    ASSERT_EQ(cols, 80);
    ASSERT_EQ(rows, 100);

    destroy_key_mock_term(term);
}

/* A scale change that does not move the cell size leaves the grid alone. */
static void test_display_scale_change_without_reload_keeps_grid(void)
{
    reset_state();
    g_state.display_scale = 1.0f;
    g_state.reload_result = false;

    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend, .dpi_scale = 1.0f };

    bool changed = portty_app_handle_display_scale_changed(&app, 800, 600);

    ASSERT_FALSE(changed);
    ASSERT_TRUE(g_state.reload_called);
    ASSERT_FALSE(g_state.resize_called);

    int rows = 0, cols = 0;
    terminal_get_dimensions(term, &rows, &cols);
    ASSERT_EQ(cols, 80);
    ASSERT_EQ(rows, 24);

    destroy_key_mock_term(term);
}

/* The user's --dpi-scale folds into the content scale the fonts are
 * rasterized for. */
static void test_display_scale_change_applies_user_scale(void)
{
    reset_state();
    g_state.display_scale = 1.5f;
    g_state.reload_result = true;

    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend, .dpi_scale = 2.0f };

    portty_app_handle_display_scale_changed(&app, 800, 600);

    ASSERT_TRUE(g_state.reload_called);
    ASSERT_FLOAT_NEAR(g_state.reload_scale, 3.0f, 0.01f);

    destroy_key_mock_term(term);
}

/* The pager draws its own overlay terminal, but the wheel is still the host's
 * scroll path: the platform asks pager_mouse first and only scrolls when it
 * declines. A pager that consumed button 4/5 would leave the document stuck. */
static void test_pager_wheel_declines_to_the_scroll_path(void)
{
    reset_state();
    TerminalBackend *term = create_key_mock_term();
    PorttyApp app = { .term = term, .backend = &g_stub_backend };
    app.pager = pager_create(&g_stub_backend, &app);
    ASSERT_NOT_NULL(app.pager);

    ASSERT_TRUE(pager_open(app.pager, "one\ntwo\nthree\nfour\nfive\n", 80, 24));
    ASSERT_TRUE(pager_active(app.pager));
    ASSERT_NOT_NULL(g_state.overlay);

    // Wheel up: not consumed, and no scroll happened behind the app's back.
    ASSERT_FALSE(portty_app_handle_pointer_button(&app, 100, 50, 4, true, 0, 0));
    ASSERT_EQ(g_state.scroll_calls, 0);

    // The fall-through scroll path moves the overlay, not the shell's grid.
    portty_app_handle_scroll(&app, 1);
    ASSERT_EQ(g_state.scroll_calls, 1);
    ASSERT_EQ(g_state.scroll_delta, SCROLL_LINES_PER_TICK);
    ASSERT_EQ(g_state.scroll_term, g_state.overlay);
    ASSERT_TRUE(g_state.scroll_term != term);

    // Wheel down declines the same way, with the opposite direction.
    ASSERT_FALSE(portty_app_handle_pointer_button(&app, 100, 50, 5, true, 0, 0));
    portty_app_handle_scroll(&app, -1);
    ASSERT_EQ(g_state.scroll_calls, 2);
    ASSERT_EQ(g_state.scroll_delta, -SCROLL_LINES_PER_TICK);

    // Buttons stay modal: a click in the pager never reaches the shell.
    ASSERT_TRUE(portty_app_handle_pointer_button(&app, 100, 50, 1, true, 1, 0));

    pager_destroy(app.pager);
    destroy_key_mock_term(term);
}

int main(int argc, char *argv[])
{
    test_parse_args(argc, argv);

    RUN_TEST(test_selection_change_pauses_and_resumes);
    RUN_TEST(test_selection_change_ignores_duplicate_active);
    RUN_TEST(test_clipboard_set_forwards_text);
    RUN_TEST(test_clipboard_read_paste_policy);
    RUN_TEST(test_clipboard_read_off_policy);
    RUN_TEST(test_clipboard_read_always_policy);
    RUN_TEST(test_paste_event_when_mode_on);
    RUN_TEST(test_paste_text_when_mode_off);
    RUN_TEST(test_paste_text_when_policy_off_and_mode_on);
    RUN_TEST(test_paste_empty_paste_for_image_clipboard);
    RUN_TEST(test_paste_uri_list_pastes_like_drop);
    RUN_TEST(test_paste_gnome_copied_files_as_drop);
    RUN_TEST(test_paste_nonlocal_uri_list_falls_through);
    RUN_TEST(test_middle_click_pastes_primary_selection);
    RUN_TEST(test_paste_payload_strips_terminal_controls);
    RUN_TEST(test_paste_event_failure_falls_back);
    RUN_TEST(test_cwd_change_forwards_dir);
    RUN_TEST(test_bell_notifies_panel);
    RUN_TEST(test_bell_body_carries_window_title);
    RUN_TEST(test_bell_respects_config_modes);
    RUN_TEST(test_bell_does_not_restack_message);
    RUN_TEST(test_term_output_to_pty_writes);
    RUN_TEST(test_clear_hover_when_active);
    RUN_TEST(test_clear_hover_always_resets_cursor);
    RUN_TEST(test_output_revalidation_clears_stale_hint);
    RUN_TEST(test_clear_hover_after_scrolling_output);
    RUN_TEST(test_feed_terminal_revalidates_after_output);
    RUN_TEST(test_resize_clears_link_hover);
    RUN_TEST(test_mouse_mode_clears_link_hover);
    RUN_TEST(test_clear_hover_null_safety);
    RUN_TEST(test_clear_then_revalidate_no_link);
    RUN_TEST(test_panel_hover_on_motion);
    RUN_TEST(test_panel_hover_click_hides_and_resets);
    RUN_TEST(test_clear_hover_clears_panel_hover);
    RUN_TEST(test_drag_survives_leaving_the_window);

    // Keypress-during-selection behavior
    RUN_TEST(test_keypress_does_not_clear_selection);
    RUN_TEST(test_keypress_resumes_pty_during_selection);
    RUN_TEST(test_ctrl_c_still_copies_and_clears);
    RUN_TEST(test_text_input_does_not_clear_selection);

    // State dump notification
    RUN_TEST(test_ctrl_shift_f7_notifies_dump_result);
    RUN_TEST(test_ctrl_shift_f7_notifies_dump_failure);
    RUN_TEST(test_release_does_not_repeat_the_copy);
    RUN_TEST(test_release_does_not_reset_input_state);
    RUN_TEST(test_release_does_not_reset_the_terminal);
    RUN_TEST(test_key_events_carry_the_event_subfield);
    RUN_TEST(test_release_silent_without_flag_csi_u_with_it);
    RUN_TEST(test_repeat_without_the_flag_is_a_press);
    RUN_TEST(test_shifted_key_keeps_the_unshifted_code);
    RUN_TEST(test_host_shortcuts_match_the_shifted_form);
    RUN_TEST(test_host_shortcut_classification);
    RUN_TEST(test_cmd_copy_and_paste_shortcuts);
    RUN_TEST(test_scroll_chord_repeat_keeps_scrolling);
    RUN_TEST(test_report_all_forwards_text_keys);
    RUN_TEST(test_ctrl_delete_resets_input_state);
    RUN_TEST(test_ctrl_shift_f8_resets_terminal);

    // Display-scale change (the window moved to another display)
    RUN_TEST(test_display_scale_change_reloads_fonts);
    RUN_TEST(test_display_scale_change_without_reload_keeps_grid);
    RUN_TEST(test_display_scale_change_applies_user_scale);

    // Pager overlay: the wheel declines to the host scroll path
    RUN_TEST(test_pager_wheel_declines_to_the_scroll_path);

    TEST_SUMMARY();
}
