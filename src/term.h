/*
 * portty — Terminal abstraction interface
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef TERM_H
#define TERM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <coffer/coffer.h> // CfrImage — sixel images are owned by the VT engine

// Forward declarations
struct TerminalBackend;
typedef struct TerminalBackend TerminalBackend;

// Callback type for terminal output (e.g., mouse escape sequences to send to PTY)
typedef void (*TerminalOutputCallback)(const char *data, size_t len, void *user);

// Callback fired when selection becomes active or inactive
typedef void (*TerminalSelectionChangeFn)(bool active, void *user_data);

// Callback fired when the application reports its working directory via
// OSC 7 (file:// URI) or OSC 9;9 (ConEmu CWD). `utf8` is NUL-terminated
// and valid only during the call.
typedef void (*TerminalCwdFn)(const char *utf8, void *user_data);

// Callback fired when the application asks the terminal to set the system
// clipboard via OSC 52. `text` is the decoded payload (raw bytes; not
// necessarily NUL-terminated, may contain interior NULs). `len` is the
// byte count.
typedef void (*TerminalClipboardSetFn)(const char *text, size_t len, void *user_data);

// Callback fired on BEL. The host decides how to present it; portty shows a
// notification panel.
typedef void (*TerminalBellFn)(void *user_data);

// Callback fired when the application sets or resets synchronized output
// (DECSET 2026), including a reset by terminal_sync_output_cancel(). It runs
// while PTY output is being parsed.
typedef void (*TerminalSyncOutputFn)(bool active, void *user_data);

// Clipboard read hooks (OSC 5522 read side). The application owns the
// clipboard data and the consent policy; the terminal wrapper forwards
// these to the engine's four clipboard callbacks. A NULL function pointer
// is treated as "deny" / "no data" and "release" is only called on
// pointers the hooks returned.
typedef struct
{
    bool (*allowed)(bool list_only, const char *password, const char *name,
                    bool primary, void *user);
    char *(*mimes)(bool primary, void *user);
    void *(*data)(const char *mime, bool primary, size_t *len, void *user);
    void (*release)(void *p, void *user);
    void *user;
} TerminalClipboardReadOps;

typedef struct
{
    int row;
    int col;
} TerminalPos;

// Cursor shape — the engine's DECSCUSR state (xterm vocabulary).
typedef enum
{
    TERMINAL_CURSOR_BLOCK = 0,
    TERMINAL_CURSOR_UNDERLINE, // a bar along the cell bottom
    TERMINAL_CURSOR_BAR,       // a vertical bar on the cell's left edge
} TerminalCursorShape;

// "block", "underline", "bar".
const char *terminal_cursor_shape_name(TerminalCursorShape shape);

typedef struct
{
    int start_row, start_col;
    int end_row, end_col;
} TerminalDamageRect;

typedef enum
{
    TERM_SELECT_NONE = 0,
    TERM_SELECT_CHAR, // click-drag
    TERM_SELECT_WORD, // double-click
    TERM_SELECT_LINE, // triple-click
} TerminalSelectMode;

typedef struct
{
    bool active;
    TerminalSelectMode mode;
    TerminalPos anchor; // original click point
    TerminalPos start;  // normalized start (always <= end)
    TerminalPos end;    // normalized end (always >= start)
    char *word_chars;   // configurable word character set
} TerminalSelection;

typedef struct
{
    uint8_t r, g, b;
    bool is_default;
} TerminalColor;

typedef struct
{
    unsigned int bold : 1;
    unsigned int underline : 3;
    unsigned int italic : 1;
    unsigned int blink : 1;
    unsigned int reverse : 1;
    unsigned int strikethrough : 1;
    unsigned int font : 4;
    unsigned int dwl : 1;
    unsigned int dhl : 2;
    unsigned int dim : 1;
    unsigned int invis : 1;
    unsigned int overline : 1;
} TerminalCellAttr;

typedef struct
{
    // Primary codepoint of the cell's grapheme cluster. 0 for an empty cell.
    uint32_t cp;
    // Opaque cluster handle. 0 ⇒ single-codepoint cluster, use `cp` directly.
    // Non-zero ⇒ multi-codepoint cluster (emoji ZWJ, flag, long combining
    // run); fetch the full sequence with `terminal_cell_get_grapheme(term,
    // row, col, ...)`. The value is backend-private and lifetime-tied to
    // the cell at (row, col) — never store across reads.
    uint32_t grapheme_id;
    int width;
    TerminalCellAttr attrs;
    TerminalColor fg;
    TerminalColor bg;
    TerminalColor ul_color; // per-cell underline color (is_default=true → use theme default)
    // OSC-8 hyperlink key derived from the URI. 0 = no link. Equal URIs
    // share a key across rows, pages and screens; different URIs have
    // different keys with probability 1 - 2^-64. Fetch the URI with
    // terminal_cell_get_hyperlink(row, col).
    uint64_t hyperlink_key;
} TerminalCell;

// Backend interface definition
struct TerminalBackend
{
    const char *name;

    // Backend-specific data
    void *backend_data;

    // Application-level selection state (not backend-specific)
    TerminalSelection selection;
    TerminalSelectionChangeFn selection_change_cb;
    void *selection_change_data;

    // OSC 52 clipboard-set hook. Application installs this so that
    // sequences emitted by tmux/neovim/etc. can reach the OS clipboard.
    TerminalClipboardSetFn clipboard_set_cb;
    void *clipboard_set_data;

    // OSC 7 / OSC 9;9 working-directory hook. Application installs this so
    // that Ctrl+Shift+N spawns the new terminal in the shell's CWD.
    TerminalCwdFn cwd_cb;
    void *cwd_cb_data;

    // BEL hook. Application installs this to show its visual bell.
    TerminalBellFn bell_cb;
    void *bell_cb_data;

    // Synchronized-output hook. The host holds its presents while it is set.
    TerminalSyncOutputFn sync_output_cb;
    void *sync_output_cb_data;

    // Path to the running executable (set by main.c after init). Used by
    // the OSC 7 / OSC 9;9 handlers on Windows to convert MSYS2/Unix paths
    // to native Windows paths via path_compat_msys_to_win.
    const char *exe_path;

    // Active OSC-8 hyperlink under the mouse (0 = none). The URI-derived
    // key is stable across rows, pages and screens. This is the app's UI
    // state — the hint panel and the pointer cursor are derived from it —
    // so the application owns it: it re-resolves the key after terminal
    // output rewrites the cells under the pointer, and clears it through
    // portty_app_clear_hover() when the hover ends. The terminal core never
    // clears it behind the app's back (that would desync panel and cursor).
    uint64_t hovered_hyperlink_key;

    // Backend function pointers
    bool (*init)(TerminalBackend *term, const CfrConfig *cfg);
    void (*destroy)(TerminalBackend *term);
    void (*resize)(TerminalBackend *term, int width, int height);
    int (*process_input)(TerminalBackend *term, const char *input, size_t len);
    /* Unified rows: visible >= 0, scrollback < 0 (-1 = most recent). */
    int (*get_cell)(TerminalBackend *term, int row, int col, TerminalCell *cell);
    /* Width of one unified row; 0 when the row does not exist. */
    int (*get_row_width)(TerminalBackend *term, int row);
    int (*get_dimensions)(TerminalBackend *term, int *rows, int *cols);
    TerminalPos (*get_cursor_pos)(TerminalBackend *term);
    bool (*get_cursor_visible)(TerminalBackend *term);
    bool (*get_cursor_blink)(TerminalBackend *term);
    TerminalCursorShape (*get_cursor_shape)(TerminalBackend *term);
    /* Effective cursor color (the OSC 12 state, or the configured
     * default). False means no explicit color is in effect — the
     * renderer then draws its own default treatment. */
    bool (*get_cursor_color)(TerminalBackend *term, uint32_t *out_rgb);
    /* Effective default colors (the OSC 10/11 state, or the configured
     * defaults) as 0x00RRGGBB. Either out pointer may be NULL. */
    void (*get_default_colors)(TerminalBackend *term, uint32_t *out_fg,
                               uint32_t *out_bg);
    /* One entry of the live 256-color palette (OSC 4 overrides included)
     * as 0x00RRGGBB. NULL means no live palette: the wrapper then reports
     * the engine's built-in value. */
    uint32_t (*get_palette_color)(TerminalBackend *term, uint8_t index);
    const char *(*get_title)(TerminalBackend *term);
    bool (*needs_redraw)(TerminalBackend *term);
    void (*clear_redraw)(TerminalBackend *term);
    /* Drain VT-engine damage into needs_redraw (consumer-controlled timing;
     * call once per frame before the redraw decision). */
    void (*flush_damage)(TerminalBackend *term);
    /* Mark the grid dirty for a change the VT engine can't see (cursor
     * blink, selection, scroll view, focus, resize). Unions a full-screen
     * damage rect, so the renderer rebuilds the whole cached grid layer. */
    void (*mark_dirty)(TerminalBackend *term);
    /* Mark only the scene dirty (panel chrome, image pixels): present a
     * frame but reuse the cached grid layer. */
    void (*mark_scene_dirty)(TerminalBackend *term);
    /* The accumulated grid-content damage rect (false when none). Image
     * damage is NOT included — it sets needs_redraw without a grid rect. */
    bool (*get_damage_rect)(TerminalBackend *term, TerminalDamageRect *rect);
    int (*get_scrollback_lines)(TerminalBackend *term);
    /* Configured scrollback capacity in lines (0 = disabled), independent of
     * how many lines are currently held. */
    int (*get_scrollback_capacity)(TerminalBackend *term);
    /* Read-and-reset count of rows pushed to scrollback since the last
     * call. Used by the renderer to keep a held scroll-lock view stable
     * across new PTY output and reflow — sb_lines saturates at the
     * scrollback ring's capacity, so a before/after diff under-counts
     * once the ring is full. */
    int (*consume_pushed_rows)(TerminalBackend *term);
    /* Read-and-reset the selection_damaged flag. Set by the damage
     * callback when a damage rect overlaps the active selection. The
     * caller clears the selection if this returns true. */
    bool (*consume_selection_damaged)(TerminalBackend *term);
    /* Read the full codepoint sequence for a multi-codepoint cluster.
     * `unified_row` follows the same convention as the renderer: visible
     * rows >= 0, scrollback rows < 0 (-1 = most recent). For
     * single-codepoint cells the caller should use `cell.cp` directly
     * instead of going through this hook. Returns the number of
     * codepoints written (clamped to `cap`). */
    size_t (*get_grapheme)(TerminalBackend *term, int unified_row, int col,
                           uint32_t *out, size_t cap);

    /* Read the OSC-8 hyperlink URI for the cell at (unified_row, col).
     * Returns the byte count written (clamped to `cap`); 0 if the cell
     * has no link. Output is NUL-terminated when cap > 0 and bytes were
     * written. URI bytes are raw (per OSC 8 spec, ASCII 32–126). */
    size_t (*get_hyperlink)(TerminalBackend *term, int unified_row, int col,
                            char *out, size_t cap);

    // Alternate screen and mouse mode support
    bool (*is_altscreen)(TerminalBackend *term);
    int (*get_mouse_mode)(TerminalBackend *term);
    void (*send_mouse_event)(TerminalBackend *term, int row, int col, int button, bool pressed,
                             int mod);
    void (*set_output_callback)(TerminalBackend *term, TerminalOutputCallback cb, void *user);

    // Keyboard input via terminal emulator (handles DECCKM, modifiers, etc.)
    void (*send_key)(TerminalBackend *term, int key, int mod);
    // A printable key: its unshifted Unicode key code and the shifted form
    // of the same physical key (0 when the layout has none).
    void (*send_key_code)(TerminalBackend *term, uint32_t key_code,
                          uint32_t shifted, int mod);
    // Press, repeat and release. The engine emits nothing for an event the
    // protocol cannot express (no `CSI > 2 u` from the child, or a key whose
    // encoding has no modifiers field), so a backend forwards every key
    // event it sees and lets the engine decide.
    void (*send_key_event)(TerminalBackend *term, int key, int mod,
                           CfrKeyEvent event);
    void (*send_key_code_event)(TerminalBackend *term, uint32_t key_code,
                                uint32_t shifted, int mod, CfrKeyEvent event);

    // Reset the input-protocol state: kitty keyboard flags,
    // modifyOtherKeys, application cursor/keypad modes, mouse and focus
    // reporting. The screen and the scrollback are left alone. Use it to
    // recover from a program that enabled one of those protocols and died
    // without cleaning up.
    void (*reset_input_state)(TerminalBackend *term);
    // Full reset (RIS): everything reset_input_state() clears, plus the
    // screen, the scrollback and the rest of the terminal state.
    void (*reset)(TerminalBackend *term);
    // Kitty keyboard protocol flags currently in effect (0 = the protocol
    // is off and keys are encoded the legacy way).
    uint32_t (*get_kitty_kb_flags)(TerminalBackend *term);

    // Bracketed paste support
    void (*start_paste)(TerminalBackend *term);
    void (*end_paste)(TerminalBackend *term);

    // Line continuation (soft-wrap) query
    bool (*get_line_continuation)(TerminalBackend *term, int row);

    // Configure scrollback ring capacity (0 disables scrollback).
    void (*set_scrollback_size)(TerminalBackend *term, int lines);

    // Sixel graphics (owned by the VT engine). get_images returns the live
    // images for this frame (NULL/0 if none); set_cell_px tells the engine
    // the pixel size of a character cell so it can place images in rows.
    const CfrImage *(*get_images)(TerminalBackend *term, int *count);
    const CfrImagePlacement *(*get_image_placements)(TerminalBackend *term,
                                                     int *count);
    void (*set_cell_px)(TerminalBackend *term, int cell_w, int cell_h);
    void (*set_content_scale)(TerminalBackend *term, float scale);

    // The animation clock. The VT engine owns every animated source —
    // Lottie records and kitty graphics images with frames — and the host
    // drives them all with one clock, once per presented frame. Lottie
    // frames are phase-sampled from the presentation time; kitty frames
    // are frame-gap driven and step when their gap has elapsed. A frame
    // switch damages the source's placement rows through the engine's
    // damage accumulator (drain with terminal_flush_damage()).
    // anim_present/anim_tick return true when a LOTTIE frame changed;
    // kitty frame switches report through the damage drain instead.
    bool (*anim_tick)(TerminalBackend *term, uint64_t now_us);
    bool (*anim_present)(TerminalBackend *term, uint64_t present_us,
                         uint64_t hold_us);
    // Sources with a running clock (Lottie playing + kitty run/loading).
    // Zero-allocation and side-effect-free: the pacing decision calls it
    // every loop pass.
    int (*anim_playing_count)(TerminalBackend *term);

    // Lottie scene queries. The engine owns JSON, placement and playback;
    // the host owns vector rasterization and the texture cache.
    const CfrLottie *(*get_lotties)(TerminalBackend *term, int *count);
    // Registered Lottie animations (playing or not).
    int (*lottie_count)(TerminalBackend *term);

    // Clipboard reads (OSC 5522 read side): install/uninstall the app's
    // hooks, report whether the application enabled paste events, and
    // send a clipboard paste event for the user's paste keypress.
    void (*set_clipboard_read)(TerminalBackend *term,
                               const TerminalClipboardReadOps *ops);
    bool (*clipboard_events_active)(TerminalBackend *term);
    bool (*clipboard_paste_event)(TerminalBackend *term, bool primary,
                                  const char *password);

    // Query a coffer mode (CfrMode). Returns false if the backend or mode
    // is unavailable.
    bool (*get_mode)(TerminalBackend *term, CfrMode mode);

    // Query the active selection rectangle. Fills *out and returns true when
    // a selection is active; returns false (leaving *out untouched) otherwise.
    bool (*get_selection)(TerminalBackend *term, TerminalSelection *out);
};

