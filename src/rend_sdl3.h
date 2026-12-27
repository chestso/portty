/*
 * portty — SDL3 GPU renderer interface
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef REND_SDL3_H
#define REND_SDL3_H

#include "diag.h"
#include "embedded_term.h"
#include "font.h"
#include "lottie_raster.h"
#include "portty_backend.h"
#include "portty_panel.h"
#include "rend_common.h"
#include "rend_sdl3_atlas.h"
#include "rend_sdl3_shader.h"
#include "rend_sdl3_upload.h"
#include "term.h"
#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "term_colors.h"

#define IMAGE_CACHE_MAX 256
// Upper bound on cached minification variants per image (a kitty image may be
// placed in several cell boxes at once; a resize can change the box of an
// existing placement). Beyond this the oldest variant of that image is
// recycled, so repeated resizes cannot grow the cache without bound.
#define IMAGE_VARIANTS_MAX 4
#define LOTTIE_CACHE_MAX   64

// How an upload texture's pixels are stored for the active compositing
// space. Lottie frames use every value; images use UPLOAD_SRGB8 on the legacy
// path and UPLOAD_SRGB8_GPU or UPLOAD_LINEAR16F on the linear path.
typedef enum
{
    UPLOAD_SRGB8 = 0,    /* 8-bit sRGB bytes, drawn as-is (legacy sRGB blend) */
    UPLOAD_SRGB8_DECODE, /* 8-bit sRGB bytes, decoded by the draw shader */
    UPLOAD_SRGB8_GPU,    /* 8-bit sRGB bytes in an sRGB GPU texture: the
                          * sampler decodes each texel to linear light */
    UPLOAD_LINEAR16F,    /* RGBA16F linear */
} UploadFormat;

// One cached image texture. kx == ky == 1 is the native upload of the whole
// pixel buffer; otherwise the entry is a CPU box-reduced crop of
// src_w x src_h at src_x/src_y, shrunk by kx/ky — see image_get_texture.
typedef struct ImageCacheEntry
{
    SDL_Texture *texture;
    uint64_t id;
    uint64_t handle; /* the engine's image identity (see
                      * image_identity) — the id alone is not unique
                      * across the protocols */
    uint32_t version;
    int w, h;                    /* texture size in pixels */
    UploadFormat upload;         /* how texture's pixels are stored */
    SDL_GPUTexture *gpu_texture; /* inner GPU texture for UPLOAD_SRGB8_GPU,
                                  * owned separately from the SDL texture */
    bool gpu_failed;             /* GPU texture creation failed for this image */
    int kx, ky;
    int src_x, src_y, src_w, src_h;
} ImageCacheEntry;

// Per-slot render state for an active notification panel: the embedded
// terminal holding its content plus the linear float texture the content
// was composited into. One size check owns both (panel_render_ensure).
typedef struct PanelRender
{
    EmbeddedTerm et;  // embedded terminal: the panel's content
    SDL_Texture *tex; // linear float target; NULL when unset
    int w, h;         // pixel size of tex (single source of truth)
} PanelRender;

typedef struct LottieCacheEntry
{
    SDL_Texture *texture;
    SDL_GPUTexture *gpu_texture; /* inner GPU texture for UPLOAD_SRGB8_GPU */
    bool gpu_failed;             /* GPU texture creation failed for this one */
    uint64_t handle;
    uint32_t raster_rev;
    int w, h;
    UploadFormat upload; /* how texture's pixels are stored */
    bool ready;          /* texture holds the frame `raster_rev` names */
} LottieCacheEntry;

// One row-iterator result for the renderer's reusable per-row cell array.
typedef struct
{
    int vt_col;
    int vis_col;
    int pres_w;
    TerminalCell cell;
} RendRowCell;

