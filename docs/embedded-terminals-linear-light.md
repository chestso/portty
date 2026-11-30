# Embedded Terminals and Ubiquitous Linear Light

> **Status: implemented.** This design has shipped: `EmbeddedTerm`
> (`src/embedded_term.{c,h}`) is the shared substrate for the pager overlay and
> notification panels; `render_scene()` in `rend_sdl3.c` is the single
> gamma-correct render path for every `TerminalBackend` destination (main
> frame, pager overlay, PNG export, panel content), with the panel chrome layer
> composited into the linear frame before the single blit-out. This document
> retains the motivation, the non-goal (panels and pager stay separate
> components on a shared substrate) and the sequencing rationale.

## Motivation

Two bugs and one near-miss, all with the same root cause:

1. **Panel text renders thin** (`BUGS.md`). `build_panel_terminal()` renders
   glyph coverage directly into an sRGB `SDL_PIXELFORMAT_RGBA32` target,
   bypassing the linear-light compositing path the main view and PNG export
   use. Coverage alpha blends gamma-incorrectly (a 50% stem reads ~128 instead
   of ~188 — the exact delta `linear_blend_selfcheck()` measures).
2. **Panel textures never resize.** The reuse condition in
   `build_panel_terminal()` is always false (the comma operator discards the
   size check), so the link-hint panel keeps a stale-size texture across hovers
   of different-length URLs.
3. **Panel chrome composites in sRGB.** The background rect, accent stripe,
   and anti-aliased close "×" are drawn over the _encoded_ frame, after the
   linear target's blit-out — so even with (1) fixed, panel edges blend
   gamma-incorrectly against the terminal.

The root cause is structural: linear-light is a **convention** ("callers
should route through `draw_scene_linear()`") and conventions rot. Panels
duplicated the render pipeline by hand and missed it.

## Current state

There are three places that render a `TerminalBackend`, and they have drifted:

| Caller                                 | Path                                       | Gamma  | Resize-correct |
| -------------------------------------- | ------------------------------------------ | ------ | -------------- |
| Main frame (`rend_sdl3_draw_terminal`) | `draw_scene_linear()`                      | linear | n/a            |
| PNG export (`rend_sdl3_render_to_png`) | `draw_scene_linear()`                      | linear | n/a            |
| Panels (`build_panel_terminal`)        | hand-rolled clear + `render_visible_cells` | sRGB   | broken         |

The pager overlay is the one embedded terminal that gets both right — but by
riding `set_overlay` into the main frame path, not by sharing code with panels.
Underneath, the pager and panels duplicate the same mechanical substrate:

- create a `CFR_CONFIG_DEFAULTS`-derived terminal via `term_cfr_new`,
- size it to `cols × rows` with the host cell metrics,
- feed it an ANSI string (`feed_text` in `pager.c`, `rend_sdl3_panel_build_ansi`
  - `terminal_process_input` in `rend_sdl3.c`),
- flush damage, recreate on dimension mismatch, destroy.

That substrate exists twice and will exist a third time with any future
overlay.

## Non-goal: merging panels and pager

Panels and the pager look like twins ("a coffer terminal without a PTY") but
are built on the same substrate for opposite purposes:

|                   | Pager                                                                                   | Panels                                                                              |
| ----------------- | --------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------- |
| Identity          | A **view mode** — full-screen overlay, input routed to it modally, PTY paused behind it | **UI chrome** — floating rects composited over the frame, input is hit-testing only |
| Geometry          | Full-screen; renderer draws it as _the_ scene via `set_overlay`                         | Positioned sub-rects with own offscreen targets                                     |
| Content lifecycle | Retains the document, rebuilds on resize, pages through scrollback                      | Rebuilt from a small ANSI string when dirty                                         |

Merging them produces one struct that is "modal with input routing and PTY
pause" or "floating toast" depending on flags — a union type, which is worse
than two types plus a shared core. The pager's modal contract (the host must
not forward consumed events; the PTY pauses across the session) is precisely
what panels must never be able to reach.