TerminalBackend *terminal_init(TerminalBackend *term, const CfrConfig *cfg);
void terminal_destroy(TerminalBackend *term);
void terminal_resize(TerminalBackend *term, int width, int height);
void terminal_set_scrollback_size(TerminalBackend *term, int lines);
int terminal_process_input(TerminalBackend *term, const char *input, size_t len);
/* Unified rows: visible >= 0, scrollback < 0 (-1 = most recent). */
int terminal_get_cell(TerminalBackend *term, int row, int col, TerminalCell *cell);
/* Width of one unified row; 0 when the row does not exist. Scrollback rows
 * keep their own width, which can differ from the current grid width. */
int terminal_get_row_width(TerminalBackend *term, int row);
int terminal_get_dimensions(TerminalBackend *term, int *rows, int *cols);
TerminalPos terminal_get_cursor_pos(TerminalBackend *term);
bool terminal_get_cursor_visible(TerminalBackend *term);
bool terminal_get_cursor_blink(TerminalBackend *term);
TerminalCursorShape terminal_get_cursor_shape(TerminalBackend *term);
/* Effective cursor color as 0x00RRGGBB. False means no explicit color
 * is in effect. */
bool terminal_get_cursor_color(TerminalBackend *term, uint32_t *out_rgb);
/* Effective default foreground/background as 0x00RRGGBB. */
void terminal_get_default_colors(TerminalBackend *term, uint32_t *out_fg,
                                 uint32_t *out_bg);