typedef struct RendererSdl3Data
{
    SDL_Renderer *renderer;
    SDL_Window *window;
    SDL_GPUDevice *gpu_device; /* renderer's GPU device, NULL off the GPU path */
    bool gpu_srgb_decode;      /* R8G8B8A8_UNORM_SRGB textures usable for sampling */
    FontBackend *font;
    int cell_width;
    int cell_height;
    int char_width;
    int char_height;
    int font_ascent;
    int font_descent;
    int font_cap_height;
    int width;
    int height;
    RendScrollState scroll;

    RendSdl3Atlas atlas;

    FontResolveBackend *resolve;

    RendFallbackState fallback;
    float font_size;
    FontOptions font_options;

    float content_scale;

    // The compositor scale of the window the fonts are rasterized for.
    // The backend owns the window and publishes the scale here; the
    // renderer never asks SDL itself.
    float display_scale;

    char *font_path;
    const char *hint_name;

    // The font request, kept so the fonts can be re-rasterized for a new
    // content scale — the window moved to a display with another scale
    // factor, and the cell metrics follow the scale.
    char *font_name_req;
    float font_size_req;
    int ft_hint_target;

    char gpu_name[128];
    char gpu_driver[160];
    GpuDriverLibre gpu_driver_libre;

    SDL_Texture *linear_target;
    int linear_w, linear_h;
    bool linear_ok;
    bool linear_selfcheck_done;
    /* The window's linear_target still holds the last scene drawn by
     * rend_sdl3_draw_terminal(), at scene_w x scene_h. Anything that draws
     * into linear_target (a panel build, a PNG export), changes the scene's
     * inputs (resize, overlay, scroll, panels, fonts) or reallocates the
     * target clears it; rend_sdl3_present_held() re-presents the target only
     * while it is set. */
    bool scene_valid;
    int scene_w, scene_h;

    /* Cached text-grid layer: the cell backgrounds, glyphs, underlines,
     * strikethroughs, cursor and selection composited into a transparent
     * linear texture, independent of the animated image layers. Grid-content
     * damage (rend_sdl3_damage_grid) re-renders the damaged rows and their
     * overhang margins; a
     * grid-affecting UI change (rend_sdl3_invalidate_grid) marks the whole
     * layer. Image/animation damage touches neither, so an animation tick
     * re-blits the layer instead of re-walking every cell. Grow-only and
     * reused like linear_target; NULL on the legacy sRGB fallback. */
    SDL_Texture *grid_target;
    int grid_w, grid_h;
    bool grid_valid;          /* grid_target holds a complete grid image */
    bool grid_damage_pending; /* gd_* rect must be re-rendered into it */
    int gd_top, gd_left, gd_bottom, gd_right;

    RendShaderState *glyph_shader;
    /* 8-bit Lottie upload decode (see rend_sdl3_shader.h); NULL keeps the
     * RGBA16F staging upload. */
    RendDecodeShader *lottie_decode;

    PanelManager panels;
    PanelRender panel_renders[PORTTY_PANEL_MAX];

    ImageCacheEntry image_cache[IMAGE_CACHE_MAX];
    int image_cache_count;

    LottieCacheEntry lottie_cache[LOTTIE_CACHE_MAX];
    int lottie_cache_count;
    LottieRaster *lottie_raster;
    uint8_t *lottie_staging;
    size_t lottie_staging_cap;
    uint8_t *image_staging;
    size_t image_staging_cap;

    /* Cell backgrounds: one texel per cell in a grow-only texture, filled
     * from a reusable RGBA8 buffer for the rows being drawn. bg_upload is the
     * texture format; bg_tex_w/bg_tex_h are the allocated texture size. */
    SDL_Texture *bg_texture;
    SDL_GPUTexture *bg_gpu_texture;
    UploadFormat bg_upload;
    int bg_tex_w, bg_tex_h;
    bool bg_gpu_failed;
    bool bg_float_failed;
    uint8_t *bg_pixels;
    size_t bg_pixels_cap;

    /* Reusable row-walk snapshot, refilled for each row and never kept
     * across frames. */
    RendRowCell *row_cells;
    int row_cells_cap;

    /* Persistent host staging for texture uploads (see rend_sdl3_upload.h). */
    RendGpuUpload upload;
    /* Lottie frames park their GPU copy until the frame is presented. False
     * for an offscreen readback, where the draw must sample the new frame. */
    bool lottie_defer;

    TermColors colors;
} RendererSdl3Data;

