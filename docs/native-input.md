# Native input beyond SDL3 (`native_<platform>.c`)

Status: implemented (2026-12), verified end to end on Mutter/Wayland.
Scope: `src/native_input.h`, `src/native_input_wayland.c`,
`src/native_input_wayland_dyn.{c,h}`, `src/native_input_none.c`,
`src/uri_list.{c,h}`, `src/backend_sdl3.c`, `src/portty_app.{c,h}`,
`tests/test_uri_list.c`, `tests/test_wayland_dyn.c`, `configure.ac`,
`src/Makefile.am`.

## Why this exists

SDL is not the only possible source of input, and on some platforms it is not a
sufficient one. This module is the place where portty talks to the platform
directly when SDL cannot express something. On Wayland it carries three
capabilities:

1. **The left button's real state while a selection drag is live.** SDL never
   reports the release of a drag that crosses the window edge (it fabricates
   one on the pointer-leave and then deduplicates the real one away), so the
   drag follows the pointer forever.
2. **Drag-and-drop file and text payloads.** SDL 3.4.22's Wayland data device
   accepts `text/uri-list` and then overwrites its selected MIME with a text
   MIME when the source offers both (Nautilus/GTK file lists advertise
   `text/uri-list`, `text/plain;charset=utf-8`, and
   `x-special/gnome-copied-files`). On drop SDL runs `SDL_URIToLocal()` over
   the plain text paths, rejects every line, and sends `DROP_COMPLETE` with no
   file events — the cursor shows a valid drop target, but nothing is pasted.
3. **Clipboard reads for external owners.** The native `wl_data_device` is
   created before the window is shown, while SDL's own data device is still out
   of focus, so the compositor retires SDL's resource from the seat's
   data-device list and routes selection offers to the native device. SDL
   still owns its clipboard source for copy/OSC 52 and self-owned reads; reads
   of another application's clipboard use the native selection offer.

### The bug it fixes

Press, drag out of the window, come back, release: the selection keeps following
the pointer forever. The release is never seen.

`WAYLAND_DEBUG=1` on such a drag (content surface `#38`, libdecor title-bar
subsurface `#57`) shows the compositor doing the right thing:

```
wl_pointer#45.button(42253, 272, 1)                    press
wl_pointer#45.motion(93003114, 600, 111)
wl_pointer#45.leave(42254, wl_surface#38)              leave the content surface
wl_pointer#45.enter(42255, wl_surface#57, 600, 28)     enter the title bar
wl_pointer#45.motion(93003116, 600, 28)
wl_pointer#45.leave(42256, wl_surface#57)
wl_pointer#45.enter(42257, wl_surface#38, 600, -69)    back to the content surface
wl_pointer#45.motion(93003116, 600, -69)
wl_pointer#45.button(42258, 272, 0)                    release
```

SDL eats the tail of it: `SDL_waylandevents.c:pointer_handle_leave()` sets
`seat->pointer.focus = NULL` and raises every pressed button (a fabricated
release), the `enter` for libdecor's surface is discarded because SDL does not
own that surface, and the real `button(released)` is then deduped by
`SDL_PrivateSendMouseButton()` ("Ignore this event, no state change"). The
application never learns that the button came up.

The coordinates in that tail are a separate story and are **not** needed: while
the pointer is outside the window the selection legitimately sits at the window
edge, and SDL delivers motion normally again as soon as the pointer is back over
the surface. What is missing is the button state.

### The fabricated release has no distinguishing timestamp

The fabricated release cannot be filtered out by its timestamp. The event is
pushed by `pointer_handle_leave()`, which calls `SDL_SendMouseButton(0, …)`, but
`SDL_PushEvent()` fills a zero timestamp in with the current time — so what
arrives looks entirely normal (SDL 3.4.20: a drag that crosses into the title bar
delivers `ts=4471915720`). Nothing in the event says it was fabricated.

What does say so is the platform's own button state, which is the whole point of
this module: while `wl_pointer.button` still has the button down, an SDL release
is not news.

Also worth knowing when reproducing this: dragging _off_ the window into another
application's window does **not** send `leave` while the button is held — the
implicit grab keeps every event on the grab surface — so the bug does not
reproduce that way. It needs the pointer to cross into a different surface of the
same client: up into libdecor's title bar.

## Design

One narrow interface, one implementation per platform, selected at build time.
The Wayland implementation also owns the `wl_data_device`; other platforms use
SDL's native drag-and-drop and clipboard paths unchanged.

### Interface — `src/native_input.h`

