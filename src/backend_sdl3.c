/*
 * portty — SDL3 platform backend, event loop, and window management
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "portty_version.h"

#include "backend_sdl3.h"
#include "common.h"
#include "native_input.h"
#include "display_info.h"
#include "frame_pacer.h"
#include "present_hold.h"
#include "os_compat.h"
#include "pager.h"
#include "path_compat.h"
#include "png_reader.h"
#include "png_writer.h"
#include "qoi_writer.h"
#include "portty_app.h"
#include "portty_appmodel.h"
#include "portty_frame_rec.h"
#include "portty_pace_trace.h"
#include "portty_panel.h"
#include "portty_pty.h"
#include "portty_script.h"
#include "rend_common.h"
#include "rend_sdl3.h"
#include "term.h"
#include "term_cfr.h"
#include "term_colors.h"
#include "timer.h"
#include "uri_list.h"
#include <SDL3/SDL.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <dwmapi.h>
#include <io.h>
#include <objbase.h>
#include <propkey.h>
#include <shobjidl.h>
#include <windows.h>
#define access _access
#define R_OK   4
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

// ── Custom event codes for SDL_EVENT_USER ────────────────────────────────
enum PorttyEventCode
{
    EVENT_PTY_DATA = 1,
    EVENT_PTY_CLOSED,
    EVENT_PTY_CHILD_EXIT,
    EVENT_NOTIFY_SHOW,
    EVENT_WAKE,       // no-op: ends the blocking wait so the loop re-checks its state
    EVENT_TIMER_FIRE, // a timer's deadline passed; data1 = slot, data2 = epoch
};

// What a timer does when it fires (TimerEvent.code). A timer is an SDL timer
// that posts EVENT_TIMER_FIRE; the event loop turns it back into one of these.
enum PorttyTimerCode
{
    TCODE_CURSOR_BLINK = 1,
    TCODE_AUTOSCROLL,
    TCODE_FRAME, // free-running animation frame tick (no display clock)
    TCODE_RECORD,
    TCODE_OVERLAY_HIDE, // hide the resize geometry overlay
    TCODE_NOTIFY_HIDE,  // hide the notification panel
    TCODE_PRESENT_WAKE, // the present hold opens: a held frame may present
    TCODE_SCRIPT_WAKE,  // a script wait deadline passed
};

// Output-flood guard (see the EVENT_PTY_DATA handler): how much wall time
// one event-loop pass may spend parsing PTY output before the reader is
// paused and the pass ends. Bounded passes keep input, timers and the
// script engine serviced during sustained child output.
#define PTY_FLOOD_PARSE_NS 25000000ULL /* 25 ms of parsing per pass */

// Present hold (present_hold.h): one child write crosses the PTY as a series
// of ~4 KiB reads, so a present between two of them shows a half-painted
// frame. A present waits for PTY output to go quiet for PTY_SETTLE_NS, but
// never longer than PRESENT_MAX_HOLD_NS from the first unpresented chunk,
// and while a backlog drains presents are PRESENT_FLOOD_GAP_NS apart
// (<= ~80 fps). That settle fallback is off once synchronized output (DECSET
// 2026) has been seen in the session or when `present_settle = false`. While
// the application holds synchronized output nothing presents until it ends
// the frame; a program that never does is cut off after
// PRESENT_SYNC_TIMEOUT_NS.
#define PTY_SETTLE_NS           2000000ULL    /* 2 ms of quiet ends a burst */
#define PRESENT_MAX_HOLD_NS     12000000ULL   /* longest a burst holds a frame */
#define PRESENT_FLOOD_GAP_NS    12000000ULL   /* spacing while draining */
#define PRESENT_SYNC_TIMEOUT_NS 1000000000ULL /* longest synchronized-output hold */

// PTY data event payload
typedef struct
{
    size_t len;
    char data[];
} PtyDataPayload;

// Deferred clipboard free list (Wayland use-after-free workaround).
typedef struct ClipboardDeferredFree
{
    char *ptr;
    int age;
    struct ClipboardDeferredFree *next;
} ClipboardDeferredFree;
static ClipboardDeferredFree *clipboard_deferred_head;

#define CLIPBOARD_DEFERRED_MIN_AGE 2

// SDL keycode → terminal key mapping
static const struct
{
    int sdl_key;
    int term_key;
} key_map[] = {
    { SDLK_RETURN, TERM_KEY_ENTER },
    { SDLK_BACKSPACE, TERM_KEY_BACKSPACE },
    { SDLK_ESCAPE, TERM_KEY_ESCAPE },
    { SDLK_TAB, TERM_KEY_TAB },
    { SDLK_UP, TERM_KEY_UP },
    { SDLK_DOWN, TERM_KEY_DOWN },
    { SDLK_RIGHT, TERM_KEY_RIGHT },
    { SDLK_LEFT, TERM_KEY_LEFT },
    { SDLK_HOME, TERM_KEY_HOME },
    { SDLK_END, TERM_KEY_END },
    { SDLK_INSERT, TERM_KEY_INS },
    { SDLK_DELETE, TERM_KEY_DEL },
    { SDLK_PAGEUP, TERM_KEY_PAGEUP },
    { SDLK_PAGEDOWN, TERM_KEY_PAGEDOWN },
    { SDLK_F1, TERM_KEY_F1 },
    { SDLK_F2, TERM_KEY_F2 },
    { SDLK_F3, TERM_KEY_F3 },
    { SDLK_F4, TERM_KEY_F4 },
    { SDLK_F5, TERM_KEY_F5 },
    { SDLK_F6, TERM_KEY_F6 },
    { SDLK_F7, TERM_KEY_F7 },
    { SDLK_F8, TERM_KEY_F8 },
    { SDLK_F9, TERM_KEY_F9 },
    { SDLK_F10, TERM_KEY_F10 },
    { SDLK_F11, TERM_KEY_F11 },
    { SDLK_F12, TERM_KEY_F12 },
    { SDLK_KP_0, TERM_KEY_KP_0 },
    { SDLK_KP_1, TERM_KEY_KP_1 },
    { SDLK_KP_2, TERM_KEY_KP_2 },
    { SDLK_KP_3, TERM_KEY_KP_3 },
    { SDLK_KP_4, TERM_KEY_KP_4 },
    { SDLK_KP_5, TERM_KEY_KP_5 },
    { SDLK_KP_6, TERM_KEY_KP_6 },
    { SDLK_KP_7, TERM_KEY_KP_7 },
    { SDLK_KP_8, TERM_KEY_KP_8 },
    { SDLK_KP_9, TERM_KEY_KP_9 },
    { SDLK_KP_MULTIPLY, TERM_KEY_KP_MULTIPLY },
    { SDLK_KP_PLUS, TERM_KEY_KP_PLUS },
    { SDLK_KP_COMMA, TERM_KEY_KP_COMMA },
    { SDLK_KP_MINUS, TERM_KEY_KP_MINUS },
    { SDLK_KP_PERIOD, TERM_KEY_KP_PERIOD },
    { SDLK_KP_DIVIDE, TERM_KEY_KP_DIVIDE },
    { SDLK_KP_ENTER, TERM_KEY_KP_ENTER },
    { SDLK_KP_EQUALS, TERM_KEY_KP_EQUAL },
    { SDLK_MENU, TERM_KEY_MENU },
    { SDLK_CAPSLOCK, TERM_KEY_CAPS_LOCK },
    { SDLK_SCROLLLOCK, TERM_KEY_SCROLL_LOCK },
    { SDLK_NUMLOCKCLEAR, TERM_KEY_NUM_LOCK },
    { SDLK_PRINTSCREEN, TERM_KEY_PRINT_SCREEN },
    { SDLK_PAUSE, TERM_KEY_PAUSE },
    { SDLK_LSHIFT, TERM_KEY_LEFT_SHIFT },
    { SDLK_LCTRL, TERM_KEY_LEFT_CONTROL },
    { SDLK_LALT, TERM_KEY_LEFT_ALT },
    { SDLK_LGUI, TERM_KEY_LEFT_SUPER },
    { SDLK_RSHIFT, TERM_KEY_RIGHT_SHIFT },
    { SDLK_RCTRL, TERM_KEY_RIGHT_CONTROL },
    { SDLK_RALT, TERM_KEY_RIGHT_ALT },
    { SDLK_RGUI, TERM_KEY_RIGHT_SUPER },
    { SDLK_MODE, TERM_KEY_ISO_LEVEL3_SHIFT },
};

// One armed SDL timer: what its callback needs, and nothing the main thread
// changes after SDL_AddTimerNS returns (except next_ns, which only the
// callback touches). `alive` marks the record as in use by a running SDL
// timer; a retired record is only reused after a grace period, because the
// callback may still be executing on SDL's timer thread after RemoveTimer.
typedef struct Sdl3BackendData Sdl3BackendData;
typedef struct
{
    Sdl3BackendData *d;
    Uint64 period_ns; // 0 = one-shot
    Uint64 next_ns;   // SDL ticks (ns) of the deadline now pending
    Uint64 dead_ns;   // SDL ticks (ns) the record was retired (0 = never armed)
    SDL_TimerID id;
    Uint32 slot;
    Uint32 epoch;
    SDL_AtomicInt alive;
} SdlTimerArm;

struct Sdl3BackendData
{
    PorttyApp *app;
    PtyContext *pty;
    TerminalBackend *term;
    RendererSdl3Data rend;

    SDL_Window *window;
    SDL_Renderer *sdl_renderer;
    float window_scale;   // compositor scale (SDL_GetWindowDisplayScale)
    float scale_override; // simulated compositor scale (script); 0 = none
    SDL_Thread *pty_reader_thread;
    SDL_AtomicInt running;
    SDL_AtomicInt quit_requested;
    SDL_AtomicInt pty_paused;
    unsigned pty_pause_count; /* owners of the shared reader pause */
    bool flood_paused;        /* pause held by the output-flood guard */
    /* PTY byte watermark: the reader thread bumps pty_bytes_read for
     * every chunk it pulls off the PTY; the event loop bumps
     * pty_bytes_parsed for every chunk it feeds the engine. The kitty
     * keyboard ownership check may only run while the two agree — see
     * pty_kb_check_ready(). */
    SDL_AtomicInt pty_bytes_read;
    SDL_AtomicInt pty_bytes_parsed;
    PresentHold phold;      /* when a dirty screen may present (SDL ticks, ns) */
    TimerId present_timer;  /* wakes the loop when the hold ends (TIMER_INVALID = none) */
    Uint64 present_wake_ns; /* the deadline present_timer is armed for */

#ifdef _WIN32
    HANDLE wakeup_event;
#else
    int wakeup_pipe[2];
#endif

    TimerManager *timers;
    // Arm records for SDL timers. A callback may still be running on SDL's
    // timer thread when its timer is cancelled, so a record is only reused
    // once its timer has retired and a grace period has passed. A long-lived
    // timer (the record tick, cursor blink) therefore keeps its record for
    // its whole life. timer_pending[slot] holds the epoch of the event queued
    // for the slot (0 = none).
    SdlTimerArm timer_arms[TIMER_MAX * 4];
    SDL_AtomicInt timer_pending[TIMER_MAX];
    TimerId cursor_blink_timer;
    TimerId autoscroll_timer;
    // Animation pacing (see sdl3_pace_update). While an animation plays and
    // the window is visible the loop presents once per display refresh and
    // the animation is sampled for the refresh each present occupies.
    FramePacer pacer;
    char pace_last[96];  // how the last paced run ended, for the diagnostics report
    bool pacing;         // paced mode is on
    bool window_visible; // shown, not minimized, not occluded
    bool vsync_on;       // SDL_SetRenderVSync(1) was applied
    TimerId frame_timer; // PACER_FREE: one tick per refresh period
    Uint64 last_sample_ns;
    TimerId resize_overlay_timer; // hides the resize overlay (TIMER_INVALID = hidden)
    TimerId notification_timer;   // hides the notification panel (TIMER_INVALID = hidden)
    TimerId script_wake_timer;    // a script wait's deadline
    Uint64 script_wake_ns;        // SDL ticks (ns) that timer expires at
    Uint64 run_start_ticks;       // SDL ticks when the event loop started (primes the resize overlay)
    bool cursor_blink_visible;
    bool has_focus;

    // The notification text on screen, kept so a resize can place it again in
    // the new grid.
    char notification_title[256];
    char notification_body[512];
    PorttyPanelLevel notification_level;
    unsigned int notification_flags; // panel decoration flags (accent, centering)

    SDL_Cursor *cursor_text;
    SDL_Cursor *cursor_pointer;
    PorttyCursor current_cursor;

    char exe_path[PATH_MAX];
    char working_dir[PATH_MAX];
    char *last_title;

    // A left-button drag is live: the button went down and nothing has ended
    // it yet. This is the drag latch, not a copy of SDL's button state — the
    // two disagree on Wayland, where SDL fabricates a release when the pointer
    // leaves the window and then drops the real one.
    bool left_latch;
    // Platform input beyond SDL (docs/native-input.md). NULL where SDL's
    // button state is trustworthy; on Wayland it is the only way to learn that
    // the drag's button came up.
    NativeInput *native;
    bool native_left_down;    // the platform's view of the left button
    bool native_release_seen; // set by the sink, consumed by the event loop

    // A key dispatched under `Report all keys as escape codes` that SDL
    // follows with the press's own SDL_EVENT_TEXT_INPUT. The text handler
    // drops that text — the child already heard the press as a key event —
    // and clears the flag. Text with no pairing key is compose/IME output:
    // during a compose sequence SDL reports no key events at all, so the
    // committed text is the only carrier there is and goes to the child as
    // plain UTF-8.
    bool key_expects_text;

    float wheel_accum_y;

    // File drop batch: SDL delivers one DROP_FILE event per path between
    // DROP_BEGIN and DROP_COMPLETE; the whole batch pastes as one payload.
    char **drop_paths;
    size_t drop_count;
    size_t drop_cap;

    // Native (Wayland) drop delivered inside SDL_PumpEvents; the event loop
    // applies it once the pump returns (sdl3_apply_native).
    bool pending_native_drop;
    NativeDropKind pending_native_drop_kind;
    char *pending_native_drop_text;

    // Debug script infrastructure
    PorttyScript *script;
    ScriptUIExt script_ext;
    bool script_done;
    bool child_gone;               // PTY EOF/child exit seen; quit deferred while -S runs
    CfrScriptStatus script_status; // last status; 0 (RUNNING) before the first step
    bool script_load_failed;       // -S path did not parse/load
    bool pending_screendump;
    char screendump_path[512];
    bool pending_renderdump;
    char renderdump_path[512];
    FrameRecorder *frame_recorder;
    TimerId record_timer;
    bool pending_record_frame;
    // Synthetic left button held by a debug script (mousedown without mouseup)
    bool script_button_down;
    // The SDL text event the `sdl-text` script command posts: SDL3's text
    // events carry a pointer the sender owns, so it must outlive the push.
    char script_text[128];
};

static Sdl3BackendData *sdl3_data(PorttyBackend *self)
{
    return (Sdl3BackendData *)self->data;
}

static int sdl_mod_to_term(int mod)
{
    int m = TERM_MOD_NONE;
    if (mod & SDL_KMOD_SHIFT)
        m |= TERM_MOD_SHIFT;
    if (mod & SDL_KMOD_ALT)
        m |= TERM_MOD_ALT;
    if (mod & SDL_KMOD_CTRL)
        m |= TERM_MOD_CTRL;
    if (mod & SDL_KMOD_GUI)
        m |= TERM_MOD_SUPER;
    if (mod & SDL_KMOD_CAPS)
        m |= TERM_MOD_CAPS;
    if (mod & SDL_KMOD_NUM)
        m |= TERM_MOD_NUM;
    return m;
}

// Current compositor scale for this window, cached from
// SDL_GetWindowDisplayScale and refreshed on
// SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED. All SDL logical↔physical
// coordinate conversion (mouse input, window sizing) must go through this
// value — never content_scale, which also includes the user's --dpi-scale.
//
// A debug script can simulate a display migration with the
// `display-scale` command; the override then stands in for the value the
// compositor reports.
static float sdl3_refresh_window_scale(Sdl3BackendData *d)
{
    if (d && d->scale_override > 0.0f) {
        d->window_scale = d->scale_override;
    } else if (d && d->window) {
        float scale = SDL_GetWindowDisplayScale(d->window);
        if (scale > 0.0f)
            d->window_scale = scale;
    }
    if (d && d->window_scale <= 0.0f)
        d->window_scale = 1.0f;
    // The fonts are rasterized for the compositor scale, so the renderer
    // needs it (the renderer never asks SDL itself).
    if (d && d->rend.window)
        rend_sdl3_set_display_scale(&d->rend, d->window_scale);
    return d ? d->window_scale : 1.0f;
}

static void sdl3_scale_mouse_coords(Sdl3BackendData *d, float logical_x,
                                    float logical_y, int *out_px, int *out_py)
{
    // SDL reports mouse coordinates in window logical points; convert with
    // the compositor scale. content_scale (which includes --dpi-scale) must
    // stay out of input coordinate math — see the scale contract in
    // rend_common.h.
    float scale = sdl3_refresh_window_scale(d);
    *out_px = (int)(mouse_logical_to_px(logical_x, scale));
    *out_py = (int)(mouse_logical_to_px(logical_y, scale));
}

// ── Pointer input funnels ────────────────────────────────────────────────
//
// All pointer input ends up here, whatever its source: the SDL event loop's
// switch calls these, and so does the native input module
// (docs/native-input.md). Coordinates are device pixels.

static void sdl3_mouse_leave(Sdl3BackendData *d, TerminalBackend *term)
{
    // The drag survives the pointer leaving; see sdl3_mouse_motion().
    vlog("Pointer left the window\n");
    portty_app_clear_hover(d->app);
    float mx, my;
    SDL_GetMouseState(&mx, &my);
    int px, py;
    sdl3_scale_mouse_coords(d, mx, my, &px, &py);
    portty_app_handle_mouse_leave(d->app, px, py);
    terminal_mark_dirty(term);
}

static void sdl3_mouse_enter(Sdl3BackendData *d, TerminalBackend *term)
{
    vlog("Pointer entered the window\n");
    portty_app_handle_mouse_enter(d->app);
    int px = -1, py = -1;
    float mx, my;
    if (SDL_GetMouseFocus() == d->window) {
        SDL_GetMouseState(&mx, &my);
        sdl3_scale_mouse_coords(d, mx, my, &px, &py);
    }
    if (portty_app_revalidate_hover(d->app, px, py))
        terminal_mark_dirty(term);
}

static void sdl3_mouse_wheel(Sdl3BackendData *d, TerminalBackend *term,
                             const SDL_Event *ev)
{
    float dy = ev->wheel.y;
    if (dy != 0.0f) {
        d->wheel_accum_y += dy;
        int whole_ticks = (int)d->wheel_accum_y;
        if (whole_ticks != 0) {
            d->wheel_accum_y -= (float)whole_ticks;
            bool consumed = false;
            int button = (whole_ticks > 0) ? 4 : 5;
            int clicks = abs(whole_ticks);
            int tmod = sdl_mod_to_term(SDL_GetModState());
            int mx, my;
            sdl3_scale_mouse_coords(d, ev->wheel.mouse_x, ev->wheel.mouse_y,
                                    &mx, &my);
            for (int i = 0; i < clicks && !consumed; i++)
                consumed = portty_app_handle_pointer_button(d->app, mx, my,
                                                            button, true, 0, tmod);
            if (!consumed)
                portty_app_handle_scroll(d->app, whole_ticks);
        }
    }
    terminal_mark_dirty(term);
}