bool rend_sdl3_init(RendererSdl3Data *data, SDL_Window *window, SDL_Renderer *renderer,
                    const PorttyConf *conf);
void rend_sdl3_destroy(RendererSdl3Data *data);
int rend_sdl3_load_fonts(RendererSdl3Data *data, float font_size, const char *font_name, int ft_hint_target);
// Re-rasterize the fonts for a new content scale. Returns true when the
// fonts were reloaded, so the caller can re-derive the grid from the new
// cell size.
bool rend_sdl3_reload_fonts(RendererSdl3Data *data, float content_scale);
void rend_sdl3_draw_terminal(RendererSdl3Data *data, TerminalBackend *term, bool cursor_visible);
void rend_sdl3_present(RendererSdl3Data *data);

/* Re-draw the window from the scene the last rend_sdl3_draw_terminal() left in
 * the linear target (one blit, no scene pass), ready for SDL_RenderPresent().
 * Returns false when nothing valid is cached (anything changed since, or no
 * linear target); the caller then runs a full draw. */
bool rend_sdl3_present_held(RendererSdl3Data *data);
/* Mark the whole cached text-grid layer for rebuild (resize, scale, font
 * reload, scroll, overlay, cursor blink, selection). The next draw re-renders
 * every row. Image/animation changes do NOT call this. */
void rend_sdl3_invalidate_grid(RendererSdl3Data *data);
/* Union a grid-content damage rect (visible screen rows/cols) into the cached
 * grid layer; the next draw re-renders only those rows. INT_MAX bounds mean
 * "to the edge". Called from the terminal's content damage each frame. */
void rend_sdl3_damage_grid(RendererSdl3Data *data, int top, int left,
                           int bottom, int right);
void rend_sdl3_resize(RendererSdl3Data *data, int width, int height);
void rend_sdl3_log_stats(RendererSdl3Data *data);
bool rend_sdl3_get_cell_size(RendererSdl3Data *data, int *cell_width, int *cell_height);
bool rend_sdl3_get_diag(RendererSdl3Data *data, PorttyDiag *out);
void rend_sdl3_scroll(RendererSdl3Data *data, TerminalBackend *term, int delta);
void rend_sdl3_reset_scroll(RendererSdl3Data *data);
int rend_sdl3_get_scroll_offset(RendererSdl3Data *data);
void rend_sdl3_set_overlay(RendererSdl3Data *data, TerminalBackend *overlay);
void rend_sdl3_clear_overlay(RendererSdl3Data *data);
bool rend_sdl3_has_overlay(RendererSdl3Data *data);
TerminalBackend *rend_sdl3_get_overlay(RendererSdl3Data *data);
void rend_sdl3_panel_show(RendererSdl3Data *data, int id, int col, int row, int cols, int rows,
                          const char *title, const char *body, PorttyPanelLevel level,
                          unsigned int flags);
void rend_sdl3_panel_hide(RendererSdl3Data *data, int id);
int rend_sdl3_panel_hit_test(RendererSdl3Data *data, int px, int py, bool *close_btn);
void rend_sdl3_panel_set_hover(RendererSdl3Data *data, int id, bool hovered);
int rend_sdl3_render_to_png(RendererSdl3Data *data, TerminalBackend *term, const char *output_path);
// Render the terminal scene into an offscreen RGBA32 surface of w×h pixels
// (the caller frees it with SDL_DestroySurface). scroll_offset selects the
// viewport with the same semantics as the window's scroll offset. NULL on
// failure. The window size plays no part: the render target is bound for the
// pass, so the linear-light path follows the canvas size, not the window.
SDL_Surface *rend_sdl3_render_offscreen(RendererSdl3Data *data, TerminalBackend *term,
                                        int w, int h, int scroll_offset);
void rend_sdl3_set_content_scale(RendererSdl3Data *data, float scale);
// Publish the window's compositor scale. The fonts are rasterized for it,
// so a change means the fonts have to be redone.
void rend_sdl3_set_display_scale(RendererSdl3Data *data, float scale);
int rend_sdl3_process_pty_data(RendererSdl3Data *data, TerminalBackend *term, const char *data_bytes, size_t len);

#endif // REND_SDL3_H
