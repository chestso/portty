# portty architecture

How portty is put together and why. For build instructions and the test
workflow see [CONTRIBUTING.md](CONTRIBUTING.md); for the user-facing
documentation start at [README.md](README.md) and
[docs/features.md](docs/features.md).

- [Layers](#layers)
- [Source map](#source-map)
- [Backends](#backends)
- [Startup](#startup)
- [Threads and the event loop](#threads-and-the-event-loop)
- [Timers are events](#timers-are-events)
- [Input and terminal reset](#input-and-terminal-reset)
- [Rendering](#rendering)
- [Panels](#panels)
- [Animation pacing](#animation-pacing)
- [Images](#images)
- [The coffer boundary](#the-coffer-boundary)
- [Cell widths](#cell-widths)
- [Emoji, symbol and Nerd Font rendering](#emoji-symbol-and-nerd-font-rendering)
- [Scales and coordinates](#scales-and-coordinates)
- [Debug scripts and tests](#debug-scripts-and-tests)
- [Invariants worth knowing](#invariants-worth-knowing)

## Layers

```
 child process ── PTY ──┐
                        ▼
              ┌──────────────────┐   events    ┌──────────────────────┐
              │  PTY reader      │────────────▶│  main thread         │
              │  thread          │             │  (event loop)        │
              └──────────────────┘             │                      │
                                               │  PorttyApp (policy)  │
   SDL timers ── EVENT_TIMER_FIRE ────────────▶│  TerminalBackend     │──▶ coffer (VT engine)
   SDL input / window events ─────────────────▶│  Renderer + Fonts    │──▶ SDL3 GPU renderer
                                               └──────────────────────┘
```

portty is a C99 terminal emulator. It owns the window, input, rendering, fonts
and the PTY, and delegates terminal emulation (parsing, grid, scrollback,
reflow, graphics decoding, Lottie placement and playback) to **coffer**, an
external library consumed through pkg-config. Portty rasterizes Lottie with
ThorVG's CPU canvas. SDL3 provides the window, input, timers
and a GPU renderer; FreeType and HarfBuzz rasterize and shape text; Fontconfig
(Linux), Core Text (macOS) or GDI (Windows) find fonts.

Everything the program draws or decides runs on **one main thread**. The only
other threads are the PTY reader and SDL's timer thread, and both do nothing
but post events to the main thread.

## Source map

| Area               | Files                                                                                           |
| ------------------ | ----------------------------------------------------------------------------------------------- |
| Entry, config      | `main.c`, `portty_conf.c`                                                                       |
| Application policy | `portty_app.c` (keys, mouse, selection, clipboard, panels, diagnostics, reset), `clip_policy.c` |
| Platform + loop    | `backend_sdl3.c` (window, event loop, timers glue, pacing, debug-script hooks)                  |
| Timers             | `timer.c` (pure slot table, no SDL)                                                             |
| Animation pacing   | `frame_pacer.c` (pure, no SDL), `portty_pace_trace.c`                                           |
| Present timing     | `present_hold.c` (pure, no SDL: when a dirty screen may present)                                |
| Terminal bridge    | `term.c`, `term_cfr.c` (the `TerminalBackend` interface and its coffer binding)                 |
| Embedded terminals | `embedded_term.c` (a PTY-less coffer terminal: pager overlay, panel content)                    |
| Rendering          | `rend_sdl3.c`, `rend_sdl3_atlas.c`, `rend_common.c`, `rend_boxdraw.c`, `shaders/`               |
| Lottie raster      | `lottie_raster.c` (ThorVG SW scenes and current-frame buffers, no SDL)                          |
| Fonts              | `font.c`, `font_ft.c`, `colr.c`, `font_resolve*.c`                                              |
| PTY                | `pty.c` (POSIX), `pty_w32.c` (ConPTY)                                                           |
| Debug scripts      | `portty_script.c` (UI extension commands; the engine lives in coffer)                           |
| Diagnostics        | `diag.c`, `dump.c`, `pager.c`                                                                   |
| Panels             | `portty_panel.c` (geometry and state; drawn by the renderer)                                    |

## Backends

Every subsystem that could have more than one implementation uses the same
pattern: a header defines a struct of function pointers, a small `.c` file
provides thin wrappers, and implementation files fill the pointers.

```
portty_backend.h  PorttyBackend   backend_sdl3.c   (window, input, loop, clipboard, PTY pump)
term.h            TerminalBackend term.c + term_cfr.c   (the coffer binding)
font.h            FontBackend     font.c + font_ft.c
font_resolve.h    resolver        font_resolve_{fc,ct,w32}.c
```

Adding a method means: the pointer in the struct, a wrapper in the generic
`.c` file, and an implementation in each backend (at least the one in use).
`PorttyApp` and the renderer only see the interfaces, so nothing outside
`backend_sdl3.c` includes SDL's windowing headers for decisions of policy.

Rendering decisions that do not depend on the GPU (emoji coverage routing,
downscale policy, Nerd Font v2 → v3 translation, font-style cascades) live in
`rend_common.c` and are shared; `rend_sdl3.c` only differs in atlas insertion
and final placement.

**`PorttyBackend`** (SDL3) owns windowing, input, clipboard, the PTY pump, the
main loop and graphics output. It draws into an `RGBA64_FLOAT` / `SRGB_LINEAR`
target through SDL's GPU renderer (Vulkan on Linux, D3D12 on Windows, Metal on
macOS), so glyph coverage blends in linear light and is re-encoded once on
present. Wayland decorations come from libdecor. There is no renderer vtable:
`portty_app.c` calls `rend_sdl3.c` directly. Colour-glyph texels are sRGB→linear
decoded as they enter the atlas, because SDL linearises draw and vertex colours
on this path but not sampled texels — without the decode, the present-time
encode washes colour emoji out. White text-coverage texels are gamma-invariant,
so text is unaffected. Image texels stay 8-bit sRGB and upload once per image
into a GPU texture with an sRGB format (`R8G8B8A8_UNORM_SRGB`), so the sampler
converts each texel to linear light before filtering and blending; the SDL
texture around it is `RGBA32` tagged `SRGB_LINEAR`. Where that GPU format cannot
be used, images fall back to an `RGBA16F` upload pre-linearised on the CPU in a
reused staging buffer: a linear value held in 8 bits collapses the darks (sRGB
13..17 share one level), so the half-float channels keep a dark gradient intact
through the composite and the present-time encode. Lottie frames, re-uploaded
every animation tick, use the same GPU sRGB texture when available; otherwise
they stay 8-bit sRGB and are decoded at draw time by a fragment shader
(`src/shaders/srgb8_decode.frag.glsl`): the upload is half the bytes and needs
no CPU conversion. Its lookup table carries the values the `RGBA64_FLOAT`
(RGBA16F) upload writes — half-float rounding included — so both uploads
composite identically; the 16-bit upload remains the fallback where neither the
GPU format nor SPIR-V is available, or the renderer output is linear (SDL would
decode the texels itself).

On the 8-bit path the rasterizer draws straight into a persistent transfer
buffer the GPU copies from (`rend_sdl3_upload.c`), so a tick costs no CPU copy:
SDL_UpdateTexture would stage through a transfer buffer it allocates and frees
on every call. The copy is recorded but submitted only after the frame is
presented, which keeps it out of the interval between two frames; the frame
that already went out is redrawn once so the new pixels reach the screen. An
offscreen readback (`renderdump`, frame recording) submits the copy immediately
instead, because no present follows to deliver it.

**`TerminalBackend`** is the coffer binding (`term_cfr.c`): a DEC ANSI parser
(Williams state machine), a page-based grid, a scrollback page ring, reflow and
charsets, all inside coffer. `EmbeddedTerm` (`embedded_term.c`) is a second,
PTY-less coffer terminal with the same shape; the pager overlay and panel
content are built on it.

**`FontBackend`** is FreeType + HarfBuzz, with a custom COLR v1 paint-tree
traversal in `colr.c`. FreeType exposes the paint data; the recursion, affine
transforms and Porter-Duff compositing are portty's. Solid fills,
linear/radial/sweep gradients, transforms, glyph masking and the basic
composite modes are supported; some paint semantics (extend modes, the rarer
composite operators, transform edge cases) are best-effort.

**The font resolver** is per platform: Fontconfig on Linux, Core Text on macOS
(`CTFontCreateForString` fallback), and a native Windows resolver (GDI
enumeration, DirectWrite path resolution for UWP/Store fonts, FreeType
codepoint fallback).

Every backend follows `*_init()`/`*_destroy()`. Shared policy lives in
`portty_app.c`; shared rendering helpers live in `rend_common.c`.

### Platform-specific sources

`src/Makefile.am` picks the platform files at build time: `pty.c` (POSIX) or
`pty_w32.c` (ConPTY), `native_input_wayland.c` with
`native_input_wayland_dyn.c` or `native_input_none.c` (by
`HAVE_WAYLAND_CLIENT`, which checks the wayland-client headers), and one of
`font_resolve_fc.c` / `font_resolve_ct.c` / `font_resolve_w32.c`. `main.c` selects the resolver through
`FONT_RESOLVE_BACKEND` with `#ifdef _WIN32` / `__APPLE__` / else.

On Linux the binary links with `-rdynamic` so a plugin can resolve symbols from
the executable (for example `portty_bug_register_dump`); the crash-policy and
diagnostic-dump hooks depend on it across the module boundary.

## Startup

```
config → platform → terminal → window → renderer → font loading → PTY
```

The window is created hidden at a placeholder size, the fonts are loaded, and
the grid size is derived from the cell size before the window is shown. The
font loader needs the compositor's scale, which is why the window precedes the
fonts.

## Threads and the event loop

**PTY reader thread.** Blocks in `poll()` on the PTY master, a signal fd and a
wakeup pipe. It reads a chunk and posts `EVENT_PTY_DATA` (carrying the bytes)
to the main thread. Closing and child exit arrive as `EVENT_PTY_CLOSED` and
`EVENT_PTY_CHILD_EXIT`, each posted once. The reader outlives the output
stream: after EOF or POLLHUP it stops watching the PTY fd but keeps draining
the SIGCHLD pipe, so the exit status is recorded and reported even when the
child closed its output first. The reader can be paused (`pause_pty`) by the
flood guard and by an active selection, each holding its own reference.

**Child exit vs. scripts.** Without `-S`, either PTY event quits the app. While
a debug script is running, the event only records `child_gone` and wakes the
loop: the script's `await-exit`/`assert-exit` must observe the exit before the
app goes away. Once the script finishes, the deferred quit is honored.
`PtyContext`'s exit state is guarded by a lock because the reader and the
script's `pty_poll_exit` can both reap the child.

**Main thread.** The loop in `sdl3_run()` is event-driven: it blocks in
`SDL_WaitEvent()` and does nothing while idle. One pass:

```
 1  script step            (debug scripts only; one command per pass)
 2  sdl3_pace_update()     (enter or leave paced mode; see Animation pacing)
 3  block                  (SDL_WaitEvent, unless paced)
 4  drain events           (PTY data, keys, mouse, window, timer fires)
 5  release the flood pause if the queue emptied
 6  render step            (flush damage; draw and present if something changed)
 7  post-render captures   (screendump, renderdump, frame recording)
```

Events that matter:

| Event                                         | Source             | What the loop does                                         |
| --------------------------------------------- | ------------------ | ---------------------------------------------------------- |
| `EVENT_PTY_DATA`                              | reader thread      | feed coffer; may scroll, set the title, trigger replies    |
| `EVENT_PTY_CLOSED` / `EVENT_PTY_CHILD_EXIT`   | reader thread      | quit, or defer while `-S` runs so the script sees the exit |
| `EVENT_TIMER_FIRE` (slot, epoch)              | SDL's timer thread | `timer_dispatch()` → `sdl3_handle_timer()`                 |
| `EVENT_WAKE`                                  | any thread         | nothing; ends the blocking wait so the loop re-checks      |
| `SDL_EVENT_KEY_*`, mouse, text input          | SDL                | `PorttyApp` decides; bytes go to the PTY                   |
| window resize, display scale, focus, exposure | SDL                | re-derive the grid, reload fonts, mark dirty               |
| `OCCLUDED`, `MINIMIZED`, `HIDDEN`, `SHOWN`    | SDL                | track visibility (pacing stops while not visible)          |

**Output flood guard.** A program that writes faster than the loop can parse
would otherwise starve input and timers. One pass may spend at most 25 ms
(`PTY_FLOOD_PARSE_NS`) parsing; then the reader is paused so the child blocks on
the PTY buffer, the pass ends, and input and timers get serviced. While a
backlog is draining, presents are also spaced at least 12 ms apart
(`PRESENT_FLOOD_GAP_NS`).

**Present hold.** A terminal cannot see where an application's write ends. A
`write()` larger than the PTY buffer arrives as a series of ~4 KiB reads, and
the pause between two reads is scheduler latency, so a present that lands in it
draws a half-painted frame and leaves the cursor wherever the partial paint
stopped. The one boundary the protocol lets an application state is DECSET 2026
(synchronized output; nacre brackets every paint with it); for everything else
`present_hold.c` (pure, no SDL, `test_present_hold`) decides when a dirty screen
may present:

- output chunks less than 2 ms apart (`PTY_SETTLE_NS`) form a burst, and a
  present waits until the burst has been quiet that long;
- a burst never holds a present more than 12 ms (`PRESENT_MAX_HOLD_NS`) from its
  first unpresented chunk, so a continuous stream still presents at ~80 fps;
- the settle fallback is for programs that do not use synchronized output. Once
  the session has seen synchronized output (`sync_seen` is set by the first
  `?2026h`), the fallback is off for the rest of the session: an unpresented
  chunk presents at once. `present_settle = false` turns the fallback off from
  startup, accepting tearing in programs without 2026 for the lowest latency;
- while the flood guard is draining a backlog, presents are also
  `PRESENT_FLOOD_GAP_NS` apart;
- while the application holds synchronized output nothing presents, whatever
  else asks for a redraw (a blink tick, hover, a panel). coffer withholds the
  damage too, but a present forced by something else redraws from live state,
  and the hold is the one place that says "never present mid-frame". The end
  marker is the application's own boundary: the frame presents at once.

A program that holds synchronized output and never ends the frame would freeze
the screen, so the hold is cut off after `PRESENT_SYNC_TIMEOUT_NS` (1 s):
`phold_sync_expired()` makes the render step call
`terminal_sync_output_cancel()`, and the end it reports is the boundary. A child
exit cancels the hold the same way when a script is waiting on it, so a capture
after `await-exit` shows what the program drew.

The loop reports each parsed chunk (`phold_output`), each present
(`phold_presented`) and each change of the mode (`terminal_set_sync_output_callback`
to `phold_set_sync`), and the render step presents only when `phold_release_ns()`
has passed. A held frame, or a synchronized-output hold, arms the single
`present_timer` for that deadline; the timer carries no decision, the render
step asks the hold again when it fires. A pending capture bypasses the hold, and
paced (animation) mode presents on the display's refresh instead. Debug it with
`PORTTY_PACE_TRACE`: one line per present, flushed as it is written, so a present
in the middle of an application write shows as two presents for one write.

**Redraw model.** Rendering happens only when something changed. coffer
accumulates damage; the loop folds it into one dirty flag with
`terminal_flush_damage()` once per pass, and changes coffer cannot see (cursor
blink, selection, scroll position, focus, resize) call `terminal_mark_dirty()`.
An idle terminal does no rendering work and no wakeups beyond the cursor blink.

## Timers are events

Every deadline in the backend is an SDL timer that posts an event. Nothing
counts time down, and nothing polls a clock to decide whether a timer is due.
The users are: cursor blink, autoscroll while dragging a selection, the record
tick, the resize-overlay and status-message hides, the present-hold wake, the
script `wait` deadline, and the free-running animation frame tick.

`timer.c` is a slot table (`TIMER_MAX` slots) owned by the main thread. It does
not know about SDL: a `TimerScheduler` supplied by the backend arms and cancels
the real timers, which is what lets `test_timer` run against a fake.

```
main thread                            SDL timer thread
-----------                            ----------------
timer_add_ns() ── arm(slot, epoch) ──▶ SDL_AddTimerNS
                                       ... deadline passes ...
                                       callback: queue ONE EVENT_TIMER_FIRE(slot, epoch)
                                                 return next - now  (periodic)
EVENT_TIMER_FIRE
  timer_dispatch(slot, epoch)
    stale?  → drop
    else    → TimerEvent.code → sdl3_handle_timer()
```

- **Epochs.** A timer is armed with an epoch that every re-arm, `timer_reset`
  and `timer_remove` bumps. A timer can be removed or reset after its event is
  already queued; the main thread compares the event's epoch with the slot's
  and drops a stale one. A `TimerId` additionally carries a slot generation, so
  a stale id cannot touch the timer that reused the slot.
- **No drift.** A periodic callback keeps an absolute deadline
  (`timer_next_deadline`: `prev + period`) and returns the time remaining to
  it, so a late wake does not push later ticks back. If it is more than a
  period behind it skips to the next grid point instead of firing a burst.
- **No pile-up.** The callback queues one event per slot at a time
  (`timer_pending[slot]` holds the epoch of the queued event, cleared by the
  main thread when it handles it). A busy main thread therefore never
  accumulates cursor-blink events.
- **Arm records.** SDL does not promise that a cancelled timer's callback has
  returned, so the records the callbacks read are handed out round-robin from a
  ring four times the slot count rather than reused immediately.
- **Script waits.** A script step runs one command. After it the loop arms a
  one-shot for the current wait's remaining time, and posts `EVENT_WAKE` when
  the next command is ready to run, so a script is neither slowed by nor
  dependent on unrelated events.

## Input and terminal reset

**Pointer buttons on Wayland.** SDL cannot be trusted with the left button:
crossing into a sibling surface (the libdecor title bar mid-drag) makes its
pointer-leave handler fabricate a release for a button that is still down, and
the real release then arrives as "no state change" and is dropped. So
`native_input_wayland.c` binds its own `wl_seat`/`wl_pointer` off the display
SDL already owns, on the default queue — libwayland's single reader stays
SDL's, and no thread, fd, queue or poll set is added. `native_input.h` is the
narrow sink: the button state, platform drop payloads, and a wake so a blocked
`SDL_WaitEvent` runs a pass. `backend_sdl3.c` keeps a drag latch rather than a
copy of SDL's button state, because after a leave SDL reports `state == 0` for
every motion while the drag still has to follow the pointer; a release is
applied as soon as it arrives, never deferred to see whether a leave follows.
The same Wayland module owns the `wl_data_device` created before the window is
shown: SDL 3.4.22's Wayland drag-and-drop selects a text MIME over
`text/uri-list` when a source offers both, so the native device reads file and
text drops directly (parsed by `uri_list.c`) and replaces SDL's data device for
external clipboard reads. Libwayland-client is not a link dependency: builds
with the Wayland headers load the same `libwayland-client.so.0` SDL loaded at
runtime (via `SDL_LoadObject`, so the proxies share SDL's display and queue);
X11 never opens it, and a system without the library or its symbols falls back
to SDL's pointer handling. Builds without the headers compile
`native_input_none.c`. Evidence and the protocol details:
[docs/native-input.md](docs/native-input.md).

**Key encoding.** Every key event — press, repeat or release — leaves the
backend with its identity intact and the engine decides the bytes. SDL's
key-up is the source of a release (`CFR_KEY_RELEASE`) and a key-down with
SDL's repeat flag is a repeat (`CFR_KEY_REPEAT`); coffer emits the type as
the kitty protocol's `:2`/`:3` sub-field only when the program pushed _Report
event types_ (`CSI > 2 u`), and otherwise treats a repeat as a press and
drops the release. The legacy encoding has a byte per key, not an event per
key, so autorepeat must keep working in a shell that never asked for the
protocol. A shortcut never fires on a release: `Ctrl+Shift+C` copies once,
on the press, and a release cannot pop the keyboard stack or reset the
terminal. On macOS the SDL3 backend treats Command (GUI) as a command
modifier for this path: Cmd+C and Cmd+V resolve as key events and are
handled by `portty_host_shortcut()` (with Ctrl+Shift+C/V still bound), and
text input with Command held is suppressed. The scrollback chords (`Ctrl+Shift+Up/Down/PageUp/Down`) are the
host's on a repeat too, so a held chord keeps scrolling; a key release is
not input and leaves a scrolled-up view where it is, and so is a bare
modifier or lock key — even under _Report all keys as escape codes_, where
its CSI-u code still reaches the program, pressing ctrl or shift alone
never snaps the view to the bottom.

A printable key also carries its **unshifted** codepoint and the shifted form
of the same physical key; the engine uses the former as the CSI-u key number
and the latter to fold Shift into the legacy byte for non-letters, to report
the CSI-u shifted alternate (_Report alternate keys_) and the associated text
(_Report associated text_, the character the key would insert). The
host's text-key shortcuts (`Ctrl+Shift+C/V/N`) name the shifted form, so the
app matches the shortcut letter against it.
Under _Report all keys as escape codes_ (`CSI > 8 u`) the backend resolves
and forwards even an unmodified text key (suppressing the matching SDL text
event), so coffer can report it and its modifier keys as key events. Under
_Report event types_ alone it also forwards a text key's **release** — a
release has no text, so coffer reports it as a CSI-u key (`CSI 113;1:3u` for
`q`) — while the press and repeat stay with the SDL text event. The flag
stack itself is coffer's, one per screen: portty asks the engine for the
active flags where the host must know them (text input, key resolution) and
never keeps a copy.

**Terminal reset.** A TUI that enables the kitty keyboard protocol
(`CSI > flags u`) and dies without popping it leaves every `Ctrl`+key encoded as
`CSI 97;5u` and `Enter` dead, so the shell looks like it is echoing escape
codes.

- `Ctrl+Delete` calls `terminal_reset_input_state()` (coffer's
  `cfr_reset_input_state()`): it pops the kitty keyboard stack and clears
  `modifyOtherKeys`, `DECCKM`/`DECKPAM`, mouse reporting and focus reporting.
  The screen and the scrollback survive; bracketed paste is left alone, because
  bash owns it.
- `Ctrl+Shift+F8` calls `terminal_reset()` (coffer's `cfr_reset()`, i.e. RIS):
  the screen, the scrollback and every mode go back to their initial state, and
  `pty_reset_termios()` undoes a program that died in raw mode.
- Both chords are handled in `portty_app_handle_key()` and report what was
  stuck through the notification panel.

The flags are also popped automatically:
`portty_app_check_kb_protocol_owner()`, called from the SDL3 backend after PTY
output, pops the kitty flags when the program that pushed them is gone. On
POSIX that is the terminal's foreground process group (`pty_get_fg_pgrp()`),
with `pty_pgrp_alive()` telling a dead program from a suspended job.
Windows/ConPTY has no process groups, so the check is inert there.

## Rendering

The render step draws one frame when `terminal_needs_redraw()` says so.
`rend_sdl3_draw_terminal()` has three phases:

1. **Populate the atlas.** Walk the visible cells and cache any missing glyph;
   nothing is drawn yet. Room comes from entries the current frame has not
   touched, so a frame that fits needs one pass. Only a full reset of the atlas
   makes the pass restart. Skipped entirely when the cached grid layer (below)
   is still valid — an animation tick re-blits the layer instead of re-walking
   the cells.
2. **Flush staging.** Upload the staged glyph pixels to the GPU texture in one
   batch. The draw pass never inserts a glyph: one cached after this flush would
   sample texels the GPU does not have yet, so a draw-time miss stays blank for
   that frame.
3. **Draw** (`render_scene()`).

**One render path.** `render_scene()` serves every surface: the main view, the
pager overlay, PNG export, and panel content. It clears to the destination's
base colour, draws the cells (glyphs, underline spans, cursor, selection) — or
blits the cached grid layer when the window path supplies one — draws Lottie
layers and sixel/iTerm2/kitty images (kitty `z < 0` behind the text, everything
else on top), composites the panel chrome, and blits the result out with a
single sRGB encode. Cell backgrounds are drawn first from one grow-only texture
with one texel per cell (nearest-scaled), filled into a reusable buffer and
uploaded immediately before the draw; default-background cells stay transparent
so images behind the text show through.

**Cached grid layer.** The text grid (cell backgrounds, glyphs, underline and
strikethrough spans, cursor, selection) is independent of the animated image
layers, so the window path renders it into its own grow-only transparent
`RGBA64_FLOAT` / `SRGB_LINEAR` texture (`grid_target`) and re-blits it each
frame. An animation tick therefore costs one textured blit instead of walking
every cell for backgrounds, glyphs and line decorations. The layer is drawn
source-over into transparency, so its RGB is premultiplied by coverage; the
composite blit uses `SDL_BLENDMODE_BLEND_PREMULTIPLIED` (a straight-alpha blend
would apply coverage twice and darken the text).

Updates are damage-driven. coffer reports grid-content damage and image/overlay
damage on two separate callbacks (`damage` and `image_damage`); the bridge unions
the content rect and exposes it through `terminal_get_damage_rect`, while image
damage only sets `needs_redraw`. Each frame the backend applies that rect with
`rend_sdl3_damage_grid()`, which re-renders the damaged rows and their overhang
margins into the layer: `rend_grid_redraw_ranges()` widens the damaged rows to a
clear range (one row each side) and a draw range (two rows each side); the
atlas is populated for the draw range, the clear band is clipped and filled
transparent, and the visible cells of the draw range are drawn through that
clip. The clip makes the outer rows contribute only the ink that reaches into
the cleared band, so no glyph is blended twice. A grid-affecting UI
change — cursor blink, selection, scroll, resize, scale, font reload, overlay —
unions a full-screen rect (`terminal_mark_dirty` / `rend_sdl3_invalidate_grid`),
rebuilding the whole layer with a plain clear. Image and panel changes mark the
scene only (`terminal_mark_scene_dirty`), so the layer is reused untouched. The
legacy sRGB fallback has no float layer and draws the grid fresh each frame.

**Linear light.** The scene is drawn into a grow-only `RGBA64_FLOAT` /
`SRGB_LINEAR` target (`linear_target`), so glyph coverage blends in linear
light. The last step is one full-window blit onto the sRGB destination
(`blit_linear_to_output`), which does the encode. The renderer falls back to
plain sRGB blending inside `render_scene()` if the target cannot be made, so
gamma correctness is structural, not something each caller has to remember.

**The glyph atlas** is 2048×2048 with shelf packing, FNV-1a lookup and
frame-LRU eviction: entries the current frame has not touched are dropped
oldest first and their regions recycled through a free list. It is keyed on
`(font_data, glyph_id, colour)`, where `font_data` is a stable identity rather
than a face address (the four main styles key on the loaded face and a font
reload empties the atlas; fallback glyphs key on a per-font-path record that
outlives face eviction). Emoji is rasterized at 4× and box-filtered down.

**Coverage.** A candidate face covers a cluster only when its shaped run has no
`.notdef` glyph; if no candidate fully covers, the one with the most drawable
glyphs wins, so a cluster is never blank while any face can draw part of it.

**Fallback routing** is memoised per codepoint by `rend_route_get()` in
`rend_common.c`: one fontconfig query per (codepoint, variant) for the fallback
state's lifetime, caching the covering font's identity and the glyph id (glyph
ids are per font file, so they survive face eviction) and a negative entry when
no installed font covers the codepoint. `rend_cluster_route()` resolves styled →
NORMAL → fontconfig per `(cps, style)`, holding no face pointers outside its own
scope, and fallback faces honour the cell's bold/italic (variable axis, else
synthetic). `rend_fallback_ensure()` runs only when a glyph must be
(re)rasterized, so an atlas hit touches no face and no resolver. The route table
dies with the fallback state: a font reload re-inits it, so a route can never
outlive the identity it points at.

**Held presents.** The linear target keeps the last window scene. If nothing
changed, `rend_sdl3_present_held()` redraws the window from it with one blit
and no scene pass. The `scene_valid` flag says the target still holds the
window scene; `render_scene()` clears it (every use overwrites the target),
`rend_sdl3_draw_terminal()` sets it for the window scene, and the public
mutators that change the scene's inputs (resize, scale, overlay, scroll,
panels, font reload) clear it. The hold is also refused when the output size
differs from the one the scene was drawn at.

**Font reload.** When the window moves to a display with another scale, fonts
are re-rasterized for the new DPI. The atlas must be emptied _before_ the new
faces exist, because the allocator can hand the new face the address of the one
it replaces and a stale entry would answer with the old bitmap. The order is
fallback faces → font faces → atlas → resolver, and a failed reload restores
the previous scale.

## Panels

`PorttyBackend.notify(title, body, level, flags, ttl_ms)` shows the notification
panel. The backend owns the placement and the hide timer, so the app layer only
supplies the text: `portty_app.c` elides it to the grid width, keeping the tail
(the file name, the end of a URL), and the SDL3 backend places it with
`panel_notification_rect()` (`portty_panel.c`) under the reserved id
`PANEL_ID_NOTIFICATION`. It hides on a one-shot event timer
(`TCODE_NOTIFY_HIDE`) that a newer notification restarts. `flags` are panel
decoration flags (for example `PANEL_FLAG_NO_ACCENT`); the notification panel is
always forced to `PANEL_FLAG_NO_CLOSE`.

Panel text is an `EmbeddedTerm`, so panel content is a terminal surface and goes
through the same `render_scene()` path as the grid: chrome and text composite
into the linear frame before the single sRGB encode.

## Images

**Client pixels are device pixels.** Every pixel dimension a client hands the
engine (a sixel raster, kitty `s=`/`v=`, iTerm2 `px` hints) is a device
(physical) pixel, drawn 1:1 — the kitty/foot/wezterm convention. `cfr_img_get()`
returns the raster's own pixels as the display dimensions, so the renderer does
no conversion at all.

Everything the terminal _measures_ back to the client is device pixels too, or
the client's canvas lands upscaled and blurry:

- `TIOCGWINSZ` `ws_xpixel`/`ws_ypixel`: `main.c`'s PTY block and
  `portty_app_handle_resize()` report `cols × cell_w` / `rows × cell_h` of the
  physical cell; 0 means "unmeasured", never a guess.
- coffer answers `CSI 16 t` (cell pixels), `CSI 14 t` (text area), XTSMGRAPHICS
  geometry and the Lottie APC report from `vt->cell_w_px`/`cell_h_px`.
- The one exception is iTerm2's `OSC 1337;ReportCellSize=<h>;<w>;<scale>`,
  which keeps iTerm2's defined unit: the cell in points plus device pixels per
  point. `cfr_px_logical()` survives for that report alone. The invariant is
  `physical(16t) == ReportCellSize(logical) × scale`; `test_pty_winsize` pins
  the winsize report and `test_mouse_scale` pins the scale split, while the
  report itself is checked with a debug script.

When they disagree the same PNG renders at two sizes (`chafa --format=sixel`
versus `--format=kitty|iterm`), or sharp on one and blurry on another.
`display-scale 2` in a debug script reproduces it; at scale 1 the two figures
coincide and hide it.

The behavioral consequence of the convention: an image's native pixels are
device pixels, so on a 2× display a natural-size image covers half the logical
extent a points-sized canvas would. Clients that want a cell-filling image size
their raster to the cell grid, which is the path every protocol supports.

**Minification is the renderer's job, not the sampler's.** SDL's 2D renderer
samples with one fixed 2×2 tap and has no mip levels, so `image_get_texture`
box-reduces a crop by rounded integer factors (`rend_pick_shrink_factors` +
`rend_downscale_rgba16f`, in premultiplied linear light) whenever the destination
box is at most half the crop, and caches the variant per (image, crop, factors).
A reduced texture holds only its crop and is drawn whole; a native texture keeps
the requested source rect.

**Sixel band padding** is the related engine rule: sixel data arrives in 6-row
bands, so the `"Pan;Pad;Ph;Pv` attributes command is what says where the picture
ends. coffer clamps the image to `Ph`/`Pv`; without it every sixel whose height
is not a multiple of 6 is up to 5 px taller than declared, which at a scaled DPI
rounds up to a whole extra text row.

## Animation pacing

A Lottie animation is a stream of frames that must reach the screen at a steady
rate. The goal is that each frame stays on screen for the same number of
display refreshes: 30 fps content on a 60 Hz display is always 2 refreshes, 60
fps is always 1, and 24 fps is the unavoidable 2:3 pattern. portty does not get
there by ticking at the content rate. It makes the display's refresh the clock.

**Principle 1: the frame is a function of time.** coffer anchors an animation
at the first presentation time it sees after it starts playing, resumes, seeks
or changes speed, and then computes

```
position(t) = anchor + (t - anchor_time) × speed × frame_rate
frame       = in_point + floor(position)         (loop: wrap; otherwise clamp and stop)
```

with no state carried between calls. How often the host calls, or how late a
call runs, changes nothing about which frame is chosen. The call is
`cfr_lottie_present(vt, present_us, hold_us)`: the frame about to be drawn
reaches the screen at `present_us` and stays for `hold_us` (one display
period), and the engine evaluates the position at **`present_us + hold_us / 2`**,
the middle of the frame's time on screen.

The middle matters. At 30 fps on a 60 Hz display every frame boundary lands on
a refresh. Sampling on the refresh would put the position exactly on an
integer, where rounding noise decides whether a frame is held for 2 refreshes
or 3. Sampling mid-refresh leaves a quarter frame of margin either way.

**Principle 2: the clock is the display.** While an animation plays in a
visible window, the loop is in _paced mode_ (`sdl3_pace_update()`):

- vsync is turned on (`SDL_SetRenderVSync`), and turned off again afterwards;
- the loop does not wait in `SDL_WaitEvent`; instead it presents **once per
  refresh**, and the present blocks until the next refresh;
- events are still drained every pass, so input is serviced at most one refresh
  late;
- an unchanged frame is presented too, by re-blitting the cached scene (a
  _held present_). This is not optional: a present blocks only while the swap
  queue is full, and a 30 fps animation that presented only on change would
  drain the queue and get no timing information from the present.

A held present costs about 0.08 ms. A full frame costs the scene pass plus the
ThorVG raster, 4.5 ms in a release build.

**`FramePacer`** (`frame_pacer.c`) turns that into sample times. It reads no
clock and links no SDL; every time is passed in as nanoseconds.

```
pacer_begin(now)               → the refresh the next present will occupy
pacer_cost(work)               → budget for preparing a frame
pacer_end(before, after)       → learn from how long the present blocked
```

- **The sample time is a counter, not a measurement.** `pacer_begin()` returns
  the previous value plus exactly one period. Re-deriving "the next refresh"
  from the current time flips between two adjacent refreshes whenever the
  present's return jitters across a grid point (returns jitter by about
  ±0.3 ms), and every flip is a dropped or doubled frame.
- **The period** starts from the display mode (the reported rational, so 59.94 Hz
  is not rounded to 60) and is refined from the interval over a long run of
  presents that returned exactly one period apart, clamped to ±0.5% of nominal.
  A long baseline is stable to about 1e-4, so media time does not slip against
  the display.
- **Compositor stalls.** About 1–4% of presents return a whole refresh late: the
  compositor repeats a frame on screen no matter what the application does.
  The sample time lags by a period each time. Once it lags by more than one
  period plus the frame cost, the pacer skips ahead by whole periods and counts
  a _miss_, which keeps media time on the clock instead of letting it fall
  behind. A miss shows up as one hold of 1 and one of 3 in a per-present
  histogram.
- **Blocked or not.** A present counts as blocked when it took at least a
  quarter period. The pacer is `PACER_PROBING` at first, `PACER_LOCKED` after 4
  blocked presents in a row, and `PACER_FREE` after 8 presents in a row that did
  not block. (The first presents return at once while the swap queue fills,
  which is why giving up takes 8.) `PACER_FREE` is sticky until pacing stops.
  Detection looks at duration, not at the vsync flag: the software renderer on
  Wayland reports vsync off yet blocks on the compositor's frame callback.

**The free-running grid.** In `PACER_FREE` presents do not block, so there is no
display clock to follow. Causes: vsync not honoured, a compositor without frame
callbacks, a headless run. The pacer then makes its own clock: a sequence of
sample times one period apart (about 16.67 ms at 60 Hz) that advances one period
per tick, driven by a periodic event timer (`TCODE_FRAME`). The loop goes back
to `SDL_WaitEvent`. Each tick samples the animation for the next slot of the
grid (with the same mid-slot hold) and marks the screen dirty if the frame
changed; the normal render step presents it.

The grid keeps timing exact on average, because the timer is accurate to
nanoseconds, but nothing ties it to the real display's refresh edges. A frame
committed near an edge can land on either side, so cadence is no better than
before (20–30% off at 30 and 60 fps in measurements). It is a fallback so that
a platform whose presents do not block still gets exact timers and time-correct
sampling. It also uses the period as the hold, not zero: a grid whose period
divides the frame period would otherwise sample exactly on a frame boundary.

**Visibility.** Pacing stops when the window is occluded, minimized or hidden (a
vsynced present on a hidden surface can be throttled) and when the display
changes (the refresh period may differ). Media time keeps running by the clock,
and on return the sampler lands on the right frame with no catch-up burst.

**What is not paced.** An idle terminal, and any terminal without a playing
animation, uses none of this: vsync stays off and there are no wakeups beyond
the cursor blink. A resize clears every animation in the engine, so pacing stops
with it.

**Observing it.** `PORTTY_PACE_TRACE=file` writes one line per present (start
and end time, the sample time, locked or not, the miss count, whether it was a
held present, and the frame each playing animation showed).
`scripts/pace-report.sh file` turns that into a histogram of how many
refreshes each frame stayed. `PORTTY_PACE_FREE=1` forces the free-running
mode. The diagnostics report has a `lottie pacing` row. The `present-held`
script command re-presents the cached scene, for checking that a held frame is
byte-identical to the frame it repeats.

## The coffer boundary

coffer is a separate library; portty bridges it through `TerminalBackend`
(`term_cfr.c`). A rendering symptom is often an engine one: cell width,
grapheme clustering, reflow, scrollback, alt-screen and cursor save/restore
live in coffer, as do the sixel, iTerm2, kitty and Lottie decoders. Glyph
raster, emoji routing, the atlas, box drawing, selection UX and clipboard live
in portty.

- Cell widths are computed by coffer at insertion time. The renderer treats a
  width-0 cell as a continuation.
- Raster images (sixel, iTerm2, kitty) are owned by the engine and fetched per
  frame (`terminal_get_images`). Lottie definitions, placements and frame
  selection are engine-owned too, but portty's `lottie_raster.c` owns their
  vector scenes and pixels. Lottie textures key on `(handle, raster_rev)`, and
  are re-created when the upload format changes (16-bit linear vs 8-bit
  decoded).
- **Client pixels are device pixels.** Raster sizes and cell measurements use
  physical pixels and draw 1:1. The one exception is iTerm2's
  `OSC 1337;ReportCellSize`, whose protocol-defined report is in points and
  carries the scale separately.
- The engine's cell-width contract is declared to child processes as
  `PORTTY_WIDTH=uts51` (and `PORTTY=1`).
- A heap allocator (`heap_harden.c`) wraps coffer's allocator with a magic
  value, a canary, poison-on-free and a backtrace ring. It is on in debug and
  sanitizer builds; a canary mismatch calls `PORTTY_BUG_ABORT`, which dumps the
  heap statistics and registered state and aborts.

## Clipboard reads

coffer implements the OSC 5522 read-side wire protocol (capability probe, mode, request parsing, chunked replies, paste events); portty owns the data and the consent policy. The path:

- `term_cfr.c` installs coffer's four clipboard callbacks (`clipboard_read_allowed`, `clipboard_mimes`, `clipboard_data`, `clipboard_free`) only when the app sets `TerminalClipboardReadOps` through `terminal_set_clipboard_read()`; one callback builder keeps the rest of `CfrCallbacks` intact, and `NULL` ops uninstall the feature. Four thunks forward to the ops: `allowed` to the policy, `mimes`/`data`/`release` to the backend.
- `portty_app.c` owns the `PorttyClipPolicy` (`clip_policy.c`), initialized from `clipboard_read` with `os_monotonic_ms()` and `os_random_bytes()`. `paste` allows type lists always and data only with the current unexpired one-time password (constant-time compare, single use); `always` allows everything; `off` never installs the ops. `portty_app_install_clipboard_read()` runs from `main.c` for the primary terminal only; the pager/panel embedded terminals never install it, so only the primary terminal answers reads.
- `PorttyBackend` supplies the data: SDL3's clipboard MIME list (printable ASCII types, deduplicated) and data, primary selection as text, a 16 MiB per-type cap in `clipboard_data` (refused types are simply skipped), and `clipboard_release` for both. `portty_app_paste_clipboard()` is the consent point: with the policy not `off` and paste events active, it issues the password, calls `terminal_clipboard_paste_event()`, releases a selection pause like the text path, and falls back to the normal text paste with the password revoked if the event cannot be delivered. On that fallback, when the clipboard holds no text but carries a `text/uri-list` (or GNOME's `x-special/gnome-copied-files`), it parses the local file URIs with `uri_list_parse()` and sends the paths through `portty_app_handle_drop()`'s shell-quoted drop path. Otherwise, when its MIME list includes `image/*`, it sends an empty bracketed paste (`terminal_start_paste()` + `terminal_end_paste()`) if bracketed paste is enabled; otherwise it sends nothing.
- **Pasted payloads carry no terminal controls.** Every paste source (clipboard text, file drop, dropped text) goes through `app_send_paste()`, which calls `paste_sanitize()` (`paste_sanitize.c`) before writing to the PTY: C0 controls except tab/CR/LF, DEL, and the C1 controls are removed (UTF-8 aware, so valid multibyte text survives). The payload can therefore never carry its own bracketed-paste end marker (`ESC[201~`) and split the paste into typed input.
- **Primary-selection paste.** Middle-click in the grid reads the primary selection through `clipboard_data("text/plain;charset=utf-8", primary=true)` (SDL3: `SDL_GetPrimarySelectionText()`), normalizes line endings and sends it through `app_send_paste()`. It does not fall back to the clipboard; an empty primary selection pastes nothing. While mouse tracking is active (and Shift is not held) the click is forwarded to the child as mouse input instead.
- **Main-thread rule.** PTY output reaches `terminal_process_input()` on the main thread, and coffer's callbacks run synchronously inside that parse. SDL's clipboard calls require the main thread, so the whole path stays there; nothing here is called from the PTY reader thread.
- **Output-write caveat.** coffer sends replies through the `output` callback (`portty_app_term_output_to_pty` → `pty_write`, a blocking loop). Replies are chunked at 4096 raw bytes, but a large transfer is still megabytes written from inside a parse call; if the child blocked writing its own output while portty blocked writing the reply, neither would progress. `test-clipboard-read.sh` stresses an 8 MiB transfer in both directions to catch that; if it ever hangs, the fix is a bounded output queue drained by the event loop rather than writing synchronously from the parse.
- OSC 52 read queries are still refused in `term_cfr.c`'s `cb_osc`; only OSC 5522 reads are answered, and only per `clipboard_read`.

## Cell widths

Cell width belongs to the engine, and the rules are enforced for every
emoji/symbol cluster:

1. **Colour preferred.** When a colour glyph exists in the primary or a
   fallback font, use it. Independent of VS16.
2. **Ambiguous width is 1 cell.** Ambiguous-width symbols (⚠ U+26A0) render in
   one cell regardless of font style.
3. **VS16 forces 2 cells.** U+FE0F after an emoji-presentation base makes the
   cell 2 columns.
4. **VS15 narrows to 1 cell** when UTS #51 defines a text glyph for the base
   (coffer's `TEXT_PRES` table — ⚡ U+26A1 narrows; a CJK ideograph or 😀
   U+1F600 does not). Routing is unaffected: the colour emoji font is still
   used when it has the glyph, so the bolt is drawn small in a 1-cell slot.

Rules 2–4 are the engine's cell-width contract, declared to every child process
as `PORTTY_WIDTH=uts51` (plus the identity marker `PORTTY=1`) by `pty.c` and
`pty_w32.c`, from one constant (`PORTTY_WIDTH_CONTRACT` in `common.h`). A TUI
can follow the contract instead of maintaining a terminal-name list, and an
engine change moves the declaration and the behaviour together.
`TERM_PROGRAM=ghostty` is unrelated: it exists only so third-party
keyboard-protocol allowlists opt in.

The renderer walks a row in plain column order through `TerminalRowIter` and
increments by `cell.width`; there is no peek-ahead and no shift-versus-absorb
decision. `rend_sdl3.c` does no VS16 detection of its own.

## Emoji, symbol and Nerd Font rendering

The width rules are in [Cell widths](#cell-widths); this section is how the
renderer draws the glyphs those rules place.

portty's renderer deliberately breaks the Unicode rule that VS15 (text presentation selector) forces text-only rendering. The guiding principle is **beauty over spec**: if the color emoji font has a glyph for a codepoint, portty prefers it — even when VS15 is present. VS15 only narrows the cell width to 1 column; it does not block access to the color emoji font. This is the same treatment already given to ambiguous-width symbols: they route to the color emoji font (if it carries the glyph) at 1-cell width. VS15 is just the explicit form of that.

**Coverage-aware emoji selection.** A codepoint routes to the color emoji font whenever the emoji font carries the glyph, regardless of VS15. Regional indicators are always emoji. When VS15 (U+FE0E) is present, the cell width is 1 column whenever UTS #51 defines a text glyph for the base (coffer's `CFR_TEXT_PRES` table — ⚡ U+26A1 narrows, a CJK ideograph or 😀 U+1F600 does not, having no narrow form), and routing to the color emoji font still happens if the glyph is available. Plain text-default emoji codepoints (Dingbats, Misc Symbols) without VS16 stay on the text font when the emoji font lacks the glyph — they are not silently downgraded to a missing-emoji glyph or routed through the emoji path only to fall back after shaping fails.

**Symbol-class glyphs preserve font design.** Dingbats, Misc Symbols, Misc Technical, Geometric Shapes, Supplemental Arrows-B, and Misc Symbols & Arrows rendered through a text font keep their natural design width and are centered horizontally in the cell (FreeType's left bearing is intentionally discarded because mono fonts often calibrate it to an oversized advance — e.g. Noto Sans Mono ✶ has advance 1.2×em with the ink centered in that wider advance). They sit on the typographic baseline vertically. No downscale is applied: portty never resamples non-emoji glyphs, which would visibly destroy crispness. Horizontal overhang into neighbor cells is allowed and handled cleanly by the two-pass draw (every background and the cursor first, then glyphs and line decorations); vertical overhang into the row below is carried across a partial grid-layer redraw by its clear and draw margins.

**ZWJ sequences the font can't compose.** A cluster that shapes to more than one glyph — an emoji ZWJ sequence the emoji font has no ligature for, such as 🐦‍⬛ on a font predating Emoji 15.0 — has its components laid out across the cells the cluster occupies instead of being drawn glyph-on-glyph. Each component gets an advance-proportional slot and a whole-cell raster budget, and the ZWJ's own zero-advance placeholder is dropped. Composed sequences (one glyph) and baseline-anchored text runs are untouched: the latter already honor HarfBuzz's own x positions. See `rend_layout_shaped_run`.

**Nerd Fonts render inline as icon-class text glyphs.** NF codepoints live in the BMP Private Use Area and Supplementary PUA (U+E000–U+F8FF, U+F0000–U+FFFFD, U+100000–U+10FFFD). NF glyphs are sized like text — the font's outline data renders them at native cap-height, the same as a letter `A`. They take the plain text rendering path: no downscale, no min-fit clamp, FreeType's `bitmap_left` honored on the typographic baseline, horizontal overhang into neighbor cells absorbed by the two-pass draw (backgrounds and cursor across the band first, then glyphs and line decorations). Nerd Fonts v2 codepoints in U+F900–U+FAFF are translated to their v3 SPUA equivalents before shaping. Note the cell-width difference: coffer classifies the v2 range U+F900–U+FAFF as double-width (CJK Compatibility Ideographs), so a v2 codepoint occupies 2 cells in the grid, while the v3 SPUA range is ambiguous-width and occupies 1 cell by default (2 only with `ambiguous_wide`). The translation happens in the renderer after coffer has already assigned the cell width, so a v2 codepoint keeps its 2-cell slot even though the translated v3 glyph renders at 1-cell metrics. The icons are color-modulated by the foreground SGR color (NF glyphs are plain outlines, not COLR color emoji), unlike pre-modulated emoji.

**Renderer policy lives in `rend_common`.** The decisions above (emoji coverage routing, downscale gating, NF v2→v3, symbol-class horizontal centering) are factored into shared helpers — `rend_resolve_cell_style`, `rend_plan_glyph`, `rend_apply_glyph_layout`, `rend_layout_shaped_run`, plus `rend_downscale_bitmap`. The renderer (`rend_sdl3.c`) uses these and diverges from them only in atlas insertion and final placement. The invariant these helpers enforce: only the color-emoji pipeline ever resamples; everything else renders at FreeType's native metrics so crispness is preserved.

## Scales and coordinates

There are two scales, and mixing them is the classic bug here:

- **`window_scale`** is the compositor's scale for the window. Mouse and window
  coordinates convert with it and nothing else.
- **`content_scale`** is `window_scale × user_scale`. It sizes fonts and
  therefore cells, and nothing else.

A cell hit is `logical_mouse × window_scale / (base_cell × content_scale)`.
Using `content_scale` in the numerator cancels under `--dpi-scale` and puts the
selection in the wrong place.

Rows come in three spaces: **display rows** (0 is the top visible row),
**unified rows** (negative is scrollback, non-negative is the visible area; -1
is the newest scrollback line) and the **scrollback index** (0 is the newest,
counting up to older). Mouse, cursor and selection coordinates share a single
column space: `vt_col == vis_col` always, and
`terminal_vt_col_to_vis_col()`/`terminal_vis_col_to_vt_col()` are identity
wrappers kept only for caller compatibility.

## Debug scripts and tests

**Debug scripts** (`portty -S FILE`) run headless, scriptable scenarios: send
input, wait for output, assert on the buffer, move the mouse, resize, change the
display scale, and capture the presented frame (`screendump`), an offscreen
render (`renderdump`) or a recording. The engine, parser and core commands live
in coffer; `portty_script.c` adds the UI commands. They are the fastest way to
reproduce rendering, GPU and timing bugs, because the unit tests cannot see
compositing. Two things to remember when writing one: `send` does not append a
newline (use `sendln`), and `wait-for TEXT` also matches the echoed command
line, so put the marker text together at the shell (`echo ZZLOA''DED`).

The clipboard test seam (`clipboard-set`, `clipboard-image`,
`clipboard-clear`, `paste`) drives the system clipboard and the real paste
action headlessly, so a script can prove clipboard delivery without a
display clipboard.

**Tests** are small C programs under `tests/` with a custom assertion header
(`test_helpers.h`) and stubs that isolate a unit from SDL and the terminal
(`sdl_stubs.c`, `term_stubs.c`). They compile the sources they test directly
from `src/`. Modules written to be testable without a GPU are kept free of SDL
on purpose:

| Module                   | Test                               | What it checks                                               |
| ------------------------ | ---------------------------------- | ------------------------------------------------------------ |
| `timer.c`                | `test_timer`                       | epochs, stale events, one-shots, the deadline grid           |
| `frame_pacer.c`          | `test_frame_pacer`                 | cadence against a simulated display, modes, stalls           |
| `present_hold.c`         | `test_present_hold`                | settle fallback until sync is seen, flood spacing, sync hold |
| `portty_pace_trace.c`    | `test_pace_trace`                  | trace format and file round trip                             |
| `scripts/pace-report.sh` | `test-pace-report.sh`              | the hold histogram on hand-built traces                      |
| Lottie bridge            | `test_lottie`, `test_lottie_cache` | APC to placements; sampling by presentation time             |
| `lottie_raster.c`        | `test_lottie_raster`               | CPU frames, sink buffers, seek, resize, teardown             |
| Lottie scene             | `test-lottie-render.sh`            | exact raster extent and color, display migration             |
| script parser            | `test_debug_script`                | extension commands against a fake host                       |

Run the suite with `make check` from a build directory. Anything that depends
on compositing or on a real display's timing is checked with a debug script and
the pace trace, not a unit test.

## Invariants worth knowing

- **One main thread owns all state.** Other threads only post events.
  `SDL_PushEvent` is the one call they make.
- **A timer event is a hint, not a fact.** It may be stale; `timer_dispatch()`
  decides.
- **`render_scene()` is the only way to draw a terminal surface**, and every use
  of it invalidates the held scene.
- **The cached grid layer is premultiplied.** It is rendered source-over into
  transparency and composited with `SDL_BLENDMODE_BLEND_PREMULTIPLIED`; a
  straight-alpha blit darkens the text. Only grid-affecting changes invalidate
  it — animation damage does not.
- **The draw pass never inserts into the atlas.** A miss stays blank for a
  frame rather than sampling a texel that was never uploaded.
- **The atlas is emptied before a font reload creates new faces.**
- **The pacer's sample time is a counter.** Do not recompute it from the clock.
- **Mouse uses `window_scale`; cells use `content_scale`.**
- **A hold never replaces a full draw when anything changed.** `needs_redraw`
  wins, then `scene_valid` and the output size are checked.
- **Selection state lives on `TerminalBackend`**, not in a backend's private
  data: selection is platform-agnostic and shared by every terminal backend.
- **A spawned child starts with default SIGPIPE/SIGXFSZ.** The pair arrives
  ignored (the service manager ignores SIGPIPE, SDL3 ignores SIGXFSZ at init)
  and `SIG_IGN` survives `execve`; bash restores the inherited ignore in every
  command it execs, so without the reset in `pty.c` (and the `os_compat`
  helpers) a shell pipeline like `grep | head` reports write errors where
  dying quietly is the convention.
- **Every font path produces RGBA.** Monochrome coverage, COLR v1 and bitmap
  rasterization all end in RGBA pixels.
- **The linear-light target is grow-only.** It never shrinks, which avoids the
  NVK (NVIDIA Vulkan) driver's crashes on frequent render-target resizes.
- **Comments and docs describe current behaviour.** History belongs in the git
  log.