```c
typedef struct
{
    // The left button state, straight from the platform. Sent for presses and
    // releases; portty only acts on the release (SDL owns drag initiation:
    // click counting, modifiers, panel hit-testing, link clicks).
    void (*left_button)(void *ud, bool pressed);
    // A platform drop: `text` is a text/uri-list payload or plain text,
    // NUL-terminated and valid only during the call.
    void (*drop)(void *ud, NativeDropKind kind, const char *text);
    // Break a blocked SDL_WaitEvent so the loop runs a pass and applies it.
    void (*wake)(void *ud);
} NativeInputSink;

typedef struct NativeInput NativeInput;

// NULL when the platform has nothing to add (wrong video driver, compositor
// without a seat/pointer, no wayland-client headers at build time, or the
// runtime library/symbols are unavailable).
NativeInput *native_input_create(SDL_Window *window, const NativeInputSink *sink,
                                 void *ud);
void native_input_destroy(NativeInput *self);

// Native clipboard reads (SDL_malloc'd buffers, released with SDL_free).
bool native_input_clipboard_available(const NativeInput *self);
size_t native_input_clipboard_mime_count(const NativeInput *self);
const char *native_input_clipboard_mime_at(const NativeInput *self, size_t i);
bool native_input_clipboard_has_mime(const NativeInput *self, const char *mime);
char *native_input_clipboard_text(NativeInput *self);
void *native_input_clipboard_read(NativeInput *self, const char *mime,
                                  size_t *len);
```

Callbacks are additive: a future capability (out-of-window motion for
drag-autoscroll, tablet pressure, XKB keysyms) is another callback, not a
redesign.

### Wayland implementation — `src/native_input_wayland.c`

- `wl_display*` from `SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER`.
- Bind our own `wl_seat` → `wl_pointer` from the display registry. A second
  `wl_pointer` on the same seat is legal and gets the full stream; SDL's own is
  untouched, so nothing in SDL changes behaviour.
- Bind `wl_data_device_manager` (v3) and create our `wl_data_device` from the
  same seat **before SDL shows the window**. At that moment SDL's own data
  device is still in the compositor's non-focus list; creating ours retires
  SDL's resource from the seat's resource list, leaving one data device for
  both drag-and-drop offers and external selection offers.
- Keep the proxies on the display's **default queue**: `Wayland_PumpEvents`
  already ends in `wl_display_dispatch_pending()`, so our listeners run during
  SDL's normal pump. libwayland's "one reader per display" rule stays with SDL;
  no extra queue, fd, thread or poll set.
- The two `wl_display_roundtrip()` calls needed for discovery run from
  `sdl3_show_window()` before `SDL_ShowWindow()` — the same place SDL does
  roundtrips of its own, and before the window gains focus. They block for one
  round trip.
- Pointer listener: `button` → if `BTN_LEFT`, `sink->left_button(ud, pressed
  != 0)`. Nothing else is subscribed to; `motion`, `enter`/`leave`, axis and
  frame are not in the listener struct.
- Data-device listener: `enter` selects `text/uri-list` (or the first text
  MIME the source offers) and accepts it; `drop` reads the pipe on the main
  thread with a bounded poll timeout, calls `sink->drop()`, and finishes the
  offer. `selection` keeps the current clipboard offer; `native_input_clipboard_*`
  reads it on demand, and filters SDL's private source-origin MIME from the
  advertised type list. Plain `text/uri-list` input is parsed by `uri_list.c`
  (comments, CR/LF lines, `file:` URIs, percent escapes).
- The sink is called from inside `wl_display_dispatch_pending()`, i.e. nested in
  SDL's pump, so it must not call back into the backend. It records the payload
  and calls `wake`; the backend applies it at the end of the pass.

### Runtime loading — `src/native_input_wayland_dyn.{c,h}`

portty does not link `libwayland-client`: it has no `libwayland-client` NEEDED
entry and the Wayland client libraries are loaded the same way SDL loads them.
`native_input_wayland_dyn.h` is included instead of `<wayland-client.h>`; it
includes `<wayland-client-core.h>`, declares function and interface pointers,
and macros them onto the `wl_proxy_*`/`wl_display_*` names and the
`wl_*_interface` data symbols before `<wayland-client-protocol.h>`'s inline
request wrappers are parsed. The wrappers call through the pointers.

`native_input_wayland_dyn.c` loads **`libwayland-client.so.0`** with
`SDL_LoadObject()` — the exact SONAME SDL's Wayland driver opens — and
resolves with `SDL_LoadFunction()`, reference counted per load. SDL has
already loaded that SONAME before portty sees a Wayland window, so the second
open resolves to the same loaded object: our proxies share SDL's display and
default queue, and a statically embedded second copy cannot happen. Loading
happens inside `native_input_create()` only after the window properties have
the Wayland display pointer, so portty's module never opens the library on X11
or headless runs.

