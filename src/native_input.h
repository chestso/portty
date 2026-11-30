/*
 * portty — Native input beyond SDL3 interface
 *
 * Where SDL cannot express something portty needs, this module talks to the
 * platform directly. It starts with one capability: the left button's real
 * state while a selection drag is live. On Wayland SDL never reports the
 * release of a drag that crosses the window edge (it fabricates one on the
 * pointer-leave and then deduplicates the real one away), so the drag follows
 * the pointer forever. See docs/native-input.md for the evidence.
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

    // Break a blocked SDL_WaitEvent so the event loop runs a pass and applies
    // what was recorded.
    void (*wake)(void *userdata);
} NativeInputSink;

typedef struct NativeInput NativeInput;

// NULL when the platform has nothing to add: the video driver is not one this
// module covers, the compositor exposes no pointer, or portty was built
// without the platform's client library.
NativeInput *native_input_create(struct SDL_Window *window,
                                 const NativeInputSink *sink, void *userdata);
void native_input_destroy(NativeInput *self);

#endif