/* Live palette entry (OSC 4 overrides included), 0x00RRGGBB. Falls back to
 * the engine's built-in palette when the backend exposes none. */
uint32_t terminal_get_palette_color(TerminalBackend *term, uint8_t index);
const char *terminal_get_title(TerminalBackend *term);
bool terminal_needs_redraw(TerminalBackend *term);
void terminal_clear_redraw(TerminalBackend *term);
/* Drain accumulated VT-engine damage so terminal_needs_redraw() reflects real
 * content changes. Call once per frame, after draining PTY input and before the
 * redraw decision. */
void terminal_flush_damage(TerminalBackend *term);
/* Flag a grid redraw for a change the VT engine doesn't know about (cursor
 * blink, selection, scrollback view, focus, resize). Full-grid rect. */
void terminal_mark_dirty(TerminalBackend *term);
/* Flag a scene-only redraw (panel chrome, image pixels); reuse the grid. */
void terminal_mark_scene_dirty(TerminalBackend *term);
bool terminal_get_damage_rect(TerminalBackend *term, TerminalDamageRect *rect);
int terminal_get_scrollback_lines(TerminalBackend *term);
int terminal_get_scrollback_capacity(TerminalBackend *term);
int terminal_consume_pushed_rows(TerminalBackend *term);
bool terminal_consume_selection_damaged(TerminalBackend *term);
/* Fill `out` with the full codepoint sequence at unified row `unified_row`
 * (visible >= 0, scrollback < 0; -1 == most recent). Returns the count
 * written (clamped to `cap`). For single-codepoint cells, prefer
 * `cell.cp` directly — this entry exists for the multi-cp clusters bvt
 * stores in its grapheme arena (ZWJ, flags, long combining runs, etc.). */