The symbols the protocol wrappers reference depend on the headers the build
used. Headers before Wayland 1.20 call the varargs family
(`wl_proxy_marshal`, `wl_proxy_marshal_constructor`,
`wl_proxy_marshal_constructor_versioned`); 1.20+ headers call
`wl_proxy_marshal_flags`. The loader requires the family the build's headers
emit and treats the other as optional. The release bundle compiles against
pinned Wayland 1.18 headers, so it works on libwayland ≥ 1.18; a local build
against modern headers still works, and falls back rather than crashing if
`wl_proxy_marshal_flags` is missing at runtime. Common symbols
(`wl_proxy_add_listener`, `wl_proxy_destroy`, `wl_proxy_get_user_data`,
`wl_proxy_get_version`, `wl_proxy_set_user_data`, `wl_display_flush`,
`wl_display_roundtrip`) and the core protocol interface structs are required
in every case.

On any failure (`SDL_LoadObject` returns NULL or a required symbol is missing)
`portty_wayland_load()` returns false with a diagnostic string; `-v` logs
`Native input: wayland-client unavailable: …` and `native_input_create()`
returns NULL, leaving SDL's pointer handling in charge. The fallback is the
same degraded mode as a build without wayland-client headers: portty starts
and renders normally, but the drag-release fix and native file-drop/clipboard
paths are not active.

`native_input_destroy()` destroys the proxies before dropping its reference;
the last reference calls `SDL_UnloadObject()` and clears every pointer.

### `src/native_input_none.c`

Selected when `wayland-client` headers are unavailable at build time or the
platform is not Wayland; also the behaviour a Wayland build degrades to when
the runtime library cannot be loaded. `native_input_create()` returns NULL,
`destroy()` is a no-op, and the clipboard accessors report unavailable so
callers fall back to SDL. This is the template for `native_input_win32.c` /
`native_input_cocoa.c`: same header, same sink, chosen by an automake
conditional.

### Backend integration — `src/backend_sdl3.c`

`Sdl3BackendData` gains:

```c
NativeInput *native;      // NULL when the platform has nothing to add
bool native_left_down;    // the platform's view of the left button
bool native_release_seen; // a release arrived during the last pump
bool left_latch;          // a drag is live: the press happened, nothing ended it
```

- `sdl3_native_left_button(ud, pressed)`: record `native_left_down`; on a
  release also set `native_release_seen` and `sdl3_post_wake()`.
- SDL motion: `left_down` is `left_latch || <SDL's motion state>`. The latch is
  the drag's own state, not a copy of SDL's button state — after a pointer-leave
  SDL reports `state == 0` for every motion, and the drag has to keep following
  the pointer anyway (see `test_drag_survives_leaving_the_window`).
- SDL left-button-up: with a native module present and the platform still
  reporting the button down, this is SDL's fabricated release and is ignored.
  Otherwise SDL is authoritative and ends the drag — which is what every
  non-Wayland platform and a build whose Wayland input is unavailable (no
  headers, or the runtime load failed) rely on.
- `sdl3_apply_native()`, once per event-loop pass: if a release arrived and the
  latch is still set (SDL never delivered one), end the drag through
  `portty_app_handle_pointer_button(…, 1, false, …)`. It goes through the app
  rather than clearing state directly because a child in mouse-reporting mode
  must hear about the release too; the position is SDL's last known one, which
  only decides the cell that child is told about. If the pointer is no longer
  over the surface, the hover it resurrects is cleared again. The same pass
  applies a queued native drop: `text/uri-list` goes through `uri_list_parse()`
  and `portty_app_handle_drop()` (quoted shell words), while plain text goes to
  `portty_app_handle_drop_text()`.

The clipboard backend falls back to the native selection offer when SDL has no
data for a MIME (`SDL_HasClipboardData()` is false for an external owner after
the data-device resource is retired), while self-owned clipboard data stays on
SDL's internal `selection_source` path. `SDL_GetClipboardMimeTypes()` supplies
the same MIME list format through `sdl3_join_mimes()` when the native selection
offer has no platform reader.

`-v` narrates the decisions: `Native input: left button down|up`,
`Ignore SDL's left-button-up: the platform still has it down`,
`Native input: ending the drag SDL lost`, and `Pointer entered|left the window`.

### Application API

`portty_app_handle_mouse(app, px, py, button, pressed, clicks, mod)` overloads
`button == 0` for motion — an invitation to get it wrong, and this change adds no
new caller shape to justify it. It splits into two entry points over the same
implementation:

```c
bool portty_app_handle_pointer_motion(PorttyApp *app, int px, int py,
                                      bool left_down, int mod);
bool portty_app_handle_pointer_button(PorttyApp *app, int px, int py,
                                      int button, bool pressed, int clicks, int mod);
```