**Unify at the substrate and at the render path, not at the component.**

## Design

```
EmbeddedTerm (new, small)      — owns a TerminalBackend: create/resize/destroy/feed-ANSI
    ├── Pager's overlay        — plus modal input, scroll, link resolution, PTY pause
    └── PanelRender per slot   — plus placement, chrome, dirty tracking

rend_sdl3_render_scene (new)  — the ONLY sanctioned render path for a
                                TerminalBackend; always gamma-correct
```

### 1. `EmbeddedTerm` — the shared substrate (`embedded_term.{c,h}`)

A small owner of a heap `TerminalBackend` created via `term_cfr_new`:

```c
typedef struct
{
    TerminalBackend *term; // NULL when torn down
    int cols, rows;        // current grid size (single source of truth)
} EmbeddedTerm;

// Create/resize/destroy. ensure() recreates the terminal when the requested
// dimensions differ from the current ones — one correct size check instead of
// the pager's rebuild path plus the panel's broken one.
bool embedded_term_init(EmbeddedTerm *et, int cols, int rows, int cell_w, int cell_h);
bool embedded_term_ensure(EmbeddedTerm *et, int cols, int rows, int cell_w, int cell_h);
void embedded_term_destroy(EmbeddedTerm *et);

// Feed ANSI text (LF→CRLF normalisation, as pager.c's feed_text does today).
void embedded_term_feed(EmbeddedTerm *et, const char *ansi);
```

- `term_cfr_new` is already the right primitive: it yields a fresh, independent
  coffer-backed terminal, heap-allocated, freed with `terminal_destroy()` +
  `free()`. `EmbeddedTerm` is a thin, ~100-line owner on top — not a widget
  layer. Panels are its only two consumers; abstraction stops there.
- The pager's scrollback sizing (`terminal_set_scrollback_size(t, lines + rows + 16)`,
  computed from the retained document) stays in `pager.c` — it is pager policy,
  not substrate.
- **Payoff:** panels inherit the pager's resize correctness for free. The
  always-false texture check disappears because `PanelRender` (below) carries
  one size check for both the terminal and the texture.

### 2. `rend_sdl3_render_scene()` — one render path, ubiquitous linear light

Today `draw_scene_linear()` renders the scene into the shared grow-only
`RGBA64_FLOAT` / `SDL_COLORSPACE_SRGB_LINEAR` target and blits the used region
back out. Generalize it into the only sanctioned way to draw a
`TerminalBackend` to any destination:

```c
// Render `term`'s visible grid to `dst` (window target when dst == NULL),
// gamma-correct: scene is composited in linear light and sRGB-encoded once,
// at blit-out. Falls back to direct sRGB drawing only when the float
// target is unavailable (non-gpu/vulkan backends) — same policy as today.
void rend_sdl3_render_scene(RendererSdl3Data *data, TerminalBackend *term,
                            int rows, int cols, bool cursor_visible,
                            bool with_sixel, int scroll_offset,
                            SDL_Texture *dst, const SDL_FRect *dst_rect);
```

- `draw_scene_linear()` becomes a thin wrapper (main frame: `dst == NULL`,
  full window region); PNG export passes its offscreen target.
- `render_visible_cells(draw = true)` becomes reachable **only** from inside
  `rend_sdl3_render_scene`. The no-draw pass (`populate_atlas`) stays separate
  for atlas warming. Then a fourth sRGB path is physically impossible to add
  by accident — the property is structural, not conventional.