size_t terminal_cell_get_grapheme(TerminalBackend *term, int unified_row, int col,
                                  uint32_t *out, size_t cap);

/* OSC-8 hyperlink retrieval for the cell at (unified_row, col). Returns
 * the byte count of the URI (clamped to `cap`); 0 if no link. Output is
 * NUL-terminated when cap > 0. Use with TerminalCell.hyperlink_key != 0. */
size_t terminal_cell_get_hyperlink(TerminalBackend *term, int unified_row, int col,
                                   char *out, size_t cap);

/* Safety check for OSC-8 URIs. Returns true only for an allow-listed
 * scheme (http, https, ftp, ftps, mailto, file). Refuses javascript:,
 * data:, vbscript:, etc. NUL-terminated input. */
bool terminal_hyperlink_is_safe(const char *uri);

/* Hover state for the OSC-8 link currently under the mouse. Keys are
 * URI-derived and stable across rows, pages and screens. Setting the same
 * key is a no-op. The application owns the state (see the field comment in
 * TerminalBackend): PTY input and resize leave it alone, so the hint panel
 * and the pointer cursor stay in sync with it. */
void terminal_set_hovered_hyperlink(TerminalBackend *term, uint64_t key);
uint64_t terminal_hovered_hyperlink(const TerminalBackend *term);

