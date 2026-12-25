/*
 * portty — Native input on Wayland: button, drag-and-drop, and clipboard
 *
 * Why this exists (evidence in docs/native-input.md): when a selection drag
 * crosses the window edge, SDL's Wayland driver synthesises a release for the
 * pointer-leave and then deduplicates the real one away, so the drag follows
 * the pointer forever. The compositor, meanwhile, keeps the press surface
 * grabbed and delivers the real release — it is only SDL that loses it.
 *
 * The module also owns the Wayland data device. SDL 3.4.22's drag-and-drop
 * picks the text MIME after text/uri-list when a source offers both (Nautilus
 * does), then treats the text/plain paths as URI lines and drops them — the
 * drop target is accepted but nothing is pasted. Native drag-and-drop reads
 * text/uri-list directly and keeps the clipboard read path working when SDL's
 * data-device resource is replaced.
 *
 * Everything stays on the display's default queue, which SDL dispatches in
 * Wayland_PumpEvents(): no extra queue, fd, thread or poll set, and libwayland's
 * "one reader per display" rule stays with SDL.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "common.h"
#include "native_input.h"
#include "native_input_wayland_dyn.h"
#include "os_compat.h"

#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// The Wayland protocol uses the kernel's button numbering
// (linux/input-event-codes.h); spell out the one code we need instead of
// depending on that header.
#define PORTTY_BTN_LEFT 0x110

// wl_seat/wl_pointer versions we are willing to bind. Older than this and the
// protocol still delivers the events we need; newer gains nothing here.
#define PORTTY_SEAT_MAX_VERSION 7

// wl_data_device_manager v3 provides set_actions and offer.finish.
#define PORTTY_DATA_DEVICE_MANAGER_MAX_VERSION 3

// A blocking clipboard/drop transfer from another client. The source normally
// answers in well under a millisecond; the timeout only bounds a wedged or
// vanished source. The cap keeps a hostile source from growing the buffer
// without limit.
#define NATIVE_PIPE_TIMEOUT_MS 5000ULL
#define NATIVE_PIPE_MAX_BYTES  (64u * 1024u * 1024u)

// SDL advertises this private MIME to recognise its own clipboard source. It
// is not part of the clipboard's user-visible MIME list.
#define SDL_DATA_ORIGIN_MIME "application/x-sdl3-source-id"

typedef struct NativeOffer
{
    struct wl_data_offer *offer;
    char **mimes;
    size_t mime_count;
    size_t mime_cap;
} NativeOffer;

struct NativeInput
{
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_data_device_manager *data_device_manager;
    struct wl_data_device *data_device;
    const NativeInputSink *sink;
    void *userdata;

    // The current drag-and-drop offer and the MIME selected on enter. The
    // selected string is one of the offer's offered types (or a literal in
    // the text preference list), so it stays alive until the offer is freed.
    NativeOffer *drag_offer;
    const char *drag_mime;
    NativeDropKind drag_kind;

    // The compositor's selection offer, read on demand by the clipboard
    // callbacks. SDL's own data-device resource is off the compositor's list
    // (see native_input_create), so these reads replace SDL's for external
    // clipboard owners.
    NativeOffer *selection_offer;
};

static const char *const native_text_mimes[] = {
    "text/plain;charset=utf-8",
    "text/plain",
    "TEXT",
    "UTF8_STRING",
    "STRING",
};

static bool offer_has_mime(const NativeOffer *offer, const char *mime)
{
    if (!offer || !mime)
        return false;
    for (size_t i = 0; i < offer->mime_count; i++) {
        if (strcmp(offer->mimes[i], mime) == 0)
            return true;
    }
    return false;
}

static bool offer_add_mime(NativeOffer *offer, const char *mime)
{
    if (!offer || !mime || !mime[0] || strcmp(mime, SDL_DATA_ORIGIN_MIME) == 0)
        return true;
    if (offer_has_mime(offer, mime))
        return true;
    if (offer->mime_count == offer->mime_cap) {
        size_t cap = offer->mime_cap ? offer->mime_cap * 2 : 8;
        char **grown = realloc(offer->mimes, cap * sizeof(*grown));
        if (!grown)
            return false;
        offer->mimes = grown;
        offer->mime_cap = cap;
    }
    char *copy = strdup(mime);
    if (!copy)
        return false;
    offer->mimes[offer->mime_count++] = copy;
    return true;
}

static void offer_free(NativeOffer *offer)
{
    if (!offer)
        return;
    if (offer->offer)
        wl_data_offer_destroy(offer->offer);
    for (size_t i = 0; i < offer->mime_count; i++)
        free(offer->mimes[i]);
    free(offer->mimes);
    free(offer);
}

static void offer_handle_offer(void *data, struct wl_data_offer *wl_data_offer,
                               const char *mime_type)
{
    (void)wl_data_offer;
    offer_add_mime(data, mime_type);
}

static void offer_handle_source_actions(void *data,
                                        struct wl_data_offer *wl_data_offer,
                                        uint32_t source_actions)
{
    (void)data;
    (void)wl_data_offer;
    (void)source_actions;
}

static void offer_handle_action(void *data, struct wl_data_offer *wl_data_offer,
                                uint32_t dnd_action)
{
    (void)data;
    (void)wl_data_offer;
    (void)dnd_action;
}

static const struct wl_data_offer_listener offer_listener = {
    .offer = offer_handle_offer,
    .source_actions = offer_handle_source_actions, // since 3
    .action = offer_handle_action,                 // since 3
};

static void *offer_read(NativeInput *self, NativeOffer *offer,
                        const char *mime, size_t *out_len)
{
    if (out_len)
        *out_len = 0;
    if (!self || !offer || !offer->offer || !mime)
        return NULL;

    int fds[2];
    if (pipe(fds) != 0)
        return NULL;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    fcntl(fds[0], F_SETFL, O_NONBLOCK);

    wl_data_offer_receive(offer->offer, mime, fds[1]);
    close(fds[1]);
    wl_display_flush(self->display);

    uint8_t *buffer = NULL;
    size_t len = 0;
    size_t cap = 0;
    const uint64_t deadline = os_monotonic_ms() + NATIVE_PIPE_TIMEOUT_MS;
    for (;;) {
        uint64_t now = os_monotonic_ms();
        if (now >= deadline)
            break;
        struct pollfd pfd = {
            .fd = fds[0],
            .events = POLLIN,
        };
        int ready = poll(&pfd, 1, (int)(deadline - now));
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (ready == 0)
            break;
        if (pfd.revents & (POLLERR | POLLNVAL))
            break;

        uint8_t chunk[4096];
        ssize_t n = read(fds[0], chunk, sizeof(chunk));
        if (n > 0) {
            if (len > NATIVE_PIPE_MAX_BYTES - (size_t)n) {
                SDL_free(buffer);
                buffer = NULL;
                len = 0;
                break;
            }
            size_t need = len + (size_t)n;
            if (need > cap) {
                size_t new_cap = cap ? cap : 4096;
                while (new_cap < need)
                    new_cap *= 2;
                uint8_t *grown = SDL_realloc(buffer, new_cap);
                if (!grown) {
                    SDL_free(buffer);
                    buffer = NULL;
                    len = 0;
                    break;
                }
                buffer = grown;
                cap = new_cap;
            }
            memcpy(buffer + len, chunk, (size_t)n);
            len = need;
        } else if (n == 0) {
            break;
        } else if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
            continue;
        } else {
            break;
        }
    }
    close(fds[0]);

    if (!buffer || len == 0) {
        SDL_free(buffer);
        return NULL;
    }
    uint8_t *result = SDL_realloc(buffer, len + sizeof(uint32_t));
    if (!result) {
        SDL_free(buffer);
        return NULL;
    }
    memset(result + len, 0, sizeof(uint32_t));
    if (out_len)
        *out_len = len;
    return result;
}

static void data_device_handle_data_offer(void *data,
                                          struct wl_data_device *wl_data_device,
                                          struct wl_data_offer *id)
{
    (void)data;
    (void)wl_data_device;
    if (!id)
        return;
    NativeOffer *offer = calloc(1, sizeof(*offer));
    if (!offer)
        return;
    offer->offer = id;
    wl_data_offer_set_user_data(id, offer);
    wl_data_offer_add_listener(id, &offer_listener, offer);
}

static void data_device_handle_enter(void *data,
                                     struct wl_data_device *wl_data_device,
                                     uint32_t serial, struct wl_surface *surface,
                                     wl_fixed_t x, wl_fixed_t y,
                                     struct wl_data_offer *id)
{
    (void)wl_data_device;
    (void)surface;
    (void)x;
    (void)y;
    NativeInput *self = data;
    NativeOffer *offer = id ? wl_data_offer_get_user_data(id) : NULL;
    if (self->drag_offer && self->drag_offer != offer)
        offer_free(self->drag_offer);
    self->drag_offer = offer;
    self->drag_mime = NULL;
    self->drag_kind = NATIVE_DROP_TEXT;
    if (!offer)
        return;

    const char *mime = NULL;
    if (offer_has_mime(offer, "text/uri-list")) {
        mime = "text/uri-list";
        self->drag_kind = NATIVE_DROP_FILES;
    } else {
        for (size_t i = 0; i < SDL_arraysize(native_text_mimes); i++) {
            if (offer_has_mime(offer, native_text_mimes[i])) {
                mime = native_text_mimes[i];
                break;
            }
        }
    }

    if (mime) {
        wl_data_offer_accept(offer->offer, serial, mime);
        if (wl_proxy_get_version((struct wl_proxy *)offer->offer) >=
            WL_DATA_OFFER_SET_ACTIONS_SINCE_VERSION) {
            wl_data_offer_set_actions(
                offer->offer, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY,
                WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
        }
        self->drag_mime = mime;
    } else {
        // Decline offers carrying no supported type.
        wl_data_offer_accept(offer->offer, serial, NULL);
        if (wl_proxy_get_version((struct wl_proxy *)offer->offer) >=
            WL_DATA_OFFER_SET_ACTIONS_SINCE_VERSION) {
            wl_data_offer_set_actions(
                offer->offer, WL_DATA_DEVICE_MANAGER_DND_ACTION_NONE,
                WL_DATA_DEVICE_MANAGER_DND_ACTION_NONE);
        }
    }
}

static void data_device_handle_leave(void *data,
                                     struct wl_data_device *wl_data_device)
{
    (void)wl_data_device;
    NativeInput *self = data;
    if (self->drag_offer) {
        offer_free(self->drag_offer);
        self->drag_offer = NULL;
    }
    self->drag_mime = NULL;
}

static void data_device_handle_motion(void *data,
                                      struct wl_data_device *wl_data_device,
                                      uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    (void)data;
    (void)wl_data_device;
    (void)time;
    (void)x;
    (void)y;
}

static void data_device_handle_drop(void *data,
                                    struct wl_data_device *wl_data_device)
{
    (void)wl_data_device;
    NativeInput *self = data;
    NativeOffer *offer = self->drag_offer;
    if (!offer)
        return;

    if (self->drag_mime) {
        size_t len = 0;
        void *payload = offer_read(self, offer, self->drag_mime, &len);
        if (payload) {
            if (self->sink && self->sink->drop)
                self->sink->drop(self->userdata, self->drag_kind,
                                 (const char *)payload);
            SDL_free(payload);
        }
        if (wl_proxy_get_version((struct wl_proxy *)offer->offer) >=
            WL_DATA_OFFER_FINISH_SINCE_VERSION) {
            wl_data_offer_finish(offer->offer);
        }
    }
    offer_free(offer);
    self->drag_offer = NULL;
    self->drag_mime = NULL;
}

static void data_device_handle_selection(void *data,
                                         struct wl_data_device *wl_data_device,
                                         struct wl_data_offer *id)
{
    (void)wl_data_device;
    NativeInput *self = data;
    NativeOffer *offer = id ? wl_data_offer_get_user_data(id) : NULL;
    if (self->selection_offer == offer)
        return;
    if (self->selection_offer)
        offer_free(self->selection_offer);
    self->selection_offer = offer;
}

static const struct wl_data_device_listener data_device_listener = {
    .data_offer = data_device_handle_data_offer,
    .enter = data_device_handle_enter,
    .leave = data_device_handle_leave,
    .motion = data_device_handle_motion,
    .drop = data_device_handle_drop,
    .selection = data_device_handle_selection,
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
    if (strcmp(interface, wl_seat_interface.name) == 0) {
        // The first seat is the one the pointer is on. A compositor that
        // exposes more than one is a remote-desktop or test seat; binding it
        // as well would mean tracking a button per seat for a case nobody
        // drags in.
        if (self->seat)
            return;
        uint32_t bind_version =
            version < PORTTY_SEAT_MAX_VERSION ? version : PORTTY_SEAT_MAX_VERSION;
        self->seat = wl_registry_bind(registry, name, &wl_seat_interface,
                                      bind_version);
        if (self->seat)
            wl_seat_add_listener(self->seat, &seat_listener, self);
        return;
    }
    if (strcmp(interface, wl_data_device_manager_interface.name) == 0) {
        if (self->data_device_manager)
            return;
        uint32_t bind_version =
            version < PORTTY_DATA_DEVICE_MANAGER_MAX_VERSION
                ? version
                : PORTTY_DATA_DEVICE_MANAGER_MAX_VERSION;
        self->data_device_manager =
            wl_registry_bind(registry, name, &wl_data_device_manager_interface,
                             bind_version);
    }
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

    // Loaded only once the window is actually on Wayland: X11-only systems
    // never open libwayland-client. SDL has already loaded the same SONAME,
    // so this resolves to the one libwayland instance SDL uses.
    if (!portty_wayland_load()) {
        vlog("Native input: wayland-client unavailable: %s\n",
             portty_wayland_last_error());
        return NULL;
    }

    NativeInput *self = calloc(1, sizeof(*self));
    if (!self) {
        portty_wayland_unload();
        return NULL;
    }
    self->display = display;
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

    // Created before the window is shown, while SDL's data device is still in
    // the compositor's non-focus list: get_data_device then retires SDL's
    // resource from the seat's data-device list and this becomes the only one
    // the compositor routes drag-and-drop and selection offers to. Once the
    // window gains focus it stays in the focus list, and clipboard reads from
    // external owners arrive here instead of SDL's data device.
    if (self->data_device_manager) {
        self->data_device = wl_data_device_manager_get_data_device(
            self->data_device_manager, self->seat);
        if (self->data_device) {
            wl_data_device_add_listener(self->data_device, &data_device_listener,
                                        self);
        }
    }

    return self;

fail:
    native_input_destroy(self);
    return NULL;
}

void native_input_destroy(NativeInput *self)
{
    if (!self)
        return;
    if (self->drag_offer) {
        offer_free(self->drag_offer);
        self->drag_offer = NULL;
    }
    if (self->selection_offer) {
        offer_free(self->selection_offer);
        self->selection_offer = NULL;
    }
    if (self->data_device) {
        if (wl_proxy_get_version((struct wl_proxy *)self->data_device) >=
            WL_DATA_DEVICE_RELEASE_SINCE_VERSION)
            wl_data_device_release(self->data_device);
        else
            wl_data_device_destroy(self->data_device);
        self->data_device = NULL;
    }
    if (self->data_device_manager) {
        wl_data_device_manager_destroy(self->data_device_manager);
        self->data_device_manager = NULL;
    }
    if (self->pointer)
        wl_pointer_destroy(self->pointer);
    if (self->seat)
        wl_seat_destroy(self->seat);
    if (self->registry)
        wl_registry_destroy(self->registry);
    free(self);
    portty_wayland_unload();
}

bool native_input_clipboard_available(const NativeInput *self)
{
    return self && self->selection_offer != NULL;
}

size_t native_input_clipboard_mime_count(const NativeInput *self)
{
    if (!self || !self->selection_offer)
        return 0;
    return self->selection_offer->mime_count;
}

const char *native_input_clipboard_mime_at(const NativeInput *self,
                                           size_t index)
{
    if (!self || !self->selection_offer ||
        index >= self->selection_offer->mime_count)
        return NULL;
    return self->selection_offer->mimes[index];
}

bool native_input_clipboard_has_mime(const NativeInput *self,
                                     const char *mime)
{
    if (!self || !self->selection_offer)
        return false;
    return offer_has_mime(self->selection_offer, mime);
}

char *native_input_clipboard_text(NativeInput *self)
{
    if (!self || !self->selection_offer)
        return NULL;
    for (size_t i = 0; i < SDL_arraysize(native_text_mimes); i++) {
        if (!offer_has_mime(self->selection_offer, native_text_mimes[i]))
            continue;
        size_t len = 0;
        char *text = offer_read(self, self->selection_offer,
                                native_text_mimes[i], &len);
        if (text)
            return text;
    }
    return NULL;
}

void *native_input_clipboard_read(NativeInput *self, const char *mime,
                                  size_t *len)
{
    size_t dummy = 0;
    if (!len)
        len = &dummy;
    *len = 0;
    if (!self || !mime || !self->selection_offer ||
        !offer_has_mime(self->selection_offer, mime))
        return NULL;
    return offer_read(self, self->selection_offer, mime, len);
}