- The grow-only `linear_target` is reused as the intermediate for every
  destination. It is window-sized and allocated by the time panels build
  (they build after the main frame's `draw_scene_linear` in the draw pass), and
  each use overwrites the top-left region already consumed by that frame's
  blit-out. NVK guard (`SDL_FlushRenderer` around target switches) applies to
  every switch, as in the current `draw_scene_linear()`.

### 3. Panels composite into the linear frame

Panels stop being pre-baked sRGB textures blitted over the encoded frame.
Instead:

1. **Per-slot float target.** `PanelRender` owns an
   `RGBA64_FLOAT` / `SDL_COLORSPACE_SRGB_LINEAR` texture, panel-sized (a few
   cells across — the 8 bytes/px cost is trivial):

   ```c
   typedef struct
   {
       EmbeddedTerm et;   // embedded terminal: the panel's content
       SDL_Texture *tex;  // linear float target; NULL when unset
       int w, h;          // pixel size of tex (single source of truth)
   } PanelRender;
   ```

   One lifecycle function `panel_render_ensure(...)` recreates whatever
   mismatches (terminal _and_ texture), replacing both the broken comma-
   operator check and the separate texture-creation branch. `panel_free_slot`
   and `panels_free_all` collapse into its destructor.

2. **Content** is built through the same scene path: populate the atlas, render
   the panel terminal into the top-left `w × h` region of the _shared_
   `linear_target`, then copy that region into the panel's float texture — the
   identical round trip the main frame does. Content linearizes, blends, and
   re-encodes once.

3. **Chrome and panels draw before the blit-out.** During the frame, after
   `render_visible_cells` for the main/overlay scene, and before
   `draw_scene_linear`'s final blit: panel background rects, accent stripes,
   panel float textures, and the close "×" are drawn **into the linear
   target**. Draw colors (bg rect, accent, close tint) are linearized by SDL
   on this path; the close "×" carries white coverage in alpha, and white is
   the one color where sRGB == linear RGB, so it needs no texel decode; the
   panel content textures are linear-to-linear copies, which are exact.
   One blit-out encodes everything once.

   The result is one composited linear scene per frame and one sRGB encode at
   present. No per-surface gamma decisions remain anywhere.

### 4. ANSI builder cleanup (same function family, unrelated to gamma)

`rend_sdl3_panel_build_ansi()` uses a `static char buf[2048]` (not reentrant)
with truncation checks tacked on per-`snprintf`. Replace with a heap buffer
sized by `strlen(title) + strlen(body) + overhead` — kills both.

## What stays as-is

- `portty_panel.c` (layout/state) — correctly backend-agnostic today; no
  cross-backend panel render spec.
- Per-panel damage tracking — `ps->dirty` plus the atlas-eviction rebuild is
  adequate for toasts.
- The pager's modal contract, input handlers, PTY pause, document retention —
  `Pager` keeps its identity; only its terminal creation/resize/teardown moves
  into `EmbeddedTerm`.
- The ANSI-string content model — driving the engine via input is a legitimate
  way to feed an engine whose API is input-oriented.

## Sequencing

1. Extract `rend_sdl3_render_scene` from `draw_scene_linear`; route the main
   frame and PNG export through it (no behavior change; the panel bug is not
   fixed yet — panels still draw direct-sRGB until step 2).
2. Introduce `EmbeddedTerm`; migrate the pager (`overlay_build`/`overlay_teardown`/
   `pager_resize`) and panels (`build_panel_terminal`'s terminal half) onto it.
3. `PanelRender` per slot: float targets, unified size check (fixes the resize
   bug), content built via `rend_sdl3_render_scene`; move panel + chrome
   compositing inside the linear pass before the blit-out.
4. ANSI builder cleanup.

Steps 1–3 are the architecture. Steps may land independently; each leaves the
tree building and passing `make check`.

## Why no self-check / runtime tripwire

Gamma correctness is guarded **structurally**, not by verification after the
fact. `render_visible_cells(draw = true)` is unreachable outside
`rend_sdl3_render_scene()`, so there is no code path through which a surface
can composite gamma-incorrectly except the sanctioned one — the sRGB fallback
exists only inside the scene function, selected once by `linear_ok`. A runtime
canary (reading back a 50%-coverage midtone after the first panel build) would
only re-test a property the structure already guarantees, and would still be
blind in practice: it runs under `-v` on one machine's driver, while the CPU
test suite cannot see GPU compositing either way. Making the unified path the
only path _is_ the fix; the `diag` `linear-light` field already reports whether
the linear target is active, which is the only externally observable variable
left.