static void sdl3_mouse_button(Sdl3BackendData *d, TerminalBackend *term,
                              const SDL_Event *ev)
{
    bool pressed = (ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN);
    int button = ev->button.button;
    int clicks = pressed ? ev->button.clicks : 0;
    int tmod = sdl_mod_to_term(SDL_GetModState());
    int px, py;
    sdl3_scale_mouse_coords(d, ev->button.x, ev->button.y, &px, &py);

    if (button == 1) {
        if (pressed) {
            d->left_latch = true;
            SDL_CaptureMouse(true);
        } else if (d->native && d->native_left_down) {
            /* SDL fabricates this release in its Wayland pointer-leave handler
             * (SDL_waylandevents.c: pointer_handle_leave raises every pressed
             * button) and then dedupes the real one away, so on its own the app
             * would never learn the button came up. While the platform's own
             * listener says the button is still down, this release is not it —
             * the native sink delivers the real one, outside the window
             * included. With no platform view (X11, Windows, a build without
             * wayland-client headers, or a runtime load that failed) SDL is
             * authoritative and the drag ends here. */
            vlog("Ignore SDL's left-button-up: the platform still has it down\n");
            return;
        } else {
            d->left_latch = false;
            SDL_CaptureMouse(false);
        }
    }
    if (portty_app_handle_pointer_button(d->app, px, py, button, pressed,
                                         clicks, tmod))
        terminal_mark_dirty(term);
}

static void sdl3_post_wake(void);

static void sdl3_mouse_motion(Sdl3BackendData *d, TerminalBackend *term,
                              const SDL_Event *ev)
{
    // The latch keeps a drag alive when SDL's own button state says otherwise:
    // after a pointer-leave SDL reports state == 0 for every motion, so the
    // selection would stop following the pointer as soon as it re-entered.
    bool any_button_pressed = d->left_latch || (ev->motion.state != 0);
    int tmod = sdl_mod_to_term(SDL_GetModState());
    int mx, my;
    sdl3_scale_mouse_coords(d, ev->motion.x, ev->motion.y, &mx, &my);
    if (portty_app_handle_pointer_motion(d->app, mx, my, any_button_pressed, tmod))
        terminal_mark_dirty(term);
}

// End a drag whose release the platform saw and SDL did not, and apply a
// native drop. Runs once per event-loop pass, after SDL's events for that
// pass have been handled, so a press that starts a drag is always applied
// before anything the native stream reports.
static void sdl3_input_side_effects(Sdl3BackendData *d, RendererSdl3Data *rend,
                                    TerminalBackend *term, bool snap_scroll);

static void sdl3_apply_native_drop(Sdl3BackendData *d, TerminalBackend *term)
{
    if (!d->pending_native_drop)
        return;
    char *text = d->pending_native_drop_text;
    NativeDropKind kind = d->pending_native_drop_kind;
    d->pending_native_drop = false;
    d->pending_native_drop_text = NULL;
    if (!text)
        return;
    if (kind == NATIVE_DROP_FILES) {
        size_t n = 0;
        char **paths = uri_list_parse(text, strlen(text), &n);
        if (paths && n) {
            portty_app_handle_drop(d->app, (const char *const *)paths, n);
            sdl3_input_side_effects(d, &d->rend, term, true);
        }
        uri_list_free(paths, n);
    } else if (text[0]) {
        portty_app_handle_drop_text(d->app, text);
        sdl3_input_side_effects(d, &d->rend, term, true);
    }
    free(text);
}

static void sdl3_apply_native(Sdl3BackendData *d, TerminalBackend *term)
{
    if (d->native_release_seen) {
        d->native_release_seen = false;
        if (d->left_latch) {
            vlog("Native input: ending the drag SDL lost\n");
            d->left_latch = false;
            SDL_CaptureMouse(false);
            // The release carries no position, and by now the pointer is
            // usually outside the window: the last one SDL saw is the only
            // guess available. It decides nothing about the drag (which ends
            // where the last motion left it) — only the cell a child in
            // mouse-reporting mode hears about.
            float mx, my;
            SDL_GetMouseState(&mx, &my);
            int px, py;
            sdl3_scale_mouse_coords(d, mx, my, &px, &py);
            if (portty_app_handle_pointer_button(
                    d->app, px, py, 1, false, 0,
                    sdl_mod_to_term(SDL_GetModState())))
                terminal_mark_dirty(term);
            // A release is not a reason to believe the pointer is over the
            // grid again: if it is not on this surface, take the hover back
            // out with it.
            if (SDL_GetMouseFocus() != d->window &&
                portty_app_revalidate_hover(d->app, -1, -1))
                terminal_mark_dirty(term);
        }
    }
    sdl3_apply_native_drop(d, term);
}

// ── Native input sink ────────────────────────────────────────────────────
//
// Called from inside the platform's event dispatch, which on Wayland is
// nested in SDL's own pump. Only record here; the loop applies it.

static void sdl3_native_left_button(void *userdata, bool pressed)
{
    Sdl3BackendData *d = userdata;
    vlog("Native input: left button %s\n", pressed ? "down" : "up");
    d->native_left_down = pressed;
    if (!pressed) {
        d->native_release_seen = true;
        sdl3_post_wake();
    }
}

static void sdl3_native_drop(void *userdata, NativeDropKind kind,
                             const char *text)
{
    Sdl3BackendData *d = userdata;
    if (!d)
        return;
    char *copy = strdup(text ? text : "");
    if (!copy || !copy[0]) {
        free(copy);
        return;
    }
    free(d->pending_native_drop_text);
    d->pending_native_drop_text = copy;
    d->pending_native_drop_kind = kind;
    d->pending_native_drop = true;
    sdl3_post_wake();
}

static void sdl3_native_wake(void *userdata)
{
    (void)userdata;
    sdl3_post_wake();
}

static const NativeInputSink sdl3_native_sink = {
    .left_button = sdl3_native_left_button,
    .drop = sdl3_native_drop,
    .wake = sdl3_native_wake,
};

#include "portty_icon_png.h"

static void set_window_icon(SDL_Window *win)
{
    uint8_t *pixels = NULL;
    int w = 0, h = 0;
    if (png_read_rgba_mem(portty_icon_png, portty_icon_png_len, &pixels, &w,
                          &h) != 0) {
        fprintf(stderr, "WARNING: Failed to decode embedded icon PNG\n");
        return;
    }

    SDL_Surface *surface =
        SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, pixels, w * 4);
    if (!surface) {
        fprintf(stderr, "WARNING: Failed to create icon surface: %s\n",
                SDL_GetError());
        free(pixels);
        return;
    }

    if (!SDL_SetWindowIcon(win, surface)) {
        vlog("SDL_SetWindowIcon skipped: %s\n", SDL_GetError());
    } else {
        vlog("Window icon set from embedded PNG (%dx%d)\n", w, h);
    }

    SDL_DestroySurface(surface);
    free(pixels);
}

// ── Clipboard deferred-free helpers ──────────────────────────────────────

/* One clipboard type's byte cap for the OSC 5522 read path (and the
 * clipboard-image script fixture). */
#define CLIPBOARD_MAX_BYTES ((size_t)16 * 1024u * 1024u)

typedef struct
{
    uint8_t *data;
    size_t len;
} ClipboardImage;

static const void *clipboard_data_callback(void *userdata, const char *mime_type,
                                           size_t *size)
{
    (void)mime_type;
    const char *text = (const char *)userdata;
    if (size)
        *size = text ? strlen(text) : 0;
    return text;
}

static const void *clipboard_image_data_callback(void *userdata,
                                                 const char *mime_type,
                                                 size_t *size)
{
    (void)mime_type;
    const ClipboardImage *img = (const ClipboardImage *)userdata;
    if (!img) {
        if (size)
            *size = 0;
        return NULL;
    }
    if (size)
        *size = img->len;
    return img->data;
}

static void clipboard_defer_free(char *ptr)
{
    if (!ptr)
        return;
    ClipboardDeferredFree *entry = malloc(sizeof(*entry));
    if (!entry) {
        free(ptr);
        return;
    }
    entry->ptr = ptr;
    entry->age = 0;
    entry->next = clipboard_deferred_head;
    clipboard_deferred_head = entry;
}

static void clipboard_cleanup_callback(void *userdata)
{
    clipboard_defer_free((char *)userdata);
}

static void clipboard_image_cleanup_callback(void *userdata)
{
    ClipboardImage *img = (ClipboardImage *)userdata;
    if (!img)
        return;
    clipboard_defer_free((char *)img->data);
    free(img);
}

static void clipboard_deferred_free_advance(void)
{
    ClipboardDeferredFree **pp = &clipboard_deferred_head;
    while (*pp) {
        (*pp)->age++;
        if ((*pp)->age >= CLIPBOARD_DEFERRED_MIN_AGE) {
            ClipboardDeferredFree *old = *pp;
            *pp = old->next;
            free(old->ptr);
            free(old);
        } else {
            pp = &(*pp)->next;
        }
    }
}

// ── PTY reader thread ────────────────────────────────────────────────────

/* Queue a PTY lifecycle event. Both readers post each event at most once:
 * PTY_CLOSED when the output stream ends, PTY_CHILD_EXIT when the process is
 * known to be gone. */
static void pty_reader_post(int code)
{
    SDL_Event event = { 0 };
    event.type = SDL_EVENT_USER;
    event.user.code = code;
    SDL_PushEvent(&event);
}

#ifdef _WIN32
static int pty_reader_thread_func(void *data)
{
    Sdl3BackendData *d = (Sdl3BackendData *)data;
    char buf[4096];

    vlog("PTY reader thread started (W32)\n");

    HANDLE hProcess = (HANDLE)pty_get_process_handle(d->pty);

    /* Manual-reset event for overlapped read completion. */
    HANDLE read_event = CreateEvent(NULL, TRUE, FALSE, NULL);
    if (!read_event) {
        vlog("PTY reader: failed to create read event: %lu\n",
             GetLastError());
        goto done;
    }

    OVERLAPPED ovl = { 0 };
    ovl.hEvent = read_event;

    /* Track whether we have a pending overlapped read. */
    bool read_pending = false;
    bool stream_closed = false;
    bool child_exit_posted = false;

    while (SDL_GetAtomicInt(&d->running)) {
        if (SDL_GetAtomicInt(&d->pty_paused)) {
            /* If a read is pending, cancel it so we don't leak it. */
            if (read_pending) {
                pty_cancel_read(d->pty);
                WaitForSingleObject(read_event, 100);
                read_pending = false;
            }
            HANDLE wait_h[2] = { d->wakeup_event, hProcess };
            DWORD wr = WaitForMultipleObjects(2, wait_h, FALSE, INFINITE);
            ResetEvent(d->wakeup_event);

            if (wr == WAIT_OBJECT_0) {
                if (!SDL_GetAtomicInt(&d->running))
                    break;
                continue;
            }
            if (wr == WAIT_OBJECT_0 + 1) {
                vlog("PTY reader thread: child process exited\n");
                pty_reader_post(EVENT_PTY_CHILD_EXIT);
                child_exit_posted = true;
                break;
            }
            break;
        }

        /* Initiate an overlapped read if not already pending. */
        if (!read_pending) {
            ResetEvent(read_event);
            ssize_t n = pty_read_overlapped(d->pty, buf, sizeof(buf), &ovl);
            if (n > 0) {
                /* Data available immediately. */
                SDL_AddAtomicInt(&d->pty_bytes_read, (int)n);
                PtyDataPayload *payload = malloc(sizeof(PtyDataPayload) + n);
                if (payload) {
                    payload->len = n;
                    memcpy(payload->data, buf, n);
                    SDL_Event ev = { 0 };
                    ev.type = SDL_EVENT_USER;
                    ev.user.code = EVENT_PTY_DATA;
                    ev.user.data1 = payload;
                    if (!SDL_PushEvent(&ev)) {
                        free(payload);
                    }
                }
                continue;
            } else if (n == 0) {
                /* I/O pending — wait for completion or wakeup. */
                read_pending = true;
            } else {
                /* Error. A read cancelled by pty_cancel_read() (issued when
                 * a selection pauses the PTY) reports ERROR_OPERATION_ABORTED;
                 * that is an expected pause, not end-of-stream, so loop back
                 * and re-evaluate the pause flag. */
                DWORD err = GetLastError();
                if (err == ERROR_OPERATION_ABORTED)
                    continue;
                if (err == ERROR_BROKEN_PIPE) {
                    vlog("PTY reader thread: pipe closed\n");
                    if (!stream_closed) {
                        stream_closed = true;
                        pty_reader_post(EVENT_PTY_CLOSED);
                    }
                    /* The stream is gone but the process may briefly
                     * outlive it; wait for the exit so a -S script's
                     * await-exit is woken instead of sitting on its timer. */
                    HANDLE wait_h[2] = { hProcess, d->wakeup_event };
                    DWORD wr2 = WaitForMultipleObjects(2, wait_h, FALSE,
                                                       INFINITE);
                    ResetEvent(d->wakeup_event);
                    if (wr2 == WAIT_OBJECT_0) {
                        vlog("PTY reader thread: child process exited\n");
                        pty_reader_post(EVENT_PTY_CHILD_EXIT);
                        child_exit_posted = true;
                    }
                } else {
                    vlog("PTY reader thread: read error: %lu\n", err);
                }
                break;
            }
        }

        /* Wait for overlapped read completion or wakeup event. */
        HANDLE wait_h[2] = { read_event, d->wakeup_event };
        DWORD wr = WaitForMultipleObjects(2, wait_h, FALSE, INFINITE);
        ResetEvent(d->wakeup_event);
        read_pending = false;

        if (wr == WAIT_OBJECT_0) {
            /* Read completed — get the result. */
            ssize_t n = 0;
            if (pty_get_overlapped_result(d->pty, &ovl, &n) && n > 0) {
                SDL_AddAtomicInt(&d->pty_bytes_read, (int)n);
                PtyDataPayload *payload = malloc(sizeof(PtyDataPayload) + n);
                if (payload) {
                    payload->len = n;
                    memcpy(payload->data, buf, n);
                    SDL_Event ev = { 0 };
                    ev.type = SDL_EVENT_USER;
                    ev.user.code = EVENT_PTY_DATA;
                    ev.user.data1 = payload;
                    if (!SDL_PushEvent(&ev)) {
                        free(payload);
                    }
                }
            } else if (n <= 0) {
                /* Check for error. */
                DWORD err = GetLastError();
                if (err == ERROR_OPERATION_ABORTED)
                    continue; /* cancelled by pause */
                if (err == ERROR_BROKEN_PIPE) {
                    vlog("PTY reader thread: pipe closed\n");
                    if (!stream_closed) {
                        stream_closed = true;
                        pty_reader_post(EVENT_PTY_CLOSED);
                    }
                    HANDLE wait_h[2] = { hProcess, d->wakeup_event };
                    DWORD wr2 = WaitForMultipleObjects(2, wait_h, FALSE,
                                                       INFINITE);
                    ResetEvent(d->wakeup_event);
                    if (wr2 == WAIT_OBJECT_0) {
                        vlog("PTY reader thread: child process exited\n");
                        pty_reader_post(EVENT_PTY_CHILD_EXIT);
                        child_exit_posted = true;
                    }
                    break;
                }
                vlog("PTY reader thread: read error: %lu\n", err);
                break;
            }

            if (!child_exit_posted && !pty_is_running(d->pty)) {
                vlog("PTY reader thread: child exited after read\n");
                pty_reader_post(EVENT_PTY_CHILD_EXIT);
                child_exit_posted = true;
                break;
            }
        } else if (wr == WAIT_OBJECT_0 + 1) {
            /* Wakeup — check running/pause flags. */
            if (!SDL_GetAtomicInt(&d->running))
                break;
            /* The pending read is still active; we'll re-check it
             * at the top of the loop. But if paused, we cancel it. */
            read_pending = true;
            continue;
        }
    }

    if (read_event)
        CloseHandle(read_event);

done:
    if (!stream_closed)
        pty_reader_post(EVENT_PTY_CLOSED);

    vlog("PTY reader thread exiting\n");
    return 0;
}
#else
/* Optional PTY wire journal — PORTTY_PTY_LOG=path appends every chunk
 * the reader thread pulls off the PTY, verbatim, before it is queued
 * for the parser. Recording the wire lets one repro of a missing
 * escape sequence (a program's cleanup pop, say) show which side lost
 * it: the child never wrote it, the reader dropped it, or the parser
 * ate it. Off unless the env var is set: one getenv per thread start,
 * nothing in the per-chunk path when unset. */
static FILE *s_pty_journal;

static void pty_journal_open(void)
{
    const char *path = getenv("PORTTY_PTY_LOG");
    if (path && *path) {
        s_pty_journal = fopen(path, "ab");
        if (s_pty_journal)
            vlog("PTY journal: appending every chunk to %s\n", path);
    }
}

static void pty_journal_write(const char *buf, ssize_t n)
{
    if (s_pty_journal && n > 0) {
        fwrite(buf, 1, (size_t)n, s_pty_journal);
        fflush(s_pty_journal);
    }
}

static int pty_reader_thread_func(void *data)
{
    Sdl3BackendData *d = (Sdl3BackendData *)data;
    char buf[4096];

    vlog("PTY reader thread started\n");
    pty_journal_open();

    int pty_fd = pty_get_master_fd(d->pty);
    int signal_fd = pty_signal_get_fd();
    int wakeup_fd = d->wakeup_pipe[0];
    bool stream_closed = false;
    bool child_exit_posted = false;

    if (pty_fd < 0) {
        vlog("PTY reader thread: no PTY fd\n");
        stream_closed = true;
        pty_reader_post(EVENT_PTY_CLOSED);
    }

    while (SDL_GetAtomicInt(&d->running)) {
        bool paused = SDL_GetAtomicInt(&d->pty_paused) != 0;

        struct pollfd pfds[3];
        int nfds = 0;
        int pty_idx = -1;
        int signal_idx = -1;
        int wakeup_idx = -1;

        if (!paused && !stream_closed) {
            pty_idx = nfds;
            pfds[nfds].fd = pty_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }

        if (signal_fd >= 0) {
            signal_idx = nfds;
            pfds[nfds].fd = signal_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }

        if (wakeup_fd >= 0) {
            wakeup_idx = nfds;
            pfds[nfds].fd = wakeup_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }

        if (nfds == 0) {
            /* Nothing to wait on (no SIGCHLD pipe, no wakeup pipe). */
            SDL_Delay(10);
            continue;
        }

        int poll_ret = poll(pfds, nfds, -1);

        if (poll_ret < 0) {
            if (errno == EINTR)
                continue;
            vlog("PTY reader thread: poll error: %s\n", strerror(errno));
            break;
        }

        if (wakeup_idx >= 0 && (pfds[wakeup_idx].revents & POLLIN)) {
            char tmp;
            while (read(wakeup_fd, &tmp, 1) > 0)
                ;
            if (!SDL_GetAtomicInt(&d->running)) {
                vlog("PTY reader thread: wakeup received, shutting down\n");
                break;
            }
            continue;
        }

        if (signal_idx >= 0 && (pfds[signal_idx].revents & POLLIN)) {
            pty_signal_drain(d->pty);
            vlog("PTY reader thread: SIGCHLD received\n");

            if (!child_exit_posted && !pty_is_running(d->pty)) {
                vlog("PTY reader thread: child process has exited\n");
                pty_reader_post(EVENT_PTY_CHILD_EXIT);
                child_exit_posted = true;
            }
            /* Keep the thread alive after the child exits: the exit status
             * is sticky on the context, and the event loop may still be
             * running a -S script that has not observed it yet. Helper
             * children are reaped here too. */
        }

        if (pty_idx >= 0 && (pfds[pty_idx].revents & POLLIN)) {
            ssize_t n = pty_read(d->pty, buf, sizeof(buf));
            if (n > 0) {
                pty_journal_write(buf, n);
                SDL_AddAtomicInt(&d->pty_bytes_read, (int)n);
                PtyDataPayload *payload = malloc(sizeof(PtyDataPayload) + (size_t)n);
                if (payload) {
                    payload->len = n;
                    memcpy(payload->data, buf, (size_t)n);
                    SDL_Event event = { 0 };
                    event.type = SDL_EVENT_USER;
                    event.user.code = EVENT_PTY_DATA;
                    event.user.data1 = payload;
                    if (!SDL_PushEvent(&event)) {
                        vlog("PTY reader thread: failed to push event: %s\n", SDL_GetError());
                        free(payload);
                    }
                }
            } else if (n == 0) {
                vlog("PTY reader thread: EOF from PTY\n");
                if (!stream_closed) {
                    stream_closed = true;
                    pty_reader_post(EVENT_PTY_CLOSED);
                }
            } else if (errno != EAGAIN && errno != EINTR) {
                vlog("PTY reader thread: read error: %s\n", strerror(errno));
                if (!stream_closed) {
                    stream_closed = true;
                    pty_reader_post(EVENT_PTY_CLOSED);
                }
            }
        } else if (pty_idx >= 0 &&
                   (pfds[pty_idx].revents & (POLLERR | POLLHUP | POLLNVAL))) {
            vlog("PTY reader thread: poll error condition (revents=0x%x)\n",
                 pfds[pty_idx].revents);
            if (!stream_closed) {
                stream_closed = true;
                pty_reader_post(EVENT_PTY_CLOSED);
            }
            /* The stream is gone, but the process may outlive it: keep
             * polling the signal pipe for the exit and for helper reaping. */
        }
    }

    if (!stream_closed)
        pty_reader_post(EVENT_PTY_CLOSED);

    if (s_pty_journal) {
        fclose(s_pty_journal);
        s_pty_journal = NULL;
    }

    vlog("PTY reader thread exiting\n");
    return 0;
}
#endif

