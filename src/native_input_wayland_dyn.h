/*
 * portty — Runtime loader for libwayland-client interface
 *
 * Native Wayland input talks to the same libwayland object SDL loaded, so
 * both sides share the display's queues and proxies. Portty therefore has
 * no link-time dependency on libwayland-client and never loads the library
 * on X11; it opens the SONAME SDL uses when it actually needs Wayland
 * input. A system without the library, or with one too old for the
 * protocol wrappers compiled into portty, falls back to SDL's pointer
 * handling instead of failing to start.
 *
 * Include this header instead of <wayland-client.h>: the macros below
 * redirect the library symbols and the core protocol interfaces to the
 * dynamically resolved pointers before wayland-client-protocol.h's inline
 * request wrappers are parsed.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef PORTTY_NATIVE_INPUT_WAYLAND_DYN_H
#define PORTTY_NATIVE_INPUT_WAYLAND_DYN_H

#include <stdbool.h>

#include <wayland-client-core.h>

// The SONAME SDL's Wayland driver loads (SDL_VIDEO_DRIVER_WAYLAND_DYNAMIC).
// Opening the same name returns the already-loaded object, never a second
// copy of libwayland.
#define PORTTY_WAYLAND_CLIENT_SONAME "libwayland-client.so.0"

// Load the library and resolve the symbols below. Reference counted: every
// successful call needs a matching portty_wayland_unload(). Returns false
// when the library cannot be loaded or lacks a required symbol; the reason
// is available from portty_wayland_last_error().
bool portty_wayland_load(void);
void portty_wayland_unload(void);
const char *portty_wayland_last_error(void);

// Resolved libwayland-client symbols. Plain globals so the inline wrappers
// in wayland-client-protocol.h can reach them through the macros below.
extern void (*portty_wl_proxy_marshal)(struct wl_proxy *, uint32_t, ...);
extern struct wl_proxy *(*portty_wl_proxy_marshal_constructor)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, ...);
extern struct wl_proxy *(*portty_wl_proxy_marshal_constructor_versioned)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t, ...);
extern struct wl_proxy *(*portty_wl_proxy_marshal_flags)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t,
    uint32_t, ...);
extern struct wl_proxy *(*portty_wl_proxy_marshal_array_flags)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t,
    uint32_t, union wl_argument *);
extern void (*portty_wl_proxy_destroy)(struct wl_proxy *);
extern int (*portty_wl_proxy_add_listener)(struct wl_proxy *,
                                           void (**)(void), void *);
extern void (*portty_wl_proxy_set_user_data)(struct wl_proxy *, void *);
extern void *(*portty_wl_proxy_get_user_data)(struct wl_proxy *);
extern uint32_t (*portty_wl_proxy_get_version)(struct wl_proxy *);
extern int (*portty_wl_display_flush)(struct wl_display *);
extern int (*portty_wl_display_roundtrip)(struct wl_display *);

extern const struct wl_interface *portty_wl_seat_interface;
extern const struct wl_interface *portty_wl_surface_interface;
extern const struct wl_interface *portty_wl_shm_pool_interface;
extern const struct wl_interface *portty_wl_buffer_interface;
extern const struct wl_interface *portty_wl_registry_interface;
extern const struct wl_interface *portty_wl_region_interface;
extern const struct wl_interface *portty_wl_pointer_interface;
extern const struct wl_interface *portty_wl_keyboard_interface;
extern const struct wl_interface *portty_wl_compositor_interface;
extern const struct wl_interface *portty_wl_output_interface;
extern const struct wl_interface *portty_wl_shm_interface;
extern const struct wl_interface *portty_wl_data_device_interface;
extern const struct wl_interface *portty_wl_data_offer_interface;
extern const struct wl_interface *portty_wl_data_source_interface;
extern const struct wl_interface *portty_wl_data_device_manager_interface;

#ifndef PORTTY_WAYLAND_DYN_IMPL

// Every symbol the protocol headers' inline wrappers emit goes through the
// pointers. The old varargs marshal family and the 1.20 flags family are
// both redirected; the loader requires the family the build's headers emit.
#define wl_proxy_marshal             (*portty_wl_proxy_marshal)
#define wl_proxy_marshal_constructor (*portty_wl_proxy_marshal_constructor)
#define wl_proxy_marshal_constructor_versioned \
    (*portty_wl_proxy_marshal_constructor_versioned)
#define wl_proxy_marshal_flags       (*portty_wl_proxy_marshal_flags)
#define wl_proxy_marshal_array_flags (*portty_wl_proxy_marshal_array_flags)
#define wl_proxy_destroy             (*portty_wl_proxy_destroy)
#define wl_proxy_add_listener        (*portty_wl_proxy_add_listener)
#define wl_proxy_set_user_data       (*portty_wl_proxy_set_user_data)
#define wl_proxy_get_user_data       (*portty_wl_proxy_get_user_data)
#define wl_proxy_get_version         (*portty_wl_proxy_get_version)
#define wl_display_flush             (*portty_wl_display_flush)
#define wl_display_roundtrip         (*portty_wl_display_roundtrip)

#define wl_seat_interface        (*portty_wl_seat_interface)
#define wl_surface_interface     (*portty_wl_surface_interface)
#define wl_shm_pool_interface    (*portty_wl_shm_pool_interface)
#define wl_buffer_interface      (*portty_wl_buffer_interface)
#define wl_registry_interface    (*portty_wl_registry_interface)
#define wl_region_interface      (*portty_wl_region_interface)
#define wl_pointer_interface     (*portty_wl_pointer_interface)
#define wl_keyboard_interface    (*portty_wl_keyboard_interface)
#define wl_compositor_interface  (*portty_wl_compositor_interface)
#define wl_output_interface      (*portty_wl_output_interface)
#define wl_shm_interface         (*portty_wl_shm_interface)
#define wl_data_device_interface (*portty_wl_data_device_interface)
#define wl_data_offer_interface  (*portty_wl_data_offer_interface)
#define wl_data_source_interface (*portty_wl_data_source_interface)
#define wl_data_device_manager_interface \
    (*portty_wl_data_device_manager_interface)

// Included after the macros so its inline wrappers call the pointers. The
// interface declarations it contains expand to compatible pointer
// declarations for the portty_wl_* globals above.
#include <wayland-client-protocol.h>

#endif // PORTTY_WAYLAND_DYN_IMPL

#endif // PORTTY_NATIVE_INPUT_WAYLAND_DYN_H