// Alternate screen and mouse mode support
bool terminal_is_altscreen(TerminalBackend *term);
int terminal_get_mouse_mode(TerminalBackend *term);
void terminal_send_mouse_event(TerminalBackend *term, int row, int col, int button, bool pressed,
                               int mod);
void terminal_set_output_callback(TerminalBackend *term, TerminalOutputCallback cb, void *user);

// Keyboard input via terminal emulator (handles DECCKM, modifiers, etc.)
// Modifier flags (match VTermModifier values)
#define TERM_MOD_NONE  0x00
#define TERM_MOD_SHIFT 0x01
#define TERM_MOD_ALT   0x02
#define TERM_MOD_CTRL  0x04
#define TERM_MOD_SUPER 0x08
#define TERM_MOD_CAPS  0x40
#define TERM_MOD_NUM   0x80

// Kitty keyboard protocol flags (the `CSI > flags u` mask). The engine owns
// the encoding; a backend only needs these to decide whether a key has a
// text form or must be forwarded as a key event.
#define TERM_KITTY_DISAMBIGUATE       0x1u
#define TERM_KITTY_REPORT_EVENT_TYPES 0x2u
#define TERM_KITTY_REPORT_ALTERNATES  0x4u
#define TERM_KITTY_REPORT_ALL         0x8u
#define TERM_KITTY_REPORT_TEXT        0x10u