/* May the kitty keyboard ownership check run now? The check compares
 * LIVE process state (fg pgrp, owner liveness) against the engine's
 * flag stack — and the engine lags the wire by whatever chunks are
 * still queued for the event loop (or waiting in the kernel buffer).
 * Deciding while behind produces a false "program died holding the
 * flags" verdict while that program's own cleanup pop is still in
 * flight: measured (Nov 2026), nevermore's exit pop had been read off
 * the PTY but sat un-parsed in the event queue when the check fired.
 * Caught up = every byte the reader read has been parsed AND nothing
 * is readable on the master right now. The 32-bit counters wrap
 * together (the queued backlog is bounded far below 2^31 bytes), and
 * a wrap can only make this say "not ready" — the safe direction. */
static bool pty_kb_check_ready(Sdl3BackendData *d)
{
    if (SDL_GetAtomicInt(&d->pty_bytes_read) !=
        SDL_GetAtomicInt(&d->pty_bytes_parsed))
        return false;
#ifndef _WIN32
    int fd = pty_get_master_fd(d->pty);
    if (fd >= 0) {
        struct pollfd p = { fd, POLLIN, 0 };
        if (poll(&p, 1, 0) == 1 && (p.revents & POLLIN))
            return false; /* the reader has not pulled these bytes yet */
    }
#endif
    return true;
}

// ── Wakeup helper ────────────────────────────────────────────────────────

static void sdl3_wakeup_reader(Sdl3BackendData *d)
{
#ifdef _WIN32
    SetEvent(d->wakeup_event);
#else
    if (d->wakeup_pipe[1] >= 0) {
        char c = 1;
        ssize_t r = write(d->wakeup_pipe[1], &c, 1);
        (void)r;
    }
#endif
}

// ── Timers ───────────────────────────────────────────────────────────────
//
// Every deadline is an SDL timer that posts EVENT_TIMER_FIRE. The callback
// runs on SDL's timer thread and touches nothing but its own arm record, the
// pending slot and the event queue. Periodic timers keep an absolute
// deadline (timer_next_deadline) so a late wake does not push later ticks
// back, and post nothing while their previous event is still queued.

// Post a no-op event so a loop blocked in SDL_WaitEvent runs another pass.
// Safe from any thread.
static void sdl3_post_wake(void)
{
    SDL_Event ev;
    SDL_zero(ev);
    ev.type = SDL_EVENT_USER;
    ev.user.code = EVENT_WAKE;
    SDL_PushEvent(&ev);
}

static Uint64 sdl3_timer_cb(void *userdata, SDL_TimerID id, Uint64 interval_ns)
{
    (void)id;
    (void)interval_ns;
    SdlTimerArm *a = (SdlTimerArm *)userdata;
    Sdl3BackendData *d = a->d;

    // A record retired before this callback started: its timer is gone.
    if (!SDL_GetAtomicInt(&a->alive))
        return 0;

    if (SDL_GetAtomicInt(&d->timer_pending[a->slot]) != (int)a->epoch) {
        SDL_SetAtomicInt(&d->timer_pending[a->slot], (int)a->epoch);
        SDL_Event ev;
        SDL_zero(ev);
        ev.type = SDL_EVENT_USER;
        ev.user.code = EVENT_TIMER_FIRE;
        ev.user.data1 = (void *)(uintptr_t)a->slot;
        ev.user.data2 = (void *)(uintptr_t)a->epoch;
        if (!SDL_PushEvent(&ev))
            SDL_SetAtomicInt(&d->timer_pending[a->slot], 0);
    }

    if (a->period_ns == 0) {
        a->dead_ns = SDL_GetTicksNS();
        SDL_SetAtomicInt(&a->alive, 0);
        return 0;
    }
    Uint64 now = SDL_GetTicksNS();
    a->next_ns = timer_next_deadline(a->next_ns, a->period_ns, now);
    return a->next_ns - now;
}

// How long a retired arm record waits before it may carry a new timer: long
// enough for a callback that was already running when its timer was removed.
#define TIMER_ARM_GRACE_NS 100000000ULL /* 100 ms */

static SdlTimerArm *sdl3_timer_arm_take(Sdl3BackendData *d, Uint64 now)
{
    SdlTimerArm *oldest = NULL;
    for (int i = 0; i < TIMER_MAX * 4; i++) {
        SdlTimerArm *c = &d->timer_arms[i];
        if (SDL_GetAtomicInt(&c->alive))
            continue;
        if (c->dead_ns == 0 || now - c->dead_ns >= TIMER_ARM_GRACE_NS)
            return c;
        if (!oldest || c->dead_ns < oldest->dead_ns)
            oldest = c;
    }
    // Everything is live or freshly retired. TIMER_MAX live timers can never
    // fill the table, so this only happens right after a burst of removals;
    // the oldest record is the one whose callback has had the longest to
    // finish.
    return oldest;
}

static uintptr_t sdl3_timer_arm(void *ctx, uint64_t delay_ns, uint64_t period_ns,
                                uint32_t slot, uint32_t epoch)
{
    Sdl3BackendData *d = (Sdl3BackendData *)ctx;
    Uint64 now = SDL_GetTicksNS();
    SdlTimerArm *a = sdl3_timer_arm_take(d, now);
    if (!a)
        return 0;
    a->d = d;
    a->period_ns = period_ns;
    a->next_ns = now + delay_ns;
    a->dead_ns = 0;
    a->slot = slot;
    a->epoch = epoch;
    SDL_SetAtomicInt(&a->alive, 1);
    // A very short delay can run the callback before AddTimerNS returns; all
    // the fields it reads are already in place.
    SDL_TimerID id = SDL_AddTimerNS(delay_ns, sdl3_timer_cb, a);
    if (!id) {
        a->dead_ns = SDL_GetTicksNS();
        SDL_SetAtomicInt(&a->alive, 0);
        return 0;
    }
    a->id = id;
    return (uintptr_t)a;
}

static void sdl3_timer_cancel(void *ctx, uintptr_t handle)
{
    (void)ctx;
    SdlTimerArm *a = (SdlTimerArm *)handle;
    if (!a)
        return;
    SDL_RemoveTimer(a->id);
    a->dead_ns = SDL_GetTicksNS();
    SDL_SetAtomicInt(&a->alive, 0);
}

// Start (or restart with a new delay) the one-shot timer held in *id.
static void sdl3_arm_once(Sdl3BackendData *d, TimerId *id, uint32_t delay_ms,
                          uint32_t code)
{
    if (*id != TIMER_INVALID)
        timer_remove(d->timers, *id);
    *id = timer_add_once(d->timers, delay_ms ? delay_ms : 1, code, NULL);
}

static void sdl3_cancel_timer(Sdl3BackendData *d, TimerId *id)
{
    if (*id != TIMER_INVALID) {
        timer_remove(d->timers, *id);
        *id = TIMER_INVALID;
    }
}

// coffer set or reset synchronized output (while parsing PTY output, or from
// terminal_sync_output_cancel()).
static void sdl3_sync_output_changed(bool active, void *user)
{
    Sdl3BackendData *d = user;
    phold_set_sync(&d->phold, active, SDL_GetTicksNS());
}

// Aim the one present timer at `at_ns` (SDL ticks), or cancel it when 0. It
// carries no decision: when it fires, the render step asks the hold again.
static void sdl3_present_wake(Sdl3BackendData *d, Uint64 at_ns)
{
    if (at_ns == 0) {
        sdl3_cancel_timer(d, &d->present_timer);
        return;
    }
    if (timer_active(d->timers, d->present_timer) && d->present_wake_ns == at_ns)
        return;
    sdl3_cancel_timer(d, &d->present_timer);
    Uint64 now = SDL_GetTicksNS();
    d->present_wake_ns = at_ns;
    d->present_timer = timer_add_once_ns(d->timers, at_ns > now ? at_ns - now : 1,
                                         TCODE_PRESENT_WAKE, NULL);
}

// Keep a one-shot timer aimed at a script wait that ends in `ms`. The step
// recomputes the remaining time on every pass, so an unchanged deadline must
// not re-arm.
static void sdl3_script_wake_update(Sdl3BackendData *d, uint32_t ms)
{
    if (ms == UINT32_MAX) {
        sdl3_cancel_timer(d, &d->script_wake_timer);
        return;
    }
    Uint64 deadline = SDL_GetTicksNS() + (Uint64)ms * 1000000ULL;
    const Uint64 slack_ns = 2000000ULL; // the remaining time is rounded up to whole ms
    if (timer_active(d->timers, d->script_wake_timer) &&
        deadline <= d->script_wake_ns + slack_ns &&
        deadline + slack_ns >= d->script_wake_ns)
        return;
    sdl3_arm_once(d, &d->script_wake_timer, ms, TCODE_SCRIPT_WAKE);
    d->script_wake_ns = deadline;
}

// ── Lifecycle ────────────────────────────────────────────────────────────

#ifdef _WIN32
/* Set one string property. SetValue copies the value, so the copy is freed as
 * soon as the call returns. VT_LPWSTR is built by hand rather than with
 * InitPropVariantFromString so nothing links against propsys. */
static void store_string(IPropertyStore *store, REFPROPERTYKEY key, const wchar_t *text)
{
    PROPVARIANT value;
    size_t bytes = (wcslen(text) + 1) * sizeof(wchar_t);
    LPWSTR copy = (LPWSTR)CoTaskMemAlloc(bytes);

    if (!copy)
        return;
    memcpy(copy, text, bytes);

    memset(&value, 0, sizeof(value));
    value.vt = VT_LPWSTR;
    value.pwszVal = copy;
    store->lpVtbl->SetValue(store, key, &value);
    CoTaskMemFree(copy);
}

/* Hand the window the app identity and the relaunch information the taskbar
 * needs to build a pin (portty_appmodel.h).
 *
 * A pin made from a running window is a shortcut whose target is the process
 * image — portty.exe, console subsystem — unless the window names a relaunch
 * command, and it is stamped with the window's AppUserModelID, which is what
 * makes the pinned button and the running window one entry instead of two.
 * Naming porttyw.exe here keeps the pin a windowed launch; the display name and
 * the icon are what the pinned button shows when nothing is running. Without a
 * sibling launcher (a lone portty.exe) only the identity is claimed, and the
 * shell falls back to the process image as it always would. */
static void set_window_appmodel(HWND hwnd)
{
    wchar_t module[PORTTY_MODULE_PATH_MAX];
    wchar_t launcher[PORTTY_MODULE_PATH_MAX];
    wchar_t command[PORTTY_MODULE_PATH_MAX];
    wchar_t icon[PORTTY_MODULE_PATH_MAX];
    wchar_t *slash;
    DWORD n;
    IPropertyStore *store = NULL;

    n = GetModuleFileNameW(NULL, module, PORTTY_MODULE_PATH_MAX);
    /* Room for the sibling's name, the quotes around the command and the icon's
     * ",0" index suffix, all of which land in same-sized buffers below. */
    if (n == 0 || n + 32 >= PORTTY_MODULE_PATH_MAX)
        return;
    slash = wcsrchr(module, L'\\');
    if (!slash)
        return;
    slash[1] = L'\0'; /* keep the directory, drop "portty.exe" */

    swprintf(launcher, PORTTY_MODULE_PATH_MAX, L"%ls%ls", module, PORTTY_LAUNCHER_EXE);
    /* Quoted: the relaunch command is a ShellExecute command line, and an
     * install under "C:\Program Files" has a space in it. */
    swprintf(command, PORTTY_MODULE_PATH_MAX, L"\"%ls\"", launcher);
    swprintf(icon, PORTTY_MODULE_PATH_MAX, L"%ls,0", launcher);

    /* SDL may already have initialized COM for this thread; another apartment
     * is not a reason to leave the window unidentified. */
    (void)CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    if (FAILED(SHGetPropertyStoreForWindow(hwnd, &IID_IPropertyStore, (void **)&store)))
        return;

    store_string(store, &PKEY_AppUserModel_ID, PORTTY_APP_USER_MODEL_ID);

    /* Without a sibling launcher (a lone portty.exe) only the identity is
     * claimed; the shell then falls back to the process image, as it would
     * anyway. RelaunchCommand and RelaunchDisplayNameResource are
     * all-or-nothing: with either missing, the shell ignores both. */
    if (GetFileAttributesW(launcher) != INVALID_FILE_ATTRIBUTES) {
        store_string(store, &PKEY_AppUserModel_RelaunchCommand, command);
        store_string(store, &PKEY_AppUserModel_RelaunchDisplayNameResource,
                     PORTTY_APP_DISPLAY_NAME);
        store_string(store, &PKEY_AppUserModel_RelaunchIconResource, icon);
    }

    store->lpVtbl->Commit(store);
    store->lpVtbl->Release(store);
}
#endif /* _WIN32 */

static bool sdl3_init(PorttyBackend *self, PorttyApp *app,
                      const char *title, int width, int height)
{
    (void)width;
    (void)height;
    Sdl3BackendData *d = calloc(1, sizeof(*d));
    if (!d)
        return false;
    self->data = d;
    d->app = app;
    d->term = app->term;
    d->pty = app->pty;
    TimerScheduler sched = { sdl3_timer_arm, sdl3_timer_cancel, d };
    d->timers = timer_manager_create(&sched);
    d->cursor_blink_timer = TIMER_INVALID;
    d->frame_timer = TIMER_INVALID;
    d->window_visible = true;
    d->autoscroll_timer = TIMER_INVALID;
    d->resize_overlay_timer = TIMER_INVALID;
    d->notification_timer = TIMER_INVALID;
    d->script_wake_timer = TIMER_INVALID;
    d->present_timer = TIMER_INVALID;
    bool settle = !app->conf || app->conf->present_settle != 0;
    phold_init(&d->phold, &(PresentHoldConfig){
                              .settle_ns = settle ? PTY_SETTLE_NS : 0,
                              .max_hold_ns = settle ? PRESENT_MAX_HOLD_NS : 0,
                              .flood_interval_ns = PRESENT_FLOOD_GAP_NS,
                              .sync_timeout_ns = PRESENT_SYNC_TIMEOUT_NS,
                          });
    terminal_set_sync_output_callback(d->term, sdl3_sync_output_changed, d);
    d->record_timer = TIMER_INVALID;
    d->cursor_blink_visible = true;
    d->has_focus = true;

    app->backend = self;

    // Set app metadata before SDL initialization
    if (!SDL_SetAppMetadata("portty", PORTTY_VERSION, "portty")) {
        fprintf(stderr, "WARNING: Failed to set SDL app metadata: %s\n", SDL_GetError());
    }

    if (verbose) {
        int sdl_version = SDL_GetVersion();
        vlog("SDL version %d.%d.%d\n",
             SDL_VERSIONNUM_MAJOR(sdl_version),
             SDL_VERSIONNUM_MINOR(sdl_version),
             SDL_VERSIONNUM_MICRO(sdl_version));
    }

#ifdef NDEBUG
    /* Release builds skip SDL's per-call object validity checks, which look
     * every renderer, texture and window up in a hash table. Debug and
     * sanitizer builds keep them because they catch use of destroyed
     * objects. Normal hint priority lets SDL_INVALID_PARAM_CHECKS override. */
    SDL_SetHint(SDL_HINT_INVALID_PARAM_CHECKS, "1");
#endif

    SDL_ClearError();

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        const char *error = SDL_GetError();
        fprintf(stderr, "ERROR: Failed to initialize SDL video subsystem\n");
        if (error && error[0] != '\0')
            fprintf(stderr, "ERROR: SDL_GetError() returned: '%s'\n", error);
        timer_manager_destroy(d->timers);
        free(d);
        self->data = NULL;
        return false;
    }

    SDL_SetAtomicInt(&d->running, 0);
    SDL_SetAtomicInt(&d->quit_requested, 0);
    SDL_SetAtomicInt(&d->pty_paused, 0);
    SDL_SetAtomicInt(&d->pty_bytes_read, 0);
    SDL_SetAtomicInt(&d->pty_bytes_parsed, 0);

    // Create wakeup mechanism for reader thread
#ifdef _WIN32
    d->wakeup_event = CreateEvent(NULL, TRUE, FALSE, NULL);
    if (!d->wakeup_event) {
        fprintf(stderr, "ERROR: Failed to create wakeup event: %lu\n", GetLastError());
        timer_manager_destroy(d->timers);
        SDL_Quit();
        free(d);
        self->data = NULL;
        return false;
    }
#else
    d->wakeup_pipe[0] = -1;
    d->wakeup_pipe[1] = -1;
    if (pipe(d->wakeup_pipe) < 0) {
        fprintf(stderr, "ERROR: Failed to create wakeup pipe: %s\n", strerror(errno));
        timer_manager_destroy(d->timers);
        SDL_Quit();
        free(d);
        self->data = NULL;
        return false;
    }
    fcntl(d->wakeup_pipe[0], F_SETFL, O_NONBLOCK);
    fcntl(d->wakeup_pipe[1], F_SETFL, O_NONBLOCK);
    fcntl(d->wakeup_pipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(d->wakeup_pipe[1], F_SETFD, FD_CLOEXEC);
#endif

    // Cache exe path
    os_compat_get_exe_path(d->exe_path, sizeof(d->exe_path));

    // Create window
    vlog("Creating window (placeholder size, will resize after font load)\n");
    SDL_ClearError();

    Uint32 window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (app->borderless)
        window_flags |= SDL_WINDOW_BORDERLESS;
    d->window = SDL_CreateWindow(title, 800, 600, window_flags);
    if (!d->window) {
        const char *error = SDL_GetError();
        fprintf(stderr, "ERROR: Failed to create window: %s\n",
                (error && error[0]) ? error : "no specific error message");
        goto fail_wakeup;
    }
    vlog("Window created successfully\n");

    set_window_icon(d->window);

    // Cache the compositor scale; input/window-size conversions use this,
    // never content_scale (see the scale contract in rend_common.h).
    d->window_scale = 1.0f;
    sdl3_refresh_window_scale(d);
    vlog("Window display scale: %.2fx\n", (double)d->window_scale);

#ifdef _WIN32
    {
        HWND hwnd = (HWND)SDL_GetPointerProperty(
            SDL_GetWindowProperties(d->window),
            SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
        /* The taskbar identity goes on before the window is ever shown: a
         * window the shell has seen keeps the identity it had at that point. */
        if (hwnd)
            set_window_appmodel(hwnd);
        if (!app->borderless && hwnd) {
            BOOL dark = TRUE;
            DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE,
                                  &dark, sizeof(dark));
            int backdrop = 2;
            DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE,
                                  &backdrop, sizeof(backdrop));
            COLORREF caption = RGB((DRACULA_SELECTION >> 16) & 0xFF,
                                   (DRACULA_SELECTION >> 8) & 0xFF,
                                   DRACULA_SELECTION & 0xFF);
            DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR,
                                  &caption, sizeof(caption));
            DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
            DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE,
                                  &corner, sizeof(corner));
            vlog("DWM: dark mode + Mica + rounded corners applied\n");
        }
    }
