/*
 * portty — libwayland-client runtime loader tests
 *
 * Exercises native_input_wayland_dyn.c with fake SDL loadso functions: a
 * missing library, a missing required symbol, the marshal family matching
 * the build's Wayland headers, optional older/newer marshal symbols,
 * reference counting and reloading after unload.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "test_helpers.h"

#include "../src/native_input_wayland_dyn.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_loadso.h>

#include <string.h>

static int fake_open_count;
static int fake_close_count;
static int fake_open_fail;
static const char *fake_missing;
static const char *fake_error = "no error";

static const char *const fake_symbols[] = {
    "wl_proxy_destroy",
    "wl_proxy_add_listener",
    "wl_proxy_set_user_data",
    "wl_proxy_get_user_data",
    "wl_proxy_get_version",
    "wl_display_flush",
    "wl_display_roundtrip",
    "wl_proxy_marshal",
    "wl_proxy_marshal_constructor",
    "wl_proxy_marshal_constructor_versioned",
    "wl_proxy_marshal_flags",
    "wl_proxy_marshal_array_flags",
    "wl_seat_interface",
    "wl_surface_interface",
    "wl_shm_pool_interface",
    "wl_buffer_interface",
    "wl_registry_interface",
    "wl_region_interface",
    "wl_pointer_interface",
    "wl_keyboard_interface",
    "wl_compositor_interface",
    "wl_output_interface",
    "wl_shm_interface",
    "wl_data_device_interface",
    "wl_data_offer_interface",
    "wl_data_source_interface",
    "wl_data_device_manager_interface",
};

static struct wl_interface fake_interface;
static void fake_function(void)
{
}

static void fake_reset(void)
{
    fake_open_count = 0;
    fake_close_count = 0;
    fake_open_fail = 0;
    fake_missing = NULL;
    fake_error = "no error";
}

static bool fake_known(const char *name)
{
    for (size_t i = 0; i < sizeof(fake_symbols) / sizeof(fake_symbols[0]); i++) {
        if (strcmp(name, fake_symbols[i]) == 0)
            return true;
    }
    return false;
}

SDL_SharedObject *SDL_LoadObject(const char *sofile)
{
    (void)sofile;
    fake_open_count++;
    if (fake_open_fail) {
        fake_error = "fake library missing";
        return NULL;
    }
    return (SDL_SharedObject *)&fake_interface;
}

SDL_FunctionPointer SDL_LoadFunction(SDL_SharedObject *handle, const char *name)
{
    if (handle != (SDL_SharedObject *)&fake_interface)
        return NULL;
    if (!fake_known(name))
        return NULL;
    if (fake_missing && strcmp(fake_missing, name) == 0)
        return NULL;
    if (strstr(name, "_interface") != NULL)
        return (SDL_FunctionPointer)(void *)&fake_interface;
    return (SDL_FunctionPointer)fake_function;
}

void SDL_UnloadObject(SDL_SharedObject *handle)
{
    (void)handle;
    fake_close_count++;
}

const char *SDL_GetError(void)
{
    return fake_error;
}

static void test_missing_library(void)
{
    fake_reset();
    fake_open_fail = 1;

    ASSERT_FALSE(portty_wayland_load());
    ASSERT_STR_EQ(portty_wayland_last_error(), "fake library missing");
    ASSERT_EQ(fake_open_count, 1);
    ASSERT_EQ(fake_close_count, 0);
    ASSERT_NULL(portty_wl_display_roundtrip);
    ASSERT_NULL(portty_wl_seat_interface);
}

static void test_missing_common_symbol(void)
{
    fake_reset();
    fake_missing = "wl_display_roundtrip";

    ASSERT_FALSE(portty_wayland_load());
    ASSERT_TRUE(strstr(portty_wayland_last_error(), "wl_display_roundtrip") !=
                NULL);
    ASSERT_EQ(fake_open_count, 1);
    ASSERT_EQ(fake_close_count, 1);
    ASSERT_NULL(portty_wl_display_roundtrip);
    ASSERT_NULL(portty_wl_seat_interface);
}

static void test_missing_interface_symbol(void)
{
    fake_reset();
    fake_missing = "wl_pointer_interface";

    ASSERT_FALSE(portty_wayland_load());
    ASSERT_TRUE(strstr(portty_wayland_last_error(), "wl_pointer_interface") !=
                NULL);
    ASSERT_EQ(fake_close_count, 1);
    ASSERT_NULL(portty_wl_seat_interface);
}

static void test_marshal_family_for_headers(void)
{
    fake_reset();
#if WAYLAND_VERSION_MAJOR > 1 || \
    (WAYLAND_VERSION_MAJOR == 1 && WAYLAND_VERSION_MINOR >= 20)
    // 1.20+ headers generate calls to wl_proxy_marshal_flags: it is required
    // and the older varargs family may be absent.
    fake_missing = "wl_proxy_marshal_flags";
    ASSERT_FALSE(portty_wayland_load());
    ASSERT_EQ(fake_close_count, 1);

    fake_reset();
    fake_missing = "wl_proxy_marshal";
    ASSERT_TRUE(portty_wayland_load());
    ASSERT_NOT_NULL(portty_wl_proxy_marshal_flags);
    ASSERT_NULL(portty_wl_proxy_marshal);
    portty_wayland_unload();
#else
    // Pre-1.20 headers call the varargs family: it is required and the
    // flags entry points may be absent.
    fake_missing = "wl_proxy_marshal";
    ASSERT_FALSE(portty_wayland_load());
    ASSERT_EQ(fake_close_count, 1);

    fake_reset();
    fake_missing = "wl_proxy_marshal_flags";
    ASSERT_TRUE(portty_wayland_load());
    ASSERT_NOT_NULL(portty_wl_proxy_marshal);
    ASSERT_NULL(portty_wl_proxy_marshal_flags);
    portty_wayland_unload();
#endif
}

static void test_refcount_and_reload(void)
{
    fake_reset();
    ASSERT_TRUE(portty_wayland_load());
    ASSERT_EQ(fake_open_count, 1);
    ASSERT_NOT_NULL(portty_wl_proxy_destroy);
    ASSERT_NOT_NULL(portty_wl_seat_interface);
    ASSERT_NOT_NULL(portty_wl_data_device_manager_interface);

    // A second user shares the one loaded library.
    ASSERT_TRUE(portty_wayland_load());
    ASSERT_EQ(fake_open_count, 1);

    portty_wayland_unload();
    ASSERT_EQ(fake_close_count, 0);
    ASSERT_NOT_NULL(portty_wl_proxy_destroy);

    portty_wayland_unload();
    ASSERT_EQ(fake_close_count, 1);
    ASSERT_NULL(portty_wl_proxy_destroy);
    ASSERT_NULL(portty_wl_seat_interface);
    ASSERT_NULL(portty_wl_data_device_manager_interface);

    // Unloading more than was loaded is a no-op.
    portty_wayland_unload();
    ASSERT_EQ(fake_close_count, 1);

    ASSERT_TRUE(portty_wayland_load());
    ASSERT_EQ(fake_open_count, 2);
    ASSERT_NOT_NULL(portty_wl_display_roundtrip);
    portty_wayland_unload();
    ASSERT_EQ(fake_close_count, 2);
}

int main(int argc, char *argv[])
{
    test_parse_args(argc, argv);

    RUN_TEST(test_missing_library);
    RUN_TEST(test_missing_common_symbol);
    RUN_TEST(test_missing_interface_symbol);
    RUN_TEST(test_marshal_family_for_headers);
    RUN_TEST(test_refcount_and_reload);

    TEST_SUMMARY();
}