Call sites: `backend_sdl3.c` (SDL events and the script harness's synthetic
mouse), `tests/test_portty_app.c`.

### No release deferral

The backend applies a release as soon as it has one; it never holds one back to
see whether a `leave` follows. A release at the window edge ends the implicit
grab, so the leave is guaranteed and a cancel-on-leave rule throws away exactly
the releases that matter.

Pointer handling lives in the funnels in `backend_sdl3.c` —
`sdl3_mouse_motion()`, `sdl3_mouse_button()`, `sdl3_mouse_leave()`,
`sdl3_mouse_enter()` — and the switch in `sdl3_run()` only dispatches to them.

## Build

- `configure.ac`: `PKG_CHECK_MODULES([WAYLAND_CLIENT], [wayland-client], ...)`
  on Linux only, `AM_CONDITIONAL([HAVE_WAYLAND_CLIENT], ...)`,
  `AC_DEFINE(PORTTY_HAVE_WAYLAND_CLIENT)`. The pkg-config check is for the
  headers (and their include path); `WAYLAND_CLIENT_LIBS` is not linked.
- `src/Makefile.am`: `NATIVE_INPUT_SOURCE = native_input_wayland.c
  native_input_wayland_dyn.c` or `native_input_none.c`, added to
  `portty_SOURCES` (SDL-facing), with `$(WAYLAND_CLIENT_CFLAGS)` in
  `portty_CFLAGS` and no wayland entry in `portty_LDADD`.

## Behaviour matrix

| situation                                      | behaviour                                                                                                                                                                                                                               |
| ---------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| no wayland-client headers, X11, Windows, macOS | `native_input_create()` → NULL; SDL's release is authoritative. Correct on X11/Windows/macOS; on Wayland without `wayland-client` a drag that crosses into the title bar ends there instead of at the release (degraded, still no hang) |
| Wayland library/symbols missing at runtime     | load fails, `create()` → NULL and `-v` names the reason; same degraded behaviour as above, portty still starts (no `NEEDED` on libwayland-client; X11 never opens it)                                                                   |
| compositor without a seat pointer              | `create()` → NULL, same as above                                                                                                                                                                                                        |
| no pointer capability on the bound seat        | `create()` → NULL, same as above                                                                                                                                                                                                        |
| drag crosses into libdecor's title bar         | SDL's fabricated release is ignored; the drag survives; the platform's release ends it                                                                                                                                                  |
| pointer off the window into another app        | no `leave` is sent while the button is held; SDL delivers the release normally, drag ends                                                                                                                                               |
| pointer leaves the content surface             | drag survives; the selection pins at the surface edge; resumes when the pointer is back over it                                                                                                                                         |
| release outside the surface                    | caught by the native listener, drag ends                                                                                                                                                                                                |
| release inside the surface                     | SDL delivers it, or the native one does — the latch makes it idempotent, the drag ends once                                                                                                                                             |
| file drop from a source offering both          | native `wl_data_device` accepts `text/uri-list`, parses it through `uri_list.c`, and pastes the quoted paths                                                                                                                            |
| text drop                                      | native device accepts a text MIME and pastes it through `portty_app_handle_drop_text()`                                                                                                                                                 |
| clipboard set from portty                      | SDL's data source still owns the selection; self-owned reads use SDL's internal source                                                                                                                                                  |
| clipboard owned by another app                 | native selection offer is read by `native_input_clipboard_*`; mimes and bytes work without SDL's retired data device                                                                                                                    |

## Testing

1. `tests/test_portty_app.c::test_drag_survives_leaving_the_window` — press,
   drag, leave, re-enter, motion extends the selection, release ends it, later
   motion does not. This is the app-side contract; the backend's decision rule
   lives in the SDL event loop.
2. `tests/test_uri_list.c` — `text/uri-list` parsing: `file:` forms, comments,
   CR/LF separation, percent escapes, local absolute paths, and rejection of
   remote/non-file/invalid lines.
3. `tests/test_wayland_dyn.c` — runtime loader with fake SDL loadso functions:
   missing library, missing required symbol, marshal family matching the build
   headers, optional older/newer symbols, reference counting and reload after
   unload.
4. `scripts/check-linux-bundle-elf.sh` — the bundle must have no
   `libwayland-client` NEEDED entry and no undefined `wl_*` symbols.
5. `scripts/ci-test-linux-baseline.sh` — on an old-distro container: the X11
   smoke asserts `Native input: not used` and, in a root container, runs with
   `libwayland-client` hidden to prove X11 does not need it; the Ubuntu 20.04
   Wayland floor runs under weston's X11 backend in pixman mode
   (libwayland-client 1.18) and checks `Native input: available`, a
   screendump, and a real xdotool click delivered as
   `Native input: left button down/up`.