#endif

    // Create GPU renderer, falling back to the software renderer when no GPU
    // is available (e.g. headless CI runners without Metal/Vulkan/D3D12).
    vlog("Creating GPU renderer\n");
    SDL_ClearError();

    SDL_PropertiesID rprops = SDL_CreateProperties();
    if (rprops) {
        SDL_SetPointerProperty(rprops, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, d->window);
        SDL_SetStringProperty(rprops, SDL_PROP_RENDERER_CREATE_NAME_STRING, "gpu");
        d->sdl_renderer = SDL_CreateRendererWithProperties(rprops);
        SDL_DestroyProperties(rprops);
    }
    if (!d->sdl_renderer) {
        const char *gpu_error = SDL_GetError();
        vlog("GPU renderer unavailable (%s); falling back to software renderer\n",
             (gpu_error && gpu_error[0]) ? gpu_error : "no specific error message");
        SDL_ClearError();
        d->sdl_renderer = SDL_CreateRenderer(d->window, "software");
    }
    if (!d->sdl_renderer) {
        const char *error = SDL_GetError();
        fprintf(stderr,
                "ERROR: Failed to create GPU renderer (requires Vulkan/D3D12/Metal): %s\n",
                (error && error[0]) ? error : "no specific error message");
        SDL_DestroyWindow(d->window);
        d->window = NULL;
        goto fail_wakeup;
    }
    vlog("Renderer created: %s\n", SDL_GetRendererName(d->sdl_renderer));

    SDL_SetRenderVSync(d->sdl_renderer, 0);

    // Initialize renderer backend
    if (!rend_sdl3_init(&d->rend, d->window, d->sdl_renderer, app->conf)) {
        SDL_DestroyRenderer(d->sdl_renderer);
        d->sdl_renderer = NULL;
        SDL_DestroyWindow(d->window);
        d->window = NULL;
        goto fail_wakeup;
    }
    // The renderer is up: hand it the compositor scale it has to
    // rasterize the fonts for.
    rend_sdl3_set_display_scale(&d->rend, d->window_scale);

    return true;

fail_wakeup:
#ifdef _WIN32
    CloseHandle(d->wakeup_event);
#else
    close(d->wakeup_pipe[0]);
    close(d->wakeup_pipe[1]);
#endif
    timer_manager_destroy(d->timers);
    SDL_Quit();
    free(d);
    self->data = NULL;
    return false;
}

static void sdl3_drop_batch_clear(Sdl3BackendData *d);

static void sdl3_destroy(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return;

    // Stop reader thread if running
    if (d->pty_reader_thread) {
        SDL_SetAtomicInt(&d->running, 0);
#ifdef _WIN32
        if (d->pty)
            pty_close_console(d->pty);
#endif
        sdl3_wakeup_reader(d);
        SDL_WaitThread(d->pty_reader_thread, NULL);
        d->pty_reader_thread = NULL;
    }

    native_input_destroy(d->native);
    d->native = NULL;

    rend_sdl3_destroy(&d->rend);

    if (d->timers) {
        timer_manager_destroy(d->timers);
        d->timers = NULL;
    }

#ifdef _WIN32
    if (d->wakeup_event) {
        CloseHandle(d->wakeup_event);
        d->wakeup_event = NULL;
    }
#else
    if (d->wakeup_pipe[0] >= 0)
        close(d->wakeup_pipe[0]);
    if (d->wakeup_pipe[1] >= 0)
        close(d->wakeup_pipe[1]);
#endif

    if (d->cursor_text) {
        SDL_DestroyCursor(d->cursor_text);
        d->cursor_text = NULL;
    }
    if (d->cursor_pointer) {
        SDL_DestroyCursor(d->cursor_pointer);
        d->cursor_pointer = NULL;
    }

    free(d->last_title);

    sdl3_drop_batch_clear(d);
    free(d->drop_paths);
    free(d->pending_native_drop_text);

    // Flush any remaining deferred clipboard frees
    while (clipboard_deferred_head) {
        ClipboardDeferredFree *next = clipboard_deferred_head->next;
        free(clipboard_deferred_head->ptr);
        free(clipboard_deferred_head);
        clipboard_deferred_head = next;
    }

    if (d->sdl_renderer) {
        SDL_DestroyRenderer(d->sdl_renderer);
        d->sdl_renderer = NULL;
    }
    if (d->window) {
        SDL_DestroyWindow(d->window);
        d->window = NULL;
    }

    free(d);
    self->data = NULL;

    SDL_Quit();
}

// ── Window management ────────────────────────────────────────────────────

static void sdl3_show_window(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (d && d->window) {
        vlog("Showing window\n");

        // Platform input beyond SDL: on Wayland SDL never reports the release
        // of a drag that leaves the window (docs/native-input.md). Created
        // before the window is mapped so the platform data device replaces
        // SDL's on the compositor's seat list while SDL's is still out of
        // focus; once the window gains focus the native device owns both
        // drag-and-drop offers and external clipboard reads.
        if (!d->native) {
            d->native = native_input_create(d->window, &sdl3_native_sink, d);
            vlog("Native input: %s\n", d->native ? "available" : "not used");
        }
        SDL_ShowWindow(d->window);
    }
}

static void sdl3_set_window_title(PorttyBackend *self, const char *title)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d || !d->window)
        return;
    // Title dedup
    if (d->last_title && title && strcmp(d->last_title, title) == 0)
        return;
    if (!d->last_title && !title)
        return;
    free(d->last_title);
    d->last_title = title ? strdup(title) : NULL;
    SDL_SetWindowTitle(d->window, title ? title : "portty");
    vlog("Window title set to: %s\n", title ? title : "(default)");
}

static void sdl3_set_window_size(PorttyBackend *self, int width, int height)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (d && d->window) {
        // Use the compositor's window scale for logical conversion, not
        // content_scale (which includes the user's --dpi-scale). SDL's
        // coordinate system uses the system DPI scale only — see the scale
        // contract in rend_common.h.
        float scale = sdl3_refresh_window_scale(d);
        int logical_w = physical_to_logical(width, scale);
        int logical_h = physical_to_logical(height, scale);
        SDL_SetWindowSize(d->window, logical_w, logical_h);

        SDL_SyncWindow(d->window);
        int pix_w, pix_h;
        SDL_GetWindowSizeInPixels(d->window, &pix_w, &pix_h);
        if (pix_w > 0 && pix_h > 0) {
            if (pix_w < width) {
                int extra = physical_to_logical(width - pix_w, scale);
                SDL_SetWindowSize(d->window, logical_w + extra, logical_h);
                SDL_SyncWindow(d->window);
                SDL_GetWindowSizeInPixels(d->window, &pix_w, &pix_h);
            }
            if (pix_w > 0 && pix_h > 0)
                rend_sdl3_resize(&d->rend, pix_w, pix_h);
        }
    }
}

static bool sdl3_get_drawable_size(PorttyBackend *self, int *w, int *h)
{
    (void)self;
    (void)w;
    (void)h;
    return false;
}

static float sdl3_get_display_scale(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (d && d->scale_override > 0.0f)
        return d->scale_override;
    if (d && d->window) {
        float scale = SDL_GetWindowDisplayScale(d->window);
        if (scale > 0.0f)
            return scale;
    }
    return 0.0f;
}

static bool sdl3_get_display_size(PorttyBackend *self, int *w, int *h)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return false;
    SDL_DisplayID display_id = 0;
    if (d->window)
        display_id = SDL_GetDisplayForWindow(d->window);
    if (!display_id)
        display_id = SDL_GetPrimaryDisplay();
    if (!display_id)
        return false;
    SDL_Rect bounds;
    if (!SDL_GetDisplayUsableBounds(display_id, &bounds))
        return false;
    /* SDL_GetDisplayUsableBounds returns logical coordinates. Convert to
     * physical pixels using the window's display scale so comparisons
     * against physical pixel dimensions in main.c are correct. */
    float scale = sdl3_refresh_window_scale(d);
    if (w)
        *w = logical_to_physical(bounds.w, scale);
    if (h)
        *h = logical_to_physical(bounds.h, scale);
    return true;
}

static bool sdl3_has_focus(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    return d ? d->has_focus : false;
}

// ── Clipboard ────────────────────────────────────────────────────────────

static char *sdl3_clipboard_get(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (d && d->native && !SDL_HasClipboardText()) {
        char *text = native_input_clipboard_text(d->native);
        if (text)
            return text;
    }
    return SDL_GetClipboardText();
}

static bool sdl3_clipboard_set_text(const char *text)
{
    char *copy = strdup(text ? text : "");
    if (!copy)
        return false;
    static const char *mime_types[] = { "text/plain;charset=utf-8" };
    if (!SDL_SetClipboardData(clipboard_data_callback, clipboard_cleanup_callback,
                              copy, mime_types, 1)) {
        free(copy);
        return false;
    }
    return true;
}

static bool sdl3_clipboard_set(PorttyBackend *self, const char *text)
{
    (void)self;
    return sdl3_clipboard_set_text(text);
}

/* Take ownership of `data` and offer it as image/png; the cleanup
 * callback frees it through the deferred list. Frees `data` on failure. */
static bool sdl3_clipboard_set_image(uint8_t *data, size_t len)
{
    if (!data)
        data = malloc(1);
    ClipboardImage *img = malloc(sizeof(*img));
    if (!data || !img) {
        free(data);
        free(img);
        return false;
    }
    img->data = data;
    img->len = len;
    static const char *mime_types[] = { "image/png" };
    if (!SDL_SetClipboardData(clipboard_image_data_callback,
                              clipboard_image_cleanup_callback, img,
                              mime_types, 1)) {
        free(data);
        free(img);
        return false;
    }
    return true;
}

static void sdl3_clipboard_free(PorttyBackend *self, char *text)
{
    (void)self;
    SDL_free(text);
}

/* ── OSC 5522 clipboard reads (main thread only: the parse path) ── */

// Space-join the printable MIME types into the string coffer expects.
static char *sdl3_join_mimes(const char *const *types, size_t count)
{
    char *out = NULL;
    size_t out_len = 0;
    for (size_t i = 0; i < count; i++) {
        const char *t = types[i];
        if (!t || !t[0])
            continue;
        bool printable = true;
        for (const char *p = t; *p; p++) {
            unsigned char c = (unsigned char)*p;
            if (c < 0x21 || c > 0x7e) {
                printable = false;
                break;
            }
        }
        if (!printable)
            continue;
        size_t tlen = strlen(t);
        bool dup = false;
        size_t pos = 0;
        while (pos < out_len) {
            size_t start = pos;
            while (pos < out_len && out[pos] != ' ')
                pos++;
            if (pos - start == tlen && memcmp(out + start, t, tlen) == 0) {
                dup = true;
                break;
            }
            if (pos < out_len)
                pos++;
        }
        if (dup)
            continue;
        size_t need = out_len + (out_len ? 1 : 0) + tlen + 1;
        char *grown = SDL_realloc(out, need);
        if (!grown) {
            SDL_free(out);
            return NULL;
        }
        out = grown;
        if (out_len)
            out[out_len++] = ' ';
        memcpy(out + out_len, t, tlen);
        out_len += tlen;
        out[out_len] = '\0';
    }
    return out;
}

static char *sdl3_clipboard_mimes(PorttyBackend *self, bool primary)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (primary) {
        char *text = SDL_GetPrimarySelectionText();
        if (!text)
            return NULL;
        bool has_text = text[0] != '\0';
        SDL_free(text);
        if (!has_text)
            return NULL;
        static const char list[] = "text/plain;charset=utf-8";
        char *out = SDL_malloc(sizeof(list));
        if (out)
            memcpy(out, list, sizeof(list));
        return out;
    }

    if (d && d->native && native_input_clipboard_available(d->native)) {
        size_t count = native_input_clipboard_mime_count(d->native);
        if (count == 0)
            return NULL;
        const char **types = SDL_malloc(count * sizeof(*types));
        if (!types)
            return NULL;
        for (size_t i = 0; i < count; i++)
            types[i] = native_input_clipboard_mime_at(d->native, i);
        char *out = sdl3_join_mimes(types, count);
        SDL_free(types);
        return out;
    }

    size_t count = 0;
    char **types = SDL_GetClipboardMimeTypes(&count);
    if (!types)
        return NULL;
    char *out = sdl3_join_mimes((const char *const *)types, count);
    SDL_free(types);
    return out;
}

static void *sdl3_clipboard_data(PorttyBackend *self, const char *mime,
                                 bool primary, size_t *len)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!mime || !len)
        return NULL;
    *len = 0;
    if (primary) {
        if (strcmp(mime, "text/plain;charset=utf-8") != 0 &&
            strcmp(mime, "text/plain") != 0)
            return NULL;
        char *text = SDL_GetPrimarySelectionText();
        if (!text)
            return NULL;
        size_t n = strlen(text);
        if (n == 0) {
            SDL_free(text);
            return NULL;
        }
        if (n > CLIPBOARD_MAX_BYTES) {
            vlog("clipboard read: primary text (%zu bytes) exceeds 16 MiB\n",
                 n);
            SDL_free(text);
            return NULL;
        }
        *len = n;
        return text;
    }
    if (d && d->native && !SDL_HasClipboardData(mime) &&
        native_input_clipboard_has_mime(d->native, mime)) {
        size_t n = 0;
        void *data = native_input_clipboard_read(d->native, mime, &n);
        if (!data)
            return NULL;
        if (n > CLIPBOARD_MAX_BYTES) {
            vlog("clipboard read: %s (%zu bytes) exceeds 16 MiB\n", mime, n);
            SDL_free(data);
            return NULL;
        }
        *len = n;
        return data;
    }
    size_t n = 0;
    void *data = SDL_GetClipboardData(mime, &n);
    if (!data)
        return NULL;
    if (n > CLIPBOARD_MAX_BYTES) {
        vlog("clipboard read: %s (%zu bytes) exceeds 16 MiB\n", mime, n);
        SDL_free(data);
        return NULL;
    }
    *len = n;
    return data;
}

static void sdl3_clipboard_release(PorttyBackend *self, void *p)
{
    (void)self;
    SDL_free(p);
}

// ── PTY ──────────────────────────────────────────────────────────────────

static bool sdl3_register_pty(PorttyBackend *self, PtyContext *pty)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d || !pty)
        return false;
    d->pty = pty;
    return true;
}

static void sdl3_pause_pty(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return;
    /* The pause flag is shared (selection, flood guard); the count keeps a
     * resume from one owner from releasing another owner's pause. */
    if (d->pty_pause_count++ > 0)
        return;
    SDL_SetAtomicInt(&d->pty_paused, 1);
    vlog("PTY paused (backpressure)\n");
#ifdef _WIN32
    /* Cancel any pending overlapped read so the reader thread can
     * re-evaluate the pause flag immediately. Without this, the
     * thread is stuck in WaitForMultipleObjects on the read event
     * and won't notice the pause until new data arrives. */
    if (d->pty)
        pty_cancel_read(d->pty);
#endif
    sdl3_wakeup_reader(d);
}

static void sdl3_resume_pty(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return;
    if (d->pty_pause_count == 0) {
        /* A resume with no matching pause is harmless here but always a
         * symptom: the pause flag is then left exactly as it was. */
        vlog("PTY resume without a held pause — ignoring\n");
        return;
    }
    if (--d->pty_pause_count > 0)
        return;
    SDL_SetAtomicInt(&d->pty_paused, 0);
    vlog("PTY resumed\n");
    sdl3_wakeup_reader(d);
}

// ── OS integration ───────────────────────────────────────────────────────

static void sdl3_set_cursor(PorttyBackend *self, PorttyCursor shape)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return;
    PorttyCursor cursor = (shape == PORTTY_CURSOR_POINTER) ? PORTTY_CURSOR_POINTER
                                                           : PORTTY_CURSOR_TEXT;
    if (d->current_cursor == cursor &&
        ((cursor == PORTTY_CURSOR_TEXT && d->cursor_text) ||
         (cursor == PORTTY_CURSOR_POINTER && d->cursor_pointer)))
        return;

    SDL_Cursor *c = NULL;
    if (cursor == PORTTY_CURSOR_POINTER) {
        if (!d->cursor_pointer)
            d->cursor_pointer = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
        c = d->cursor_pointer;
    } else {
        if (!d->cursor_text)
            d->cursor_text = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
        c = d->cursor_text;
    }
    if (c)
        SDL_SetCursor(c);
    d->current_cursor = cursor;
}

static bool sdl3_open_url(PorttyBackend *self, const char *url,
                          char *err, size_t errlen)
{
    (void)self;
    return os_compat_open_url(url, err, errlen);
}

static void sdl3_set_autoscroll(PorttyBackend *self, bool enabled)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return;
    if (enabled) {
        if (d->autoscroll_timer == TIMER_INVALID && d->timers) {
            d->autoscroll_timer = timer_add(d->timers, AUTOSCROLL_INTERVAL_MS,
                                            TCODE_AUTOSCROLL, NULL);
        }
    } else {
        if (d->autoscroll_timer != TIMER_INVALID) {
            timer_remove(d->timers, d->autoscroll_timer);
            d->autoscroll_timer = TIMER_INVALID;
        }
    }
}

static void sdl3_set_working_dir(PorttyBackend *self, const char *dir)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d || !dir)
        return;
    snprintf(d->working_dir, sizeof(d->working_dir), "%s", dir);
}

static const char *sdl3_get_exe_path(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    return (d && d->exe_path[0]) ? d->exe_path : NULL;
}

static bool sdl3_spawn_new_terminal(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d || !d->exe_path[0])
        return false;

    char cwd_path[PATH_MAX] = "";
    if (d->working_dir[0]) {
        snprintf(cwd_path, sizeof(cwd_path), "%s", d->working_dir);
    }
#ifndef _WIN32
    else if (d->pty) {
        pty_get_child_cwd(d->pty, cwd_path, sizeof(cwd_path));
    }
#endif

    return os_compat_spawn_process(d->exe_path, cwd_path);
}

static char *sdl3_get_default_font(PorttyBackend *self)
{
    (void)self;
#ifdef _WIN32
    HKEY hkey;
    LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, L"Console", 0,
                            KEY_READ, &hkey);
    if (rc != ERROR_SUCCESS)
        return NULL;

    WCHAR face_w[256];
    DWORD len = sizeof(face_w);
    DWORD type;
    rc = RegQueryValueExW(hkey, L"FaceName", NULL, &type,
                          (BYTE *)face_w, &len);
    RegCloseKey(hkey);

    if (rc != ERROR_SUCCESS || type != REG_SZ)
        return NULL;

    if (_wcsicmp(face_w, L"0") == 0 ||
        _wcsicmp(face_w, L"Terminal") == 0)
        return NULL;

    if (_wcsicmp(face_w, L"__DefaultTTFont__") == 0) {
        HKEY ttkey;
        rc = RegOpenKeyExW(
            HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\"
            L"Console\\TrueTypeFont",
            0, KEY_READ, &ttkey);
        if (rc != ERROR_SUCCESS)
            return NULL;
        len = sizeof(face_w);
        rc = RegQueryValueExW(ttkey, L"00", NULL, &type,
                              (BYTE *)face_w, &len);
        RegCloseKey(ttkey);
        if (rc != ERROR_SUCCESS || type != REG_SZ)
            return NULL;
    }

    int utf8_len = WideCharToMultiByte(CP_UTF8, 0, face_w, -1,
                                       NULL, 0, NULL, NULL);
    if (utf8_len <= 0)
        return NULL;
    char *buf = malloc(utf8_len);
    if (!buf)
        return NULL;
    WideCharToMultiByte(CP_UTF8, 0, face_w, -1, buf, utf8_len,
                        NULL, NULL);
    vlog("W32: system default console font: %s\n", buf);
    return buf;
