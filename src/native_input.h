/*
 * portty — Native input beyond SDL3 interface
 *
 * Where SDL cannot express something portty needs, this module talks to the
 * platform directly. On Wayland SDL never reports the release of a drag that
 * crosses the window edge (it fabricates one on the pointer-leave and then
 * deduplicates the real one away), so the drag follows the pointer forever.
 * The same platform layer owns Wayland drag-and-drop and clipboard reads,
 * where SDL 3.4.22 drops file drops that also offer a text MIME type. See
 * docs/native-input.md for the evidence.
 *
 * Adding a platform: write native_input_<platform>.c with this header, add it
 * to the automake conditional in src/Makefile.am, and return NULL from
 * native_input_create() when the platform cannot help.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef PORTTY_NATIVE_INPUT_H
#define PORTTY_NATIVE_INPUT_H

#include <stdbool.h>
#include <stddef.h>

// SDL_Window is opaque to this module; it is only passed through to the
// platform implementation, which reads the window properties it needs.
struct SDL_Window;

typedef enum
{
    NATIVE_DROP_FILES, // `text` is a text/uri-list payload
    NATIVE_DROP_TEXT,  // `text` is plain text, newlines intact
} NativeDropKind;

typedef struct
{
    // The left button state, straight from the platform. Sent for presses and
    // releases; portty only acts on the release, because SDL owns drag
    // initiation (click counting, modifiers, panel hit-testing, link clicks).
    //
    // Called from inside the platform's event dispatch, which on Wayland is
    // nested in SDL's own pump: implementations must not call back into the
    // backend from here. Record the state, then call wake().
    void (*left_button)(void *userdata, bool pressed);

    // A drop delivered by the platform. `text` is NUL-terminated and valid
    // only for this call. Called from the same dispatch context as
    // left_button: copy the payload and call wake().
    void (*drop)(void *userdata, NativeDropKind kind, const char *text);

    // Break a blocked SDL_WaitEvent so the event loop runs a pass and applies
    // what was recorded.
    void (*wake)(void *userdata);
} NativeInputSink;

typedef struct NativeInput NativeInput;

// NULL when the platform has nothing to add: the video driver is not one this
// module covers, the compositor exposes no pointer, or the platform's client
// library is missing at build time or cannot be loaded at runtime.
NativeInput *native_input_create(struct SDL_Window *window,
                                 const NativeInputSink *sink, void *userdata);
void native_input_destroy(NativeInput *self);

// ── Native clipboard reads ─────────────────────────────────────────────
//
// All buffers returned by these calls are SDL_malloc'd; release them with
// SDL_free(). The functions return false/0/NULL on non-Wayland platforms or
// when no selection offer is available.

// True while the compositor has a selection offer for the focused window.
bool native_input_clipboard_available(const NativeInput *self);
// The MIME types advertised by the current selection offer.
size_t native_input_clipboard_mime_count(const NativeInput *self);
const char *native_input_clipboard_mime_at(const NativeInput *self,
                                           size_t index);
bool native_input_clipboard_has_mime(const NativeInput *self,
                                     const char *mime);
// Read the first available text MIME as a NUL-terminated UTF-8 string.
char *native_input_clipboard_text(NativeInput *self);
// Read one MIME type. `*len` receives the byte count.
void *native_input_clipboard_read(NativeInput *self, const char *mime,
                                  size_t *len);

#endif
