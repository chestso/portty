/*
 * portty — Native input stub for non-Wayland builds
 *
 * X11, Windows and macOS have nothing to bypass: none of them fake a release
 * when the pointer leaves a surface, so SDL's button state is the truth the
 * backend wants. Native Wayland drag-and-drop and clipboard reads are absent
 * there too; SDL handles those directly.
 *
 * This stub is also what a Unix build without wayland-client headers gets,
 * and what the Wayland module falls back to when libwayland-client cannot be
 * loaded or lacks the symbols it needs. There the Wayland problems the module
 * exists for are simply not fixed: SDL's fabricated release is the only one
 * the backend hears about, and SDL's Wayland drag-and-drop drops file drops
 * that also offer a text MIME type. It degrades to that, rather than failing
 * to build or start.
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

bool native_input_clipboard_available(const NativeInput *self)
{
    (void)self;
    return false;
}

size_t native_input_clipboard_mime_count(const NativeInput *self)
{
    (void)self;
    return 0;
}

const char *native_input_clipboard_mime_at(const NativeInput *self,
                                           size_t index)
{
    (void)self;
    (void)index;
    return NULL;
}

bool native_input_clipboard_has_mime(const NativeInput *self,
                                     const char *mime)
{
    (void)self;
    (void)mime;
    return false;
}

char *native_input_clipboard_text(NativeInput *self)
{
    (void)self;
    return NULL;
}

void *native_input_clipboard_read(NativeInput *self, const char *mime,
                                  size_t *len)
{
    (void)self;
    (void)mime;
    if (len)
        *len = 0;
    return NULL;
}