#else
    return NULL;
#endif
}

// ── Panel API, notification panel & link hints ───────────────────────────

static void sdl3_script_panel(void *backend, int id, int col, int row,
                              int cols, int rows,
                              const char *title, const char *body, int level,
                              unsigned int flags)
{
    PorttyBackend *self = (PorttyBackend *)backend;
    self->panel_show(self, id, col, row, cols, rows, title, body,
                     (PorttyPanelLevel)level, flags);
}

static void sdl3_script_panel_hide(void *backend, int id)
{
    PorttyBackend *self = (PorttyBackend *)backend;
    self->panel_hide(self, id);
}

static void sdl3_panel_show(PorttyBackend *self, int id,
                            int col, int row, int cols, int rows,
                            const char *title, const char *body,
                            PorttyPanelLevel level, unsigned int flags)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return;
    rend_sdl3_panel_show(&d->rend, id, col, row, cols, rows, title, body, level, flags);
    SDL_Event ev;
    SDL_zero(ev);
    ev.type = SDL_EVENT_USER;
    ev.user.code = EVENT_NOTIFY_SHOW;
    SDL_PushEvent(&ev);
}

static void sdl3_panel_hide(PorttyBackend *self, int id)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return;
    rend_sdl3_panel_hide(&d->rend, id);
    if (d->term)
        terminal_mark_scene_dirty(d->term);
}

static int sdl3_panel_hit_test(PorttyBackend *self, int px, int py, bool *close_btn)
{
    return rend_sdl3_panel_hit_test(&sdl3_data(self)->rend, px, py, close_btn);
}

static void sdl3_panel_set_hover(PorttyBackend *self, int id, bool hovered)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return;
    rend_sdl3_panel_set_hover(&d->rend, id, hovered);
    if (d->term)
        terminal_mark_scene_dirty(d->term);
}

// ── Notification panel ───────────────────────────────────────────────────
// The notification panel is a full-width two-row strip (title, detail) that
// the backend places at the top of the grid and hides again once its lifetime
// is over, on a one-shot timer (TCODE_NOTIFY_HIDE) that a newer notification
// restarts.
#define NOTIFICATION_DEFAULT_TTL_MS 4000

static void sdl3_notify_hide(Sdl3BackendData *d)
{
    if (!d)
        return;
    sdl3_cancel_timer(d, &d->notification_timer);
    if (d->app && d->app->backend)
        d->app->backend->panel_hide(d->app->backend, PANEL_ID_NOTIFICATION);
}

// Place the current notification panel in the grid. Called when it appears
// and again after a resize, which changes the grid it is placed in.
static void sdl3_notify_place(Sdl3BackendData *d)
{
    if (!d || !d->term || !d->app || !d->app->backend)
        return;

    int rows = 0, cols = 0;
    terminal_get_dimensions(d->term, &rows, &cols);
    if (rows <= 0 || cols <= 0)
        return;

    PanelRect r = panel_notification_rect(cols, rows);
    d->app->backend->panel_show(d->app->backend, PANEL_ID_NOTIFICATION, r.col, r.row,
                                r.cols, r.rows, d->notification_title, d->notification_body,
                                d->notification_level,
                                d->notification_flags | PANEL_FLAG_NO_CLOSE);
}

static void sdl3_notify(PorttyBackend *self, const char *title, const char *body,
                        PorttyPanelLevel level, unsigned int flags, unsigned int ttl_ms)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d || !d->term)
        return;

    snprintf(d->notification_title, sizeof(d->notification_title), "%s", title ? title : "");
    snprintf(d->notification_body, sizeof(d->notification_body), "%s", body ? body : "");
    d->notification_level = level;
    d->notification_flags = flags;

    sdl3_notify_place(d);
    sdl3_arm_once(d, &d->notification_timer, ttl_ms ? ttl_ms : NOTIFICATION_DEFAULT_TTL_MS,
                  TCODE_NOTIFY_HIDE);

    // The panel lives in the chrome layer above the grid, so nothing else
    // may have marked the terminal dirty — a notification that arrives on
    // its own (a BEL from a finished command, a dump result) has to draw
    // itself. Scene-only: the cached grid layer is reused.
    terminal_mark_scene_dirty(d->term);
}

static bool sdl3_notify_active(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    return d && timer_active(d->timers, d->notification_timer);
}

// ── Rendering ────────────────────────────────────────────────────────────

static int sdl3_load_fonts(PorttyBackend *self, float size,
                           const char *name, int ft_hint_target)
{
    return rend_sdl3_load_fonts(&sdl3_data(self)->rend, size, name, ft_hint_target);
}

static bool sdl3_reload_fonts(PorttyBackend *self, float content_scale)
{
    return rend_sdl3_reload_fonts(&sdl3_data(self)->rend, content_scale);
}

static void sdl3_draw_terminal(PorttyBackend *self, TerminalBackend *term,
                               bool cursor_visible)
{
    rend_sdl3_draw_terminal(&sdl3_data(self)->rend, term, cursor_visible);
}

static void sdl3_present(PorttyBackend *self)
{
    rend_sdl3_present(&sdl3_data(self)->rend);
}

static void sdl3_resize(PorttyBackend *self, int w, int h)
{
    rend_sdl3_resize(&sdl3_data(self)->rend, w, h);
}

static bool sdl3_get_cell_size(PorttyBackend *self, int *cw, int *ch)
{
    return rend_sdl3_get_cell_size(&sdl3_data(self)->rend, cw, ch);
}

static void sdl3_scroll(PorttyBackend *self, TerminalBackend *term, int delta)
{
    rend_sdl3_scroll(&sdl3_data(self)->rend, term, delta);
}

static void sdl3_reset_scroll(PorttyBackend *self)
{
    rend_sdl3_reset_scroll(&sdl3_data(self)->rend);
}

static int sdl3_get_scroll_offset(PorttyBackend *self)
{
    return rend_sdl3_get_scroll_offset(&sdl3_data(self)->rend);
}

static void sdl3_set_content_scale(PorttyBackend *self, float scale)
{
    rend_sdl3_set_content_scale(&sdl3_data(self)->rend, scale);
}

// ── Pager overlay ────────────────────────────────────────────────────────

static void sdl3_set_overlay(PorttyBackend *self, TerminalBackend *overlay)
{
    rend_sdl3_set_overlay(&sdl3_data(self)->rend, overlay);
}

static void sdl3_clear_overlay(PorttyBackend *self)
{
    rend_sdl3_clear_overlay(&sdl3_data(self)->rend);
}

static bool sdl3_has_overlay(PorttyBackend *self)
{
    return rend_sdl3_has_overlay(&sdl3_data(self)->rend);
}

// ── Offscreen rendering ──────────────────────────────────────────────────

static int sdl3_render_to_png(PorttyBackend *self, TerminalBackend *term,
                              const char *path)
{
    return rend_sdl3_render_to_png(&sdl3_data(self)->rend, term, path);
}

// ── Diagnostics ───────────────────────────────────────────────────────────

static void sdl3_log_stats(PorttyBackend *self)
{
    rend_sdl3_log_stats(&sdl3_data(self)->rend);
}

static void sdl3_pace_describe(const Sdl3BackendData *d, char *buf, size_t len);

static bool sdl3_get_diag(PorttyBackend *self, PorttyDiag *out)
{
    if (!self || !self->data || !out)
        return false;
    Sdl3BackendData *d = sdl3_data(self);
    if (!rend_sdl3_get_diag(&d->rend, out))
        return false;
    out->platform_name = self->name;

    {
        static char pacing_str[160];
        if (d->pacing) {
            char now[96];
            sdl3_pace_describe(d, now, sizeof(now));
            snprintf(pacing_str, sizeof(pacing_str), "%s", now);
        } else if (d->pace_last[0]) {
            snprintf(pacing_str, sizeof(pacing_str), "idle (last run: %s)", d->pace_last);
        } else {
            snprintf(pacing_str, sizeof(pacing_str), "idle");
        }
        out->lottie_pacing = pacing_str;
    }

    // Display diagnostics — windowing/compositor info, not renderer
    out->display_physical = display_info_get_physical();

    {
        static char session_str[32];
        static char xwayland_str[8];
        static char screen_str[128];
        static char scale_str[128];
        static char dpi_str[128];

        const char *video_driver = SDL_GetCurrentVideoDriver();
        const char *xdg_session = getenv("XDG_SESSION_TYPE");

        if (xdg_session && *xdg_session) {
            snprintf(session_str, sizeof(session_str), "%s", xdg_session);
        } else if (video_driver) {
            snprintf(session_str, sizeof(session_str), "%s", video_driver);
        }
        if (session_str[0])
            out->display_session = session_str;

        // XWayland detection (Linux only)
        if (xdg_session && strcmp(xdg_session, "wayland") == 0 && video_driver &&
            strcmp(video_driver, "x11") == 0) {
            snprintf(xwayland_str, sizeof(xwayland_str), "yes");
            out->display_xwayland = xwayland_str;
        }

        if (d->window) {
            SDL_DisplayID display_id = SDL_GetDisplayForWindow(d->window);
            if (!display_id)
                display_id = SDL_GetPrimaryDisplay();
            if (display_id) {
                SDL_Rect bounds;
                if (SDL_GetDisplayBounds(display_id, &bounds)) {
                    const char *display_name = SDL_GetDisplayName(display_id);
                    if (display_name)
                        snprintf(screen_str, sizeof(screen_str), "%dx%d px (%s)",
                                 bounds.w, bounds.h, display_name);
                    else
                        snprintf(screen_str, sizeof(screen_str), "%dx%d px",
                                 bounds.w, bounds.h);
                    out->display_screen = screen_str;
                }

                float window_scale = SDL_GetWindowDisplayScale(d->window);
                snprintf(scale_str, sizeof(scale_str), "%.2fx (compositor)", (double)window_scale);
                out->display_scale = scale_str;

                // DPI for font sizing: window_scale is what the compositor uses
                if (window_scale > 0.0f) {
                    float dpi = window_scale * 96.0f;
                    snprintf(dpi_str, sizeof(dpi_str), "%.0f (%.2f × 96)", dpi, (double)window_scale);
                    out->display_dpi = dpi_str;
                }
            }
        }
    }

    return true;
}

static void sdl3_request_quit(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return;
    SDL_SetAtomicInt(&d->quit_requested, 1);
    // The loop may be blocked in SDL_WaitEvent; wake it to see the flag.
    sdl3_post_wake();
}

static void sdl3_debug_screendump(Sdl3BackendData *d, const char *path)
{
    int w, h;
    SDL_GetCurrentRenderOutputSize(d->sdl_renderer, &w, &h);
    SDL_Surface *surface = SDL_RenderReadPixels(d->sdl_renderer, NULL);
    if (!surface)
        return;
    SDL_Surface *rgba = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
    if (rgba) {
        png_write_rgba(path, rgba->pixels, rgba->w, rgba->h);
        SDL_DestroySurface(rgba);
    }
    SDL_DestroySurface(surface);
    vlog("screendump: saved %s (%dx%d)\n", path, w, h);
}

static void sdl3_record_frame(Sdl3BackendData *d, const char *path)
{
    SDL_Surface *rgba = NULL;

    if (d->app && d->app->record_offscreen) {
        // Render the scene offscreen at the full grid resolution. The
        // window stays hidden, so the windowing system never clamps the
        // frame size — the recording is sized by cells, not the screen.
        // Linear-light compositing is preserved: the render pass binds its
        // own target texture and the float target follows that size.
        int term_rows, term_cols;
        terminal_get_dimensions(d->term, &term_rows, &term_cols);
        int img_w = term_cols * d->rend.cell_width;
        int img_h = term_rows * d->rend.cell_height;
        rgba = rend_sdl3_render_offscreen(&d->rend, d->term, img_w, img_h,
                                          rend_sdl3_get_scroll_offset(&d->rend));
    } else {
        // Legacy path: read back the presented window backbuffer.
        SDL_Surface *surface = SDL_RenderReadPixels(d->sdl_renderer, NULL);
        if (surface) {
            rgba = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
            SDL_DestroySurface(surface);
        }
    }

    if (rgba) {
        qoi_write_rgba(path, rgba->pixels, rgba->w, rgba->h);
        SDL_DestroySurface(rgba);
    }
}

// ── Resize geometry overlay ──────────────────────────────────────────────
// While the user drags the window border, a small panel reports the current
// grid geometry (cols x rows) and the cell size, centered over the terminal.
// Each resize event pushes the hide deadline out, so the steady stream of
// configure events a drag produces keeps the panel up and it disappears once
// resizing stops (a one-shot TCODE_OVERLAY_HIDE timer, restarted per event).
//
// The delay follows human-interface guidance for transient notifications:
// Material Design 3 auto-dismisses snackbars after 4-10 s, Windows keeps
// notification banners up for 5 s by default, and accessibility guidance for
// transient toasts starts around 5 s. A resize readout is repeated feedback
// rather than something the user must act on, so it uses the short end of
// that range after the last configure event. A single event
// (toggling full screen, snapping the window) gets the whole delay, so the
// readout is still visible after the transition finishes; a drag keeps
// re-arming the timer and hides it once the border has been released.
#define RESIZE_OVERLAY_HIDE_MS 4000
// Startup applies the window size before the event loop runs; those queued
// resize events must not flash the overlay. Ignore overlay updates for this
// long after the loop starts, which covers the initial sizing burst while
// still showing the panel for any resize the user performs.
#define RESIZE_OVERLAY_PRIME_MS 500

static void sdl3_resize_overlay_hide(Sdl3BackendData *d)
{
    if (!d)
        return;
    sdl3_cancel_timer(d, &d->resize_overlay_timer);
    if (d->app && d->app->backend)
        d->app->backend->panel_hide(d->app->backend, PANEL_ID_RESIZE_OVERLAY);
}

static void sdl3_resize_overlay_update(Sdl3BackendData *d)
{
    if (!d || !d->app || !d->app->backend || !d->term)
        return;
    if (SDL_GetTicks() - d->run_start_ticks < RESIZE_OVERLAY_PRIME_MS)
        return;

    int rows, cols;
    terminal_get_dimensions(d->term, &rows, &cols);
    if (rows <= 0 || cols <= 0)
        return;

    int cell_w, cell_h;
    if (!d->app->backend->get_cell_size(d->app->backend, &cell_w, &cell_h) ||
        cell_w <= 0 || cell_h <= 0)
        return;

    char title[48];
    char body[48];
    snprintf(title, sizeof(title), "%d x %d", cols, rows);
    snprintf(body, sizeof(body), "cell %d x %d px", cell_w, cell_h);

    int content_cols = (int)strlen(title);
    int body_cols = (int)strlen(body);
    if (body_cols > content_cols)
        content_cols = body_cols;

    // No accent, no close button: content + gap + right pad, with one content
    // row for the geometry and one for the cell size, plus the row padding.
    int panel_cols = content_cols + PANEL_CELL_GAP + PANEL_CELL_PAD_RIGHT;
    int panel_rows = 2 + PANEL_DECORATION_ROWS;
    if (panel_cols > cols)
        panel_cols = cols;
    if (panel_rows > rows)
        panel_rows = rows;

    int panel_col, panel_row;
    panel_center_in_grid(cols, rows, panel_cols, panel_rows, &panel_col, &panel_row);

    d->app->backend->panel_show(d->app->backend, PANEL_ID_RESIZE_OVERLAY,
                                panel_col, panel_row, panel_cols, panel_rows,
                                title, body, PORTTY_PANEL_LEVEL_INFO,
                                PANEL_FLAG_NO_ACCENT | PANEL_FLAG_NO_CLOSE |
                                    PANEL_FLAG_CENTER_TEXT);

    sdl3_arm_once(d, &d->resize_overlay_timer, RESIZE_OVERLAY_HIDE_MS,
                  TCODE_OVERLAY_HIDE);
}

// ── Event loop ───────────────────────────────────────────────────────────

static void sdl3_script_resize(void *user_data, int cols, int rows)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !d->app)
        return;
    int cell_w, cell_h;
    if (!d->app->backend->get_cell_size(d->app->backend, &cell_w, &cell_h))
        return;
    int pixel_w = cols * cell_w;
    int pixel_h = rows * cell_h;
    portty_app_handle_resize(d->app, pixel_w, pixel_h);
    sdl3_resize_overlay_update(d);
    // The notification panel was placed for the old geometry.
    if (timer_active(d->timers, d->notification_timer))
        sdl3_notify_place(d);
    vlog("resize: %d cols x %d rows\n", cols, rows);
}

static void sdl3_script_winsize(void *user_data, int w, int h)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !d->window)
        return;
    /* Use SDL_SetWindowSize to trigger the real compositor resize path.
     * This goes through Wayland's xdg_surface configure/ack flow, matching
     * what happens when the user drags the window border. Window sizing
     * converts with the compositor's window_scale, not content_scale —
     * see the scale contract in rend_common.h. */
    float scale = sdl3_refresh_window_scale(d);
    int logical_w = physical_to_logical(w, scale);
    int logical_h = physical_to_logical(h, scale);
    SDL_SetWindowSize(d->window, logical_w, logical_h);
    vlog("winsize: %dx%d (logical %dx%d)\n", w, h, logical_w, logical_h);
}

// Simulate the window moving to a display with another scale factor: the
// compositor scale changes, the fonts are re-rasterized for the new DPI,
// and the grid is derived from the new cell size.
static void sdl3_script_display_scale(void *user_data, float scale)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !d->window || !d->app)
        return;
    d->scale_override = scale;
    sdl3_refresh_window_scale(d);
    int pix_w, pix_h;
    SDL_GetWindowSizeInPixels(d->window, &pix_w, &pix_h);
    if (portty_app_handle_display_scale_changed(d->app, pix_w, pix_h)) {
        sdl3_resize_overlay_update(d);
        // The notification panel was placed for the old geometry.
        if (timer_active(d->timers, d->notification_timer))
            sdl3_notify_place(d);
    }
    terminal_mark_dirty(d->term);
    vlog("display-scale: %.2fx\n", (double)scale);
}

static void sdl3_script_mousemove(void *user_data, int x, int y)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !d->app)
        return;
    portty_app_handle_pointer_motion(d->app, x, y, d->script_button_down, 0);
    if (portty_app_revalidate_hover(d->app, x, y))
        terminal_mark_dirty(d->term);
}

static void sdl3_script_mouse_button(void *user_data, int x, int y, int button,
                                     bool pressed, int clicks)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !d->app)
        return;
    if (button == 1)
        d->script_button_down = pressed;
    if (portty_app_handle_pointer_button(d->app, x, y, button, pressed, clicks, 0))
        terminal_mark_dirty(d->term);
    // Wheel not consumed by the app (no mouse tracking, pager open) is the
    // scroll path, exactly as the SDL wheel event routes it.
    else if (pressed && (button == 4 || button == 5)) {
        portty_app_handle_scroll(d->app, (button == 4) ? clicks : -clicks);
        terminal_mark_dirty(d->term);
    }
}

/* Script `drop` / `drop-text`: the same app handlers the SDL drop events
 * use, with the same view-side effects. */
