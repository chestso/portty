/*
 * portty — PorttyBackend function-pointer interface
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef PORTTY_BACKEND_H
#define PORTTY_BACKEND_H

#include "portty_pty.h"
#include "term.h"
#include "diag.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct PorttyApp;
typedef struct PorttyApp PorttyApp;

typedef struct
{
    char data[16];
    size_t len;
    bool handled;      // If true, event was consumed by an app-level shortcut
    bool request_quit; // If true, request event loop to quit
    bool force_redraw; // If true, request a redraw after this event
} KeyboardResult;

typedef enum
{
    PORTTY_CURSOR_TEXT = 0,
    PORTTY_CURSOR_POINTER,
} PorttyCursor;

// Accent-stripe severity for a panel. The notification panel colours its
// stripe by level; panels that disable the accent ignore the value.
typedef enum
{
    PORTTY_PANEL_LEVEL_INFO = 0,
    PORTTY_PANEL_LEVEL_WARNING,
    PORTTY_PANEL_LEVEL_ERROR,
} PorttyPanelLevel;

// Read-only snapshot for diagnostics report.
typedef struct
{
    const char *platform_name; // windowing/platform system: "SDL3", etc.
    const char *backend_name;  // renderer name: "gpu", "vulkan", etc.
    const char *gpu_device;
    const char *gpu_driver;
    const char *graphics_api; // "Vulkan" / "OpenGL" / "Metal" / "D3D12", or NULL
    GpuDriverLibre gpu_driver_libre;
    bool linear_light;
    bool glyph_shader;
    float content_scale;
    int pixel_width, pixel_height;
    int cell_width, cell_height;
    const char *font_path;
    const char *hinting;

    // Display / scaling info (all platforms, NULL if unavailable)
    const char *display_session;  // "wayland", "x11", "macOS", "windows", or NULL
    const char *display_xwayland; // "yes" / "no" / NULL (Linux only)
    const char *display_screen;   // "3072x1728 px (Display Name)" or NULL
    const char *display_dpi;      // "physical 96.1, Xft.dpi 192" or NULL
    const char *display_scale;    // "content 2.00, window 2.00" or NULL
    const char *display_physical; // "1920x1080, 309x174 mm (eDP-1)" or NULL

    // How animation frames are paced: "idle", "vsync-locked 60.000 Hz, 2 misses",
    // "free-running 60.000 Hz" (a backend without a pacer leaves it NULL).
    const char *lottie_pacing;

    // Windows: pinned Microsoft.Windows.Console.ConPTY version, or "system".
    const char *conpty_version;
} PorttyDiag;

struct PorttyBackend;
typedef struct PorttyBackend PorttyBackend;

struct PorttyBackend
{
    const char *name;
    void *data; // backend-private state

    // ── Lifecycle ──────────────────────────────────────────────
    bool (*init)(PorttyBackend *self, struct PorttyApp *app,
                 const char *title, int width, int height);
    int (*run)(PorttyBackend *self); // enters event loop; blocks; returns process status
    void (*destroy)(PorttyBackend *self);

    // Called by shared code to exit the event loop
    void (*request_quit)(PorttyBackend *self);

    // ── Clipboard ──────────────────────────────────────────────
    char *(*clipboard_get)(PorttyBackend *self);
    bool (*clipboard_set)(PorttyBackend *self, const char *text);
    void (*clipboard_free)(PorttyBackend *self, char *text);
    /* OSC 5522 reads: the space-separated MIME list of the clipboard (or
     * primary selection; NULL when none), the data of one type (NULL when
     * unavailable or over 16 MiB), and the releaser for both. Only ever
     * called from the terminal parse path on the main thread. */
    char *(*clipboard_mimes)(PorttyBackend *self, bool primary);
    void *(*clipboard_data)(PorttyBackend *self, const char *mime,
                            bool primary, size_t *len);
    void (*clipboard_release)(PorttyBackend *self, void *p);

    // ── PTY thread ─────────────────────────────────────────────
    bool (*register_pty)(PorttyBackend *self, PtyContext *pty);
    void (*pause_pty)(PorttyBackend *self);
    void (*resume_pty)(PorttyBackend *self);

    // ── Window ─────────────────────────────────────────────────
    void (*show_window)(PorttyBackend *self);
    void (*set_window_title)(PorttyBackend *self, const char *title);
    void (*set_window_size)(PorttyBackend *self, int width, int height);
    bool (*get_drawable_size)(PorttyBackend *self, int *w, int *h);
    float (*get_display_scale)(PorttyBackend *self);
    bool (*get_display_size)(PorttyBackend *self, int *w, int *h);
    // Whether the window holds keyboard focus. Focus-dependent behavior
    // (the visual bell's `unfocused` mode) reads it from here.
    bool (*has_focus)(PorttyBackend *self);

    // ── OS integration ─────────────────────────────────────────
    void (*set_cursor)(PorttyBackend *self, PorttyCursor shape);
    bool (*open_url)(PorttyBackend *self, const char *url,
                     char *err, size_t errlen);
    void (*set_autoscroll)(PorttyBackend *self, bool enabled);
    bool (*spawn_new_terminal)(PorttyBackend *self);
    void (*set_working_dir)(PorttyBackend *self, const char *dir);
    const char *(*get_exe_path)(PorttyBackend *self);
    char *(*get_default_font)(PorttyBackend *self);

    // ── Panels (general-purpose grid-anchored overlays) ───────
    void (*panel_show)(PorttyBackend *self, int id,
                       int col, int row, int cols, int rows,
                       const char *title, const char *body,
                       PorttyPanelLevel level, unsigned int flags);
    void (*panel_hide)(PorttyBackend *self, int id);
    int (*panel_hit_test)(PorttyBackend *self, int px, int py, bool *close_btn);
    void (*panel_set_hover)(PorttyBackend *self, int id, bool hovered);

    // ── Notification panel ─────────────────────────────────────
    // Show a notification panel that disappears again after `ttl_ms`.
    // The backend owns the placement and the hide timer, so the caller
    // only supplies the notification text. `title` is a short headline,
    // `body` the detail line; both may be NULL. `flags` are panel
    // decoration flags (e.g. PANEL_FLAG_NO_ACCENT); the panel never
    // shows a close button, whatever the caller passes.
    void (*notify)(PorttyBackend *self, const char *title, const char *body,
                   PorttyPanelLevel level, unsigned int flags, unsigned int ttl_ms);
    // Whether a notification panel is on screen right now. There is one panel
    // slot, so callers that would overwrite its text (the visual bell) ask
    // first.
    bool (*notify_active)(PorttyBackend *self);

    // ── Rendering ──────────────────────────────────────────────
    int (*load_fonts)(PorttyBackend *self, float size,
                      const char *name, int ft_hint_target);
    // Re-rasterize the fonts for a new content scale — the window moved to
    // a display with another scale factor. Returns true when the fonts
    // were reloaded, so the caller can re-derive the grid from the new
    // cell size.
    bool (*reload_fonts)(PorttyBackend *self, float content_scale);
    void (*draw_terminal)(PorttyBackend *self, TerminalBackend *term,
                          bool cursor_visible);
    void (*present)(PorttyBackend *self);
    void (*resize)(PorttyBackend *self, int w, int h);
    bool (*get_cell_size)(PorttyBackend *self, int *cw, int *ch);
    void (*scroll)(PorttyBackend *self, TerminalBackend *term, int delta);
    void (*reset_scroll)(PorttyBackend *self);
    int (*get_scroll_offset)(PorttyBackend *self);

    // ── Content scale ──────────────────────────────────────────
    void (*set_content_scale)(PorttyBackend *self, float scale);

    // ── Pager overlay ──────────────────────────────────────────
    void (*set_overlay)(PorttyBackend *self, TerminalBackend *overlay);
    void (*clear_overlay)(PorttyBackend *self);
    bool (*has_overlay)(PorttyBackend *self);

    // ── Offscreen rendering ────────────────────────────────────
    int (*render_to_png)(PorttyBackend *self, TerminalBackend *term,
                         const char *path);

    // ── Diagnostics ────────────────────────────────────────────
    void (*log_stats)(PorttyBackend *self);
    bool (*get_diag)(PorttyBackend *self, PorttyDiag *out);
};

#endif // PORTTY_BACKEND_H
