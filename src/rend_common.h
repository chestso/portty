/*
 * portty — GPU-agnostic renderer helper interface
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef REND_COMMON_H
#define REND_COMMON_H

#include <stdbool.h>
#include <stdint.h>

// Underline style values (matches terminal cell attr.underline)
typedef enum
{
    UNDERLINE_NONE = 0,
    UNDERLINE_SINGLE = 1,
    UNDERLINE_DOUBLE = 2,
    UNDERLINE_CURLY = 3,
    UNDERLINE_DOTTED = 4,
    UNDERLINE_DASHED = 5
} UnderlineStyle;

// Cursor shape values (matches TerminalCursorShape / xterm DECSCUSR)
typedef enum
{
    CURSOR_SHAPE_BLOCK = 0,
    CURSOR_SHAPE_UNDERLINE = 1,
    CURSOR_SHAPE_BAR = 2
} RendCursorShape;

// Cursor shape geometry within the cursor's cell box, in pixels.
typedef struct
{
    int x, y, w, h;
} RendCursorRect;

// Where the cursor shape sits inside its cell box (the box spans the
// cursor's full cell width, so a wide cluster's bar/underline still
// covers both cells). Block fills the box, underline is a band along
// the bottom edge, bar is a column along the left edge; thin bands are
// 1/8 of the cell dimension, minimum 2 px.
RendCursorRect rend_cursor_shape_rect(RendCursorShape shape, int cell_w,
                                      int cell_h);

// Unicode codepoint constants used by emoji routing
#define UNICODE_VARIATION_SELECTOR_15 0xFE0E
#define UNICODE_VARIATION_SELECTOR_16 0xFE0F

// Emoji detection functions (moved from the former unicode module)
bool is_emoji_presentation(uint32_t cp);
bool is_regional_indicator(uint32_t cp);

// sRGB transfer function, single-sourced here for every CPU-side color-space
// conversion in the renderer (the color-glyph atlas linearize LUT and the
// notification/link-hint panel glyph blend). The standard sRGB EOTF/OETF.
float rend_srgb_to_linear(uint8_t v);
uint8_t rend_linear_to_srgb(float lin);

// Decode RGBA8 sRGB pixels to RGBA64 linear (`dst` is w*h*8 bytes, 16-bit
// channels). Used for sixel/image textures on the linear-light path so they
// round-trip correctly through the SRGB_LINEAR render target. Alpha is
// preserved unchanged.
//
// The destination channels are 16-bit on purpose: the linear encoding
// compresses the darks, so a linear value held in 8 bits collapses sRGB
// 13..17 into a single level and turns a dark gradient into bands. Sixteen
// bits resolve every 8-bit sRGB level exactly.
void rend_linearize_rgba64(const uint8_t *src, uint8_t *dst, int w, int h);

// Decode RGBA8 sRGB pixels to RGBA16F linear (`dst` is w*h*8 bytes). This is
// the GPU renderer's native upload format: a texture re-uploaded every frame
// (a playing Lottie) skips SDL's software RGBA64-to-float conversion. The
// half-float mantissa still resolves the dark levels that 8-bit linear would
// band.
void rend_linearize_rgba16f(const uint8_t *src, uint8_t *dst, int w, int h);

// The exact linear values the RGBA16F upload carries for every 8-bit sRGB
// level (`rgb`) and every alpha level (`alpha`), widened back to float. A GPU
// shader looks these up to decode an 8-bit sRGB texture into the linear-light
// target, so that upload composites exactly as rend_linearize_rgba16f()
// does — the half-float rounding is part of the value.
void rend_linear_upload_lut(float rgb[256], float alpha[256]);

// Nerd Fonts v2 -> v3 codepoint translation. Returns the v3 equivalent if
// `cp` is in the legacy U+F900-U+FAFF range, otherwise returns `cp` unchanged.
uint32_t rend_nf_translate_codepoint(uint32_t cp);

// Convert a display row to a unified row. Scrollback rows are negative:
// -1 is the most recent scrollback line. `scroll_offset` is the renderer's
// current scroll position (0 = no scrollback visible).
int rend_display_row_to_unified(int scroll_offset, int display_row);

// Inverse mapping for live-screen rows: given a row on the live screen,
// return the display row it currently occupies when the viewport is
// scrolled `scroll_offset` lines back (live content is pushed down by
// `scroll_offset` rows), or -1 for negative `live_row`. Bound-check the
// result against the display height in the caller.
int rend_live_row_to_display_row(int scroll_offset, int live_row);

// Map an accumulated grid-content damage rect (inclusive start/end rows) to
// the half-open row range [*row_begin, *row_end) a cached-grid rebuild has to
// re-render. Rows outside the viewport are dropped and the INT_MAX "to the
// edge" bound a full-screen damage mark uses is clamped, not incremented: an
// empty range (row_begin == row_end) means nothing visible was damaged.
void rend_grid_damage_rows(int top, int bottom, int display_rows,
                           int *row_begin, int *row_end);

// Widen a half-open damaged row range [first, end) into the two ranges a
// partial cached-grid rebuild uses: the rows to clear and the rows to draw.
// Clearing takes one row of margin on each side and drawing two, so glyph ink
// overhanging into a cleared row is redrawn while the outer rows contribute
// only their overhang through the clip. Both ranges are clamped to
// [0, display_rows); an empty damaged range yields two empty ranges.
void rend_grid_redraw_ranges(int first, int end, int display_rows,
                             int *clear_begin, int *clear_end,
                             int *draw_begin, int *draw_end);

// Clamp a pixel coordinate into the viewport. Helper for selection drag.
void rend_clamp_pixel_to_viewport(int *px, int *py, int viewport_w, int viewport_h);

// =============================================================================
// Coordinate spaces and scale factors — HiDPI scaling
// =============================================================================
//
// portty uses two coordinate spaces:
//
// LOGICAL (from terminal engine/coffer):
//   - sixel.width_px, sixel.height_px: unscaled pixel dimensions
//   - LottieFrame.w, LottieFrame.h: exact device-pixel raster dimensions
//   - Terminal column/row positions: always logical
//   - Font metrics: unscaled
//
// PHYSICAL (backend-internal):
//   - Window/framebuffer dimensions
//   - cell_w, cell_h: scaled by content_scale during font load
//   - Mouse coordinates: converted from SDL logical points to physical px
//   - All rendering coordinates
//
// There are THREE distinct scale factors. Mixing them is the classic HiDPI
// bug; each one has a single legal purpose:
//
//   window_scale  — the compositor's scale for this window
//                   (SDL_GetWindowDisplayScale). SDL reports window sizes
//                   and ALL input coordinates (mouse, wheel) in logical
//                   points; converting those to/from physical pixels MUST
//                   use window_scale and nothing else.
//
//   user_scale    — the --dpi-scale CLI flag. Never used directly; it is
//                   only an input to content_scale.
//
//   content_scale — window_scale × user_scale. Used ONLY for font
//                   rasterization DPI and cell metrics (cell_w, cell_h).
//                   It is NOT a coordinate conversion factor: cells happen
//                   to be sized by it, but SDL coordinate math must never
//                   touch it.
//
// The invariant that keeps mouse hit-testing correct:
//
//   cell hit = logical_mouse × window_scale / (base_cell × content_scale)
//
// Using content_scale in place of window_scale in the numerator cancels
// the user_scale in the denominator only when user_scale == 1; any other
// value shifts every mouse hit by that factor. See tests/test_mouse_scale.c.
//
// Use the conversion helpers consistently throughout all backends.

static inline int logical_to_physical(int logical, float scale)
{
    return (int)(logical * scale + 0.5f);
}

static inline int physical_to_logical(int physical, float scale)
{
    return (int)(physical / scale + 0.5f);
}

static inline float logical_to_physical_f(float logical, float scale)
{
    return logical * scale;
}

// Two content scales count as the same when they differ by less than this.
// A compositor's reported scale jitters by a fraction of a percent, and
// re-rasterizing every font for that is wasted work.
#define REND_CONTENT_SCALE_EPSILON 0.01f

// Whether a content-scale change is big enough to move the cell metrics.
// The fonts are rasterized for the content scale, so this decides whether
// a scale change needs a font reload.
bool rend_content_scale_changed(float old_scale, float new_scale);

// Convert an SDL input coordinate (mouse/wheel, in window logical points)
// to a physical pixel coordinate for the renderer's coordinate space.
// `window_scale` is the compositor scale (SDL_GetWindowDisplayScale), NOT
// content_scale — see the scale contract above.
static inline float mouse_logical_to_px(float logical, float window_scale)
{
    return logical * (window_scale > 0.0f ? window_scale : 1.0f);
}

// =============================================================================
// Glyph atlas packing — GPU-agnostic
// =============================================================================
//
// Used by the SDL3 backend. The packing algorithm (shelf-based
// bin packing, hash table, eviction) is pure integer math. Only the texture
// upload path differs between backends (SDL_Texture vs sg_image).
//
// Each backend embeds a RendAtlas struct inside its own atlas struct and
// calls these functions for packing/lookup. The backend implements only
// init (create GPU texture), flush (upload dirty staging buffer to GPU),
// and destroy (free GPU texture).

#include "font.h"

// Downscale a glyph bitmap to fit within max_w × max_h using area-averaging.
// The bitmap is scaled by the smaller ratio to preserve aspect. Returns a
// new GlyphBitmap (caller frees pixels + struct), or NULL if no scaling was
// needed or on allocation failure.
GlyphBitmap *rend_downscale_bitmap(GlyphBitmap *src, int max_w, int max_h);

// Downscale an RGBA8 image region by integer factors (kx, ky) with an exact
// box (area) average in premultiplied alpha, so transparent edges do not
// bleed and the result matches what an ideal low-pass would produce.
//
// This is the image analogue of rend_downscale_bitmap, and it exists for the
// same reason: a GPU sampler takes a 2x2 tap, so minifying a detailed image
// by more than ~2x through the sampler alone aliases badly (fine stripes
// break into moiré, thin strokes and small text drop out). The renderers
// reduce the crop by a rounded integer factor first, leaving the GPU a <2x
// residual, where a 2x2 tap is an acceptable filter.
//
// `src` points at the region's first pixel, which need not be the buffer
// origin: `stride_px` is the row stride in pixels (the source buffer width).
//
// Returns a malloc'd (sw/kx) x (sh/ky) RGBA8 buffer, or NULL when kx == ky
// == 1 (nothing to do) or on allocation failure. `*out_w`/`*out_h` receive
// the reduced size.
uint8_t *rend_downscale_rgba(const uint8_t *src, int stride_px,
                             int sw, int sh, int kx, int ky,
                             int *out_w, int *out_h);

// The linear-light variant of rend_downscale_rgba: decodes RGB through the
// sRGB->linear transfer function while averaging and writes RGBA64 with
// 16-bit linear channels (8 bytes per pixel), the precision the SRGB_LINEAR
// target needs to keep darks from banding. Averaging the sRGB bytes instead
// would make a downscaled image too dark. Same contract otherwise.
uint8_t *rend_downscale_rgba64(const uint8_t *src, int stride_px,
                               int sw, int sh, int kx, int ky,
                               int *out_w, int *out_h);

// Pick the integer shrink factors for drawing a sw x sh crop into a
// dst_w x dst_h box. k == 1 means "let the GPU sampler do it" (a shrink
// below 2x, where its 2x2 tap is an acceptable filter); otherwise the factor
// takes the bulk of the shrink and leaves the sampler a residual inside
// [0.8, 1.25], too small to alias visibly.
void rend_pick_shrink_factors(int sw, int sh, int dst_w, int dst_h,
                              int *kx, int *ky);

// Check if a codepoint is a symbol/dingbat that may overflow the text cell
// and needs centered placement (no downscale — symbol glyphs are rasterized
// at the text font's native metrics, like ASCII, so they stay crisp).
bool rend_is_symbol_cell_cp(uint32_t cp);

// Check if a font style produces color (COLR v1 or emoji) glyphs.
bool rend_is_color_font(FontBackend *font, FontStyle style);

// Number of .notdef (glyph 0) glyphs in the run. A face "covers" a cluster
// only when this is 0: HarfBuzz replaces default-ignorables (ZWJ, VS15/16)
// with an invisible glyph, never glyph 0, so a non-zero count means a real
// codepoint the face cannot draw.
int rend_shaped_notdef_count(const ShapedGlyphs *run);
// Number of glyphs that would actually be drawn (glyph != 0).
int rend_shaped_drawable_count(const ShapedGlyphs *run);

// Cluster coverage rule: a candidate face is accepted when its run has
// rend_shaped_notdef_count() == 0. If no candidate is accepted, the
// candidate with the most drawable glyphs wins (earliest in the chain
// wins ties) — a cluster is never blank when any face can draw part
// of it. Only when every candidate draws nothing does the cell fall
// back to the single-glyph path.

// Decide whether a codepoint cluster should route to the color emoji font.
// Returns true if the emoji font should be used. VS15 narrows the cell to
// 1 column but does NOT block color emoji routing — if the emoji font
// carries the glyph, portty prefers it (beauty over spec).
//
// `cps` is the codepoint array for the cell (base + variation selectors).
// `cp_count` is the number of codepoints. `has_glyph` should be the result
// of font_get_glyph_index(font, FONT_STYLE_EMOJI, cps[0]) != 0.
bool rend_should_use_emoji(const uint32_t *cps, int cp_count,
                           bool emoji_font_available, bool emoji_has_glyph);

// Resolve the FontStyle to use for a cell from its SGR attributes and
// codepoint sequence. Wraps the bold/italic cascade with graceful fallback
// when a requested style isn't loaded (bold+italic prefers bold or italic
// before falling back to NORMAL — preserves exising glyph styling instead
// of dropping it altogether), then consults `rend_should_use_emoji` to
// route through the color emoji font when applicable.
// Used by the SDL3 renderer.
typedef struct
{
    FontStyle style;
    bool use_emoji;
} RendCellStyle;

RendCellStyle rend_resolve_cell_style(FontBackend *font,
                                      bool cell_bold, bool cell_italic,
                                      const uint32_t *cps, int cp_count);

// Apply the downscale-or-center policy to a freshly rasterized glyph
// bitmap before it goes into the per-backend atlas. The SDL3
// `cache_glyph` wrapper does the same three things://
//   * if downscale: scale the bitmap to fit max_w x max_h via the 4x emoji
//     pipeline (which supersampled before clamping) and mark the result
//     as centered;
//   * else if center_horizontally: override x_offset so the ink sits
//     centered in the cell while bitmap_top still anchors to the
//     typographic baseline — for mono fonts whose freeType bitmap_left
//     is calibrated against an oversized advance;
//   * else: leave the bitmap untouched and let the backend position
//     it by FreeType's natural metrics on the baseline.
//
// Downscale is reserved for the 4x emoji path; never applied to plain
// text, Nerd Fonts, or symbol-class glyphs (they render at FreeType's
// native metrics, so resampling would destroy crispness). Consumes
// `bitmap` and returns either a freshly-allocated scaled copy or NULL
// if neither downscale nor center_horizontal was requested (caller
// inserts `bitmap` itself in that case).
//
// Caller frees the returned bitmap's pixels + struct (if non-NULL) and
// inserts itself — the helper does not touch any atlas.
GlyphBitmap *rend_apply_glyph_layout(GlyphBitmap *bitmap,
                                     bool downscale,
                                     bool center_horizontally,
                                     int max_w, int max_h);

// One drawable glyph of a multi-glyph shaped run, placed inside the cell
// box the cluster occupies.
typedef struct
{
    int index;      // glyph index within the run
    int x;          // slot origin in px, from the box's left edge
    int slot_cells; // raster budget and centering box, in whole cells (>= 1)
} RendRunGlyphSlot;

// Distribute the glyphs of a shaped run across the cell box its cluster
// occupies, so a run the font has no ligature for lays its components out
// side by side instead of drawing every one of them on top of the others.
// Each glyph gets an advance-proportional x origin and a whole-cell raster
// budget, which the backend uses as both the atlas entry's pixel budget and
// the box the glyph is centered in.
//
// Callers reach for this when the run's glyphs are placed by cell-centering
// (downscaled color emoji, symbol-class glyphs); the baseline-anchored path
// already honours HarfBuzz's own x positions and needs no help.
//
// Glyphs with nothing to place are skipped: notdef (glyph 0), and
// zero-advance glyphs, which own no advance (a ZWJ's placeholder glyph, an
// emoji modifier the font did not compose) and would land on their
// neighbour. Zero-advance glyphs of *baseline-anchored* runs are still
// drawn by the caller — a combining mark with ink and no advance belongs on
// top of its base.
//
// Returns the number of glyphs written to `slots`, or 0 when the run
// carries no drawable advance at all (caller keeps single-glyph placement).
int rend_layout_shaped_run(const ShapedGlyphs *run, int box_w, int cell_w,
                           int columns_to_consume, RendRunGlyphSlot *slots,
                           int max_slots);

// Per-cell glyph rendering decisions: presentation sizes, color-baked
// flag, atlas color key, render colors, symbol-class flag, and the
// downscale-or-center policy. Caller already picked a FontStyle via
// rend_resolve_cell_style. The helper also pushes
// font_set_presentation_box into the font backend for every style —
// backends must call this once at the top of render_cell before
// font_render_*.
typedef struct
{
    void *font_data;
    bool color_baked;
    uint8_t render_r, render_g, render_b; // for font_render_*
    uint32_t color_key;                   // for atlas lookup
    bool symbol_cell;
    bool downscale_glyph;     // 4x emoji pipeline only
    bool center_horizontally; // symbol-class without color-baked
    bool height_only_fit;     // symbol-class: rasterizer may overhang the
                              // cell horizontally, scales only on height
    int avail_w, avail_h;     // post-emoji square clamp
    int cache_w, cache_h;     // — initially equals avail_w/avail_h.
                              // Kept as a separate field so backends can
                              // override without recomputing the budget.
} RendGlyphPlan;

void rend_plan_glyph(FontBackend *font, FontStyle style, bool emoji_render,
                     const uint32_t *cps, int cp_count,
                     int cell_w, int cell_h, int columns_to_consume,
                     uint8_t fg_r, uint8_t fg_g, uint8_t fg_b,
                     RendGlyphPlan *out);

// Cached glyphs survive across frames; they are only dropped when the atlas
// runs out of room, and then the entries the current frame did not touch go
// first. The table is sized so a full screen of distinct codepoints — plus the
// fallback fonts that serve them — fits without eviction: rebuilding the atlas
// mid-frame is what makes a redraw blink.
#define REND_ATLAS_HASH_SIZE    32768
#define REND_ATLAS_TEXTURE_SIZE 2048
#define REND_ATLAS_MAX_SHELVES  128

// Regions of evicted glyphs are recycled before a new shelf is opened. The
// list is bounded; space it cannot account for comes back with the next full
// reset of the atlas.
#define REND_ATLAS_FREE_REGIONS 2048

typedef struct
{
    int x, y, w, h;
} RendAtlasRegion;

typedef struct
{
    int y;
    int height;
    int cursor_x;
} RendAtlasShelf;

typedef struct
{
    void *font_data;
    int glyph_id;
    uint32_t color;
    RendAtlasRegion region;
    int x_offset, y_offset;
    uint64_t last_used_frame;
    bool occupied;
    bool centered;
} RendAtlasEntry;

typedef struct
{
    uint8_t *staging;
    bool dirty;
    RendAtlasRegion dirty_rect;
    RendAtlasShelf shelves[REND_ATLAS_MAX_SHELVES];
    int num_shelves;
    int next_shelf_y;
    RendAtlasRegion free_regions[REND_ATLAS_FREE_REGIONS];
    int num_free_regions;
    RendAtlasEntry entries[REND_ATLAS_HASH_SIZE];
    int entry_count;
    uint64_t current_frame;
    bool eviction_occurred;
    // Set when the atlas had to drop everything inside a populate pass (no
    // room and nothing recyclable): the glyphs staged for that pass are gone
    // with it, so the pass has to walk the cells again.
    bool reset_occurred;
} RendAtlas;

// Initialize the packing state. `staging` must be a pre-allocated RGBA buffer
// of size REND_ATLAS_TEXTURE_SIZE * REND_ATLAS_TEXTURE_SIZE * 4.
void rend_atlas_init(RendAtlas *atlas, uint8_t *staging);

// Begin a new frame: increments the frame counter for LRU tracking. Entries
// touched since the previous call are the current frame's working set and are
// never evicted to make room for that same frame.
void rend_atlas_begin_frame(RendAtlas *atlas);

// Drop every cached glyph and the shelf layout, keeping the staging
// buffer. Used when the fonts are re-rasterized: the atlas keys its
// glyphs on the font_data pointers, and a new face can be allocated at
// the address of the face it replaces, so a stale entry would answer a
// lookup with the old face's bitmap.
void rend_atlas_reset(RendAtlas *atlas);

// Look up a cached glyph. Returns NULL on miss.
RendAtlasEntry *rend_atlas_lookup(RendAtlas *atlas, void *font_data,
                                  int glyph_id, uint32_t color);

// Insert a rasterized glyph bitmap into the staging buffer and hash table.
// `is_color` and `linearize_color` control sRGB→linear decode for color glyphs.
// Returns the entry, or NULL if the glyph is too large even for an empty atlas.
RendAtlasEntry *rend_atlas_insert(RendAtlas *atlas, void *font_data,
                                  int glyph_id, uint32_t color,
                                  GlyphBitmap *bmp, bool is_color,
                                  bool linearize_color);

// Insert a placeholder entry (no pixels) to mark a glyph as missing.
RendAtlasEntry *rend_atlas_insert_empty(RendAtlas *atlas, void *font_data,
                                        int glyph_id, uint32_t color);

// Log packing statistics.
void rend_atlas_log_stats(RendAtlas *atlas);

// =============================================================================
// Font loading orchestration — GPU-agnostic
// =============================================================================
//
// Used by the SDL3 backend. Resolves font paths via the
// platform-specific FontResolveBackend, loads all styles via FreeType,
// and computes cell metrics. The backend provides the font resolver
// and font backend; the function fills in the result struct.

#include "font.h"
#include "font_resolve.h"

#define REND_EMOJI_FONT_SCALE 4.0f

typedef struct
{
    FontBackend *font;
    FontResolveBackend *resolve;
    float font_size;
    FontOptions font_options;
    char *font_path;
    int cell_width;
    int cell_height;
    int font_ascent;
    int font_descent;
    int font_cap_height;
    int char_width;
    int char_height;
    const char *hint_name;
} RendFontLoadResult;

// Load all font styles (normal, bold, italic, bold-italic, emoji) and
// compute cell metrics. `content_scale` is used for DPI scaling.
//
// `font` must be initialized (font_init called). `resolve` must be
// initialized (font_resolve_init called). On failure, the caller is
// responsible for cleaning up `font` and `resolve`.
//
// Returns 0 on success, -1 on failure.
// `hint_name` is a human-readable string for logging (e.g. "light", "normal").
int rend_load_fonts(RendFontLoadResult *result,
                    FontBackend *font, FontResolveBackend *resolve,
                    float font_size, const char *font_name,
                    int ft_hint_target, float content_scale,
                    const char *hint_name);

// =============================================================================
// Box-drawing glyph rasterization — GPU-agnostic
// =============================================================================

// Returns true if the codepoint is a box drawing (U+2500-U+257F)
// or block element (U+2580-U+259F) character we can draw procedurally.
bool rend_boxdraw_is_supported(uint32_t cp);

// Render a box drawing or block element character into a CPU-side RGBA
// pixel buffer (GlyphBitmap). The bitmap is cell-sized with centered=true
// so the atlas pipeline places it at the cell centre. Ink is white with
// coverage in alpha; the renderer tints it with the cell's foreground.
// Caller must free: free(bmp->pixels); free(bmp);
GlyphBitmap *rend_boxdraw_render(uint32_t cp, int cell_w, int cell_h);

// Sentinel font_data pointer used as the atlas key for box-drawing
// glyphs, distinguishing them from real font glyphs.
#define BOXDRAW_FONT_DATA ((void *)(intptr_t)1)

// Atlas glyph ID for close button (distinguishes from box-drawing)
#define CLOSE_BUTTON_GLYPH_ID 0xFFFFFFFE

// =============================================================================
// Close "×" bitmap helper — used by the SDL3 backend
// =============================================================================
// Fill a `size`×`size` RGBA buffer with an anti-aliased white "×".
// The bitmap is white (255,255,255) with alpha coverage in the A channel;
// callers tint it via their renderer. `buf` must hold `size*size*4` bytes.
void rend_make_close_x_bitmap(uint8_t *buf, int size);

// =============================================================================
// Fallback font resolution — GPU-agnostic
// =============================================================================

// Each loaded fallback is a whole face, but a screen full of text from many
// scripts resolves to a handful; too small a pool evicts and reloads faces
// (and re-rasterizes their glyphs) on every frame. Sized from a measurement
// with ~15k codepoints across many scripts in regular and bold: 18 distinct
// fallback files are resolved, so a pool of 16 thrashes (37 loads) while 24
// loads each file once.
#define REND_MAX_LOADED_FALLBACKS 24

typedef struct
{
    char *font_path;
    void *font_data;
} RendLoadedFallbackFont;

typedef struct
{
    char *font_path; // owned by the fallback state
    // Atlas key for the glyphs of this face. It is the address of this record,
    // which never moves and outlives every load of the file, so the atlas can
    // keep a face's glyphs after the face itself has been evicted and find
    // them again when the path is reloaded — even at a different address.
    void *key;
    // Whether the face for this path is a color font. Set when the face is
    // loaded; the atlas-hit path needs the baked-color decision without
    // loading the face again. Stable for the life of the font file.
    bool color_font;
    // The bold/italic variant this identity is for. A variable font serves
    // each variant from one file, but the atlas keys the variants apart so
    // a bold fallback raster never answers a regular lookup.
    bool bold;
    bool italic;
} RendFallbackIdentity;

// The route table: which font covers a codepoint, and which glyph id it has
// there. A screen full of codepoints the primary font does not cover asks
// the same question once per cell; the answer depends only on the codepoint
// and the installed fonts, so it is memoised here.
#define REND_ROUTE_TABLE_SIZE 32768 // power of two
// Stop memoising at 75% fill; a full table would make the probe walk
// forever. Past the limit a codepoint is still resolved, just not stored.
#define REND_ROUTE_STORE_LIMIT (REND_ROUTE_TABLE_SIZE / 4 * 3)

typedef struct
{
    RendFallbackIdentity *identity; // NULL = no installed font covers it
    uint32_t glyph_id;              // glyph id in identity's font file; 0 = absent
} RendRoute;

typedef struct
{
    bool used;
    uint32_t codepoint;
    uint32_t glyph_id;
    bool bold;
    bool italic;
    RendFallbackIdentity *identity;
} RendRouteEntry;

// What to draw for a cell, and from which face. Pure data: no face pointers.
typedef struct
{
    FontStyle style;                // slot the glyph ids belong to: a primary
                                    // style, EMOJI, or FALLBACK
    RendFallbackIdentity *identity; // FALLBACK only; NULL otherwise
    void *atlas_font_key;           // primary face data or identity (atlas key)
    bool color_baked;
    int num_glyphs;      // 0 = nothing drawable; render the codepoint-0
                         // .notdef from the primary face
    uint32_t *glyph_ids; // owned by the route cache
    int *x_positions;    // owned by the route cache
    int *x_advances;     // owned by the route cache
} RendClusterRoute;

// The cluster route cache: one shaped run per distinct (cps, style). A
// shaped cluster is shaped at most once per (cps, style) for the lifetime
// of the fallback state, so an atlas hit performs no shaping, no
// fontconfig query and no face load. Keyed open-addressing; longer
// clusters and a filled table resolve uncached into a scratch ring.
#define REND_CLUSTER_TABLE_SIZE  8192 // power of two
#define REND_CLUSTER_STORE_LIMIT (REND_CLUSTER_TABLE_SIZE / 4 * 3)
#define REND_CLUSTER_KEY_MAX     32
#define REND_CLUSTER_SCRATCH     8

typedef struct
{
    bool used;
    FontStyle style;
    bool use_emoji;
    int cp_count;
    uint32_t cps[REND_CLUSTER_KEY_MAX];
    RendClusterRoute route;
} RendClusterEntry;

// The state is ~2.4 MB (the tables above): it lives in the heap-allocated
// renderer and must never be placed on the stack — the default Windows
// stack is 1 MB, and a stack instance crashes there.
typedef struct
{
    RendRouteEntry routes[REND_ROUTE_TABLE_SIZE];
    int route_count;
    RendLoadedFallbackFont loaded[REND_MAX_LOADED_FALLBACKS];
    int loaded_count;
    // One record per distinct fallback path seen, kept for the life of the
    // state so the atlas keys stay valid across evictions and reloads.
    RendFallbackIdentity **identities;
    int identity_count;
    int identity_cap;
    RendClusterEntry clusters[REND_CLUSTER_TABLE_SIZE];
    int cluster_count;
    RendClusterRoute cluster_scratch[REND_CLUSTER_SCRATCH];
    int cluster_scratch_next;
} RendFallbackState;

// Resolve what to draw for a cell through the memoised cluster route.
// Single codepoints resolve by cmap through styled, NORMAL, then the
// fontconfig route for the codepoint; multi-codepoint clusters are shaped
// with the coverage rule above (accepted on no .notdef, best effort
// otherwise). The returned route is owned by the fallback state and stays
// valid until the state is destroyed or (for uncached resolves) the
// scratch ring cycles.
const RendClusterRoute *rend_cluster_route(
    RendFallbackState *st, FontBackend *font, FontResolveBackend *resolve,
    const uint32_t *cps, int cp_count, RendCellStyle cell_style,
    float font_size, const FontOptions *options, int cell_width);

void rend_fallback_init(RendFallbackState *st);
void rend_fallback_destroy(RendFallbackState *st, FontBackend *font);
// Resolve (and memoise) the rendering route for `codepoint` in the
// bold/italic variant: the covering font and the glyph id it maps to
// there. The resolver is consulted at most once per (codepoint, variant)
// for the life of the fallback state; identity == NULL (also memoised)
// means no installed font covers it. The covering font is loaded once to
// learn its glyph id; ids are per font file, so they stay valid across
// face evictions and reloads.
RendRoute rend_route_get(RendFallbackState *st, FontBackend *font,
                         FontResolveBackend *resolve, uint32_t codepoint,
                         bool bold, bool italic, float font_size,
                         const FontOptions *options, int cell_width);
// Load the face behind `identity` as the FONT_STYLE_FALLBACK face, reusing
// an already loaded one when possible. Loading a new face past
// REND_MAX_LOADED_FALLBACKS drops the oldest; the glyphs it cached stay in
// the atlas under `rend_fallback_key` and are found again if the path comes
// back.
bool rend_fallback_ensure(RendFallbackState *st, FontBackend *font,
                          RendFallbackIdentity *identity, float font_size,
                          const FontOptions *options, int cell_width);

// Atlas key for the glyphs rasterized from `font_path` in the bold/italic
// variant. The key depends only on the path and variant, never on the
// loaded face's address: a cached glyph survives the eviction of its face,
// and a face loaded at an address a previous one used cannot answer with
// the previous face's bitmaps. Returns NULL on allocation failure.
void *rend_fallback_key(RendFallbackState *st, const char *font_path,
                        bool bold, bool italic);

// =============================================================================
// Scroll offset management — GPU-agnostic
// =============================================================================

#include "term.h"

typedef struct
{
    int scroll_offset;
    int saved_scroll_offset;
    TerminalBackend *overlay;
} RendScrollState;

void rend_scroll(RendScrollState *st, TerminalBackend *term, int delta);
// Clamp scroll_offset down to the terminal's current scrollback count. Safe to
// call every frame; a no-op unless scrollback shrank below the offset (e.g.
// RIS from `reset`, or ED 3 purging scrollback while scrolled back).
void rend_scroll_clamp(RendScrollState *st, TerminalBackend *term);
void rend_reset_scroll(RendScrollState *st);
int rend_get_scroll_offset(RendScrollState *st);
void rend_set_overlay(RendScrollState *st, TerminalBackend *overlay);
void rend_clear_overlay(RendScrollState *st);
bool rend_has_overlay(RendScrollState *st);

// =============================================================================
// Diagnostics helpers — GPU-agnostic
// =============================================================================

// Classify whether a GPU driver is open-source (libre) based on its
// driver name and driver info strings. Returns true if the strings
// indicate a Mesa or open-source driver.
bool rend_classify_gpu_driver_libre(const char *driver_name,
                                    const char *driver_info);

// Infer the graphics API (Vulkan, OpenGL, Metal, D3D) from the driver name.
// Returns NULL if unknown.
const char *rend_infer_graphics_api(const char *driver_name);

// Format a GPU driver string for diagnostics output.
// `buf` must be at least 160 bytes. Produces e.g. "Mesa (open source) — 24.1".
void rend_format_gpu_driver(char *buf, size_t bufsz,
                            const char *driver_name,
                            const char *driver_info,
                            const char *driver_version);

#endif // REND_COMMON_H