static void sdl3_script_drop(void *user_data, const char *const *paths, size_t n)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !d->app)
        return;
    portty_app_handle_drop(d->app, paths, n);
    sdl3_input_side_effects(d, &d->rend, d->term, true);
}

static void sdl3_script_drop_text(void *user_data, const char *text)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !d->app)
        return;
    portty_app_handle_drop_text(d->app, text);
    sdl3_input_side_effects(d, &d->rend, d->term, true);
}

/* Script clipboard test seam: put text or an image file on the system
 * clipboard, clear it, and paste through the real paste action. */
static void sdl3_script_clipboard_set(void *user_data, const char *text)
{
    (void)user_data;
    if (!sdl3_clipboard_set_text(text ? text : ""))
        fprintf(stderr, "clipboard-set: SDL_SetClipboardData failed: %s\n",
                SDL_GetError());
}

static void sdl3_script_clipboard_image(void *user_data, const char *path)
{
    (void)user_data;
    if (!path || !path[0]) {
        fprintf(stderr, "clipboard-image: requires a file path\n");
        return;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "clipboard-image: cannot read '%s'\n", path);
        return;
    }
    uint8_t *data = NULL;
    size_t len = 0;
    size_t cap = 0;
    uint8_t buf[65536];
    size_t n;
    int failed = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (n > CLIPBOARD_MAX_BYTES - len) {
            fprintf(stderr, "clipboard-image: '%s' exceeds 16 MiB\n", path);
            failed = 1;
            break;
        }
        if (len + n > cap) {
            size_t ncap = cap ? cap : 65536;
            while (ncap < len + n)
                ncap *= 2;
            if (ncap > CLIPBOARD_MAX_BYTES)
                ncap = CLIPBOARD_MAX_BYTES;
            uint8_t *nd = realloc(data, ncap);
            if (!nd) {
                failed = 1;
                break;
            }
            data = nd;
            cap = ncap;
        }
        memcpy(data + len, buf, n);
        len += n;
    }
    if (!failed && ferror(f)) {
        fprintf(stderr, "clipboard-image: cannot read '%s'\n", path);
        failed = 1;
    }
    fclose(f);
    if (failed) {
        free(data);
        return;
    }
    if (!sdl3_clipboard_set_image(data, len))
        fprintf(stderr, "clipboard-image: SDL_SetClipboardData failed: %s\n",
                SDL_GetError());
}

static void sdl3_script_clipboard_clear(void *user_data)
{
    (void)user_data;
    if (!SDL_ClearClipboardData())
        vlog("clipboard-clear: SDL_ClearClipboardData failed: %s\n",
             SDL_GetError());
}

static void sdl3_script_paste(void *user_data)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !d->app)
        return;
    portty_app_paste_clipboard(d->app);
    sdl3_input_side_effects(d, &d->rend, d->term, true);
}

static bool sdl3_script_dumpstate(void *user_data, const char *path)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !d->app)
        return false;
    PorttyDumpResult res;
    if (portty_app_dump_state(d->app, path, &res))
        return true;
    fprintf(stderr, "ERROR: dumpstate: %s\n", res.error);
    return false;
}

static void sdl3_script_diag(void *user_data)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !d->app)
        return;
    portty_app_show_diagnostics(d->app);
    // The overlay replaced the view; make this pass draw it so a following
    // screendump captures the report.
    if (d->term)
        terminal_mark_dirty(d->term);
}

// Script `present-held`: put the cached scene on screen again without a scene
// pass, so a screendump can be compared with the frame it re-presents.
static bool sdl3_script_present_held(void *user_data)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d || !rend_sdl3_present_held(&d->rend))
        return false;
    SDL_RenderPresent(d->sdl_renderer);
    if (rend_gpu_upload_flush(&d->rend.upload) && d->term)
        terminal_mark_scene_dirty(d->term);
    return true;
}

static void sdl3_record_start(void *user_data, int fps)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d)
        return;
    int interval_ms = 1000 / fps;
    d->record_timer = timer_add(d->timers, interval_ms, TCODE_RECORD, NULL);
}

static void sdl3_record_stop(void *user_data)
{
    Sdl3BackendData *d = (Sdl3BackendData *)user_data;
    if (!d)
        return;
    if (d->record_timer != TIMER_INVALID) {
        timer_remove(d->timers, d->record_timer);
        d->record_timer = TIMER_INVALID;
    }
}

// ── Animation pacing ─────────────────────────────────────────────────────
//
// Every animation's clock is driven by one host call per presented frame
// (terminal_anim_present): Lottie frames are a pure function of the time
// they reach the screen, kitty frames step when their frame gap has elapsed.
// While a clock runs in a visible window (terminal_anim_playing_count) the
// loop runs in paced mode: vsync on, one present per display refresh, and
// each present blocks until the next refresh. A FramePacer turns that into
// the refresh the next present occupies, which is the time to sample the
// animations for. A present that does not block (no vsync, a compositor
// without frame callbacks) leaves the pacer in PACER_FREE: a periodic event
// timer then stands in for the display clock and the loop goes back to
// waiting on events.

// The display's refresh period, from its current mode (59.94 Hz is not 60).
static Uint64 sdl3_refresh_period_ns(Sdl3BackendData *d)
{
    const SDL_DisplayMode *m = NULL;
    if (d->window) {
        SDL_DisplayID display = SDL_GetDisplayForWindow(d->window);
        if (display)
            m = SDL_GetCurrentDisplayMode(display);
    }
    if (m && m->refresh_rate_numerator > 0 && m->refresh_rate_denominator > 0)
        return 1000000000ULL * (Uint64)m->refresh_rate_denominator /
               (Uint64)m->refresh_rate_numerator;
    if (m && m->refresh_rate > 1.0f)
        return (Uint64)(1e9 / (double)m->refresh_rate);
    return 16666667ULL;
}

// Append one line to the pace trace ($PORTTY_PACE_TRACE) for a presented
// frame: when it was presented and which frame each animation showed.
static void sdl3_pace_trace(Sdl3BackendData *d, TerminalBackend *term,
                            Uint64 t_before_ns, Uint64 t_after_ns, bool held)
{
    PaceTraceRec rec = { 0 };
    rec.t_before_ns = t_before_ns;
    rec.t_after_ns = t_after_ns;
    if (d->pacing) {
        rec.sample_ns = d->last_sample_ns;
        rec.locked = pacer_mode(&d->pacer) == PACER_LOCKED;
        rec.misses = d->pacer.misses;
    }
    rec.held = held;
    int count = 0;
    const CfrLottie *anims = terminal_get_lotties(term, &count);
    for (int i = 0; i < count && rec.nframes < PACE_TRACE_MAX_FRAMES; i++) {
        if (anims[i].playing)
            rec.frames[rec.nframes++] = anims[i].current_frame;
    }
    pace_trace_record(&rec);
}

// One-line description of the pacing state for the diagnostics report.
static void sdl3_pace_describe(const Sdl3BackendData *d, char *buf, size_t len)
{
    const FramePacer *p = &d->pacer;
    double hz = p->period_ns ? 1e9 / (double)p->period_ns : 0.0;
    const char *mode = "probing";
    if (pacer_mode(p) == PACER_LOCKED)
        mode = "vsync-locked";
    else if (pacer_mode(p) == PACER_FREE)
        mode = "free-running";
    snprintf(buf, len, "%s %.3f Hz, %u miss%s", mode, hz, p->misses,
             p->misses == 1 ? "" : "es");
}

static void sdl3_pace_stop(Sdl3BackendData *d)
{
    if (!d->pacing)
        return;
    sdl3_pace_describe(d, d->pace_last, sizeof(d->pace_last));
    d->pacing = false;
    sdl3_cancel_timer(d, &d->frame_timer);
    if (d->vsync_on) {
        SDL_SetRenderVSync(d->sdl_renderer, 0);
        d->vsync_on = false;
    }
    pacer_reset(&d->pacer);
    vlog("Animation pacing off\n");
}

// Enter, adjust or leave paced mode. Called once per loop pass, before the
// loop decides whether to block.
static void sdl3_pace_update(Sdl3BackendData *d, TerminalBackend *term)
{
    bool want = d->window_visible && terminal_anim_playing_count(term) > 0;
    if (!want) {
        sdl3_pace_stop(d);
        return;
    }
    if (!d->pacing) {
        pacer_init(&d->pacer, sdl3_refresh_period_ns(d));
        d->pacing = true;
        // PORTTY_PACE_FREE=1 skips the display clock, to exercise the
        // free-running path where presents do not block.
        if (getenv("PORTTY_PACE_FREE"))
            d->pacer.mode = PACER_FREE;
        d->vsync_on = SDL_SetRenderVSync(d->sdl_renderer, 1);
        vlog("Animation pacing on: refresh %.3f ms, vsync %s\n",
             (double)pacer_period(&d->pacer) / 1e6, d->vsync_on ? "on" : "refused");
    }
    if (pacer_mode(&d->pacer) == PACER_FREE &&
        !timer_active(d->timers, d->frame_timer)) {
        // Presents do not block: no display clock. Free-run on a timer.
        if (d->vsync_on) {
            SDL_SetRenderVSync(d->sdl_renderer, 0);
            d->vsync_on = false;
        }
        d->frame_timer = timer_add_ns(d->timers, pacer_period(&d->pacer),
                                      TCODE_FRAME, NULL);
        vlog("Animation pacing free-running at %.3f ms\n",
             (double)pacer_period(&d->pacer) / 1e6);
    }
}

// PACER_FREE: one frame tick. Samples the animations for the next slot of
// the synthetic grid and marks the screen dirty when a frame changed; the
// normal render step (which drains the damage accumulator) presents it.
static void sdl3_free_running_frame(Sdl3BackendData *d, TerminalBackend *term)
{
    if (!d->pacing)
        return;
    Uint64 v = pacer_begin(&d->pacer, SDL_GetTicksNS());
    d->last_sample_ns = v;
    if (terminal_anim_present(term, v / 1000, pacer_hold_ns(&d->pacer) / 1000))
        terminal_mark_scene_dirty(term);
}

// Paced mode, PACER_PROBING and PACER_LOCKED: sample the animations for the
// refresh this present will occupy, draw (or re-present the cached scene when
// nothing changed), and present. The present blocks until the next refresh.
static void sdl3_render_paced(Sdl3BackendData *d, TerminalBackend *term)
{
    RendererSdl3Data *rend = &d->rend;
    Uint64 start_ns = SDL_GetTicksNS();
    Uint64 v = pacer_begin(&d->pacer, start_ns);
    d->last_sample_ns = v;
    bool changed =
        terminal_anim_present(term, v / 1000, pacer_hold_ns(&d->pacer) / 1000);
    // The clocks damage their placements through the engine's damage
    // accumulator. Drain it into this frame: kitty frame switches damage
    // without a "changed" return, so the drain is unconditional (cheap
    // when empty).
    terminal_flush_damage(term);
    if (changed) {
        // A Lottie frame changed: the engine reports it on the image-damage
        // channel (drained above), which marks the scene for re-presenting
        // without touching the cached grid layer. Mark scene-dirty as well
        // so the repaint is forced even if the image callback is unset.
        terminal_mark_scene_dirty(term);
    }

    bool held = false;
    if (!terminal_needs_redraw(term))
        held = rend_sdl3_present_held(rend);
    if (!held) {
        bool cursor_vis = !d->has_focus || !terminal_get_cursor_blink(term) ||
                          d->cursor_blink_visible;
        rend_sdl3_draw_terminal(rend, term, cursor_vis);
    }

    Uint64 before_ns = SDL_GetTicksNS();
    SDL_RenderPresent(d->sdl_renderer);
    bool uploaded = rend_gpu_upload_flush(&rend->upload);
    Uint64 after_ns = SDL_GetTicksNS();
    phold_presented(&d->phold, after_ns);
    pacer_cost(&d->pacer, before_ns - start_ns);
    pacer_end(&d->pacer, before_ns, after_ns);
    if (pace_trace_active())
        sdl3_pace_trace(d, term, before_ns, after_ns, held);
    if (!held)
        terminal_clear_redraw(term);
    // The upload lands after this frame was drawn: draw one more so the
    // pixels just submitted reach the screen.
    if (uploaded)
        terminal_mark_scene_dirty(term);
}

// Act on a timer that fired (the main thread, from EVENT_TIMER_FIRE).
static void sdl3_handle_timer(PorttyBackend *self, Sdl3BackendData *d,
                              TerminalBackend *term, uint32_t code)
{
    (void)self;
    switch (code) {
    case TCODE_CURSOR_BLINK:
        if (terminal_get_cursor_blink(term)) {
            d->cursor_blink_visible = !d->cursor_blink_visible;
            terminal_mark_dirty(term);
        }
        break;
    case TCODE_AUTOSCROLL:
        portty_app_handle_autoscroll_tick(d->app);
        terminal_mark_dirty(term);
        break;
    case TCODE_FRAME:
        sdl3_free_running_frame(d, term);
        break;
    case TCODE_RECORD:
        if (d->frame_recorder && d->frame_recorder->recording) {
            d->pending_record_frame = true;
            terminal_mark_dirty(term);
        }
        break;
    case TCODE_OVERLAY_HIDE:
        // Resize activity has settled.
        sdl3_resize_overlay_hide(d);
        terminal_mark_dirty(term);
        break;
    case TCODE_NOTIFY_HIDE:
        // The notification panel's lifetime is over.
        sdl3_notify_hide(d);
        terminal_mark_dirty(term);
        break;
    case TCODE_PRESENT_WAKE:
        d->present_timer = TIMER_INVALID; // the render step asks the hold again
        break;
    case TCODE_SCRIPT_WAKE:
        d->script_wake_timer = TIMER_INVALID; // the script steps at the top of the loop
        break;
    default:
        break;
    }
}

/* A PTY EOF or child exit. While a -S script is still running this is an
 * event for the script (await-exit/assert-exit), not a quit: defer the quit
 * until the script finishes. With no script, quit as before. */
static void sdl3_pty_gone(Sdl3BackendData *d)
{
    if (d->script && !d->script_done) {
        // A script that resumes after the exit sees what the program drew,
        // including a frame it left open.
        terminal_sync_output_cancel(d->term);
        d->child_gone = true;
        sdl3_post_wake();
        return;
    }
    SDL_SetAtomicInt(&d->quit_requested, 1);
}

/* View-side effects of input reaching the terminal: optionally snap back
 * from scrollback, restart the cursor blink, redraw. */
static void sdl3_input_side_effects(Sdl3BackendData *d, RendererSdl3Data *rend,
                                    TerminalBackend *term, bool snap_scroll)
{
    if (snap_scroll && rend_sdl3_get_scroll_offset(rend) != 0) {
        rend_sdl3_reset_scroll(rend);
        terminal_mark_dirty(term);
    }
    d->cursor_blink_visible = true;
    timer_reset(d->timers, d->cursor_blink_timer);
    terminal_mark_dirty(term);
}

/* Key names the `sdl-key` script command accepts: the keys portty turns
 * into escape codes, plus a few printable keys whose key identity the
 * tests drive (the `Report all keys as escape codes` path, and the
 * legacy ctrl table's fold of a shifted non-letter). A text key only
 * becomes a key event under that flag; the rest arrive as
 * SDL_EVENT_TEXT_INPUT. */
static const struct
{
    const char *name;
    SDL_Keycode key;
    SDL_Scancode scancode;
} script_keys[] = {
    { "a", SDLK_A, SDL_SCANCODE_A },
    { "b", SDLK_B, SDL_SCANCODE_B },
    { "c", SDLK_C, SDL_SCANCODE_C },
    { "d", SDLK_D, SDL_SCANCODE_D },
    { "e", SDLK_E, SDL_SCANCODE_E },
    { "f", SDLK_F, SDL_SCANCODE_F },
    { "g", SDLK_G, SDL_SCANCODE_G },
    { "h", SDLK_H, SDL_SCANCODE_H },
    { "i", SDLK_I, SDL_SCANCODE_I },
    { "j", SDLK_J, SDL_SCANCODE_J },
    { "k", SDLK_K, SDL_SCANCODE_K },
    { "l", SDLK_L, SDL_SCANCODE_L },
    { "m", SDLK_M, SDL_SCANCODE_M },
    { "n", SDLK_N, SDL_SCANCODE_N },
    { "o", SDLK_O, SDL_SCANCODE_O },
    { "p", SDLK_P, SDL_SCANCODE_P },
    { "q", SDLK_Q, SDL_SCANCODE_Q },
    { "r", SDLK_R, SDL_SCANCODE_R },
    { "s", SDLK_S, SDL_SCANCODE_S },
    { "t", SDLK_T, SDL_SCANCODE_T },
    { "u", SDLK_U, SDL_SCANCODE_U },
    { "v", SDLK_V, SDL_SCANCODE_V },
    { "w", SDLK_W, SDL_SCANCODE_W },
    { "x", SDLK_X, SDL_SCANCODE_X },
    { "y", SDLK_Y, SDL_SCANCODE_Y },
    { "z", SDLK_Z, SDL_SCANCODE_Z },
    { "0", SDLK_0, SDL_SCANCODE_0 },
    { "1", SDLK_1, SDL_SCANCODE_1 },
    { "2", SDLK_2, SDL_SCANCODE_2 },
    { "3", SDLK_3, SDL_SCANCODE_3 },
    { "4", SDLK_4, SDL_SCANCODE_4 },
    { "5", SDLK_5, SDL_SCANCODE_5 },
    { "6", SDLK_6, SDL_SCANCODE_6 },
    { "7", SDLK_7, SDL_SCANCODE_7 },
    { "8", SDLK_8, SDL_SCANCODE_8 },
    { "9", SDLK_9, SDL_SCANCODE_9 },
    { "minus", SDLK_MINUS, SDL_SCANCODE_MINUS },
    { "enter", SDLK_RETURN, SDL_SCANCODE_RETURN },
    { "tab", SDLK_TAB, SDL_SCANCODE_TAB },
    { "escape", SDLK_ESCAPE, SDL_SCANCODE_ESCAPE },
    { "backspace", SDLK_BACKSPACE, SDL_SCANCODE_BACKSPACE },
    { "left", SDLK_LEFT, SDL_SCANCODE_LEFT },
    { "right", SDLK_RIGHT, SDL_SCANCODE_RIGHT },
    { "up", SDLK_UP, SDL_SCANCODE_UP },
    { "down", SDLK_DOWN, SDL_SCANCODE_DOWN },
    { "home", SDLK_HOME, SDL_SCANCODE_HOME },
    { "end", SDLK_END, SDL_SCANCODE_END },
    { "insert", SDLK_INSERT, SDL_SCANCODE_INSERT },
    { "delete", SDLK_DELETE, SDL_SCANCODE_DELETE },
    { "pageup", SDLK_PAGEUP, SDL_SCANCODE_PAGEUP },
    { "pagedown", SDLK_PAGEDOWN, SDL_SCANCODE_PAGEDOWN },
    { "f1", SDLK_F1, SDL_SCANCODE_F1 },
    { "f2", SDLK_F2, SDL_SCANCODE_F2 },
    { "f3", SDLK_F3, SDL_SCANCODE_F3 },
    { "f4", SDLK_F4, SDL_SCANCODE_F4 },
    { "f5", SDLK_F5, SDL_SCANCODE_F5 },
    { "f6", SDLK_F6, SDL_SCANCODE_F6 },
    { "f7", SDLK_F7, SDL_SCANCODE_F7 },
    { "f8", SDLK_F8, SDL_SCANCODE_F8 },
    { "f9", SDLK_F9, SDL_SCANCODE_F9 },
    { "f10", SDLK_F10, SDL_SCANCODE_F10 },
    { "f11", SDLK_F11, SDL_SCANCODE_F11 },
    { "f12", SDLK_F12, SDL_SCANCODE_F12 },
    { "lshift", SDLK_LSHIFT, SDL_SCANCODE_LSHIFT },
    { "rshift", SDLK_RSHIFT, SDL_SCANCODE_RSHIFT },
    { "lctrl", SDLK_LCTRL, SDL_SCANCODE_LCTRL },
    { "rctrl", SDLK_RCTRL, SDL_SCANCODE_RCTRL },
    { "lalt", SDLK_LALT, SDL_SCANCODE_LALT },
    { "ralt", SDLK_RALT, SDL_SCANCODE_RALT },
    { "lsuper", SDLK_LGUI, SDL_SCANCODE_LGUI },
    { "rsuper", SDLK_RGUI, SDL_SCANCODE_RGUI },
    { "capslock", SDLK_CAPSLOCK, SDL_SCANCODE_CAPSLOCK },
    { "numlock", SDLK_NUMLOCKCLEAR, SDL_SCANCODE_NUMLOCKCLEAR },
    { "scrolllock", SDLK_SCROLLLOCK, SDL_SCANCODE_SCROLLLOCK },
};