// Key codes for special keys (match VTermKey values)
enum
{
    TERM_KEY_NONE = 0,
    TERM_KEY_ENTER,
    TERM_KEY_TAB,
    TERM_KEY_BACKSPACE,
    TERM_KEY_ESCAPE,
    TERM_KEY_UP,
    TERM_KEY_DOWN,
    TERM_KEY_LEFT,
    TERM_KEY_RIGHT,
    TERM_KEY_INS,
    TERM_KEY_DEL,
    TERM_KEY_HOME,
    TERM_KEY_END,
    TERM_KEY_PAGEUP,
    TERM_KEY_PAGEDOWN,
    TERM_KEY_F1,
    TERM_KEY_F2,
    TERM_KEY_F3,
    TERM_KEY_F4,
    TERM_KEY_F5,
    TERM_KEY_F6,
    TERM_KEY_F7,
    TERM_KEY_F8,
    TERM_KEY_F9,
    TERM_KEY_F10,
    TERM_KEY_F11,
    TERM_KEY_F12,
    TERM_KEY_KP_0,
    TERM_KEY_KP_1,
    TERM_KEY_KP_2,
    TERM_KEY_KP_3,
    TERM_KEY_KP_4,
    TERM_KEY_KP_5,
    TERM_KEY_KP_6,
    TERM_KEY_KP_7,
    TERM_KEY_KP_8,
    TERM_KEY_KP_9,
    TERM_KEY_KP_MULTIPLY,
    TERM_KEY_KP_PLUS,
    TERM_KEY_KP_COMMA,
    TERM_KEY_KP_MINUS,
    TERM_KEY_KP_PERIOD,
    TERM_KEY_KP_DIVIDE,
    TERM_KEY_KP_ENTER,
    TERM_KEY_KP_EQUAL,
    // Keys with no legacy encoding. Modifier keys are only reported by the
    // child's terminal when it asked for `Report all keys as escape codes`.
    TERM_KEY_MENU,
    TERM_KEY_CAPS_LOCK,
    TERM_KEY_SCROLL_LOCK,
    TERM_KEY_NUM_LOCK,
    TERM_KEY_PRINT_SCREEN,
    TERM_KEY_PAUSE,
    TERM_KEY_LEFT_SHIFT,
    TERM_KEY_LEFT_CONTROL,
    TERM_KEY_LEFT_ALT,
    TERM_KEY_LEFT_SUPER,
    TERM_KEY_LEFT_HYPER,
    TERM_KEY_LEFT_META,
    TERM_KEY_RIGHT_SHIFT,
    TERM_KEY_RIGHT_CONTROL,
    TERM_KEY_RIGHT_ALT,
    TERM_KEY_RIGHT_SUPER,
    TERM_KEY_RIGHT_HYPER,
    TERM_KEY_RIGHT_META,
    TERM_KEY_ISO_LEVEL3_SHIFT,
    TERM_KEY_ISO_LEVEL5_SHIFT,
};

