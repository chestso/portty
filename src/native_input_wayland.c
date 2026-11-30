/*
 * portty — Native input on Wayland: wl_seat/wl_pointer button tracking
 *
 * Why this exists (evidence in docs/native-input.md): when a selection drag
 * crosses the window edge, SDL's Wayland driver synthesises a release for the
 * pointer-leave and then deduplicates the real one away, so the drag follows
 * the pointer forever. The compositor, meanwhile, keeps the press surface
 * grabbed and delivers the real release — it is only SDL that loses it.
 *
 * So we bind our own wl_seat/wl_pointer off the display SDL already owns and
 * listen to wl_pointer.button. A second wl_pointer on the same seat is legal
 * and receives the full event stream; SDL's own objects and behaviour are
 * untouched.
 *
 * Everything stays on the display's default queue, which SDL dispatches in
 * Wayland_PumpEvents(): no extra queue, fd, thread or poll set, and libwayland's
 * "one reader per display" rule stays with SDL. The discovery roundtrips below
 * run from sdl3_show_window(), after the window is mapped, where SDL does its
 * own.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "native_input.h"

#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_video.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

// The Wayland protocol uses the kernel's button numbering
// (linux/input-event-codes.h); spell out the one code we need instead of
// depending on that header.
#define PORTTY_BTN_LEFT 0x110

// wl_seat/wl_pointer versions we are willing to bind. Older than this and the
// protocol still delivers the events we need; newer gains nothing here.
#define PORTTY_SEAT_MAX_VERSION 7

struct NativeInput
{
    struct wl_registry *registry;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    const NativeInputSink *sink;
    void *userdata;
};

static void handle_button(void *data, struct wl_pointer *pointer, uint32_t serial,
                          uint32_t time, uint32_t button, uint32_t state)
{
    (void)pointer;
    (void)serial;
    (void)time;
    NativeInput *self = data;

    if (button != PORTTY_BTN_LEFT)
        return;
    self->sink->left_button(self->userdata,
                            state == WL_POINTER_BUTTON_STATE_PRESSED);
}

// The rest of wl_pointer is not needed: nothing here tracks position, and
// enter/leave/frame/axis would only be noise. A listener struct must cover
// every event up to the version we bound, so they are all present and empty.
static void handle_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
                         struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y)
{
    (void)data;
    (void)pointer;
    (void)serial;
    (void)surface;
    (void)x;
    (void)y;
}

static void handle_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
                         struct wl_surface *surface)
{
    (void)data;
    (void)pointer;
    (void)serial;
    (void)surface;
}

static void handle_motion(void *data, struct wl_pointer *pointer, uint32_t time,
                          wl_fixed_t x, wl_fixed_t y)
{
    (void)data;
    (void)pointer;
    (void)time;
    (void)x;
    (void)y;
}

static void handle_axis(void *data, struct wl_pointer *pointer, uint32_t time,
                        uint32_t axis, wl_fixed_t value)
{
    (void)data;
    (void)pointer;
    (void)time;
    (void)axis;
    (void)value;
}

static void handle_frame(void *data, struct wl_pointer *pointer)
{
    (void)data;
    (void)pointer;
}

static void handle_axis_source(void *data, struct wl_pointer *pointer, uint32_t source)
{
    (void)data;
    (void)pointer;
    (void)source;
}

static void handle_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time,
                             uint32_t axis)
{
    (void)data;
    (void)pointer;
    (void)time;
    (void)axis;
}

static void handle_axis_discrete(void *data, struct wl_pointer *pointer,
                                 uint32_t axis, int32_t discrete)
{
    (void)data;
    (void)pointer;
    (void)axis;
    (void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = handle_enter,
    .leave = handle_leave,
    .motion = handle_motion,
    .button = handle_button,
    .axis = handle_axis,
    .frame = handle_frame,                 // since 5
    .axis_source = handle_axis_source,     // since 5
    .axis_stop = handle_axis_stop,         // since 5
    .axis_discrete = handle_axis_discrete, // since 5
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t capabilities)
{
    NativeInput *self = data;
    bool has_pointer = (capabilities & WL_SEAT_CAPABILITY_POINTER) != 0;

    if (has_pointer && !self->pointer) {
        self->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(self->pointer, &pointer_listener, self);
    } else if (!has_pointer && self->pointer) {
        wl_pointer_destroy(self->pointer);
        self->pointer = NULL;
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
    (void)data;
    (void)seat;
    (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name, // since 2
};

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version)
{
    NativeInput *self = data;
    // The first seat is the one the pointer is on. A compositor that exposes
    // more than one is a remote-desktop or test seat; binding it as well would
    // mean tracking a button per seat for a case nobody drags in.
    if (self->seat || strcmp(interface, wl_seat_interface.name) != 0)
        return;

    uint32_t bind_version =
        version < PORTTY_SEAT_MAX_VERSION ? version : PORTTY_SEAT_MAX_VERSION;
    self->seat = wl_registry_bind(registry, name, &wl_seat_interface,
                                  bind_version);
    wl_seat_add_listener(self->seat, &seat_listener, self);
}

static void registry_global_remove(void *data, struct wl_registry *registry,
                                   uint32_t name)
{
    // The seat we bound outliving a global removal is the compositor's
    // problem, not ours: SDL tears the whole display down on a lost connection.
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

NativeInput *native_input_create(SDL_Window *window, const NativeInputSink *sink,
                                 void *userdata)
{
    if (!window || !sink || !sink->left_button)
        return NULL;

    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    struct wl_display *display = SDL_GetPointerProperty(
        props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
    if (!display)
        return NULL; // Not the Wayland video driver.

    NativeInput *self = calloc(1, sizeof(*self));
    if (!self)
        return NULL;
    self->sink = sink;
    self->userdata = userdata;

    self->registry = wl_display_get_registry(display);
    if (!self->registry)
        goto fail;
    wl_registry_add_listener(self->registry, &registry_listener, self);

    // Round 1: receive the globals. Round 2: bind the seat and receive its
    // capabilities, which is what gets us the pointer. Both on the default
    // queue — the same roundtrips SDL itself performs while setting up.
    if (wl_display_roundtrip(display) < 0)
        goto fail;
    if (!self->seat)
        goto fail;
    if (wl_display_roundtrip(display) < 0)
        goto fail;
    if (!self->pointer)
        goto fail; // Compositor has no pointer capability on this seat.

    return self;

fail:
    native_input_destroy(self);
    return NULL;
}

void native_input_destroy(NativeInput *self)
{
    if (!self)
        return;
    if (self->pointer)
        wl_pointer_destroy(self->pointer);
    if (self->seat)
        wl_seat_destroy(self->seat);
    if (self->registry)
        wl_registry_destroy(self->registry);
    free(self);
}