/* Post a key event to the platform queue, so the loop runs its own
 * SDL_EVENT_KEY_DOWN/UP case rather than calling the handler directly. A
 * repeat is a key-down with the repeat flag, which is how SDL reports
 * autorepeat. `mods` names the held modifiers (shift, ctrl, alt, super,
 * caps, num); empty leaves the platform's current modifier state. */
static bool sdl3_script_key_event(void *ud, const char *name, CfrKeyEvent event,
                                  const char *mods)
{
    Sdl3BackendData *d = ud;
    size_t i;

    for (i = 0; i < sizeof(script_keys) / sizeof(script_keys[0]); i++)
        if (strcmp(script_keys[i].name, name) == 0)
            break;
    if (i == sizeof(script_keys) / sizeof(script_keys[0]))
        return false;

    SDL_Keymod mod = SDL_GetModState();
    if (mods && mods[0]) {
        mod = SDL_KMOD_NONE;
        char buf[128];
        snprintf(buf, sizeof(buf), "%s", mods);
        for (char *tok = strtok(buf, " \t"); tok; tok = strtok(NULL, " \t")) {
            if (strcmp(tok, "shift") == 0)
                mod |= SDL_KMOD_SHIFT;
            else if (strcmp(tok, "ctrl") == 0)
                mod |= SDL_KMOD_CTRL;
            else if (strcmp(tok, "alt") == 0)
                mod |= SDL_KMOD_ALT;
            else if (strcmp(tok, "super") == 0)
                mod |= SDL_KMOD_GUI;
            else if (strcmp(tok, "caps") == 0)
                mod |= SDL_KMOD_CAPS;
            else if (strcmp(tok, "num") == 0)
                mod |= SDL_KMOD_NUM;
            else
                return false;
        }
        SDL_SetModState(mod);
    }

    SDL_Event ev;
    SDL_zero(ev);
    ev.type = event == CFR_KEY_RELEASE ? SDL_EVENT_KEY_UP : SDL_EVENT_KEY_DOWN;
    ev.key.windowID = d->window ? SDL_GetWindowID(d->window) : 0;
    ev.key.scancode = script_keys[i].scancode;
    ev.key.key = script_keys[i].key;
    ev.key.mod = mod;
    ev.key.down = event != CFR_KEY_RELEASE;
    ev.key.repeat = event == CFR_KEY_REPEAT;
    SDL_PushEvent(&ev);
    return true;
}

/* The `sdl-text` script command: post a real SDL_EVENT_TEXT_INPUT so the
 * backend's own text path runs. A compose or IME commit arrives that way —
 * text with no key event behind it at all. */
static void sdl3_script_text_event(void *ud, const char *text)
{
    Sdl3BackendData *d = ud;

    /* SDL3's text events carry a pointer the sender owns, not a copy:
     * it must stay valid until the event loop polls it, so it lives in
     * the backend data. */
    snprintf(d->script_text, sizeof(d->script_text), "%s", text);
    SDL_Event ev;
    SDL_zero(ev);
    ev.type = SDL_EVENT_TEXT_INPUT;
    ev.text.windowID = d->window ? SDL_GetWindowID(d->window) : 0;
    ev.text.text = d->script_text;
    SDL_PushEvent(&ev);
}

/* Keypad keys that produce text. SDL reports that text through
 * SDL_EVENT_TEXT_INPUT as well, so the key event is only forwarded when the
 * text is suppressed (Report all keys) or cannot be sent (Ctrl/Alt held);
 * otherwise the digit would arrive twice. */
static bool keypad_is_text(int term_key)
{
    switch (term_key) {
    case TERM_KEY_KP_0:
    case TERM_KEY_KP_1:
    case TERM_KEY_KP_2:
    case TERM_KEY_KP_3:
    case TERM_KEY_KP_4:
    case TERM_KEY_KP_5:
    case TERM_KEY_KP_6:
    case TERM_KEY_KP_7:
    case TERM_KEY_KP_8:
    case TERM_KEY_KP_9:
    case TERM_KEY_KP_MULTIPLY:
    case TERM_KEY_KP_PLUS:
    case TERM_KEY_KP_COMMA:
    case TERM_KEY_KP_MINUS:
    case TERM_KEY_KP_PERIOD:
    case TERM_KEY_KP_DIVIDE:
    case TERM_KEY_KP_EQUAL:
        return true;
    default:
        return false;
    }
}

/* Modifier and lock keys: the engine reports these only under `Report all
 * keys as escape codes`, and even then a bare press carries no text — it
 * notifies the program of a modifier state change rather than delivering
 * input, so it never snaps the scrollback view to the bottom. Mirrors the
 * engine's modifier-key set. */
static bool modifier_or_lock_key(int term_key)
{
    switch (term_key) {
    case TERM_KEY_LEFT_SHIFT:
    case TERM_KEY_LEFT_CONTROL:
    case TERM_KEY_LEFT_ALT:
    case TERM_KEY_LEFT_SUPER:
    case TERM_KEY_LEFT_HYPER:
    case TERM_KEY_LEFT_META:
    case TERM_KEY_RIGHT_SHIFT:
    case TERM_KEY_RIGHT_CONTROL:
    case TERM_KEY_RIGHT_ALT:
    case TERM_KEY_RIGHT_SUPER:
    case TERM_KEY_RIGHT_HYPER:
    case TERM_KEY_RIGHT_META:
    case TERM_KEY_ISO_LEVEL3_SHIFT:
    case TERM_KEY_ISO_LEVEL5_SHIFT:
    case TERM_KEY_CAPS_LOCK:
    case TERM_KEY_SCROLL_LOCK:
    case TERM_KEY_NUM_LOCK:
        return true;
    default:
        return false;
    }
}

/* Modifiers that turn a printable key into a command key rather than
 * text. Ctrl and Alt do everywhere; on macOS the Command (GUI) modifier
 * does too, so Cmd+C/Cmd+V arrive as key events for the app's host
 * shortcut handling and Cmd+key text input is suppressed. */
static bool sdl3_modifier_consumes_text(SDL_Keymod mod)
{
    if (mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT))
        return true;
#ifdef __APPLE__
    if (mod & SDL_KMOD_GUI)
        return true;
#endif
    return false;
}

/* The macOS host copy/paste chords resolve as key events even though
 * Command is otherwise not a text-consuming modifier on the key path. */
static bool sdl3_is_macos_copy_paste(const SDL_KeyboardEvent *ev)
{
#ifdef __APPLE__
    if (!(ev->mod & SDL_KMOD_GUI) ||
        (ev->mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT)))
        return false;
    return ev->key == SDLK_C || ev->key == SDLK_V;
#else
    (void)ev;
    return false;
#endif
}

/* Resolve an SDL key event to the identity portty forwards to the child: a
 * mapped functional key, or a printable key code and its shifted form.
 * Plain text keys resolve to nothing — their text arrives as
 * SDL_EVENT_TEXT_INPUT. They become key events when Ctrl or Alt makes
 * them a key, when macOS Command is held with C/V, when the child asked
 * for `Report all keys as escape codes`, or on a release under `Report
 * event types` (a release has no text, so the engine reports it as a
 * CSI-u key). */
static bool sdl_resolve_key(const SDL_KeyboardEvent *ev, bool report_all,
                            bool text_release, int *term_key,
                            uint32_t *codepoint, uint32_t *shifted)
{
    *term_key = TERM_KEY_NONE;
    *codepoint = 0;
    *shifted = 0;
    bool command_mod = (ev->mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT)) != 0 ||
                       sdl3_is_macos_copy_paste(ev);
    for (int i = 0; i < (int)(sizeof(key_map) / sizeof(key_map[0])); i++) {
        if (key_map[i].sdl_key == (int)ev->key) {
            if (keypad_is_text(key_map[i].term_key) && !report_all &&
                !text_release && !command_mod)
                return false;
            if (modifier_or_lock_key(key_map[i].term_key) && !report_all)
                return false;
            *term_key = key_map[i].term_key;
            return true;
        }
    }
    if (ev->scancode == 0)
        return false;
    if (!report_all && !text_release && !command_mod)
        return false;
    /* The key code is the unshifted codepoint: Shift travels in the
     * modifier bitmask. The shifted form folds Shift into the legacy
     * byte for non-letters, and feeds the CSI-u shifted alternate and
     * associated text the kitty protocol reports. */
    SDL_Keycode base = SDL_GetKeyFromScancode(ev->scancode, SDL_KMOD_NONE,
                                              false);
    SDL_Keycode upper = SDL_GetKeyFromScancode(ev->scancode, SDL_KMOD_SHIFT,
                                               false);
    if (base < 0x20 || base >= SDLK_SCANCODE_MASK || base == 0x7f)
        return false;
    *codepoint = (uint32_t)base;
    *shifted = (uint32_t)upper;
    return true;
}

/* Hand one key event to the application and act on what it asked for. */
static void sdl_dispatch_key(Sdl3BackendData *d, RendererSdl3Data *rend,
                             TerminalBackend *term, const SDL_KeyboardEvent *ev,
                             CfrKeyEvent event)
{
    uint32_t flags = terminal_get_kitty_kb_flags(term);
    bool report_all = (flags & TERM_KITTY_REPORT_ALL) != 0;
    bool text_release = (flags & TERM_KITTY_REPORT_EVENT_TYPES) != 0 &&
                        event == CFR_KEY_RELEASE;
    int term_key = TERM_KEY_NONE;
    uint32_t codepoint = 0;
    uint32_t shifted = 0;
    if (!sdl_resolve_key(ev, report_all, text_release, &term_key, &codepoint,
                         &shifted))
        return;

    /* A key reported as a key event under `Report all keys as escape
     * codes` is the same press as the SDL_EVENT_TEXT_INPUT that follows
     * it; record the pairing so the text handler can drop the duplicate.
     * A press with Ctrl, Alt or macOS Command held produces no text, and
     * a release neither; a keypad digit types only with Num Lock on. */
    if (report_all && event != CFR_KEY_RELEASE &&
        !sdl3_modifier_consumes_text(ev->mod) &&
        (codepoint || (keypad_is_text(term_key) && (ev->mod & SDL_KMOD_NUM))))
        d->key_expects_text = true;

    KeyboardResult result = portty_app_handle_key_event(
        d->app, term_key, sdl_mod_to_term(ev->mod), codepoint, shifted, event);

    if (result.request_quit) {
        SDL_SetAtomicInt(&d->quit_requested, 1);
    } else if (result.force_redraw) {
        terminal_mark_dirty(term);
    } else if (result.handled || result.len > 0) {
        /* A release is not input: it must not snap a scrollback view back
         * to the bottom. The legacy encoding drops it, and even with
         * `Report event types` the child only learns the key came up. A
         * bare modifier or lock key is not input either: under `Report all
         * keys as escape codes` the child still receives its CSI-u, but
         * pressing ctrl or shift alone leaves a scrolled-up view where it
         * is. */
        if (event != CFR_KEY_RELEASE)
            sdl3_input_side_effects(d, rend, term,
                                    !modifier_or_lock_key(term_key));
        if (result.len > 0 && !result.handled && d->pty) {
            ssize_t written = pty_write(d->pty, result.data, result.len);
            if (written < 0)
                vlog("PTY write failed: %s\n", strerror(errno));
        }
    }
}

static void sdl3_drop_batch_clear(Sdl3BackendData *d)
{
    for (size_t i = 0; i < d->drop_count; i++)
        free(d->drop_paths[i]);
    d->drop_count = 0;
}

static void sdl3_drop_batch_add(Sdl3BackendData *d, const char *path)
{
    if (!path)
        return;
    if (d->drop_count == d->drop_cap) {
        size_t cap = d->drop_cap ? d->drop_cap * 2 : 8;
        char **paths = realloc(d->drop_paths, cap * sizeof(*paths));
        if (!paths)
            return;
        d->drop_paths = paths;
        d->drop_cap = cap;
    }
    char *copy = strdup(path);
    if (!copy)
        return;
    d->drop_paths[d->drop_count++] = copy;
}

/* The drop is complete: paste the batch as one payload. */
static void sdl3_drop_flush(Sdl3BackendData *d, RendererSdl3Data *rend,
                            TerminalBackend *term)
{
    if (d->drop_count == 0)
        return;
    portty_app_handle_drop(d->app, (const char *const *)d->drop_paths,
                           d->drop_count);
    sdl3_drop_batch_clear(d);
    sdl3_input_side_effects(d, rend, term, true);
}

