/*
 * portty — Runtime loader for libwayland-client
 *
 * Resolves the libwayland-client symbols used by native_input_wayland.c from
 * the library SDL already loaded. See native_input_wayland_dyn.h for why the
 * module is not a link dependency.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#define PORTTY_WAYLAND_DYN_IMPL
#include "native_input_wayland_dyn.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_loadso.h>

#include <stddef.h>
#include <stdio.h>

// Headers from Wayland 1.20 onward generate protocol wrappers that call
// wl_proxy_marshal_flags; older headers call the varargs marshal family.
// The loader requires the family the compiled wrappers use, so a binary
// built against new headers fails cleanly (and falls back to SDL) on a
// system whose libwayland is older than the headers. Bundles are built
// against Wayland 1.18 headers.
#if WAYLAND_VERSION_MAJOR > 1 || \
    (WAYLAND_VERSION_MAJOR == 1 && WAYLAND_VERSION_MINOR >= 20)
#define PORTTY_WAYLAND_NEEDS_MARSHAL_FLAGS 1
#endif

void (*portty_wl_proxy_marshal)(struct wl_proxy *, uint32_t, ...) = NULL;
struct wl_proxy *(*portty_wl_proxy_marshal_constructor)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, ...) = NULL;
struct wl_proxy *(*portty_wl_proxy_marshal_constructor_versioned)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t,
    ...) = NULL;
struct wl_proxy *(*portty_wl_proxy_marshal_flags)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t,
    uint32_t, ...) = NULL;
struct wl_proxy *(*portty_wl_proxy_marshal_array_flags)(
    struct wl_proxy *, uint32_t, const struct wl_interface *, uint32_t,
    uint32_t, union wl_argument *) = NULL;
void (*portty_wl_proxy_destroy)(struct wl_proxy *) = NULL;
int (*portty_wl_proxy_add_listener)(struct wl_proxy *, void (**)(void),
                                    void *) = NULL;
void (*portty_wl_proxy_set_user_data)(struct wl_proxy *, void *) = NULL;
void *(*portty_wl_proxy_get_user_data)(struct wl_proxy *) = NULL;
uint32_t (*portty_wl_proxy_get_version)(struct wl_proxy *) = NULL;
int (*portty_wl_display_flush)(struct wl_display *) = NULL;
int (*portty_wl_display_roundtrip)(struct wl_display *) = NULL;

const struct wl_interface *portty_wl_seat_interface = NULL;
const struct wl_interface *portty_wl_surface_interface = NULL;
const struct wl_interface *portty_wl_shm_pool_interface = NULL;
const struct wl_interface *portty_wl_buffer_interface = NULL;
const struct wl_interface *portty_wl_registry_interface = NULL;
const struct wl_interface *portty_wl_region_interface = NULL;
const struct wl_interface *portty_wl_pointer_interface = NULL;
const struct wl_interface *portty_wl_keyboard_interface = NULL;
const struct wl_interface *portty_wl_compositor_interface = NULL;
const struct wl_interface *portty_wl_output_interface = NULL;
const struct wl_interface *portty_wl_shm_interface = NULL;
const struct wl_interface *portty_wl_data_device_interface = NULL;
const struct wl_interface *portty_wl_data_offer_interface = NULL;
const struct wl_interface *portty_wl_data_source_interface = NULL;
const struct wl_interface *portty_wl_data_device_manager_interface = NULL;

static SDL_SharedObject *wayland_lib;
static int wayland_refs;
static char wayland_error[256];

static void wayland_reset_symbols(void)
{
    portty_wl_proxy_marshal = NULL;
    portty_wl_proxy_marshal_constructor = NULL;
    portty_wl_proxy_marshal_constructor_versioned = NULL;
    portty_wl_proxy_marshal_flags = NULL;
    portty_wl_proxy_marshal_array_flags = NULL;
    portty_wl_proxy_destroy = NULL;
    portty_wl_proxy_add_listener = NULL;
    portty_wl_proxy_set_user_data = NULL;
    portty_wl_proxy_get_user_data = NULL;
    portty_wl_proxy_get_version = NULL;
    portty_wl_display_flush = NULL;
    portty_wl_display_roundtrip = NULL;

    portty_wl_seat_interface = NULL;
    portty_wl_surface_interface = NULL;
    portty_wl_shm_pool_interface = NULL;
    portty_wl_buffer_interface = NULL;
    portty_wl_registry_interface = NULL;
    portty_wl_region_interface = NULL;
    portty_wl_pointer_interface = NULL;
    portty_wl_keyboard_interface = NULL;
    portty_wl_compositor_interface = NULL;
    portty_wl_output_interface = NULL;
    portty_wl_shm_interface = NULL;
    portty_wl_data_device_interface = NULL;
    portty_wl_data_offer_interface = NULL;
    portty_wl_data_source_interface = NULL;
    portty_wl_data_device_manager_interface = NULL;
}

// SDL_LoadFunction returns SDL_FunctionPointer; going through void * keeps
// -Wcast-function-type quiet, as SDL's own Wayland loader does. POSIX
// defines the object/function pointer interconversion dlsym relies on.
static void *wayland_symbol(SDL_SharedObject *lib, const char *name)
{
    SDL_FunctionPointer fn = SDL_LoadFunction(lib, name);
    return (void *)fn;
}

static bool wayland_missing(const char *name)
{
    snprintf(wayland_error, sizeof wayland_error,
             "libwayland-client is missing %s", name);
    return false;
}

static bool load_interface(SDL_SharedObject *lib, const char *name,
                           const struct wl_interface **out)
{
    void *sym = wayland_symbol(lib, name);
    if (!sym)
        return wayland_missing(name);
    *out = (const struct wl_interface *)sym;
    return true;
}

static bool wayland_load_symbols(SDL_SharedObject *lib)
{
    // Present in every libwayland this module supports.
    if (!(portty_wl_proxy_destroy = (void (*)(struct wl_proxy *))
              wayland_symbol(lib, "wl_proxy_destroy")))
        return wayland_missing("wl_proxy_destroy");
    if (!(portty_wl_proxy_add_listener = (int (*)(struct wl_proxy *,
                                                  void (**)(void), void *))
              wayland_symbol(lib, "wl_proxy_add_listener")))
        return wayland_missing("wl_proxy_add_listener");
    if (!(portty_wl_proxy_set_user_data =
              (void (*)(struct wl_proxy *, void *))
                  wayland_symbol(lib, "wl_proxy_set_user_data")))
        return wayland_missing("wl_proxy_set_user_data");
    if (!(portty_wl_proxy_get_user_data =
              (void *(*)(struct wl_proxy *))
                  wayland_symbol(lib, "wl_proxy_get_user_data")))
        return wayland_missing("wl_proxy_get_user_data");
    if (!(portty_wl_proxy_get_version =
              (uint32_t (*)(struct wl_proxy *))
                  wayland_symbol(lib, "wl_proxy_get_version")))
        return wayland_missing("wl_proxy_get_version");
    if (!(portty_wl_display_flush =
              (int (*)(struct wl_display *))
                  wayland_symbol(lib, "wl_display_flush")))
        return wayland_missing("wl_display_flush");
    if (!(portty_wl_display_roundtrip =
              (int (*)(struct wl_display *))
                  wayland_symbol(lib, "wl_display_roundtrip")))
        return wayland_missing("wl_display_roundtrip");

    // The marshal family depends on the headers the protocol wrappers were
    // generated from. Optional entries may be absent on older libraries.
#ifdef PORTTY_WAYLAND_NEEDS_MARSHAL_FLAGS
    if (!(portty_wl_proxy_marshal_flags =
              (struct wl_proxy * (*)(struct wl_proxy *, uint32_t,
                                     const struct wl_interface *, uint32_t,
                                     uint32_t, ...))
                  wayland_symbol(lib, "wl_proxy_marshal_flags")))
        return wayland_missing("wl_proxy_marshal_flags");
    portty_wl_proxy_marshal_array_flags =
        (struct wl_proxy * (*)(struct wl_proxy *, uint32_t,
                               const struct wl_interface *, uint32_t, uint32_t,
                               union wl_argument *))
            wayland_symbol(lib, "wl_proxy_marshal_array_flags");
    portty_wl_proxy_marshal = (void (*)(struct wl_proxy *, uint32_t, ...))
        wayland_symbol(lib, "wl_proxy_marshal");
    portty_wl_proxy_marshal_constructor =
        (struct wl_proxy * (*)(struct wl_proxy *, uint32_t,
                               const struct wl_interface *, ...))
            wayland_symbol(lib, "wl_proxy_marshal_constructor");
    portty_wl_proxy_marshal_constructor_versioned =
        (struct wl_proxy * (*)(struct wl_proxy *, uint32_t,
                               const struct wl_interface *, uint32_t, ...))
            wayland_symbol(lib, "wl_proxy_marshal_constructor_versioned");
#else
    if (!(portty_wl_proxy_marshal =
              (void (*)(struct wl_proxy *, uint32_t, ...))
                  wayland_symbol(lib, "wl_proxy_marshal")))
        return wayland_missing("wl_proxy_marshal");
    if (!(portty_wl_proxy_marshal_constructor =
              (struct wl_proxy * (*)(struct wl_proxy *, uint32_t,
                                     const struct wl_interface *, ...))
                  wayland_symbol(lib, "wl_proxy_marshal_constructor")))
        return wayland_missing("wl_proxy_marshal_constructor");
    if (!(portty_wl_proxy_marshal_constructor_versioned =
              (struct wl_proxy * (*)(struct wl_proxy *, uint32_t,
                                     const struct wl_interface *, uint32_t,
                                     ...))
                  wayland_symbol(lib,
                                 "wl_proxy_marshal_constructor_versioned")))
        return wayland_missing("wl_proxy_marshal_constructor_versioned");
    portty_wl_proxy_marshal_flags =
        (struct wl_proxy * (*)(struct wl_proxy *, uint32_t,
                               const struct wl_interface *, uint32_t, uint32_t,
                               ...))
            wayland_symbol(lib, "wl_proxy_marshal_flags");
    portty_wl_proxy_marshal_array_flags =
        (struct wl_proxy * (*)(struct wl_proxy *, uint32_t,
                               const struct wl_interface *, uint32_t, uint32_t,
                               union wl_argument *))
            wayland_symbol(lib, "wl_proxy_marshal_array_flags");
#endif

#define LOAD_INTERFACE(name)                                  \
    if (!load_interface(lib, "wl_" #name, &portty_wl_##name)) \
    return false
    LOAD_INTERFACE(seat_interface);
    LOAD_INTERFACE(surface_interface);
    LOAD_INTERFACE(shm_pool_interface);
    LOAD_INTERFACE(buffer_interface);
    LOAD_INTERFACE(registry_interface);
    LOAD_INTERFACE(region_interface);
    LOAD_INTERFACE(pointer_interface);
    LOAD_INTERFACE(keyboard_interface);
    LOAD_INTERFACE(compositor_interface);
    LOAD_INTERFACE(output_interface);
    LOAD_INTERFACE(shm_interface);
    LOAD_INTERFACE(data_device_interface);
    LOAD_INTERFACE(data_offer_interface);
    LOAD_INTERFACE(data_source_interface);
    LOAD_INTERFACE(data_device_manager_interface);
#undef LOAD_INTERFACE

    return true;
}

bool portty_wayland_load(void)
{
    if (wayland_lib) {
        wayland_refs++;
        return true;
    }

    wayland_error[0] = '\0';
    SDL_SharedObject *lib = SDL_LoadObject(PORTTY_WAYLAND_CLIENT_SONAME);
    if (!lib) {
        const char *err = SDL_GetError();
        snprintf(wayland_error, sizeof wayland_error, "%s",
                 (err && err[0]) ? err : "cannot load " PORTTY_WAYLAND_CLIENT_SONAME);
        return false;
    }

    wayland_reset_symbols();
    if (!wayland_load_symbols(lib)) {
        SDL_UnloadObject(lib);
        wayland_reset_symbols();
        return false;
    }

    wayland_lib = lib;
    wayland_refs = 1;
    return true;
}

void portty_wayland_unload(void)
{
    if (!wayland_lib)
        return;
    if (--wayland_refs > 0)
        return;
    SDL_UnloadObject(wayland_lib);
    wayland_lib = NULL;
    wayland_reset_symbols();
}

const char *portty_wayland_last_error(void)
{
    return wayland_error;
}