void terminal_send_key(TerminalBackend *term, int key, int mod);
void terminal_send_key_code(TerminalBackend *term, uint32_t key_code,
                            uint32_t shifted, int mod);
void terminal_send_key_event(TerminalBackend *term, int key, int mod,
                             CfrKeyEvent event);
void terminal_send_key_code_event(TerminalBackend *term, uint32_t key_code,
                                  uint32_t shifted, int mod,
                                  CfrKeyEvent event);

// Reset the input-protocol state (kitty keyboard flags, modifyOtherKeys,
// application cursor/keypad modes, mouse and focus reporting). The screen
// and the scrollback are left alone.
void terminal_reset_input_state(TerminalBackend *term);

// Full reset (RIS): the input-protocol state, the screen, the scrollback
// and the rest of the terminal state.
void terminal_reset(TerminalBackend *term);

// Kitty keyboard protocol flags currently in effect (0 = off).
uint32_t terminal_get_kitty_kb_flags(TerminalBackend *term);

// Bracketed paste support
void terminal_start_paste(TerminalBackend *term);
void terminal_end_paste(TerminalBackend *term);

/* Normalize clipboard line endings for pasting into the PTY. Converts
 * CRLF and bare LF to a single CR (the PTY "Enter" byte), so a
 * multi-line clipboard paste produces one Enter per line instead of
 * two (which on Windows CRLF clipboards inserts a blank line after
 * every line). Returns a malloc'd, NUL-terminated buffer the caller
 * frees, or NULL. *out_len (if non-NULL) receives the byte length
 * excluding the NUL. */
char *terminal_paste_normalize(const char *text, size_t len, size_t *out_len);

// Line continuation (soft-wrap) query
bool terminal_get_line_continuation(TerminalBackend *term, int row);

// Selection API
void terminal_selection_start(TerminalBackend *term, int row, int col, TerminalSelectMode mode);
void terminal_selection_update(TerminalBackend *term, int row, int col);
void terminal_selection_extend(TerminalBackend *term, int row, int col);
void terminal_selection_clear(TerminalBackend *term);
bool terminal_selection_active(TerminalBackend *term);
/* Fill *out with the active selection and return true; false if none. */
bool terminal_get_selection(TerminalBackend *term, TerminalSelection *out);
/* Shift selection coordinates by -pushed_rows to follow content that
 * scrolled off the top. Called after terminal_process_input when rows
 * were pushed to scrollback. No-op if no selection is active or
 * pushed_rows is 0. */
void terminal_selection_adjust_scroll(TerminalBackend *term, int pushed_rows);
/* Check whether a damage rect (in screen-space row/col) overlaps the
 * active selection. Returns false if no selection is active. */
bool terminal_selection_overlaps_damage(TerminalBackend *term,
                                        int start_row, int start_col,
                                        int end_row, int end_col);
bool terminal_cell_in_selection(TerminalBackend *term, int row, int col);
char *terminal_selection_get_text(TerminalBackend *term);
void terminal_selection_set_word_chars(TerminalBackend *term, const char *chars);
void terminal_set_selection_callback(TerminalBackend *term, TerminalSelectionChangeFn cb,
                                     void *user_data);
void terminal_set_clipboard_set_callback(TerminalBackend *term, TerminalClipboardSetFn cb,
                                         void *user_data);

/* Install (or, with NULL, uninstall) the OSC 5522 clipboard read hooks.
 * The ops struct is copied. Without all four hooks coffer treats the
 * feature as uninstalled: DECRQM ?5522 answers 0 and reads get no reply. */
void terminal_set_clipboard_read(TerminalBackend *term,
                                 const TerminalClipboardReadOps *ops);
