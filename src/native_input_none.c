/*
 * portty — Native input stub: builds where SDL's button state is authoritative
 *
 * X11, Windows and macOS have nothing to bypass: none of them fake a release
 * when the pointer leaves a surface, so SDL's button state is the truth the
 * backend wants.
 *
 * This stub is also what a Unix build without wayland-client gets, and there
 * the Wayland problem the module exists for is simply not fixed: SDL's
 * fabricated release is the only one the backend hears about, so a drag that
 * crosses into the title bar ends there instead of at the real release. It
 * degrades to that, rather than failing to build.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "native_input.h"

NativeInput *native_input_create(struct SDL_Window *window,
                                 const NativeInputSink *sink, void *userdata)
{
    (void)window;
    (void)sink;
    (void)userdata;
    return NULL;
}

void native_input_destroy(NativeInput *self)
{
    (void)self;
}