static int sdl3_run(PorttyBackend *self)
{
    Sdl3BackendData *d = sdl3_data(self);
    if (!d)
        return 1;

    TerminalBackend *term = d->term;
    RendererSdl3Data *rend = &d->rend;

    // Start cursor blink timer
    d->cursor_blink_visible = true;
    d->has_focus = true;
    d->cursor_blink_timer = timer_add(d->timers, CURSOR_BLINK_INTERVAL_MS,
                                      TCODE_CURSOR_BLINK, NULL);

    // Start PTY reader thread
    SDL_SetAtomicInt(&d->running, 1);
    SDL_SetAtomicInt(&d->quit_requested, 0);
    if (d->pty) {
        d->pty_reader_thread = SDL_CreateThread(pty_reader_thread_func, "pty_reader", d);
        if (!d->pty_reader_thread) {
            fprintf(stderr, "ERROR: Failed to create PTY reader thread: %s\n", SDL_GetError());
            return 1;
        }
    }

    SDL_StartTextInput(d->window);

    // Load debug script if specified
    if (d->app->script_path) {
        d->frame_recorder = frame_recorder_new();
        if (!d->frame_recorder) {
            fprintf(stderr, "ERROR: Failed to allocate frame recorder\n");
            SDL_SetAtomicInt(&d->quit_requested, 1);
        }

        // The extension context points at backend state; it must stay
        // valid for the whole run, so it lives in Sdl3BackendData.
        d->script_ext = (ScriptUIExt){
            .term = term,
            .pty = d->pty,
            .cfr_term = term_cfr_get_cfr_term(term),
            .emit_fn = (void (*)(void *, const char *, size_t))portty_app_feed_terminal,
            .app = d->app,
            .pending_screendump = &d->pending_screendump,
            .screendump_path_buf = d->screendump_path,
            .pending_renderdump = &d->pending_renderdump,
            .renderdump_path_buf = d->renderdump_path,
            .mousemove_fn = sdl3_script_mousemove,
            .mousemove_ud = d,
            .key_event_fn = sdl3_script_key_event,
            .key_event_ud = d,
            .text_event_fn = sdl3_script_text_event,
            .text_event_ud = d,
            .mouse_button_fn = sdl3_script_mouse_button,
            .mouse_button_ud = d,
            .drop_fn = sdl3_script_drop,
            .drop_ud = d,
            .drop_text_fn = sdl3_script_drop_text,
            .drop_text_ud = d,
            .clipboard_set_fn = sdl3_script_clipboard_set,
            .clipboard_set_ud = d,
            .clipboard_image_fn = sdl3_script_clipboard_image,
            .clipboard_image_ud = d,
            .clipboard_clear_fn = sdl3_script_clipboard_clear,
            .clipboard_clear_ud = d,
            .paste_fn = sdl3_script_paste,
            .paste_ud = d,
            .panel_fn = sdl3_script_panel,
            .panel_ud = self,
            .panel_hide_fn = sdl3_script_panel_hide,
            .panel_hide_ud = self,
            .resize_fn = sdl3_script_resize,
            .resize_ud = d,
            .winsize_fn = sdl3_script_winsize,
            .winsize_ud = d,
            .display_scale_fn = sdl3_script_display_scale,
            .display_scale_ud = d,
            .recorder = d->frame_recorder,
            .record_start_fn = sdl3_record_start,
            .record_stop_fn = sdl3_record_stop,
            .record_ud = d,
            .dump_fn = sdl3_script_dumpstate,
            .dump_ud = d,
            .diag_fn = sdl3_script_diag,
            .diag_ud = d,
            .present_held_fn = sdl3_script_present_held,
            .present_held_ud = d,
        };

        char err[512];
        d->script = portty_script_load(d->app->script_path,
                                       &d->script_ext, err, sizeof(err));
        if (!d->script) {
            fprintf(stderr, "ERROR: %s: %s\n", d->app->script_path, err);
            d->script_load_failed = true;
            SDL_SetAtomicInt(&d->quit_requested, 1);
        }
    }

    pace_trace_open_from_env();
    vlog("Event loop starting (event-driven)\n");
    terminal_mark_dirty(term);

    SDL_Event event;
    d->run_start_ticks = SDL_GetTicks();
    while (!SDL_GetAtomicInt(&d->quit_requested)) {
        // === Debug script: pre-render commands ===
        // Run before we block so a script that does not emit events (e.g. a
        // bare "wait") can still register its own wake deadline right after.
        // While a flood backlog is draining, the step's own buffer scan
        // (wait-for walks every scrollback row per poll) would run once per
        // multi-millisecond pass and eat the parse budget; it resumes when
        // the backlog is gone.
        if (d->script && !d->script_done && !d->flood_paused) {
            CfrScriptStatus st = portty_script_step(d->script);
            if (st != CFR_SCRIPT_RUNNING) {
                d->script_done = true;
                d->script_status = st;
                if (st == CFR_SCRIPT_FAILED) {
                    // The failure line names the assertion or the wait that
                    // timed out; the grid it was looking at is what says why
                    // (a wrapped line, a shell that never printed its
                    // prompt). In CI that screen is otherwise lost.
                    fprintf(stderr, "script FAILED — quitting\n");
                    CfrTerm *vt = term_cfr_get_cfr_term(term);
                    if (vt) {
                        fprintf(stderr, "--- visible screen ---\n");
                        cfr_script_dump(vt, stderr, CFR_SCRIPT_DUMP_VISIBLE,
                                        0, 0, -1);
                        fprintf(stderr, "--- end screen ---\n");
                    }
                }
                if (st == CFR_SCRIPT_FAILED ||
                    portty_script_quit_requested(d->script))
                    self->request_quit(self);
            }
        }
        if (d->script) {
            uint32_t wait_ms = d->script_done ? UINT32_MAX
                                              : portty_script_wait_ms(d->script);
            sdl3_script_wake_update(d, wait_ms);
            // A step runs one command: unless the script is now waiting, the
            // next command is ready and needs another pass without waiting
            // for an unrelated event.
            if (!d->script_done && (wait_ms == UINT32_MAX || wait_ms == 0))
                sdl3_post_wake();
        }
        // A child exit seen while the script was still running was deferred
        // so await-exit/assert-exit could observe it. Now that the script is
        // over, it becomes the quit it would have been without a script.
        if (d->script && d->script_done && d->child_gone)
            self->request_quit(self);

        bool pty_processed = false;
        bool pty_scrolled = false;
        bool flood_break = false;
        Uint64 parse_start_ns = 0; /* first PTY chunk processed this pass */

        // === 0. Block until real work arrives ===
        sdl3_pace_update(d, term);
        // Paced mode does not wait here: the blocking present below is the
        // wait. Otherwise SDL_WaitEvent (infinite) blocks until an event is
        // posted (PTY data, input, or a timer firing). Passing NULL blocks without
        // removing the event, so the drain loop below consumes everything.
        // SDL_PollEvent on Wayland doesn't dispatch the display queue, so
        // resize configure events never arrive; SDL_PumpEvents after the wake
        // forces the Wayland event queue to be dispatched before polling.
        if (!(d->pacing && pacer_mode(&d->pacer) != PACER_FREE))
            SDL_WaitEvent(NULL);
        SDL_PumpEvents();
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
            case SDL_EVENT_USER:
                switch (event.user.code) {
                case EVENT_PTY_DATA:
                {
                    PtyDataPayload *payload = (PtyDataPayload *)event.user.data1;
                    if (payload) {
                        int pushed = rend_sdl3_process_pty_data(rend, term, payload->data, payload->len);
                        if (pushed > 0)
                            pty_scrolled = true;
                        phold_output(&d->phold, SDL_GetTicksNS());
                        SDL_AddAtomicInt(&d->pty_bytes_parsed, (int)payload->len);
                        /* A program that pushed the kitty keyboard flags
                         * and died leaves them set; the shell then gets
                         * CSI-u encodings it cannot read. Only decide
                         * when the engine has caught up with the wire —
                         * the flag stack lags the PTY by the queued
                         * backlog, and a verdict behind the backlog
                         * indicts a program whose cleanup pop is still
                         * in flight (see pty_kb_check_ready). */
                        if (pty_kb_check_ready(d))
                            portty_app_check_kb_protocol_owner(d->app);
                        self->set_window_title(self, terminal_get_title(term));
                        free(payload);
                        pty_processed = true;
                        /* Output-flood guard: stop draining once the pass
                         * has spent its parse budget. The budget counts
                         * parsing alone — an event loop pass that blocked
                         * in SDL_WaitEvent for a long idle stretch must
                         * not trip it on its first chunk. The reader pauses
                         * so the child's write side blocks against the PTY
                         * buffer, the queued backlog waits for the next
                         * pass, and input/timers get serviced between
                         * passes instead of waiting out the whole flood. */
                        if (parse_start_ns == 0)
                            parse_start_ns = SDL_GetTicksNS();
                        if (SDL_GetTicksNS() - parse_start_ns >=
                            PTY_FLOOD_PARSE_NS) {
                            if (!d->flood_paused) {
                                self->pause_pty(self);
                                d->flood_paused = true;
                            }
                            flood_break = true;
                        }
                    }
                    break;
                }
                case EVENT_PTY_CLOSED:
                    vlog("PTY closed event received\n");
                    sdl3_pty_gone(d);
                    break;

                case EVENT_PTY_CHILD_EXIT:
                    vlog("PTY child exit event received\n");
                    sdl3_pty_gone(d);
                    break;

                case EVENT_NOTIFY_SHOW:
                    terminal_mark_scene_dirty(term);
                    break;

                case EVENT_WAKE:
                    break;

                case EVENT_TIMER_FIRE:
                {
                    uint32_t slot = (uint32_t)(uintptr_t)event.user.data1;
                    uint32_t epoch = (uint32_t)(uintptr_t)event.user.data2;
                    // The callback queues one event per slot at a time; this
                    // one is being handled, so the next may post.
                    if (slot < TIMER_MAX)
                        SDL_CompareAndSwapAtomicInt(&d->timer_pending[slot],
                                                    (int)epoch, 0);
                    TimerEvent te;
                    if (timer_dispatch(d->timers, slot, epoch, &te))
                        sdl3_handle_timer(self, d, term, te.code);
                    break;
                }
                }
                break;

            case SDL_EVENT_QUIT:
                vlog("SDL quit event received\n");
                SDL_SetAtomicInt(&d->quit_requested, 1);
                break;

            case SDL_EVENT_KEY_DOWN:
                sdl_dispatch_key(d, rend, term, &event.key,
                                 event.key.repeat ? CFR_KEY_REPEAT
                                                  : CFR_KEY_PRESS);
                break;

            case SDL_EVENT_KEY_UP:
                sdl_dispatch_key(d, rend, term, &event.key, CFR_KEY_RELEASE);
                break;

            case SDL_EVENT_TEXT_INPUT:
                /* The text of a key reported under `Report all keys as
                 * escape codes` duplicates the key event the child already
                 * heard; SDL delivers both for the one press. Text with no
                 * pairing key is compose/IME output — during a compose
                 * sequence SDL reports no key events at all, so the
                 * committed text is the only thing there is to send, and
                 * it reaches the child as plain UTF-8, the bytes kitty
                 * sends for a compose commit under these flags. Ctrl and
                 * Alt consume the key in the key path instead. */
                if (d->key_expects_text) {
                    d->key_expects_text = false;
                    break;
                }
                if (!sdl3_modifier_consumes_text(SDL_GetModState())) {
                    KeyboardResult result = portty_app_handle_text(
                        d->app, event.text.text);

                    if (result.handled || result.force_redraw || result.len > 0) {
                        sdl3_input_side_effects(d, rend, term, true);
                        if (result.len > 0 && !result.handled && d->pty)
                            pty_write(d->pty, result.data, result.len);
                    }
                }
                break;

            case SDL_EVENT_DROP_BEGIN:
                sdl3_drop_batch_clear(d);
                break;

            case SDL_EVENT_DROP_FILE:
                sdl3_drop_batch_add(d, event.drop.data);
                break;

            case SDL_EVENT_DROP_TEXT:
                portty_app_handle_drop_text(d->app, event.drop.data);
                sdl3_input_side_effects(d, rend, term, true);
                break;

            case SDL_EVENT_DROP_COMPLETE:
                sdl3_drop_flush(d, rend, term);
                break;

            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            {
                int pix_w, pix_h;
                SDL_GetWindowSizeInPixels(d->window, &pix_w, &pix_h);
                portty_app_handle_resize(d->app, pix_w, pix_h);
                sdl3_resize_overlay_update(d);
                // The notification panel was placed for the old geometry.
                if (timer_active(d->timers, d->notification_timer))
                    sdl3_notify_place(d);
                terminal_mark_dirty(term);
                break;
            }

            case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                // The window moved to a display with another scale factor.
                // The compositor scale changed, so the fonts are
                // re-rasterized for the new DPI and the grid is derived
                // from the new cell size.
                vlog("Window display scale changed: %.2fx -> %.2fx\n",
                     (double)d->window_scale,
                     (double)SDL_GetWindowDisplayScale(d->window));
                sdl3_refresh_window_scale(d);
                {
                    int pix_w, pix_h;
                    SDL_GetWindowSizeInPixels(d->window, &pix_w, &pix_h);
                    if (portty_app_handle_display_scale_changed(d->app, pix_w, pix_h)) {
                        sdl3_resize_overlay_update(d);
                        // The notification panel was placed for the old geometry.
                        if (timer_active(d->timers, d->notification_timer))
                            sdl3_notify_place(d);
                    }
                }
                terminal_mark_dirty(term);
                break;

            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                vlog("Window close requested\n");
                SDL_SetAtomicInt(&d->quit_requested, 1);
                break;

            case SDL_EVENT_WINDOW_OCCLUDED:
            case SDL_EVENT_WINDOW_MINIMIZED:
            case SDL_EVENT_WINDOW_HIDDEN:
                // Nothing is visible: animations stop being presented (a
                // vsynced present on a hidden surface may be throttled).
                // Media time keeps running by the clock.
                d->window_visible = false;
                break;

            case SDL_EVENT_WINDOW_SHOWN:
            case SDL_EVENT_WINDOW_RESTORED:
                d->window_visible = true;
                terminal_mark_dirty(term);
                break;

            case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
                // The refresh period may differ: pacing starts over with it.
                sdl3_pace_stop(d);
                break;

            case SDL_EVENT_WINDOW_EXPOSED:
                d->window_visible = true;
                // libdecor decoration subsurfaces are synchronized: their
                // commits (hover highlights, focus title-bar redraws) are
                // cached by the compositor until the parent content surface
                // commits. SDL sends EXPOSED when libdecor redraws the
                // decorations, so present a frame to flush them now instead
                // of waiting for the next cursor blink timer tick.
                terminal_mark_dirty(term);
                break;

            case SDL_EVENT_WINDOW_FOCUS_GAINED:
                d->has_focus = true;
                terminal_mark_dirty(term);
                {
                    int px = -1, py = -1;
                    float mx, my;
                    if (SDL_GetMouseFocus() == d->window) {
                        SDL_GetMouseState(&mx, &my);
                        sdl3_scale_mouse_coords(d, mx, my, &px, &py);
                    }
                    if (portty_app_revalidate_hover(d->app, px, py))
                        terminal_mark_dirty(term);
                }
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                d->has_focus = false;
                portty_app_clear_hover(d->app);
                terminal_mark_dirty(term);
                break;

            case SDL_EVENT_WINDOW_MOUSE_LEAVE:
                sdl3_mouse_leave(d, term);
                break;

            case SDL_EVENT_WINDOW_MOUSE_ENTER:
                sdl3_mouse_enter(d, term);
                break;

            case SDL_EVENT_MOUSE_WHEEL:
                sdl3_mouse_wheel(d, term, &event);
                break;

            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
                sdl3_mouse_button(d, term, &event);
                break;

            case SDL_EVENT_MOUSE_MOTION:
                sdl3_mouse_motion(d, term, &event);
                break;

            default:
                break;
            }
            if (flood_break)
                break;
        }

        // The drain pass ended because the queue emptied: release the flood
        // guard's reader pause so the child can push the next slice. A pass
        // that stopped early on the parse budget leaves the pause held. If
        // the selection also paused the reader, its own ref keeps the reader
        // stopped regardless of what we do here.
        if (!flood_break && d->flood_paused) {
            self->resume_pty(self);
            d->flood_paused = false;
        }

        // Apply a release the platform saw and SDL did not.
        sdl3_apply_native(d, term);

        // Age and prune deferred-clipboard entries (event-based: once per
        // wake, matching the Wayland use-after-free workaround that requires
        // an entry to survive one full SDL_WaitEvent before it is freed).
        clipboard_deferred_free_advance();

        // Re-resolve OSC-8 hover after PTY output. If the terminal content
        // scrolled (rows pushed to scrollback), the link under the cursor may
        // have moved, so clear first then re-resolve to avoid stale hover.
        // Otherwise the app re-resolves at the position the pointer was last
        // seen at — the hint panel and the pointer cursor are derived from the
        // hover state, so letting them go stale is a visible bug.
        if (pty_processed) {
            if (pty_scrolled) {
                portty_app_clear_hover(d->app);
            } else if (portty_app_revalidate_hover_after_output(d->app)) {
                terminal_mark_dirty(term);
            }
        }

        // === 3. Render (only blocking call during active rendering) ===
        phold_set_flooding(&d->phold, d->flood_paused);
        // A program that never ends its synchronized-output frame is cut off;
        // the end this reports releases the frame (see present_hold.h).
        if (phold_sync_expired(&d->phold, SDL_GetTicksNS()))
            terminal_sync_output_cancel(term);
        terminal_flush_damage(term);
        /* Apply grid-content damage to the renderer's cached grid layer.
         * coffer reports image/animation damage on a separate channel that
         * only sets needs_redraw, so a pure animation tick leaves the grid
         * layer intact and re-blits it. */
        TerminalDamageRect grid_rect;
        if (terminal_get_damage_rect(term, &grid_rect))
            rend_sdl3_damage_grid(rend, grid_rect.start_row, grid_rect.start_col,
                                  grid_rect.end_row, grid_rect.end_col);
        if (d->pacing && pacer_mode(&d->pacer) != PACER_FREE) {
            sdl3_render_paced(d, term);
        } else if (terminal_needs_redraw(term)) {
            // The present hold holds a frame while PTY output is still
            // arriving (see present_hold.h). Skipping the draw leaves the
            // redraw flag and the accumulated damage rect alone: the next
            // pass that presents covers it all. A pending capture reads the
            // presented buffer, so it always presents.
            bool capture_pending = d->pending_screendump ||
                                   d->pending_renderdump ||
                                   d->pending_record_frame;
            if (capture_pending || phold_release_ns(&d->phold) <= SDL_GetTicksNS()) {
                bool cursor_vis = !d->has_focus || !terminal_get_cursor_blink(term) || d->cursor_blink_visible;
                rend_sdl3_draw_terminal(rend, term, cursor_vis);
                Uint64 present_start_ns = SDL_GetTicksNS();
                SDL_RenderPresent(d->sdl_renderer);
                bool uploaded = rend_gpu_upload_flush(&rend->upload);
                Uint64 present_end_ns = SDL_GetTicksNS();
                phold_presented(&d->phold, present_end_ns);
                if (pace_trace_active())
                    sdl3_pace_trace(d, term, present_start_ns, present_end_ns,
                                    false);
                terminal_clear_redraw(term);
                // The upload lands after this frame was drawn: draw one more
                // so the pixels just submitted reach the screen.
                if (uploaded)
                    terminal_mark_scene_dirty(term);
            }
        }

        // === Wake for the next present ===
        // Nothing else is guaranteed to wake the loop when the present hold
        // ends: arm the timer for its deadline when a frame is waiting on it. A pass that ends on the flood guard's parse
        // budget has the reader paused, and a paused reader posts nothing, so
        // the loop would block in SDL_WaitEvent with the child blocked on a
        // full PTY buffer; wake it for the next slice whether or not a frame
        // is waiting.
        {
            Uint64 now_ns = SDL_GetTicksNS();
            Uint64 release_ns = phold_release_ns(&d->phold);
            Uint64 wake_ns = 0;
            bool frame_waiting = !(d->pacing && pacer_mode(&d->pacer) != PACER_FREE) &&
                                 terminal_needs_redraw(term);
            if ((frame_waiting || phold_syncing(&d->phold)) && release_ns > now_ns)
                wake_ns = release_ns;
            else if (d->flood_paused)
                wake_ns = release_ns > now_ns ? release_ns : now_ns + 100000ULL;
            sdl3_present_wake(d, wake_ns);
        }

        // === Debug script: post-render screendump ===
        if (d->pending_screendump) {
            d->pending_screendump = false;
            sdl3_debug_screendump(d, d->screendump_path);
        }

        // === Debug script: post-render renderdump ===
        // Offscene render of the terminal scene: content-trimmed,
        // chrome-free, independent of whether a frame was presented
        // (unlike screendump, which captures the presented backbuffer).
        // While the pager overlay is active, dump the overlay's content —
        // that is the terminal the script is interacting with.
        if (d->pending_renderdump) {
            d->pending_renderdump = false;
            TerminalBackend *dump_term = term;
            if (rend_sdl3_has_overlay(rend))
                dump_term = rend_sdl3_get_overlay(rend);
            if (sdl3_render_to_png(self, dump_term, d->renderdump_path) != 0)
                fprintf(stderr, "ERROR: renderdump failed: %s\n", d->renderdump_path);
        }

        // === Debug script: post-render frame capture ===
        if (d->pending_record_frame) {
            d->pending_record_frame = false;
            // Only capture while recording: a tick that lands after
            // record-stop must not write a frame the manifest cannot list.
            if (d->frame_recorder && d->frame_recorder->recording) {
                frame_recorder_build_path(d->frame_recorder, d->screendump_path,
                                          sizeof(d->screendump_path));
                sdl3_record_frame(d, d->screendump_path);
                frame_recorder_advance(d->frame_recorder);
            }
        }
    }

    vlog("Event loop exiting\n");
    pace_trace_close();

    SDL_StopTextInput(d->window);

    // Free debug script
    portty_script_free(d->script);
    d->script = NULL;

    // Cleanup frame recorder
    if (d->frame_recorder) {
        if (d->frame_recorder->recording)
            frame_recorder_stop(d->frame_recorder);
        if (d->record_timer != TIMER_INVALID) {
            timer_remove(d->timers, d->record_timer);
            d->record_timer = TIMER_INVALID;
        }
        frame_recorder_free(d->frame_recorder);
        d->frame_recorder = NULL;
    }

    if (d->cursor_blink_timer != TIMER_INVALID) {
        timer_remove(d->timers, d->cursor_blink_timer);
        d->cursor_blink_timer = TIMER_INVALID;
    }
    sdl3_pace_stop(d);
    if (d->autoscroll_timer != TIMER_INVALID) {
        timer_remove(d->timers, d->autoscroll_timer);
        d->autoscroll_timer = TIMER_INVALID;
    }
    sdl3_cancel_timer(d, &d->resize_overlay_timer);
    sdl3_cancel_timer(d, &d->notification_timer);
    sdl3_cancel_timer(d, &d->script_wake_timer);
    sdl3_cancel_timer(d, &d->present_timer);

    // Stop reader thread
    SDL_SetAtomicInt(&d->running, 0);
    if (d->pty_reader_thread) {
#ifdef _WIN32
        if (d->pty)
            pty_close_console(d->pty);
#endif
        sdl3_wakeup_reader(d);
        SDL_WaitThread(d->pty_reader_thread, NULL);
        d->pty_reader_thread = NULL;
    }

    return portty_script_exit_status(d->script_status, d->script_load_failed);
}

// ── Backend definition ───────────────────────────────────────────────────

PorttyBackend backend_sdl3 = {
    .name = "sdl3",
    .data = NULL,
    .init = sdl3_init,
    .run = sdl3_run,
    .destroy = sdl3_destroy,
    .request_quit = sdl3_request_quit,

    .clipboard_get = sdl3_clipboard_get,
    .clipboard_set = sdl3_clipboard_set,
    .clipboard_free = sdl3_clipboard_free,
    .clipboard_mimes = sdl3_clipboard_mimes,
    .clipboard_data = sdl3_clipboard_data,
    .clipboard_release = sdl3_clipboard_release,

    .register_pty = sdl3_register_pty,
    .pause_pty = sdl3_pause_pty,
    .resume_pty = sdl3_resume_pty,

    .set_window_title = sdl3_set_window_title,
    .set_window_size = sdl3_set_window_size,
    .show_window = sdl3_show_window,
    .get_drawable_size = sdl3_get_drawable_size,
    .get_display_scale = sdl3_get_display_scale,
    .get_display_size = sdl3_get_display_size,
    .has_focus = sdl3_has_focus,

    .set_cursor = sdl3_set_cursor,
    .open_url = sdl3_open_url,
    .set_autoscroll = sdl3_set_autoscroll,
    .spawn_new_terminal = sdl3_spawn_new_terminal,
    .set_working_dir = sdl3_set_working_dir,
    .get_exe_path = sdl3_get_exe_path,
    .get_default_font = sdl3_get_default_font,

    .panel_show = sdl3_panel_show,
    .panel_hide = sdl3_panel_hide,
    .panel_hit_test = sdl3_panel_hit_test,
    .panel_set_hover = sdl3_panel_set_hover,

    .notify = sdl3_notify,
    .notify_active = sdl3_notify_active,

    .load_fonts = sdl3_load_fonts,
    .reload_fonts = sdl3_reload_fonts,
    .draw_terminal = sdl3_draw_terminal,
    .present = sdl3_present,
    .resize = sdl3_resize,
    .get_cell_size = sdl3_get_cell_size,
    .scroll = sdl3_scroll,
    .reset_scroll = sdl3_reset_scroll,
    .get_scroll_offset = sdl3_get_scroll_offset,
    .set_content_scale = sdl3_set_content_scale,

    .set_overlay = sdl3_set_overlay,
    .clear_overlay = sdl3_clear_overlay,
    .has_overlay = sdl3_has_overlay,

    .render_to_png = sdl3_render_to_png,

    .log_stats = sdl3_log_stats,
    .get_diag = sdl3_get_diag,
};