/* True while the application has enabled paste events (CSI ? 5522 h). */
bool terminal_clipboard_events_active(TerminalBackend *term);
/* Send a clipboard paste event for the clipboard (or primary selection).
 * False when the mode is off, the read hooks are not installed, or there
 * is no such clipboard: the caller then pastes the text as usual. */
bool terminal_clipboard_paste_event(TerminalBackend *term, bool primary,
                                    const char *password);
void terminal_set_cwd_callback(TerminalBackend *term, TerminalCwdFn cb, void *user_data);
void terminal_set_bell_callback(TerminalBackend *term, TerminalBellFn cb, void *user_data);
void terminal_set_sync_output_callback(TerminalBackend *term, TerminalSyncOutputFn cb,
                                       void *user_data);
/* End a synchronized-output hold the application never closed. The damage it
 * accumulated is reported by the next flush. No-op when the mode is off. */
void terminal_sync_output_cancel(TerminalBackend *term);

// Row iterator over a terminal row. coffer stores UAX #11 + #29
// cluster widths on the cell, so the iterator is now a plain
// `vt_col += cell.width` walk. `vis_col` is kept identical to `vt_col`
// for source-compatibility with renderer code that still passes both.
typedef struct
{
    // Inputs
    TerminalBackend *term;
    int unified_row;
    int max_vt_cols;
    // Current step — valid after terminal_row_iter_next() returns true
    int vt_col;        // column of the current cell
    int vis_col;       // == vt_col
    int pres_w;        // == cell.width (1 normal, 2 wide, 0 continuation)
    TerminalCell cell; // fetched cell contents
    // Internal state
    int next_vt_col;
    int next_vis_col;
} TerminalRowIter;

// `unified_row` is in unified-row space (negative for scrollback,
// non-negative for visible area). See rend_sdl3.c "Coordinate Spaces".
void terminal_row_iter_init(TerminalRowIter *it, TerminalBackend *term,
                            int unified_row, int max_vt_cols);
bool terminal_row_iter_next(TerminalRowIter *it);

// Visual ↔ libvterm column translation for mouse, cursor, selection.
// Thin wrappers around TerminalRowIter.
int terminal_vt_col_to_vis_col(TerminalBackend *term, int unified_row, int vt_col);
int terminal_vis_col_to_vt_col(TerminalBackend *term, int unified_row, int vis_col);

// Sixel image API. Images are decoded, stored, scrolled, and cleared by
// the VT engine (coffer); the host just queries them each frame and
// tells the engine the cell pixel size for row placement.
const CfrImage *terminal_get_images(TerminalBackend *term, int *count);
const CfrImagePlacement *terminal_get_image_placements(TerminalBackend *term,
                                                       int *count);
void terminal_set_cell_px(TerminalBackend *term, int cell_w, int cell_h);
void terminal_set_content_scale(TerminalBackend *term, float scale);

// Lottie animation API. The engine supplies vector definitions, target sizes
// and frame numbers; placements use terminal_get_image_placements().
const CfrLottie *terminal_get_lotties(TerminalBackend *term, int *count);
// The animation clock: drives every animated source (Lottie + kitty
// graphics) with one call. Point-sample form: anim_present(term, now_us, 0).
// Returns true when a Lottie frame changed; kitty frame switches damage
// their placement rows through the engine's damage accumulator, which the
// host drains with terminal_flush_damage() (cheap when empty).
bool terminal_anim_tick(TerminalBackend *term, uint64_t now_us);
// Advance the clocks to the frame that is on screen from present_us for
// hold_us (the display refresh period; 0 = point sample). Call once per
// presented frame.
bool terminal_anim_present(TerminalBackend *term, uint64_t present_us,
                           uint64_t hold_us);
// Sources with a running clock (Lottie playing + kitty run/loading).
// Side-effect-free: safe to call every loop pass for the pacing decision.
int terminal_anim_playing_count(TerminalBackend *term);
// Registered Lottie animations (playing or not).
int terminal_lottie_count(TerminalBackend *term);

// Query a coffer mode (CfrMode). Returns false if the backend or mode
// is unavailable.
bool terminal_get_mode(TerminalBackend *term, CfrMode mode);

#endif /* TERM_H */
