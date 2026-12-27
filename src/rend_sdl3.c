/*
 * portty — SDL3 GPU renderer main pipeline
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "rend_sdl3.h"

#include "common.h"
#include "font.h"
#include "font_ft.h"
#include "font_resolve.h"
#include "term_cfr.h"
#include "term_colors.h"
#ifdef _WIN32
#include "font_resolve_w32.h"
#define FONT_RESOLVE_BACKEND font_resolve_backend_w32
#elif defined(__APPLE__)
#include "font_resolve_ct.h"
#define FONT_RESOLVE_BACKEND font_resolve_backend_ct
#else
#include "font_resolve_fc.h"
#define FONT_RESOLVE_BACKEND font_resolve_backend_fc
#endif
#include "png_writer.h"
#include "display_info.h"

#include <SDL3/SDL.h>
#include <stdint.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EMOJI_FONT_SCALE     4.0f
#define FALLBACK_CACHE_SIZE  64
#define MAX_LOADED_FALLBACKS 8

// Atlas key tags. The atlas is keyed by (font_data, glyph_id, color), so a
// glyph rasterized against a different pixel budget needs its own key.
// Font glyph indices stay in the low thousands even for color fonts, leaving
// the top bits free.
#define ATLAS_WIDE_GLYPH_TAG (1u << 29) // single-glyph path: 2-cell raster
#define ATLAS_RUN_GLYPH_TAG  (1u << 27) // shaped run: laid out in a slot,
#define ATLAS_RUN_CELL_SHIFT 28         // ...slot_cells cells wide

typedef struct
{
    uint32_t codepoint;
    char *font_path; // NULL = no font found for this codepoint
} FallbackCacheEntry;

typedef struct
{
    char *font_path;
    void *font_data; // FtFontData*, kept alive for pointer stability
} LoadedFallbackFont;

// See rend_common.c for the (4x emoji only) glyph downscaler
// `rend_downscale_bitmap`. SDL3 caches glyphs via `cache_glyph` below.

// Draw a filled rounded rectangle
static void draw_rounded_rect(SDL_Renderer *renderer, float x, float y,
                              float w, float h, float radius)
{
    if (radius <= 0) {
        SDL_FRect rect = { x, y, w, h };
        SDL_RenderFillRect(renderer, &rect);
        return;
    }

    // Clamp radius to half of smallest dimension
    if (radius > w / 2)
        radius = w / 2;
    if (radius > h / 2)
        radius = h / 2;

    // Draw center rectangle (full width, excluding corner rows)
    SDL_FRect center = { x, y + radius, w, h - 2 * radius };
    SDL_RenderFillRect(renderer, &center);

    // Draw top and bottom rectangles (excluding corners)
    SDL_FRect top = { x + radius, y, w - 2 * radius, radius };
    SDL_FRect bottom = { x + radius, y + h - radius, w - 2 * radius, radius };
    SDL_RenderFillRect(renderer, &top);
    SDL_RenderFillRect(renderer, &bottom);

    // Draw corner circles using filled points
    float r2 = radius * radius;
    for (int dy = 0; dy < (int)radius; dy++) {
        for (int dx = 0; dx < (int)radius; dx++) {
            float dist2 = (radius - dx - 0.5f) * (radius - dx - 0.5f) +
                          (radius - dy - 0.5f) * (radius - dy - 0.5f);
            if (dist2 <= r2) {
                // Top-left
                SDL_RenderPoint(renderer, x + dx, y + dy);
                // Top-right
                SDL_RenderPoint(renderer, x + w - 1 - dx, y + dy);
                // Bottom-left
                SDL_RenderPoint(renderer, x + dx, y + h - 1 - dy);
                // Bottom-right
                SDL_RenderPoint(renderer, x + w - 1 - dx, y + h - 1 - dy);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Underline drawing helpers (DPI-aware)
// ---------------------------------------------------------------------------

static void draw_underline_single(SDL_Renderer *renderer, int x, int y, int width,
                                  float pixel_density)
{
    int thickness = (int)roundf(1.0f * pixel_density);
    if (thickness < 1)
        thickness = 1;
    SDL_FRect rect = { (float)x, (float)y, (float)width, (float)thickness };
    SDL_RenderFillRect(renderer, &rect);
}

// Overline: one DPI-aware rule across the top of the cell, drawn over the
// glyphs so accents poking above cap height cannot hide it.
static void draw_overline(SDL_Renderer *renderer, int x, int y, int width,
                          float pixel_density)
{
    draw_underline_single(renderer, x, y, width, pixel_density);
}

static void draw_underline_double(SDL_Renderer *renderer, int x, int y, int width,
                                  float pixel_density)
{
    int thickness = (int)roundf(1.0f * pixel_density);
    if (thickness < 1)
        thickness = 1;
    int gap = (int)roundf(1.0f * pixel_density);
    if (gap < 1)
        gap = 1;
    SDL_FRect top = { (float)x, (float)y, (float)width, (float)thickness };
    SDL_RenderFillRect(renderer, &top);
    SDL_FRect bot = { (float)x, (float)(y + thickness + gap), (float)width, (float)thickness };
    SDL_RenderFillRect(renderer, &bot);
}

static void draw_underline_curly(SDL_Renderer *renderer, int x, int y, int width,
                                 float pixel_density, Uint8 cr, Uint8 cg, Uint8 cb)
{
    float amplitude = 1.5f * pixel_density;
    if (amplitude < 1.0f)
        amplitude = 1.0f;
    float wavelength = 8.0f * pixel_density;
    if (wavelength < 4.0f)
        wavelength = 4.0f;
    float thickness = 0.5f * pixel_density;
    if (thickness < 0.5f)
        thickness = 0.5f;
    float center_y = (float)y + amplitude;

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    for (int px = 0; px < width; px++) {
        float sine_y = center_y + amplitude * sinf((float)px / wavelength * 2.0f * (float)M_PI);
        int y_min = (int)floorf(sine_y - thickness);
        int y_max = (int)ceilf(sine_y + thickness);
        for (int iy = y_min; iy <= y_max; iy++) {
            float dist = fabsf((float)iy + 0.5f - sine_y);
            float alpha;
            if (dist <= thickness)
                alpha = 1.0f;
            else if (dist <= thickness + 1.0f)
                alpha = 1.0f - (dist - thickness);
            else
                continue;
            Uint8 a = (Uint8)(alpha * 255.0f);
            SDL_SetRenderDrawColor(renderer, cr, cg, cb, a);
            SDL_RenderPoint(renderer, (float)(x + px), (float)iy);
        }
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
}

static void draw_underline_dotted(SDL_Renderer *renderer, int x, int y, int width,
                                  float pixel_density)
{
    float radius = 0.5f * pixel_density;
    if (radius < 0.5f)
        radius = 0.5f;
    float gap = roundf(2.0f * pixel_density);
    if (gap < 2.0f)
        gap = 2.0f;
    float stride = radius * 2.0f + gap;
    float cy = (float)y + radius;

    if (radius < 1.0f) {
        // Low DPI: single-pixel dots
        for (float cx = (float)x; cx < (float)(x + width); cx += stride)
            SDL_RenderPoint(renderer, cx, (float)y);
    } else {
        // HiDPI: filled circles via scanlines
        float r2 = radius * radius;
        for (float cx = (float)x + radius; cx < (float)(x + width); cx += stride) {
            for (float dy = -radius; dy <= radius; dy += 1.0f) {
                float half_w = sqrtf(r2 - dy * dy);
                SDL_FRect span = { cx - half_w, cy + dy, half_w * 2.0f, 1.0f };
                SDL_RenderFillRect(renderer, &span);
            }
        }
    }
}

static void draw_underline_dashed(SDL_Renderer *renderer, int x, int y, int width,
                                  float pixel_density)
{
    int thickness = (int)roundf(1.0f * pixel_density);
    if (thickness < 1)
        thickness = 1;
    int dash_w = (int)roundf(3.0f * pixel_density);
    if (dash_w < 1)
        dash_w = 1;
    int gap = (int)roundf(2.0f * pixel_density);
    if (gap < 1)
        gap = 1;
    int stride = dash_w + gap;
    for (int px = x; px < x + width; px += stride) {
        int w = dash_w;
        if (px + w > x + width)
            w = x + width - px;
        SDL_FRect rect = { (float)px, (float)y, (float)w, (float)thickness };
        SDL_RenderFillRect(renderer, &rect);
    }
}

// ---------------------------------------------------------------------------
// Strikethrough drawing helper (DPI-aware)
// ---------------------------------------------------------------------------

static void draw_strikethrough(SDL_Renderer *renderer, int x, int y, int width,
                               float pixel_density)
{
    int thickness = (int)roundf(1.0f * pixel_density);
    if (thickness < 1)
        thickness = 1;
    SDL_FRect rect = { (float)x, (float)y, (float)width, (float)thickness };
    SDL_RenderFillRect(renderer, &rect);
}

// Forward declaration for sixel cache cleanup (used in rend_sdl3_destroy)
static void image_cache_clear(RendererSdl3Data *data);
static void lottie_cache_clear(RendererSdl3Data *data);

// Destroy an upload texture and, when it wraps one, its inner GPU texture.
// SDL_DestroyTexture does not free a GPU texture supplied through
// SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, so release it afterwards.
static void upload_texture_destroy(RendererSdl3Data *data, SDL_Texture **texture,
                                   SDL_GPUTexture **gpu_texture)
{
    if (texture && *texture) {
        SDL_DestroyTexture(*texture);
        *texture = NULL;
    }
    if (gpu_texture && *gpu_texture) {
        if (data && data->gpu_device)
            SDL_ReleaseGPUTexture(data->gpu_device, *gpu_texture);
        *gpu_texture = NULL;
    }
}

// Convert RGBA8 sRGB pixels to RGBA16F linear in a staging buffer reused
// across uploads. Used when the GPU cannot decode the image's sRGB texels.
static const uint8_t *image_linearize_rgba16f(RendererSdl3Data *data,
                                              const uint8_t *src, int w, int h)
{
    size_t need = (size_t)w * (size_t)h * 8u;
    if (data->image_staging_cap < need) {
        uint8_t *staging = realloc(data->image_staging, need);
        if (!staging)
            return NULL;
        data->image_staging = staging;
        data->image_staging_cap = need;
    }
    rend_linearize_rgba16f(src, data->image_staging, w, h);
    return data->image_staging;
}

// Bytes per pixel an upload texture of `format` takes, for the update pitch.
static size_t upload_bpp(UploadFormat format)
{
    return format == UPLOAD_LINEAR16F ? 8u : 4u;
}

// The upload format for an image texture. Reduced copies are CPU box averages
// already produced in linear light (RGBA16F); native images upload plain
// 8-bit sRGB texels when the GPU can decode them on sample, and fall back to
// the same RGBA16F staging conversion otherwise. Off the linear path the
// bytes are drawn as-is.
static UploadFormat image_upload_format(const RendererSdl3Data *data,
                                        bool reduced, bool gpu_failed)
{
    if (!data->linear_ok)
        return UPLOAD_SRGB8;
    if (!reduced && data->gpu_srgb_decode && !gpu_failed)
        return UPLOAD_SRGB8_GPU;
    return UPLOAD_LINEAR16F;
}

// Create an upload texture for `format`, filling *out_gpu with the inner GPU
// texture when the format wraps one. UPLOAD_SRGB8 and UPLOAD_SRGB8_DECODE are
// plain 8-bit RGBA32 textures: the first is drawn untouched (legacy sRGB
// blending), the second is decoded by the Lottie draw shader.
// UPLOAD_SRGB8_GPU is an RGBA32 SDL texture around an R8G8B8A8_UNORM_SRGB GPU
// texture: the sampler converts each texel to linear light before blending.
// UPLOAD_LINEAR16F is the RGBA16F format the GPU renderer accepts directly; it
// is tagged SRGB_LINEAR so SDL hands it to the linear target unchanged.
static SDL_Texture *upload_texture_create(RendererSdl3Data *data, int w, int h,
                                          UploadFormat format,
                                          SDL_GPUTexture **out_gpu)
{
    if (out_gpu)
        *out_gpu = NULL;
    if (format == UPLOAD_SRGB8_GPU) {
        if (!data->gpu_device)
            return NULL;
        SDL_GPUTextureCreateInfo info;
        SDL_zero(info);
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = (Uint32)w;
        info.height = (Uint32)h;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        SDL_GPUTexture *gpu = SDL_CreateGPUTexture(data->gpu_device, &info);
        if (!gpu)
            return NULL;
        SDL_PropertiesID props = SDL_CreateProperties();
        if (!props) {
            SDL_ReleaseGPUTexture(data->gpu_device, gpu);
            return NULL;
        }
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                              SDL_PIXELFORMAT_RGBA32);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER,
                              SDL_COLORSPACE_SRGB_LINEAR);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,
                              SDL_TEXTUREACCESS_STATIC);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, w);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, h);
        SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER,
                               gpu);
        SDL_Texture *tex = SDL_CreateTextureWithProperties(data->renderer, props);
        SDL_DestroyProperties(props);
        if (!tex) {
            SDL_ReleaseGPUTexture(data->gpu_device, gpu);
            return NULL;
        }
        if (out_gpu)
            *out_gpu = gpu;
        return tex;
    }
    if (format == UPLOAD_SRGB8 || format == UPLOAD_SRGB8_DECODE)
        return SDL_CreateTexture(data->renderer, SDL_PIXELFORMAT_RGBA32,
                                 SDL_TEXTUREACCESS_STATIC, w, h);
    SDL_PropertiesID props = SDL_CreateProperties();
    if (!props)
        return NULL;
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                          SDL_PIXELFORMAT_RGBA64_FLOAT);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER,
                          SDL_COLORSPACE_SRGB_LINEAR);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,
                          SDL_TEXTUREACCESS_STATIC);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, w);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, h);
    SDL_Texture *tex = SDL_CreateTextureWithProperties(data->renderer, props);
    SDL_DestroyProperties(props);
    return tex;
}

// Forward declaration for panel terminal building
static void build_panel_terminal(RendererSdl3Data *data, int slot);

// Free a slot's embedded terminal and content texture
static void panel_free_slot(RendererSdl3Data *data, int slot)
{
    if (slot < 0 || slot >= PORTTY_PANEL_MAX)
        return;
    PanelRender *pr = &data->panel_renders[slot];
    if (pr->tex) {
        SDL_DestroyTexture(pr->tex);
        pr->tex = NULL;
    }
    pr->w = 0;
    pr->h = 0;
    embedded_term_destroy(&pr->et);
}

// Free all panel terminals and textures
static void panels_free_all(RendererSdl3Data *data)
{
    for (int i = 0; i < PORTTY_PANEL_MAX; i++) {
        panel_free_slot(data, i);
    }
}

// Capture the GPU model + driver from SDL's GPU renderer device for the
// diagnostics report. SDL GPU owns the device here.
static void capture_sdl_gpu_info(RendererSdl3Data *data)
{
    data->gpu_name[0] = '\0';
    data->gpu_driver[0] = '\0';
    data->gpu_driver_libre = GPU_DRIVER_LIBRE_NO;
    SDL_PropertiesID rp = SDL_GetRendererProperties(data->renderer);
    if (!rp)
        return;
    SDL_GPUDevice *gpu = SDL_GetPointerProperty(rp, SDL_PROP_RENDERER_GPU_DEVICE_POINTER, NULL);
    if (!gpu)
        return; // not a GPU render driver
    SDL_PropertiesID dp = SDL_GetGPUDeviceProperties(gpu);
    if (!dp)
        return;

    const char *name = SDL_GetStringProperty(dp, SDL_PROP_GPU_DEVICE_NAME_STRING, NULL);
    const char *dname = SDL_GetStringProperty(dp, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, NULL);
    const char *dinfo = SDL_GetStringProperty(dp, SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING, NULL);
    const char *dver = SDL_GetStringProperty(dp, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, NULL);

    if (name && *name)
        snprintf(data->gpu_name, sizeof(data->gpu_name), "%s", name);

    data->gpu_driver_libre = rend_classify_gpu_driver_libre(dname, dinfo)
                                 ? GPU_DRIVER_LIBRE_YES
                                 : GPU_DRIVER_LIBRE_NO;
    rend_format_gpu_driver(data->gpu_driver, sizeof(data->gpu_driver),
                           dname, dinfo, dver);
}

// A fallback face comes and goes as the pool fills, but the atlas keys its
// glyphs on the path's identity record, so a face's glyphs survive the eviction
// of the face itself and a reload at any address finds them again.

bool rend_sdl3_init(RendererSdl3Data *data, SDL_Window *window_handle,
                    SDL_Renderer *renderer_handle, const PorttyConf *conf)
{
    data->window = window_handle;
    data->renderer = renderer_handle;
    data->gpu_device = NULL;
    data->gpu_srgb_decode = false;

    // Initialize fields
    data->font = NULL;
    data->cell_width = 0;
    data->cell_height = 0;
    data->char_width = 0;
    data->char_height = 0;
    data->font_ascent = 0;
    data->font_descent = 0;
    data->width = 0;
    data->height = 0;
    memset(&data->scroll, 0, sizeof(data->scroll));
    data->hint_name = NULL;
    data->gpu_name[0] = '\0';
    data->gpu_driver[0] = '\0';
    data->gpu_driver_libre = GPU_DRIVER_LIBRE_NO;
    data->resolve = NULL;
    rend_fallback_init(&data->fallback);
    data->font_size = 0;
    memset(&data->font_options, 0, sizeof(data->font_options));
    data->content_scale = 1.0f;
    data->display_scale = 0.0f;
    data->font_path = NULL;
    data->font_name_req = NULL;
    data->font_size_req = 0.0f;
    data->ft_hint_target = FT_LOAD_TARGET_LIGHT;
    memset(&data->panels, 0, sizeof(data->panels));
    memset(data->panel_renders, 0, sizeof(data->panel_renders));
    data->lottie_raster = NULL;
    data->lottie_defer = true;
    data->lottie_staging = NULL;
    data->lottie_staging_cap = 0;
    data->image_staging = NULL;
    data->image_staging_cap = 0;
    data->bg_texture = NULL;
    data->bg_gpu_texture = NULL;
    data->bg_upload = UPLOAD_SRGB8;
    data->bg_tex_w = 0;
    data->bg_tex_h = 0;
    data->bg_gpu_failed = false;
    data->bg_float_failed = false;
    data->bg_pixels = NULL;
    data->bg_pixels_cap = 0;
    data->row_cells = NULL;
    data->row_cells_cap = 0;
    data->linear_target = NULL;
    data->linear_w = 0;
    data->linear_h = 0;
    data->grid_target = NULL;
    data->grid_w = 0;
    data->grid_h = 0;
    data->grid_valid = false;
    data->grid_damage_pending = false;
    // Linear-light compositing requires SDL's Vulkan-based renderers ("gpu" or
    // "vulkan"), which honor the SRGB_LINEAR colorspace on float render targets
    // (linearize -> blend -> re-encode). The OpenGL/software renderers blend in
    // sRGB regardless, so there we skip the linear pass and draw straight
    // (legacy behavior).
    const char *rname = SDL_GetRendererName(data->renderer);
    data->linear_ok = (rname && (strcmp(rname, "gpu") == 0 || strcmp(rname, "vulkan") == 0));
    data->linear_selfcheck_done = false;
    term_colors_init(&data->colors, conf);
    vlog("Renderer '%s': linear-light compositing %s\n", rname ? rname : "(null)",
         data->linear_ok ? "enabled" : "disabled (sRGB blending)");

    // Whether the GPU can decode 8-bit sRGB texels itself before filtering
    // and blending. Decided once: images upload plain RGBA8 bytes through an
    // R8G8B8A8_UNORM_SRGB GPU texture when the format is supported for
    // sampling, and are converted to RGBA16F on the CPU otherwise.
    data->gpu_device = SDL_GetGPURendererDevice(data->renderer);
    data->gpu_srgb_decode =
        data->linear_ok && data->gpu_device &&
        SDL_GPUTextureSupportsFormat(data->gpu_device,
                                     SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
                                     SDL_GPU_TEXTURETYPE_2D,
                                     SDL_GPU_TEXTUREUSAGE_SAMPLER);
    vlog("Image upload: %s\n",
         !data->linear_ok        ? "8-bit sRGB (legacy blending)"
         : data->gpu_srgb_decode ? "8-bit sRGB, GPU sRGB decode"
                                 : "8-bit sRGB, RGBA16F fallback");

    // GPU model + driver for the diagnostics report (portable; "gpu" driver only).
    capture_sdl_gpu_info(data);
    if (data->gpu_name[0])
        vlog("GPU '%s' driver '%s'%s\n", data->gpu_name, data->gpu_driver,
             data->gpu_driver_libre == GPU_DRIVER_LIBRE_YES ? " (open source)" : "");

    // Host staging for texture uploads: a frame re-uploaded every tick (a
    // playing Lottie) is written straight into memory the GPU reads from, so
    // the upload costs no CPU copy. See rend_sdl3_upload.h.
    rend_gpu_upload_init(&data->upload, data->renderer);
    vlog("Texture upload staging: %s\n",
         rend_gpu_upload_available(&data->upload) ? "GPU" : "SDL");

    // GPU glyph-coverage shader. Only attempt on the linear-light backends
    // (gpu/vulkan) — the shader rides on the same float target. rend_shader_create
    // returns NULL for a neutral curve, a missing GPU device, or no SPIR-V, in
    // which case we keep the atlas-baked curve. font_ft_set_shader_curve_active
    // MUST run before the first glyph is rasterized (which happens on the first
    // draw, after this init), so rasterization bakes raw coverage iff the shader
    // is active — avoiding a double-applied curve.
    data->glyph_shader = NULL;
    if (data->linear_ok)
        data->glyph_shader =
            rend_shader_create(data->renderer, portty_text_gamma, portty_text_contrast);
    font_ft_set_shader_curve_active(data->glyph_shader != NULL);
    vlog("Glyph curve: %s\n",
         data->glyph_shader ? "GPU shader (luminance-scaled)" : "baked LUT (uniform)");

    // 8-bit Lottie upload decode. Halves the per-tick upload and drops the
    // CPU linearize; the shader's table is the value set the RGBA16F upload
    // carries, so the composited scene is unchanged. Falls back to that 16-bit
    // upload when the shader cannot be created (logged by the create).
    data->lottie_decode = NULL;
    if (data->linear_ok) {
        float rgb_lut[256], alpha_lut[256];
        rend_linear_upload_lut(rgb_lut, alpha_lut);
        data->lottie_decode = rend_decode_shader_create(
            data->renderer, rgb_lut, alpha_lut);
        if (!data->lottie_decode)
            vlog("Lottie upload: CPU linearize (RGBA16F)\n");
    }

    // Initialize glyph atlas
    if (!rend_sdl3_atlas_init(&data->atlas, data->renderer)) {
        vlog("Failed to initialize glyph atlas\n");
        return false;
    }
    // On the linear-light path, color-glyph texels are sRGB->linear decoded on
    // insert so the blit-out re-encode round-trips them (SDL never decodes
    // sampled texels). See rend_sdl3_atlas.h.
    data->atlas.linearize_color = data->linear_ok;

    // Initialize font backend with FreeType backend
    data->font = &font_backend_ft;
    if (!font_init(data->font)) {
        vlog("Failed to initialize font backend\n");
        rend_sdl3_atlas_destroy(&data->atlas);
        return false;
    }

    data->lottie_raster = lottie_raster_create();
    return true;
}

void rend_sdl3_destroy(RendererSdl3Data *data)
{
    if (!data)
        return;

    rend_gpu_upload_quit(&data->upload);

    // Destroy sixel texture cache
    image_cache_clear(data);

    // Destroy lottie texture cache and host-side vector scenes
    lottie_cache_clear(data);
    lottie_raster_destroy(data->lottie_raster);
    data->lottie_raster = NULL;
    free(data->lottie_staging);
    data->lottie_staging = NULL;
    data->lottie_staging_cap = 0;
    free(data->image_staging);
    data->image_staging = NULL;
    data->image_staging_cap = 0;

    upload_texture_destroy(data, &data->bg_texture, &data->bg_gpu_texture);
    free(data->bg_pixels);
    data->bg_pixels = NULL;
    data->bg_pixels_cap = 0;
    free(data->row_cells);
    data->row_cells = NULL;
    data->row_cells_cap = 0;

    // Destroy linear-light render target
    if (data->linear_target) {
        SDL_DestroyTexture(data->linear_target);
        data->linear_target = NULL;
    }
    if (data->grid_target) {
        SDL_DestroyTexture(data->grid_target);
        data->grid_target = NULL;
    }

    // Destroy GPU glyph-coverage shader (no-op if it was never created)
    rend_shader_destroy(data->glyph_shader);
    data->glyph_shader = NULL;
    rend_decode_shader_destroy(data->lottie_decode);
    data->lottie_decode = NULL;

    // Destroy panel textures
    panels_free_all(data);

    free(data->font_path);
    data->font_path = NULL;

    free(data->font_name_req);
    data->font_name_req = NULL;

    // Destroy glyph atlas
    rend_sdl3_atlas_destroy(&data->atlas);

    // Destroy fallback fonts and cache
    rend_fallback_destroy(&data->fallback, data->font);

    if (data->font) {
        font_destroy(data->font);
    }

    // Cleanup font resolver (deferred from rend_sdl3_load_fonts)
    if (data->resolve) {
        font_resolve_destroy(data->resolve);
        data->resolve = NULL;
    }
}

// The content scale the fonts are rasterized for: the requested scale, or
// the compositor's own when the requested one is not set (a window on a
// 2x display with no --dpi-scale gets the compositor's scale).
static float rend_sdl3_effective_content_scale(RendererSdl3Data *data,
                                               float requested)
{
    float content_scale = requested;
    if (content_scale <= 1.0f && data->display_scale > 1.0f)
        content_scale = data->display_scale;
    return content_scale;
}

// Load every font style for an already-resolved content scale. The
// resolver is created here, so the caller must not hold one.
static int rend_sdl3_load_fonts_at(RendererSdl3Data *data, float content_scale)
{
    if (data->resolve) {
        font_resolve_destroy(data->resolve);
        data->resolve = NULL;
    }
    data->resolve = font_resolve_init(&FONT_RESOLVE_BACKEND);
    if (!data->resolve) {
        fprintf(stderr, "Failed to initialize font resolver\n");
        return -1;
    }
    data->content_scale = content_scale;

    const char *hint_name = "none";
    if (data->ft_hint_target == FT_LOAD_TARGET_LIGHT)
        hint_name = "light";
    else if (data->ft_hint_target == FT_LOAD_TARGET_NORMAL)
        hint_name = "normal";
    else if (data->ft_hint_target == FT_LOAD_TARGET_MONO)
        hint_name = "mono";

    RendFontLoadResult r = { 0 };
    if (rend_load_fonts(&r, data->font, data->resolve, data->font_size_req,
                        data->font_name_req, data->ft_hint_target,
                        content_scale, hint_name) != 0) {
        font_resolve_destroy(data->resolve);
        data->resolve = NULL;
        return -1;
    }

    data->hint_name = r.hint_name;
    data->font_ascent = r.font_ascent;
    data->font_descent = r.font_descent;
    data->font_cap_height = r.font_cap_height;
    data->char_width = r.char_width;
    data->char_height = r.char_height;
    data->cell_width = r.cell_width;
    data->cell_height = r.cell_height;
    data->font_size = r.font_size;
    data->font_options = r.font_options;
    free(data->font_path);
    data->font_path = r.font_path;
    r.font_path = NULL;

    // Cell metrics changed — panel textures will rebuild on next draw pass
    panel_mgr_set_cell_size(&data->panels, data->cell_width, data->cell_height);

    return 0;
}

int rend_sdl3_load_fonts(RendererSdl3Data *data, float font_size, const char *font_name, int ft_hint_target)
{
    if (!data)
        return -1;

    // Remember the request: the fonts are re-rasterized from it when the
    // window moves to a display with another scale factor.
    free(data->font_name_req);
    data->font_name_req = font_name ? strdup(font_name) : NULL;
    data->font_size_req = font_size;
    data->ft_hint_target = ft_hint_target;

    return rend_sdl3_load_fonts_at(data,
                                   rend_sdl3_effective_content_scale(data, data->content_scale));
}

bool rend_sdl3_reload_fonts(RendererSdl3Data *data, float content_scale)
{
    if (data)
        rend_sdl3_invalidate_grid(data);
    if (!data || !data->font)
        return false;

    float effective = rend_sdl3_effective_content_scale(data, content_scale);
    if (!rend_content_scale_changed(data->content_scale, effective))
        return false; // the cell size cannot have moved

    float previous = data->content_scale;
    vlog("Fonts: re-rasterizing for content scale %.2f (was %.2f)\n",
         (double)effective, (double)previous);

    // Tear the old faces down. The atlas keys its glyphs on the font_data
    // pointers, and the new face can be allocated at the address of the
    // one it replaces, so the cache has to forget every entry before the
    // new faces exist.
    rend_fallback_destroy(&data->fallback, data->font);
    rend_fallback_init(&data->fallback);
    font_destroy(data->font);
    font_init(data->font);
    rend_sdl3_atlas_reset(&data->atlas);
    font_resolve_destroy(data->resolve);
    data->resolve = NULL;

    if (rend_sdl3_load_fonts_at(data, effective) != 0) {
        // The new scale did not work out — go back to the scale the fonts
        // were loaded for, so the terminal keeps its metrics.
        fprintf(stderr, "ERROR: Failed to reload fonts at scale %.2f, restoring %.2f\n",
                (double)effective, (double)previous);
        data->content_scale = previous;
        if (rend_sdl3_load_fonts_at(data, previous) != 0)
            fprintf(stderr, "ERROR: Failed to restore fonts at scale %.2f\n",
                    (double)previous);
        return false;
    }

    vlog("Fonts: reloaded, cell is now %dx%d px\n",
         data->cell_width, data->cell_height);
    return true;
}

// True while the draw pass walks the cells. The populate pass caches every
// glyph of the frame with the render queue empty and uploads it to the texture
// before drawing starts; a glyph rasterized later would sit in the staging
// buffer while the blit samples texels the GPU does not have yet. So the draw
// pass only reads the cache: a miss is a glyph the atlas could not hold, and
// it stays blank for this frame.
static bool g_atlas_draw_pass = false;

static bool atlas_inserts_allowed(void)
{
    return !g_atlas_draw_pass;
}

static RendSdl3AtlasEntry *cache_glyph(RendSdl3Atlas *atlas, void *font_data,
                                       uint32_t glyph_id, uint32_t color_key,
                                       GlyphBitmap *bitmap, bool downscale,
                                       int max_w, int max_h, bool center_horizontally,
                                       bool is_color)
{
    RendSdl3AtlasEntry *entry = rend_sdl3_atlas_lookup(atlas, font_data, glyph_id, color_key);
    if (entry)
        return entry;

    if (!atlas_inserts_allowed())
        return NULL;

    GlyphBitmap *scaled = rend_apply_glyph_layout(bitmap, downscale,
                                                  center_horizontally,
                                                  max_w, max_h);
    entry = rend_sdl3_atlas_insert(atlas, font_data, glyph_id, color_key,
                                   scaled ? scaled : bitmap, is_color);
    if (scaled) {
        free(scaled->pixels);
        free(scaled);
    }
    return entry;
}

// (rend_is_color_font moved to rend_common.c as rend_is_color_font)

// (rend_is_symbol_cell_cp moved to rend_common.c as rend_is_symbol_cell_cp)

static void blit_glyph(SDL_Renderer *renderer, RendSdl3Atlas *atlas,
                       RendSdl3AtlasEntry *entry,
                       int cell_x, int cell_y, int glyph_x_offset, int glyph_y_offset,
                       int avail_w, int avail_h, int font_ascent,
                       bool color_baked, uint8_t mod_r, uint8_t mod_g, uint8_t mod_b,
                       RendShaderState *shader, float bg_luma)
{
    if (!entry || entry->region.w <= 0)
        return;

    SDL_FRect src = { (float)entry->region.x, (float)entry->region.y,
                      (float)entry->region.w, (float)entry->region.h };
    SDL_FRect dst;
    if (entry->centered) {
        // Cell-center placement. After Commit A's clamp in
        // rend_downscale_bitmap, entry->region.{w,h} is provably bounded
        // by avail_{w,h}, so the bitmap fits inside the cell — no pad
        // branch needed. Blit is always 1:1 (no GPU scaling).
        dst = (SDL_FRect){
            floorf((float)cell_x + ((float)avail_w - (float)entry->region.w) * 0.5f),
            floorf((float)cell_y + ((float)avail_h - (float)entry->region.h) * 0.5f),
            (float)entry->region.w, (float)entry->region.h
        };
    } else {
        // Trust FreeType's bitmap bounds: anchor at cell_x + bitmap_left and
        // let the glyph overhang the cell. Row draw is two-pass — all cell
        // backgrounds in pass 1 before any glyph in pass 2 — so a small
        // overhang lands on top of an already-painted neighbor background.
        dst = (SDL_FRect){
            (float)cell_x + glyph_x_offset,
            (float)cell_y + font_ascent - glyph_y_offset,
            (float)entry->region.w, (float)entry->region.h
        };
    }
    if (!color_baked)
        SDL_SetTextureColorMod(atlas->texture, mod_r, mod_g, mod_b);

    // Non-color glyphs carry coverage in alpha and get the luminance-scaled
    // coverage curve from the GPU shader (when active). Color glyphs blend with
    // SDL's default shader. The shader is bound only around this one draw so
    // cursor/selection fills keep the default pipeline.
    bool use_shader = shader && !color_baked;
    if (use_shader) {
        rend_shader_set_bg_luma(shader, bg_luma);
        rend_shader_bind(shader);
    }
    SDL_RenderTexture(renderer, atlas->texture, &src, &dst);
    if (use_shader)
        rend_shader_unbind(shader);

    if (!color_baked)
        SDL_SetTextureColorMod(atlas->texture, 255, 255, 255);
}

// Look up or query fontconfig for a fallback font covering the given codepoint.
// Returns the cached font_path (may be NULL if no font was found).

// The pixel format for the background texture: like a native image, GPU sRGB
// decode when the linear path supports it, RGBA16F otherwise, and 8-bit sRGB
// when linear blending is off. A format that already failed to create falls
// back to the next one.
static UploadFormat bg_upload_format(const RendererSdl3Data *data)
{
    UploadFormat format = image_upload_format(data, false, data->bg_gpu_failed);
    if (format == UPLOAD_LINEAR16F && data->bg_float_failed)
        format = UPLOAD_SRGB8;
    return format;
}

// Ensure the background texture covers cols x rows cells. It grows only and
// is recreated when the compositing format changes.
static bool bg_texture_ensure(RendererSdl3Data *data, int cols, int rows)
{
    UploadFormat format = bg_upload_format(data);
    if (data->bg_texture && data->bg_upload == format &&
        data->bg_tex_w >= cols && data->bg_tex_h >= rows)
        return true;

    int new_w = data->bg_tex_w > cols ? data->bg_tex_w : cols;
    int new_h = data->bg_tex_h > rows ? data->bg_tex_h : rows;
    upload_texture_destroy(data, &data->bg_texture, &data->bg_gpu_texture);
    data->bg_tex_w = 0;
    data->bg_tex_h = 0;

    SDL_Texture *texture = upload_texture_create(data, new_w, new_h, format,
                                                 &data->bg_gpu_texture);
    if (!texture && format == UPLOAD_SRGB8_GPU) {
        vlog("Background texture: GPU sRGB8 failed (%s); using RGBA16F\n",
             SDL_GetError());
        data->bg_gpu_failed = true;
        format = bg_upload_format(data);
        texture = upload_texture_create(data, new_w, new_h, format,
                                        &data->bg_gpu_texture);
    }
    if (!texture && format == UPLOAD_LINEAR16F) {
        vlog("Background texture: RGBA16F failed (%s); using 8-bit sRGB\n",
             SDL_GetError());
        data->bg_float_failed = true;
        format = UPLOAD_SRGB8;
        texture = upload_texture_create(data, new_w, new_h, format,
                                        &data->bg_gpu_texture);
    }
    if (!texture) {
        vlog("Background texture: 8-bit sRGB failed (%s)\n", SDL_GetError());
        return false;
    }
    SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    data->bg_texture = texture;
    data->bg_upload = format;
    data->bg_tex_w = new_w;
    data->bg_tex_h = new_h;
    return true;
}

// Make sure the row array can hold `count` cells. The iterator produces at
// most display_cols entries for a row, however narrow or wide the stored row
// is after a resize.
static bool row_cells_ensure(RendererSdl3Data *data, int count)
{
    if (count <= 0)
        return false;
    if (data->row_cells_cap >= count)
        return true;
    RendRowCell *grown = realloc(data->row_cells, (size_t)count * sizeof(*grown));
    if (!grown) {
        vlog("Row cells: allocation for %d columns failed\n", count);
        return false;
    }
    data->row_cells = grown;
    data->row_cells_cap = count;
    return true;
}

// Fill the reusable row array from one iterator walk and report whether the
// row uses any underline, strikethrough or overline. Returns the number of
// cells produced.
static int fill_row_cells(RendererSdl3Data *data, TerminalBackend *term,
                          int unified_row, int display_cols,
                          bool *has_underline, bool *has_strikethrough,
                          bool *has_overline)
{
    if (has_underline)
        *has_underline = false;
    if (has_strikethrough)
        *has_strikethrough = false;
    if (has_overline)
        *has_overline = false;
    if (!row_cells_ensure(data, display_cols))
        return 0;

    TerminalRowIter it;
    terminal_row_iter_init(&it, term, unified_row, display_cols);
    RendRowCell *cells = data->row_cells;
    int n = 0;
    while (n < data->row_cells_cap && terminal_row_iter_next(&it)) {
        RendRowCell *rc = &cells[n++];
        rc->vt_col = it.vt_col;
        rc->vis_col = it.vis_col;
        rc->pres_w = it.pres_w;
        rc->cell = it.cell;
        if (has_underline && it.cell.attrs.underline)
            *has_underline = true;
        if (has_strikethrough && it.cell.attrs.strikethrough)
            *has_strikethrough = true;
        if (has_overline && it.cell.attrs.overline)
            *has_overline = true;
    }
    return n;
}

// Draw the cell backgrounds of rows [row_begin, row_end) as one texture, one
// texel per cell. The buffer is filled and uploaded immediately before the
// draw so each grid (main terminal, panel content, pager) shows its own
// colors. Default-background cells stay transparent, so images behind the
// text show through.
static void render_backgrounds(RendererSdl3Data *data, TerminalBackend *term,
                               int display_rows, int display_cols,
                               int scroll_offset, int row_begin, int row_end)
{
    int cols = display_cols;
    int rows = row_end - row_begin;
    if (cols <= 0 || rows <= 0)
        return;
    if (!bg_texture_ensure(data, cols, display_rows))
        return;

    size_t buffer_bytes = (size_t)cols * (size_t)rows * 4u;
    if (data->bg_pixels_cap < buffer_bytes) {
        uint8_t *grown = realloc(data->bg_pixels, buffer_bytes);
        if (!grown) {
            vlog("Background buffer: allocation failed\n");
            return;
        }
        data->bg_pixels = grown;
        data->bg_pixels_cap = buffer_bytes;
    }

    uint8_t *pixels = data->bg_pixels;
    memset(pixels, 0, buffer_bytes);
    for (int row = row_begin; row < row_end; row++) {
        int unified_row = row - scroll_offset;
        int cell_count = fill_row_cells(data, term, unified_row, display_cols,
                                        NULL, NULL, NULL);
        const RendRowCell *cells = data->row_cells;
        uint8_t *line = pixels + (size_t)(row - row_begin) * (size_t)cols * 4u;
        for (int i = 0; i < cell_count; i++) {
            const RendRowCell *rc = &cells[i];
            if (rc->cell.bg.is_default)
                continue;
            int width = rc->pres_w > 0 ? rc->pres_w : 1;
            int first = rc->vis_col < 0 ? 0 : rc->vis_col;
            int last = rc->vis_col + width;
            if (last > cols)
                last = cols; // a wide cell stops at the last column
            for (int col = first; col < last; col++) {
                uint8_t *p = line + (size_t)col * 4u;
                p[0] = rc->cell.bg.r;
                p[1] = rc->cell.bg.g;
                p[2] = rc->cell.bg.b;
                p[3] = 255;
            }
        }
    }

    const uint8_t *upload = pixels;
    int pitch = cols * 4;
    if (data->bg_upload == UPLOAD_LINEAR16F) {
        upload = image_linearize_rgba16f(data, pixels, cols, rows);
        if (!upload)
            return;
        pitch = cols * 8;
    }

    SDL_Rect update = { 0, row_begin, cols, rows };
    SDL_FRect src = { 0.0f, (float)row_begin, (float)cols, (float)rows };
    SDL_FRect dst = {
        0.0f,
        (float)(row_begin * data->cell_height),
        (float)(cols * data->cell_width),
        (float)(rows * data->cell_height)
    };
    SDL_FlushRenderer(data->renderer);
    if (!SDL_UpdateTexture(data->bg_texture, &update, upload, pitch)) {
        vlog("Background texture upload failed: %s\n", SDL_GetError());
        return;
    }
    SDL_RenderTexture(data->renderer, data->bg_texture, &src, &dst);
}

// Draw the selection highlight overlay for a single cell if it is inside
// the active selection range. Called from every exit path in render_cell
// so that shaped glyphs, box-drawing, and empty cells all get highlighted.
static void render_cell_selection(RendererSdl3Data *data, TerminalBackend *term,
                                  int row, int vt_col, int vis_col,
                                  int columns_to_consume, bool populate_only)
{
    if (populate_only)
        return;
    int scroll_offset = data->scroll.scroll_offset;
    int scrollback_row = scroll_offset - 1 - row;
    int unified_row = (scrollback_row >= 0) ? -(scrollback_row + 1) : (row - scroll_offset);
    if (!terminal_cell_in_selection(term, unified_row, vt_col))
        return;
    float sx = (float)(vis_col * data->cell_width);
    float sy = (float)(row * data->cell_height);
    float sw = (float)(columns_to_consume * data->cell_width);
    float sh = (float)data->cell_height;
    SDL_SetRenderDrawBlendMode(data->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(data->renderer, data->colors.selection_r, data->colors.selection_g,
                           data->colors.selection_b, data->colors.selection_a);
    SDL_FRect sel_rect = { sx, sy, sw, sh };
    SDL_RenderFillRect(data->renderer, &sel_rect);
    SDL_SetRenderDrawBlendMode(data->renderer, SDL_BLENDMODE_NONE);
}

// Look up (or, when inserts are allowed, rasterize and cache) one glyph of
// a resolved cluster route. A fallback face is re-ensured only on a miss:
// the routed face may have been evicted since the route was resolved.
static RendSdl3AtlasEntry *draw_cluster_glyph(
    RendererSdl3Data *data, const RendGlyphPlan *plan,
    const RendClusterRoute *route, uint32_t glyph_id, uint32_t atlas_gid,
    uint32_t color_key, uint8_t render_r, uint8_t render_g, uint8_t render_b,
    int budget_w)
{
    RendSdl3AtlasEntry *entry = rend_sdl3_atlas_lookup(
        &data->atlas, route->atlas_font_key, atlas_gid, color_key);
    if (!entry && atlas_inserts_allowed()) {
        if (route->style == FONT_STYLE_FALLBACK &&
            route->identity &&
            rend_fallback_ensure(&data->fallback, data->font, route->identity,
                                 data->font_size, &data->font_options,
                                 data->cell_width)) {
            font_set_presentation_box(data->font, route->style, plan->avail_w,
                                      plan->avail_h, plan->height_only_fit);
        }
        GlyphBitmap *gb = font_render_glyph_id(data->font, route->style,
                                               glyph_id, render_r, render_g,
                                               render_b);
        if (gb) {
            entry = cache_glyph(&data->atlas, route->atlas_font_key, atlas_gid,
                                color_key, gb, plan->downscale_glyph, budget_w,
                                plan->cache_h, plan->center_horizontally,
                                route->color_baked);
            data->font->free_glyph_bitmap(data->font, gb);
        } else {
            rend_sdl3_atlas_insert_empty(&data->atlas, route->atlas_font_key,
                                         atlas_gid, color_key);
        }
    }
    return entry;
}

// Draw one cell's glyphs from its resolved cluster route. The single place
// render colors are derived from the route's baked-color flag.
static void draw_cluster(RendererSdl3Data *data, const RendGlyphPlan *plan,
                         const RendClusterRoute *route, int cell_x, int cell_y,
                         int columns_to_consume, uint8_t r, uint8_t g,
                         uint8_t b, float bg_luma, bool populate_only)
{
    if (!route || route->num_glyphs <= 0)
        return;

    uint8_t render_r = route->color_baked ? r : 255;
    uint8_t render_g = route->color_baked ? g : 255;
    uint8_t render_b = route->color_baked ? b : 255;
    uint32_t color_key = route->color_baked
                             ? ((uint32_t)r << 16) | ((uint32_t)g << 8) | b
                             : 0xFFFFFF;

    ShapedGlyphs view = { 0 };
    view.num_glyphs = route->num_glyphs;
    view.glyph_ids = route->glyph_ids;
    view.x_positions = route->x_positions;
    view.x_advances = route->x_advances;

    RendRunGlyphSlot slots[32];
    int n_slots = 0;
    if (route->num_glyphs > 1 &&
        (plan->downscale_glyph || plan->center_horizontally))
        n_slots = rend_layout_shaped_run(&view, plan->avail_w, data->cell_width,
                                         columns_to_consume, slots,
                                         (int)(sizeof(slots) / sizeof(slots[0])));

    if (n_slots > 1) {
        for (int si = 0; si < n_slots; si++) {
            uint32_t gid = route->glyph_ids[slots[si].index];
            uint32_t atlas_gid = gid | ATLAS_RUN_GLYPH_TAG |
                                 ((uint32_t)slots[si].slot_cells << ATLAS_RUN_CELL_SHIFT);
            int slot_w = slots[si].slot_cells * data->cell_width;
            if (plan->downscale_glyph && slot_w > plan->avail_h)
                slot_w = plan->avail_h;
            RendSdl3AtlasEntry *entry =
                draw_cluster_glyph(data, plan, route, gid, atlas_gid, color_key,
                                   render_r, render_g, render_b, slot_w);
            if (!populate_only)
                blit_glyph(data->renderer, &data->atlas, entry,
                           cell_x + slots[si].x, cell_y,
                           entry ? entry->x_offset : 0,
                           entry ? entry->y_offset : 0,
                           slot_w, plan->avail_h, data->font_ascent,
                           route->color_baked, r, g, b, data->glyph_shader,
                           bg_luma);
        }
        return;
    }

    for (int gi = 0; gi < route->num_glyphs; gi++) {
        uint32_t gid = route->glyph_ids[gi];
        if (gid == 0)
            continue;
        uint32_t atlas_gid =
            (columns_to_consume >= 2) ? (gid | ATLAS_WIDE_GLYPH_TAG) : gid;
        RendSdl3AtlasEntry *entry =
            draw_cluster_glyph(data, plan, route, gid, atlas_gid, color_key,
                               render_r, render_g, render_b, plan->cache_w);
        if (!populate_only) {
            int x_off = route->x_positions[gi] + (entry ? entry->x_offset : 0);
            blit_glyph(data->renderer, &data->atlas, entry, cell_x, cell_y,
                       x_off, entry ? entry->y_offset : 0, plan->avail_w,
                       plan->avail_h, data->font_ascent, route->color_baked,
                       r, g, b, data->glyph_shader, bg_luma);
        }
    }
}

// Render a single cell (glyphs only; cursor is drawn separately).
// Cell must be pre-fetched by the caller (typically via TerminalRowIter).
// row:     display row (for draw position).
// vt_col:  libvterm column (for selection check).
// vis_col: visual column for draw position (may differ from vt_col on rows
//          with VS16-widened emoji).
// pres_w:  presentation width in cells (from iterator).
// under_block_cursor: the glyph sits under a visible block cursor and may
//          take the `cursor_text_color` override.
static void render_cell(RendererSdl3Data *data, TerminalBackend *term,
                        int row, int vt_col, int vis_col, int pres_w,
                        const TerminalCell *cell_in, bool populate_only,
                        bool under_block_cursor)
{
    TerminalCell cell = *cell_in;
    Uint8 r = cell.fg.r, g = cell.fg.g, b = cell.fg.b;

    // Dim/faint (SGR 2): blend foreground toward background. The opacity is
    // the `dim_opacity` config knob (default 0.6), so dim text stays legible
    // instead of the more aggressive kitty 0.4 default. Works for both
    // color-baked (emoji) and non-color-baked (text) glyph paths since the
    // blended color flows into both the atlas color_key and
    // SDL_SetTextureColorMod.
    if (cell.attrs.dim) {
        uint8_t bg_r = cell.bg.is_default ? 0 : cell.bg.r;
        uint8_t bg_g = cell.bg.is_default ? 0 : cell.bg.g;
        uint8_t bg_b = cell.bg.is_default ? 0 : cell.bg.b;
        float op = portty_dim_opacity;
        if (op < 0.0f)
            op = 0.0f;
        if (op > 1.0f)
            op = 1.0f;
        r = (Uint8)(r * op + bg_r * (1.0f - op));
        g = (Uint8)(g * op + bg_g * (1.0f - op));
        b = (Uint8)(b * op + bg_b * (1.0f - op));
    }

    // Block cursor: the glyph under it can be drawn in a dedicated color
    // (`cursor_text_color`). Applied after the dim blend so the configured
    // color wins outright; color-baked emoji glyphs carry their own colors
    // and ignore it.
    if (under_block_cursor && data->colors.cursor_text_set) {
        r = data->colors.cursor_text_r;
        g = data->colors.cursor_text_g;
        b = data->colors.cursor_text_b;
    }

    // Background perceptual luma (0..1) for the glyph-coverage shader's fg/bg
    // direction. Default-bg cells render over the black-cleared linear target,
    // so treat them as 0 — that keeps normal (light-on-dark) text neutral while
    // reverse video (explicit light bg) thickens. Rec.709 weights match the
    // shader's fg_luma.
    float bg_luma = cell.bg.is_default
                        ? 0.0f
                        : (0.2126f * cell.bg.r + 0.7152f * cell.bg.g +
                           0.0722f * cell.bg.b) /
                              255.0f;

    int columns_to_consume = pres_w > 0 ? pres_w : 1;

    if (cell.cp == 0) {
        // Empty cell - nothing to render, but still draw selection highlight
        render_cell_selection(data, term, row, vt_col, vis_col,
                              columns_to_consume, populate_only);
        return;
    }

    // Collect the cell's codepoint sequence. Single-codepoint cells —
    // ~99% of the grid — take the fast path with zero backend calls.
    // Multi-codepoint clusters (emoji ZWJ chains, flags, long combining
    // runs) come through `terminal_cell_get_grapheme` which routes to
    // bvt's grapheme arena and returns the full sequence regardless of
    // length. The 32-element local cap matches CFR_CLUSTER_MAX*2 — well
    // above any cluster the parser will commit.
    uint32_t cps[32];
    int cp_count;
    if (cell.grapheme_id == 0) {
        cps[0] = cell.cp;
        cp_count = 1;
    } else {
        int scroll_offset = data->scroll.scroll_offset;
        int scrollback_row = scroll_offset - 1 - row;
        int unified_row = (scrollback_row >= 0)
                              ? -(scrollback_row + 1)
                              : (row - scroll_offset);
        size_t n = terminal_cell_get_grapheme(term, unified_row, vt_col,
                                              cps, sizeof(cps) / sizeof(cps[0]));
        if (n == 0) {
            cps[0] = cell.cp;
            n = 1;
        }
        cp_count = (int)n;
    }

    // NERD FONTS HACK: Translate obsolete v2 codepoints to v3 equivalents
    for (int i = 0; i < cp_count; i++)
        cps[i] = rend_nf_translate_codepoint(cps[i]);

    // Procedural box drawing / block elements — render to pixel buffer
    // and cache in the atlas like a regular font glyph.
    if (cp_count == 1 && rend_boxdraw_is_supported(cps[0])) {
        uint32_t bd_cp = cps[0];
        int cell_x = vis_col * data->cell_width;
        int cell_y = row * data->cell_height;
        int avail_w = columns_to_consume * data->cell_width;
        int avail_h = data->cell_height;

        // Atlas key: sentinel font_data + codepoint as glyph_id. The bitmap
        // is a coverage mask (white ink, coverage in alpha), so one entry
        // serves every foreground colour and the blit tints it with the
        // cell's fg exactly as it does a font glyph.
        RendSdl3AtlasEntry *entry =
            rend_sdl3_atlas_lookup(&data->atlas, BOXDRAW_FONT_DATA,
                                   (int)bd_cp, 0xFFFFFF);

        if (!entry && atlas_inserts_allowed()) {
            GlyphBitmap *bmp = rend_boxdraw_render(bd_cp,
                                                   data->cell_width,
                                                   data->cell_height);
            if (bmp) {
                entry = rend_sdl3_atlas_insert(&data->atlas, BOXDRAW_FONT_DATA,
                                               (int)bd_cp, 0xFFFFFF, bmp, false);
                free(bmp->pixels);
                free(bmp);
            }
        }

        if (!populate_only && entry) {
            blit_glyph(data->renderer, &data->atlas, entry,
                       cell_x, cell_y, 0, 0,
                       avail_w, avail_h, data->font_ascent,
                       false, r, g, b, data->glyph_shader, bg_luma);
        }
        render_cell_selection(data, term, row, vt_col, vis_col,
                              columns_to_consume, populate_only);
        return;
    }

    // Select font style
    RendCellStyle cell_style = rend_resolve_cell_style(data->font,
                                                       cell.attrs.bold,
                                                       cell.attrs.italic,
                                                       cps, cp_count);

    // Width is authoritative from cell.width (the term backend enforces the
    // "VS16 → 2 cells" rule in convert_vterm_screen_cell). No render-time
    // width override needed here. See ARCHITECTURE.md "Emoji, symbol and Nerd Font rendering".

    if (cps[0] > 0x7F)
        vlog("render_cell: U+%04X style=%d emoji=%d cols=%d cell.w=%d\n",
             cps[0], cell_style.style, cell_style.use_emoji,
             columns_to_consume, cell.width);

    RendGlyphPlan plan;
    rend_plan_glyph(data->font, cell_style.style, cell_style.use_emoji, cps,
                    cp_count, data->cell_width, data->cell_height,
                    columns_to_consume, r, g, b, &plan);

    int cell_x = vis_col * data->cell_width;
    int cell_y = row * data->cell_height;

    const RendClusterRoute *route = rend_cluster_route(
        &data->fallback, data->font, data->resolve, cps, cp_count, cell_style,
        data->font_size, &data->font_options, data->cell_width);
    draw_cluster(data, &plan, route, cell_x, cell_y, columns_to_consume,
                 r, g, b, bg_luma, populate_only);

    render_cell_selection(data, term, row, vt_col, vis_col,
                          columns_to_consume, populate_only);
}

// Flush one coalesced SGR-underline run [vis_start, vis_end) on `row`, in the
// given style (1=single … 5=dashed) and color. Shared by the mid-row and
// end-of-row flushes in render_visible_cells.
static void flush_underline_run(RendererSdl3Data *data, int row, int vis_start,
                                int vis_end, unsigned int style, Uint8 r,
                                Uint8 g, Uint8 b)
{
    float pd = data->content_scale;
    int thickness = (int)roundf(1.0f * pd);
    if (thickness < 1)
        thickness = 1;
    int cell_y = row * data->cell_height;
    int underline_y = cell_y + data->font_ascent + (int)roundf(2.0f * pd);
    if (underline_y + thickness > cell_y + data->cell_height)
        underline_y = cell_y + data->cell_height - thickness;
    int run_x = vis_start * data->cell_width;
    int run_w = (vis_end - vis_start) * data->cell_width;
    SDL_SetRenderDrawColor(data->renderer, r, g, b, data->colors.underline_a);
    switch (style) {
    case UNDERLINE_SINGLE:
        draw_underline_single(data->renderer, run_x, underline_y, run_w, pd);
        break;
    case UNDERLINE_DOUBLE:
        draw_underline_double(data->renderer, run_x, underline_y, run_w, pd);
        break;
    case UNDERLINE_CURLY:
        draw_underline_curly(data->renderer, run_x, underline_y, run_w, pd, r, g, b);
        break;
    case UNDERLINE_DOTTED:
        draw_underline_dotted(data->renderer, run_x, underline_y, run_w, pd);
        break;
    case UNDERLINE_DASHED:
        draw_underline_dashed(data->renderer, run_x, underline_y, run_w, pd);
        break;
    }
}

// Flush one coalesced strikethrough run [vis_start, vis_end) on `row`.
static void flush_strike_run(RendererSdl3Data *data, int row, int vis_start,
                             int vis_end, Uint8 r, Uint8 g, Uint8 b)
{
    float pd = data->content_scale;
    int cell_y = row * data->cell_height;
    int strike_y = cell_y + data->font_ascent - data->font_cap_height / 2;
    int run_x = vis_start * data->cell_width;
    int run_w = (vis_end - vis_start) * data->cell_width;
    SDL_SetRenderDrawColor(data->renderer, r, g, b, 255);
    draw_strikethrough(data->renderer, run_x, strike_y, run_w, pd);
}

// Flush one coalesced overline run [vis_start, vis_end) on `row`. The rule
// sits on the cell's top edge, inset by one device pixel so it does not
// collide with the row above.
static void flush_overline_run(RendererSdl3Data *data, int row, int vis_start,
                               int vis_end, Uint8 r, Uint8 g, Uint8 b)
{
    float pd = data->content_scale;
    int thickness = (int)roundf(1.0f * pd);
    if (thickness < 1)
        thickness = 1;
    int cell_y = row * data->cell_height;
    int overline_y = cell_y + (int)roundf(1.0f * pd);
    if (overline_y + thickness > cell_y + data->cell_height)
        overline_y = cell_y + data->cell_height - thickness;
    int run_x = vis_start * data->cell_width;
    int run_w = (vis_end - vis_start) * data->cell_width;
    SDL_SetRenderDrawColor(data->renderer, r, g, b, 255);
    draw_overline(data->renderer, run_x, overline_y, run_w, pd);
}

/* TerminalCursorShape (term.h) → RendCursorShape (rend_common.h). The
 * values match; the switch keeps the two vocabularies decoupled. */
static RendCursorShape rend_cursor_shape_of(TerminalCursorShape s)
{
    switch (s) {
    case TERMINAL_CURSOR_UNDERLINE:
        return CURSOR_SHAPE_UNDERLINE;
    case TERMINAL_CURSOR_BAR:
        return CURSOR_SHAPE_BAR;
    case TERMINAL_CURSOR_BLOCK:
    default:
        return CURSOR_SHAPE_BLOCK;
    }
}

static void render_visible_cells(RendererSdl3Data *data, TerminalBackend *term,
                                 int display_rows, int display_cols,
                                 bool cursor_visible, bool populate_only, int scroll_offset,
                                 int row_begin, int row_end)
{
    g_atlas_draw_pass = !populate_only;
    TerminalPos cursor_pos = terminal_get_cursor_pos(term);
    // Hide the cursor when the terminal says it's not visible, when
    // cursor_visible (blink phase) is false, or when its row is outside the
    // visible window — either off the live screen or scrolled out of the
    // viewport (can also happen during resize before the shell repositions
    // the cursor). Unlike the old blanket scroll_offset == 0 check, the
    // cursor stays visible while scrolling as long as its row is on screen,
    // matching xterm behaviour after e.g. `clear` with scrollback preserved.
    int cursor_row = rend_live_row_to_display_row(scroll_offset, cursor_pos.row);
    bool cursor_row_visible = cursor_row >= 0 && cursor_row < display_rows;
    bool cursor_col_in_bounds = cursor_pos.col >= 0 && cursor_pos.col < display_cols;
    bool show_cursor = cursor_visible && cursor_row_visible && cursor_col_in_bounds &&
                       terminal_get_cursor_visible(term);
    RendCursorShape cursor_shape =
        rend_cursor_shape_of(terminal_get_cursor_shape(term));

    // Every cell background and the cursor are drawn before any glyph.
    // Glyph ink overhangs into the row below, so a background drawn after a
    // glyph would cover ink from the row above.
    if (!populate_only) {
        render_backgrounds(data, term, display_rows, display_cols,
                           scroll_offset, row_begin, row_end);
        // Draw the cursor under the glyphs. The shape comes from the
        // engine's DECSCUSR state; the fill color from the OSC 12 state,
        // falling back to the configured cursor color.
        if (show_cursor && cursor_row >= row_begin && cursor_row < row_end) {
            int unified_row = cursor_row - scroll_offset;
            TerminalRowIter it;
            terminal_row_iter_init(&it, term, unified_row, display_cols);
            while (terminal_row_iter_next(&it)) {
                if (it.vt_col == cursor_pos.col) {
                    float cx = (float)(it.vis_col * data->cell_width);
                    float cy = (float)(cursor_row * data->cell_height);
                    int cw = it.pres_w * data->cell_width;
                    int ch = data->cell_height;
                    Uint8 cr = data->colors.cursor_r;
                    Uint8 cg = data->colors.cursor_g;
                    Uint8 cb = data->colors.cursor_b;
                    uint32_t cur_rgb = 0;
                    if (terminal_get_cursor_color(term, &cur_rgb)) {
                        cr = (Uint8)((cur_rgb >> 16) & 0xff);
                        cg = (Uint8)((cur_rgb >> 8) & 0xff);
                        cb = (Uint8)(cur_rgb & 0xff);
                    }
                    RendCursorRect rr = rend_cursor_shape_rect(cursor_shape, cw, ch);
                    SDL_SetRenderDrawColor(data->renderer, cr, cg, cb, 255);
                    draw_rounded_rect(data->renderer, cx + (float)rr.x,
                                      cy + (float)rr.y, (float)rr.w,
                                      (float)rr.h, 2.0f);
                    break;
                }
            }
        }
    }

    for (int row = row_begin; row < row_end; row++) {
        int unified_row = row - scroll_offset;
        bool has_underline = false;
        bool has_strikethrough = false;
        bool has_overline = false;
        int cell_count = fill_row_cells(data, term, unified_row, display_cols,
                                        &has_underline, &has_strikethrough,
                                        &has_overline);
        const RendRowCell *cells = data->row_cells;

        // Pass 2: draw glyphs and selection overlays
        for (int i = 0; i < cell_count; i++) {
            const RendRowCell *rc = &cells[i];
            // Skip foreground rendering for invisible text (SGR 8)
            if (!rc->cell.attrs.invis) {
                bool under_block_cursor = show_cursor && cursor_row == row &&
                                          cursor_shape == CURSOR_SHAPE_BLOCK &&
                                          rc->vt_col == cursor_pos.col;
                render_cell(data, term, row, rc->vt_col, rc->vis_col, rc->pres_w,
                            &rc->cell, populate_only, under_block_cursor);
            }
        }
        if (populate_only)
            continue;

        // Pass 3: draw underlines as continuous spans across consecutive cells
        if (has_underline) {
            int vis_run_start = -1;
            int vis_run_end = 0;
            unsigned int run_style = 0;
            Uint8 run_r = 0, run_g = 0, run_b = 0;
            for (int i = 0; i < cell_count; i++) {
                const RendRowCell *rc = &cells[i];
                unsigned int cs = rc->cell.attrs.underline;
                Uint8 cr = rc->cell.ul_color.is_default ? data->colors.underline_r : rc->cell.ul_color.r;
                Uint8 cg = rc->cell.ul_color.is_default ? data->colors.underline_g : rc->cell.ul_color.g;
                Uint8 cb = rc->cell.ul_color.is_default ? data->colors.underline_b : rc->cell.ul_color.b;
                bool same_run = (run_style != 0 && cs == run_style && cr == run_r &&
                                 cg == run_g && cb == run_b);
                if (run_style != 0 && !same_run) {
                    flush_underline_run(data, row, vis_run_start, vis_run_end,
                                        run_style, run_r, run_g, run_b);
                    run_style = 0;
                }
                if (cs != 0 && run_style == 0) {
                    vis_run_start = rc->vis_col;
                    run_style = cs;
                    run_r = cr;
                    run_g = cg;
                    run_b = cb;
                }
                vis_run_end = rc->vis_col + rc->pres_w;
            }
            if (run_style != 0)
                flush_underline_run(data, row, vis_run_start, vis_run_end,
                                    run_style, run_r, run_g, run_b);
        }
        // Pass 4: draw strikethroughs as continuous spans across consecutive cells
        if (has_strikethrough) {
            int vis_run_start = -1;
            int vis_run_end = 0;
            bool in_run = false;
            Uint8 run_r = 0, run_g = 0, run_b = 0;
            for (int i = 0; i < cell_count; i++) {
                const RendRowCell *rc = &cells[i];
                bool cs = rc->cell.attrs.strikethrough;
                Uint8 cr = rc->cell.fg.r, cg = rc->cell.fg.g, cb = rc->cell.fg.b;
                bool same_run = in_run && cs && cr == run_r && cg == run_g && cb == run_b;
                if (in_run && !same_run) {
                    flush_strike_run(data, row, vis_run_start, vis_run_end, run_r,
                                     run_g, run_b);
                    in_run = false;
                }
                if (cs && !in_run) {
                    vis_run_start = rc->vis_col;
                    in_run = true;
                    run_r = cr;
                    run_g = cg;
                    run_b = cb;
                }
                vis_run_end = rc->vis_col + rc->pres_w;
            }
            if (in_run)
                flush_strike_run(data, row, vis_run_start, vis_run_end, run_r,
                                 run_g, run_b);
        }
        // Pass 5: draw overlines as continuous spans across consecutive cells
        if (has_overline) {
            int vis_run_start = -1;
            int vis_run_end = 0;
            bool in_run = false;
            Uint8 run_r = 0, run_g = 0, run_b = 0;
            for (int i = 0; i < cell_count; i++) {
                const RendRowCell *rc = &cells[i];
                bool cs = rc->cell.attrs.overline;
                Uint8 cr = rc->cell.fg.r, cg = rc->cell.fg.g, cb = rc->cell.fg.b;
                bool same_run = in_run && cs && cr == run_r && cg == run_g && cb == run_b;
                if (in_run && !same_run) {
                    flush_overline_run(data, row, vis_run_start, vis_run_end, run_r,
                                       run_g, run_b);
                    in_run = false;
                }
                if (cs && !in_run) {
                    vis_run_start = rc->vis_col;
                    in_run = true;
                    run_r = cr;
                    run_g = cg;
                    run_b = cb;
                }
                vis_run_end = rc->vis_col + rc->pres_w;
            }
            if (in_run)
                flush_overline_run(data, row, vis_run_start, vis_run_end, run_r,
                                   run_g, run_b);
        }
    }
}

// The image's identity for the texture cache.
//
// The public id is only unique WITHIN one protocol's id space: kitty's
// client-chosen i= and the engine's own counter hand out the same
// numbers, and the engine lets a kitty image and an iTerm2 image with
// the same id coexist. The handle is the engine's own identity for an
// image — unique across the protocols, never reused — so the cache
// keys on it.
static inline uint64_t image_identity(const CfrImage *img)
{
    return img->handle;
}

// Does this placement belong to this image? Same reasoning as
// image_identity: the placement names its image by the handle.
static inline bool placement_belongs_to(const CfrImagePlacement *pl,
                                        const CfrImage *img)
{
    return pl->image_handle == img->handle;
}

// Destroy all cached sixel textures
static void image_cache_clear(RendererSdl3Data *data)
{
    for (int i = 0; i < data->image_cache_count; i++) {
        upload_texture_destroy(data, &data->image_cache[i].texture,
                               &data->image_cache[i].gpu_texture);
    }
    data->image_cache_count = 0;
}

// Drop cached textures whose image is no longer live, so the cache
// tracks the engine's current image set (and frees textures for evicted /
// scrolled-off / cleared images). O(cache * live) but both are small.
static void image_cache_reconcile(RendererSdl3Data *data, const CfrImage *imgs, int count)
{
    for (int i = 0; i < data->image_cache_count;) {
        bool live = false;
        for (int j = 0; j < count; j++) {
            if (image_identity(&imgs[j]) == data->image_cache[i].handle) {
                live = true;
                break;
            }
        }
        if (live) {
            i++;
        } else {
            upload_texture_destroy(data, &data->image_cache[i].texture,
                                   &data->image_cache[i].gpu_texture);
            data->image_cache[i] = data->image_cache[--data->image_cache_count];
        }
    }
}

// Image texture cache.
//
// An entry is either the native upload of an image's whole pixel buffer or a
// CPU box-reduced crop of it (see rend_downscale_rgba and
// rend_pick_shrink_factors). Every draw names a crop and a destination box;
// a version change (animation) re-uploads in place, a size change recreates
// the texture, and a variant is keyed on its crop and shrink factors.
static bool image_entry_matches(const ImageCacheEntry *e, uint64_t handle,
                                int kx, int ky,
                                int sx, int sy, int sw, int sh)
{
    if (e->handle != handle)
        return false;
    bool entry_variant = e->kx > 1 || e->ky > 1;
    bool want_variant = kx > 1 || ky > 1;
    if (entry_variant != want_variant)
        return false;
    if (!want_variant)
        return true; // one native texture per image, whole buffer
    return e->kx == kx && e->ky == ky &&
           e->src_x == sx && e->src_y == sy &&
           e->src_w == sw && e->src_h == sh;
}

static void image_cache_remove(RendererSdl3Data *data, int i)
{
    upload_texture_destroy(data, &data->image_cache[i].texture,
                           &data->image_cache[i].gpu_texture);
    data->image_cache[i] = data->image_cache[--data->image_cache_count];
}

static bool image_gpu_failed_for(RendererSdl3Data *data, const CfrImage *img,
                                 int kx, int ky,
                                 int sx, int sy, int sw, int sh)
{
    uint64_t handle = image_identity(img);
    for (int i = 0; i < data->image_cache_count; i++) {
        ImageCacheEntry *e = &data->image_cache[i];
        if (image_entry_matches(e, handle, kx, ky, sx, sy, sw, sh))
            return e->gpu_failed;
    }
    return false;
}

static void image_mark_gpu_failed(RendererSdl3Data *data, const CfrImage *img,
                                  int kx, int ky,
                                  int sx, int sy, int sw, int sh)
{
    uint64_t handle = image_identity(img);
    for (int i = 0; i < data->image_cache_count; i++) {
        ImageCacheEntry *e = &data->image_cache[i];
        if (image_entry_matches(e, handle, kx, ky, sx, sy, sw, sh)) {
            e->gpu_failed = true;
            return;
        }
    }
}

// The cached texture for this image and geometry, or NULL when it must be
// (re)built. A stale version or a changed size is a miss; image_cache_store
// then refreshes the same entry in place.
static SDL_Texture *image_cache_lookup(RendererSdl3Data *data, const CfrImage *img,
                                       int kx, int ky,
                                       int sx, int sy, int sw, int sh,
                                       int tw, int th)
{
    uint64_t handle = image_identity(img);
    for (int i = 0; i < data->image_cache_count; i++) {
        ImageCacheEntry *e = &data->image_cache[i];
        if (!image_entry_matches(e, handle, kx, ky, sx, sy, sw, sh))
            continue;
        if (!e->texture ||
            e->upload != image_upload_format(data, kx > 1 || ky > 1,
                                             e->gpu_failed) ||
            e->w != tw || e->h != th || e->version != img->version)
            return NULL;
        return e->texture;
    }
    return NULL;
}

// Upload `pixels` (tw x th, `pitch` bytes per row) into the cache entry for
// this image and geometry, creating or resizing it as needed.
static SDL_Texture *image_cache_store(RendererSdl3Data *data, const CfrImage *img,
                                      int kx, int ky,
                                      int sx, int sy, int sw, int sh,
                                      int tw, int th, UploadFormat format,
                                      const uint8_t *pixels, int pitch)
{
    uint64_t handle = image_identity(img);
    int slot = -1;
    for (int i = 0; i < data->image_cache_count; i++) {
        if (image_entry_matches(&data->image_cache[i], handle, kx, ky,
                                sx, sy, sw, sh)) {
            slot = i;
            break;
        }
    }

    if (slot < 0) {
        // Bound the number of variants one image may keep (a resize changes
        // the box of a live placement, which would otherwise accumulate).
        int variants = 0, oldest = -1;
        for (int i = 0; i < data->image_cache_count; i++) {
            if (data->image_cache[i].handle != handle)
                continue;
            if (oldest < 0)
                oldest = i;
            variants++;
        }
        if (variants >= IMAGE_VARIANTS_MAX && oldest >= 0)
            image_cache_remove(data, oldest);

        if (data->image_cache_count >= IMAGE_CACHE_MAX) {
            // Cache full (>256 simultaneous images — effectively never).
            // Recycle this image's oldest entry, else skip rather than leak
            // an uncached texture.
            int victim = -1;
            for (int i = 0; i < data->image_cache_count; i++) {
                if (data->image_cache[i].handle == handle) {
                    victim = i;
                    break;
                }
            }
            if (victim < 0)
                return NULL;
            image_cache_remove(data, victim);
        }
        slot = data->image_cache_count++;
        ImageCacheEntry *ne = &data->image_cache[slot];
        memset(ne, 0, sizeof(*ne));
        ne->handle = handle;
        ne->id = img->id;
        ne->kx = kx;
        ne->ky = ky;
        ne->src_x = sx;
        ne->src_y = sy;
        ne->src_w = sw;
        ne->src_h = sh;
    }

    ImageCacheEntry *e = &data->image_cache[slot];
    // A change of upload format (linear fallback, GPU decode availability)
    // cannot update a texture in place.
    if (e->texture && (e->w != tw || e->h != th || e->upload != format)) {
        upload_texture_destroy(data, &e->texture, &e->gpu_texture);
    }
    if (!e->texture) {
        e->texture = upload_texture_create(data, tw, th, format,
                                           &e->gpu_texture);
        if (!e->texture)
            return NULL;
        SDL_SetTextureBlendMode(e->texture, SDL_BLENDMODE_BLEND);
    }
    if (!SDL_UpdateTexture(e->texture, NULL, pixels, pitch)) {
        upload_texture_destroy(data, &e->texture, &e->gpu_texture);
        return NULL;
    }

    e->id = img->id;
    e->handle = handle;
    e->version = img->version;
    e->w = tw;
    e->h = th;
    e->upload = format;
    e->kx = kx;
    e->ky = ky;
    e->src_x = sx;
    e->src_y = sy;
    e->src_w = sw;
    e->src_h = sh;
    return e->texture;
}

static SDL_Texture *image_get_texture(RendererSdl3Data *data, const CfrImage *img,
                                      int sx, int sy, int sw, int sh,
                                      int dst_w, int dst_h, SDL_FRect *out_src)
{
    // CfrImage dimensions are physical (coffer pre-converts). Use buf_w/buf_h
    // for the texture (native pixel buffer size) and width_px/height_px for
    // the display (destination rect, handled by the caller).
    int bw = img->buf_w > 0 ? img->buf_w : img->width_px;
    int bh = img->buf_h > 0 ? img->buf_h : img->height_px;
    if (bw < 1)
        bw = 1;
    if (bh < 1)
        bh = 1;

    // Clients may name a sub-rect that runs past the image; the CPU path
    // below must not read out of bounds, and a source rect wider than the
    // texture would be clamped by SDL anyway.
    if (sx < 0) {
        sw += sx;
        sx = 0;
    }
    if (sy < 0) {
        sh += sy;
        sy = 0;
    }
    if (sx >= bw)
        sx = bw - 1;
    if (sy >= bh)
        sy = bh - 1;
    if (sw > bw - sx)
        sw = bw - sx;
    if (sh > bh - sy)
        sh = bh - sy;
    if (sw < 1)
        sw = 1;
    if (sh < 1)
        sh = 1;

    int kx, ky;
    rend_pick_shrink_factors(sw, sh, dst_w, dst_h, &kx, &ky);

    int tw = (kx > 1) ? sw / kx : bw;
    int th = (ky > 1) ? sh / ky : bh;
    if (tw < 1)
        tw = 1;
    if (th < 1)
        th = 1;

    SDL_Texture *tex = image_cache_lookup(data, img, kx, ky, sx, sy, sw, sh,
                                          tw, th);
    if (tex) {
        // A reduced texture holds only the crop, so it is drawn whole; a
        // native one holds the buffer, so the draw keeps the crop.
        if (out_src)
            *out_src = (kx > 1 || ky > 1)
                           ? (SDL_FRect){ 0.0f, 0.0f, (float)tw, (float)th }
                           : (SDL_FRect){ (float)sx, (float)sy,
                                          (float)sw, (float)sh };
        return tex;
    }

    if (kx > 1 || ky > 1) {
        // Take the bulk of the shrink on the CPU: an exact box average in
        // premultiplied space, decoded to linear light on the linear path so
        // the reduced pixels already match the upload texture's space.
        int rw = 0, rh = 0;
        const uint8_t *crop =
            img->rgba + ((size_t)sy * (size_t)bw + (size_t)sx) * 4;
        UploadFormat format = image_upload_format(data, true, false);
        uint8_t *reduced = data->linear_ok
                               ? rend_downscale_rgba16f(crop, bw, sw, sh, kx, ky,
                                                        &rw, &rh)
                               : rend_downscale_rgba(crop, bw, sw, sh, kx, ky,
                                                     &rw, &rh);
        if (reduced) {
            tex = image_cache_store(data, img, kx, ky, sx, sy, sw, sh,
                                    rw, rh, format, reduced,
                                    rw * (int)upload_bpp(format));
            free(reduced);
            if (tex) {
                if (out_src)
                    *out_src = (SDL_FRect){ 0.0f, 0.0f, (float)rw, (float)rh };
                return tex;
            }
        }
        // Reduction unavailable (out of memory) — fall back to the sampler.
        kx = ky = 1;
        tw = bw;
        th = bh;
        tex = image_cache_lookup(data, img, kx, ky, sx, sy, sw, sh, tw, th);
    }
    if (!tex) {
        UploadFormat format = image_upload_format(
            data, false,
            image_gpu_failed_for(data, img, kx, ky, sx, sy, sw, sh));
        const uint8_t *pixels = img->rgba;
        int pitch = bw * 4;
        if (format == UPLOAD_LINEAR16F) {
            pixels = image_linearize_rgba16f(data, img->rgba, bw, bh);
            if (!pixels)
                return NULL;
            pitch = bw * 8;
        }
        tex = image_cache_store(data, img, kx, ky, sx, sy, sw, sh, tw, th,
                                format, pixels, pitch);
        if (!tex && format == UPLOAD_SRGB8_GPU) {
            // The GPU texture could not be created for this image: remember
            // it and upload the RGBA16F fallback for this image only.
            vlog("GPU sRGB8 image texture failed (%s); using RGBA16F\n",
                 SDL_GetError());
            image_mark_gpu_failed(data, img, kx, ky, sx, sy, sw, sh);
            pixels = image_linearize_rgba16f(data, img->rgba, bw, bh);
            if (pixels)
                tex = image_cache_store(data, img, kx, ky, sx, sy, sw, sh,
                                        tw, th, UPLOAD_LINEAR16F, pixels,
                                        bw * 8);
        }
        if (!tex)
            return NULL;
    }

    if (out_src)
        *out_src = (SDL_FRect){ (float)sx, (float)sy, (float)sw, (float)sh };
    return tex;
}

// Render inline images on top of the terminal. The engine returns each
// image's anchor as a unified row (>= 0 visible, < 0 scrollback); the
// display row is unified_row + scroll_offset, identical to how cells map.
//
// negative_z selects the render pass: kitty draws z_index < 0 placements
// behind text (before the cell pass) and z_index >= 0 placements on top
// (after). Sixel/iTerm2 images are 1:1 (z_index 0) and always draw in the
// non-negative pass. Lottie is a separate subsystem (own cache).
static void render_images(RendererSdl3Data *data, TerminalBackend *term,
                          bool negative_z)
{
    int count = 0;
    const CfrImage *imgs = terminal_get_images(term, &count);
    image_cache_reconcile(data, imgs, count);
    if (count == 0)
        return;

    // CfrImage dimensions are already physical (coffer pre-converts in
    // cfr_img_get). No content_scale conversion needed here.
    int pl_count = 0;
    const CfrImagePlacement *pls =
        terminal_get_image_placements(term, &pl_count);

    for (int i = 0; i < count; i++) {
        const CfrImage *img = &imgs[i];

        if (img->source == IMG_SRC_KITTY) {
            // Kitty images have no intrinsic anchor; they render only via
            // their placements. Draw the ones matching this pass.
            for (int j = 0; j < pl_count; j++) {
                const CfrImagePlacement *pl = &pls[j];
                if (!placement_belongs_to(pl, img))
                    continue;
                bool neg = pl->z_index < 0;
                if (neg != negative_z)
                    continue;

                int screen_row = pl->row + data->scroll.scroll_offset;
                int px = pl->col * data->cell_width;
                int py = screen_row * data->cell_height;
                int box_w = pl->cols * data->cell_width;
                int box_h = pl->rows * data->cell_height;

                // X=/Y= shift the image inside its first cell.
                px += pl->cell_off_x;
                py += pl->cell_off_y;

                if (py + box_h <= 0 || py >= data->height)
                    continue;
                if (px + box_w <= 0 || px >= data->width)
                    continue;

                // Source rectangle (kitty crops/sub-rects); default whole.
                int src_x = pl->src_x;
                int src_y = pl->src_y;
                int src_w = pl->src_w > 0 ? pl->src_w : img->width_px;
                int src_h = pl->src_h > 0 ? pl->src_h : img->height_px;

                SDL_FRect src;
                SDL_Texture *tex = image_get_texture(data, img, src_x, src_y,
                                                     src_w, src_h, box_w, box_h,
                                                     &src);
                if (!tex)
                    continue;

                SDL_FRect dst = {
                    (float)px, (float)py, (float)box_w, (float)box_h
                };
                SDL_RenderTexture(data->renderer, tex, &src, &dst);
            }
            continue;
        }

        // Sixel / iTerm2: 1:1, z_index == 0 (non-negative pass only).
        if (negative_z)
            continue;

        int screen_row = img->row + data->scroll.scroll_offset;
        int px = img->col * data->cell_width;
        int py = screen_row * data->cell_height;

        // width_px/height_px are already physical — use directly.
        int scaled_w = img->width_px;
        int scaled_h = img->height_px;

        if (py + scaled_h <= 0 || py >= data->height)
            continue;
        if (px + scaled_w <= 0 || px >= data->width)
            continue;

        // Whole image (sixel is 1:1; iTerm2's width/height hints may ask
        // for a smaller display, which takes the reduced path).
        int buf_w = img->buf_w > 0 ? img->buf_w : img->width_px;
        int buf_h = img->buf_h > 0 ? img->buf_h : img->height_px;
        SDL_FRect src;
        SDL_Texture *tex = image_get_texture(data, img, 0, 0, buf_w, buf_h,
                                             scaled_w, scaled_h, &src);
        if (!tex)
            continue;

        SDL_FRect dst = { (float)px, (float)py, (float)scaled_w,
                          (float)scaled_h };
        SDL_RenderTexture(data->renderer, tex, &src, &dst);
    }
}

// ---------------------------------------------------------------------------
// Lottie animation rasterization and rendering
// ---------------------------------------------------------------------------

static void lottie_cache_clear(RendererSdl3Data *data)
{
    for (int i = 0; i < data->lottie_cache_count; i++) {
        upload_texture_destroy(data, &data->lottie_cache[i].texture,
                               &data->lottie_cache[i].gpu_texture);
    }
    data->lottie_cache_count = 0;
}

static void lottie_cache_reconcile(RendererSdl3Data *data,
                                   const CfrLottie *anims, int count)
{
    for (int i = 0; i < data->lottie_cache_count;) {
        bool live = false;
        for (int j = 0; anims && j < count; j++) {
            if (anims[j].handle == data->lottie_cache[i].handle) {
                live = true;
                break;
            }
        }
        if (live) {
            i++;
        } else {
            upload_texture_destroy(data, &data->lottie_cache[i].texture,
                                   &data->lottie_cache[i].gpu_texture);
            data->lottie_cache[i] =
                data->lottie_cache[--data->lottie_cache_count];
        }
    }
}

// Convert the raster's straight-alpha sRGB pixels to the active compositing
// space. The staging allocation is reused; unchanged frames never reach here.
// Only UPLOAD_LINEAR16F needs the conversion: the 8-bit modes hand the raster
// straight to SDL, and the GPU sRGB texture or the decode shader converts the
// texels at draw time.
static const uint8_t *lottie_upload_pixels(RendererSdl3Data *data,
                                           const uint8_t *rgba, int w, int h,
                                           UploadFormat format)
{
    if (format != UPLOAD_LINEAR16F)
        return rgba;
    size_t need = (size_t)w * (size_t)h * 8u;
    if (data->lottie_staging_cap < need) {
        uint8_t *staging = realloc(data->lottie_staging, need);
        if (!staging)
            return NULL;
        data->lottie_staging = staging;
        data->lottie_staging_cap = need;
    }
    rend_linearize_rgba16f(rgba, data->lottie_staging, w, h);
    return data->lottie_staging;
}

// The upload format for Lottie frames in the current compositing space. The
// GPU sRGB texture decodes texels in the sampler when the format is available
// for this entry; next is the 8-bit decode shader where SPIR-V exists; the
// RGBA16F staging upload stays as the fallback (no SPIR-V, or a linear
// renderer output where SDL decodes the texels itself).
static UploadFormat lottie_upload_mode(const RendererSdl3Data *data,
                                       bool gpu_failed)
{
    if (!data->linear_ok)
        return UPLOAD_SRGB8;
    if (data->gpu_srgb_decode && !gpu_failed)
        return UPLOAD_SRGB8_GPU;
    return data->lottie_decode ? UPLOAD_SRGB8_DECODE : UPLOAD_LINEAR16F;
}

static LottieCacheEntry *lottie_cache_find(RendererSdl3Data *data,
                                           uint64_t handle)
{
    for (int i = 0; i < data->lottie_cache_count; i++) {
        if (data->lottie_cache[i].handle == handle)
            return &data->lottie_cache[i];
    }
    return NULL;
}

static LottieCacheEntry *lottie_cache_entry(RendererSdl3Data *data,
                                            uint64_t handle)
{
    LottieCacheEntry *entry = lottie_cache_find(data, handle);
    if (entry)
        return entry;
    if (data->lottie_cache_count >= LOTTIE_CACHE_MAX)
        return NULL;
    entry = &data->lottie_cache[data->lottie_cache_count++];
    memset(entry, 0, sizeof(*entry));
    entry->handle = handle;
    return entry;
}

// The texture for a frame of `format`, created or re-created when the raster
// size or the upload format changed.
static SDL_Texture *lottie_texture_for(RendererSdl3Data *data,
                                       LottieCacheEntry *entry, int w, int h,
                                       UploadFormat format)
{
    if (entry->texture && (entry->w != w || entry->h != h ||
                           entry->upload != format)) {
        upload_texture_destroy(data, &entry->texture, &entry->gpu_texture);
        entry->ready = false;
    }
    if (!entry->texture) {
        entry->texture = upload_texture_create(data, w, h, format,
                                               &entry->gpu_texture);
        if (!entry->texture)
            return NULL;
        SDL_SetTextureBlendMode(entry->texture, SDL_BLENDMODE_BLEND);
        /* The raster is drawn at its own device-pixel size (see
         * render_lottie_layer), so a sampler filter could only blend
         * sRGB-encoded texels before the decode sees them. */
        if (format == UPLOAD_SRGB8_DECODE || format == UPLOAD_SRGB8_GPU)
            SDL_SetTextureScaleMode(entry->texture, SDL_SCALEMODE_NEAREST);
        entry->ready = false;
    }
    entry->w = w;
    entry->h = h;
    entry->upload = format;
    return entry->texture;
}

// The sink that owns Lottie uploads: the rasterizer draws into the texture's
// staging memory when the GPU can stage it, and the copy is queued for after
// the frame is presented (see rend_gpu_upload_commit). The frame a draw samples
// is therefore the one uploaded a tick earlier.
static void lottie_sink_begin(void *user, LottieRasterTarget *target)
{
    RendererSdl3Data *data = user;
    if (target->w <= 0 || target->h <= 0)
        return;
    LottieCacheEntry *entry = lottie_cache_entry(data, target->handle);
    if (!entry)
        return;
    UploadFormat format = lottie_upload_mode(data, entry->gpu_failed);
    if (!lottie_texture_for(data, entry, target->w, target->h, format)) {
        if (format != UPLOAD_SRGB8_GPU)
            return;
        vlog("GPU sRGB8 Lottie texture failed (%s); falling back\n",
             SDL_GetError());
        entry->gpu_failed = true;
        format = lottie_upload_mode(data, entry->gpu_failed);
        if (!lottie_texture_for(data, entry, target->w, target->h, format))
            return;
    }

    if (format == UPLOAD_SRGB8_DECODE || format == UPLOAD_SRGB8_GPU) {
        size_t bytes = (size_t)target->w * (size_t)target->h * 4u;
        target->pixels = rend_gpu_upload_begin(&data->upload, bytes);
    }
}

static void lottie_sink_end(void *user, const LottieRasterTarget *target,
                            bool ok)
{
    RendererSdl3Data *data = user;
    LottieCacheEntry *entry = lottie_cache_find(data, target->handle);

    if (data->upload.mapping) {
        /* The rasterizer drew straight into the staging mapping. Tail-frame
         * uploads are parked until the present so the copy never sits between
         * two frames; the first upload of a texture is submitted now because
         * the frame about to be drawn has no earlier pixels to show. */
        bool defer = data->lottie_defer && entry && entry->ready;
        if (!ok || !entry || !entry->texture ||
            target->pixels != data->upload.mapping) {
            rend_gpu_upload_abort(&data->upload);
            return;
        }
        if (!rend_gpu_upload_commit(&data->upload, entry->texture,
                                    target->w, target->h, defer)) {
            /* Never sample a texture whose pixels are undefined: rebuild it
             * on the next tick. */
            upload_texture_destroy(data, &entry->texture, &entry->gpu_texture);
            entry->ready = false;
            return;
        }
        entry->ready = true;
        entry->raster_rev = target->raster_rev;
        return;
    }

    if (!ok || !entry || !entry->texture || !target->pixels)
        return;
    const uint8_t *pixels = lottie_upload_pixels(
        data, target->pixels, target->w, target->h, entry->upload);
    if (!pixels)
        return;
    if (!SDL_UpdateTexture(entry->texture, NULL, pixels,
                           target->w * (int)upload_bpp(entry->upload)))
        return;
    entry->ready = true;
    entry->raster_rev = target->raster_rev;
}

static void lottie_prepare(RendererSdl3Data *data, TerminalBackend *term)
{
    // A frame that never reached a present (offscreen render, teardown) still
    // has to land before its texture can be replaced or destroyed.
    (void)rend_gpu_upload_flush(&data->upload);
    int count = 0;
    const CfrLottie *anims = terminal_get_lotties(term, &count);
    LottieRasterSink sink = {
        .begin = lottie_sink_begin,
        .end = lottie_sink_end,
        .user = data,
    };
    lottie_raster_sync(data->lottie_raster, anims, count, &sink);
    lottie_cache_reconcile(data, anims, count);
}

// The texture holding `frame`. Uploads happen in lottie_prepare() through the
// sink, so this is a cache lookup that also rejects a frame the upload path
// could not take.
static SDL_Texture *lottie_get_texture(RendererSdl3Data *data,
                                       const LottieFrame *frame,
                                       UploadFormat *out_upload)
{
    LottieCacheEntry *entry = lottie_cache_find(data, frame->handle);
    if (!entry || !entry->texture || !entry->ready ||
        entry->raster_rev != frame->raster_rev ||
        entry->w != frame->w || entry->h != frame->h)
        return NULL;
    if (out_upload)
        *out_upload = entry->upload;
    return entry->texture;
}

static void render_lottie_layer(RendererSdl3Data *data, TerminalBackend *term,
                                uint8_t target_layer)
{
    int count = 0;
    const CfrLottie *anims = terminal_get_lotties(term, &count);
    if (count == 0)
        return;

    int placement_count = 0;
    const CfrImagePlacement *placements =
        terminal_get_image_placements(term, &placement_count);

    /* Shader-decoded textures need the decode shader bound; GPU sRGB and
     * RGBA16F textures must not see it. The format is per cached texture, so
     * a mixed cache after one failed GPU upload decodes each one once. */
    RendDecodeShader *shader = data->lottie_decode;
    bool shader_bound = false;

    for (int i = 0; i < count; i++) {
        const CfrLottie *anim = &anims[i];
        LottieFrame frame;
        if (!lottie_raster_get(data->lottie_raster, anim->handle, &frame))
            continue;
        UploadFormat upload = UPLOAD_SRGB8;
        SDL_Texture *tex = lottie_get_texture(data, &frame, &upload);
        if (!tex)
            continue;

        bool want_decode = upload == UPLOAD_SRGB8_DECODE && shader;
        if (want_decode != shader_bound) {
            if (want_decode)
                rend_decode_shader_bind(shader);
            else
                rend_decode_shader_unbind(shader);
            shader_bound = want_decode;
        }

        for (int j = 0; j < placement_count; j++) {
            const CfrImagePlacement *pl = &placements[j];
            if (pl->source != IMG_SRC_LOTTIE ||
                pl->image_handle != anim->handle ||
                pl->layer != target_layer)
                continue;

            int screen_row = pl->row + data->scroll.scroll_offset;
            int px = pl->col * data->cell_width;
            int py = screen_row * data->cell_height;
            int box_w = pl->cols * data->cell_width;
            int box_h = pl->rows * data->cell_height;

            if (py + box_h <= 0 || py >= data->height)
                continue;
            if (px + box_w <= 0 || px >= data->width)
                continue;

            if (pl->opacity_x256 < 255)
                SDL_SetTextureAlphaModFloat(tex,
                                            (float)pl->opacity_x256 / 255.0f);

            /* The raster is already in device pixels. Center it in the cell
             * box without resampling. */
            int off_x = (box_w - frame.w) / 2;
            int off_y = (box_h - frame.h) / 2;
            SDL_FRect dst = {
                (float)(px + off_x), (float)(py + off_y),
                (float)frame.w, (float)frame.h
            };
            SDL_RenderTexture(data->renderer, tex, NULL, &dst);

            if (pl->opacity_x256 < 255)
                SDL_SetTextureAlphaModFloat(tex, 1.0f);
        }
    }

    if (shader_bound)
        rend_decode_shader_unbind(shader);
}

// ---------------------------------------------------------------------------
// Linear-light compositing
// ---------------------------------------------------------------------------
//
// Forward declarations: the panel chrome layer and the atlas populate pass
// are used by render_scene / the draw path below.
static void render_panels_into_linear(RendererSdl3Data *data);
static bool populate_atlas(RendererSdl3Data *data, TerminalBackend *term,
                           int rows, int cols, bool cursor_visible, int scroll_offset,
                           int row_begin, int row_end);

//
// portty blends antialiased glyph coverage in *linear* light (like kitty),
// rather than gamma-incorrectly in sRGB space. We do this by drawing the whole
// frame into an RGBA64_FLOAT render target tagged SDL_COLORSPACE_SRGB_LINEAR:
// SDL linearizes sRGB *draw/vertex colors* (FillRect colors, colormod fg) on
// read, blends in linear, and re-encodes linear->sRGB when we blit the float
// target back onto the active sRGB target. Coverage (alpha) blends correctly
// and solid/colormod colors round-trip exactly.
//
// CAVEAT: SDL does NOT decode *sampled texture texels* on this path -- only
// draw colors -- unless the texture wraps a GPU texture in an sRGB format.
// The glyph atlas is white-coverage for text (gamma-invariant) so text is
// unaffected, but color emoji carry real RGB in the texel and would be
// double-encoded (washed out) by the blit-out. We compensate by sRGB->linear
// decoding color-glyph texels when they enter the atlas (rend_sdl3_atlas.c,
// gated on RendSdl3Atlas.linearize_color), so they round-trip exactly too.
// Images upload 8-bit sRGB texels in an R8G8B8A8_UNORM_SRGB GPU texture so the
// sampler decodes each texel before filtering and blending; reduced copies
// (averaged in linear light) and the fallback use RGBA16F. Lottie frames use
// the same GPU texture when available, else the draw shader
// (src/shaders/srgb8_decode.frag.glsl) whose table carries the values a 16-bit
// linear upload of the same raster would have, else RGBA16F.

// Grow-only RGBA64F / SRGB_LINEAR render target, shared by the scene target
// and the cached grid layer. Reuses *tex when it already covers w×h; otherwise
// grows each dimension independently so the allocation only ever expands (a
// later resize back up reuses it). Returns false with *tex NULL on failure.
static bool ensure_float_target(SDL_Renderer *renderer, SDL_Texture **tex,
                                int *cur_w, int *cur_h, int w, int h,
                                const char *label)
{
    if (*tex && *cur_w >= w && *cur_h >= h)
        return true;

    int alloc_w = *cur_w > w ? *cur_w : w;
    int alloc_h = *cur_h > h ? *cur_h : h;

    if (*tex) {
        SDL_DestroyTexture(*tex);
        *tex = NULL;
    }

    SDL_PropertiesID props = SDL_CreateProperties();
    if (!props)
        return false;
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                          SDL_PIXELFORMAT_RGBA64_FLOAT);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER,
                          SDL_COLORSPACE_SRGB_LINEAR);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,
                          SDL_TEXTUREACCESS_TARGET);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, alloc_w);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, alloc_h);
    SDL_Texture *t = SDL_CreateTextureWithProperties(renderer, props);
    SDL_DestroyProperties(props);

    if (!t) {
        vlog("%s %dx%d unavailable (%s)\n", label, alloc_w, alloc_h,
             SDL_GetError());
        return false;
    }

    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
    *tex = t;
    *cur_w = alloc_w;
    *cur_h = alloc_h;
    vlog("%s grown to %dx%d RGBA64F / SRGB_LINEAR (output %dx%d)\n",
         label, alloc_w, alloc_h, w, h);
    return true;
}

// Ensure a linear float render target large enough for the currently bound
// target's pixel size, writing that size to *out_w/*out_h (the top-left region
// the caller must render into and blit back out). The target is GROW-ONLY:
// linear_w/linear_h track the *allocated* size, which is always >= the output,
// and it is only ever reallocated to grow — never to shrink. Recreating this
// large RGBA64F target on every resize (especially a fullscreen<->windowed
// toggle) churns GPU allocations and forces SDL's GPU backend to rebuild
// pipelines tied to the target format; that path has crashed on NVK (a
// zeroed/freed VkPipeline bound during the command-queue flush). A stable
// grow-only target removes that per-resize churn. render_scene
// additionally calls SDL_FlushRenderer before each SDL_SetRenderTarget
// switch to invalidate any cached pipeline state that a swapchain rebuild
// may have freed. Returns false (and disables the linear path permanently)
// if the GPU can't allocate the float target.
static bool ensure_linear_target(RendererSdl3Data *data, int *out_w, int *out_h)
{
    if (out_w)
        *out_w = 0;
    if (out_h)
        *out_h = 0;

    if (!data->linear_ok)
        return false;

    int w = 0, h = 0;
    if (!SDL_GetCurrentRenderOutputSize(data->renderer, &w, &h) || w <= 0 || h <= 0)
        return false;

    if (out_w)
        *out_w = w;
    if (out_h)
        *out_h = h;

    // Reuse whenever the existing target already covers the output (grow-only).
    if (!ensure_float_target(data->renderer, &data->linear_target,
                             &data->linear_w, &data->linear_h, w, h,
                             "Linear render target")) {
        if (data->linear_ok)
            vlog("Falling back to legacy sRGB blending\n");
        data->linear_ok = false;
        return false;
    }
    return true;
}

// The cached grid layer is a window-sized transparent linear texture. It is
// only meaningful on the linear-light path; the legacy sRGB fallback draws the
// grid straight into the scene each frame.
static bool ensure_grid_target(RendererSdl3Data *data, int w, int h)
{
    return ensure_float_target(data->renderer, &data->grid_target,
                               &data->grid_w, &data->grid_h, w, h,
                               "Grid layer target");
}

void rend_sdl3_invalidate_grid(RendererSdl3Data *data)
{
    if (!data)
        return;
    data->grid_valid = false;
    data->grid_damage_pending = false;
    data->scene_valid = false;
}

void rend_sdl3_damage_grid(RendererSdl3Data *data, int top, int left,
                           int bottom, int right)
{
    if (!data)
        return;
    data->scene_valid = false;
    if (!data->grid_valid)
        return; /* a full rebuild is already pending and covers this rect */
    if (!data->grid_damage_pending) {
        data->gd_top = top;
        data->gd_left = left;
        data->gd_bottom = bottom;
        data->gd_right = right;
        data->grid_damage_pending = true;
    } else {
        if (top < data->gd_top)
            data->gd_top = top;
        if (left < data->gd_left)
            data->gd_left = left;
        if (bottom > data->gd_bottom)
            data->gd_bottom = bottom;
        if (right > data->gd_right)
            data->gd_right = right;
    }
}

// One-shot canary: composite 50%-coverage white over black through the linear
// path and read back the midtone. A linear-correct blend yields ~188; a
// gamma-incorrect sRGB blend yields ~128. This confirms SDL's renderer really
// linearizes on this backend (and is a permanent regression tripwire under -v).
static void linear_blend_selfcheck(RendererSdl3Data *data)
{
    SDL_PropertiesID props = SDL_CreateProperties();
    if (!props)
        return;
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                          SDL_PIXELFORMAT_RGBA64_FLOAT);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER,
                          SDL_COLORSPACE_SRGB_LINEAR);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,
                          SDL_TEXTUREACCESS_TARGET);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, 4);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, 4);
    SDL_Texture *lin = SDL_CreateTextureWithProperties(data->renderer, props);
    SDL_DestroyProperties(props);
    SDL_Texture *srgb = SDL_CreateTexture(data->renderer, SDL_PIXELFORMAT_RGBA32,
                                          SDL_TEXTUREACCESS_TARGET, 4, 4);
    if (!lin || !srgb) {
        if (lin)
            SDL_DestroyTexture(lin);
        if (srgb)
            SDL_DestroyTexture(srgb);
        return;
    }

    // A white texture whose coverage we drive via alpha-mod, mirroring how real
    // glyphs are drawn (textured blit, not a solid fill).
    SDL_Texture *white = SDL_CreateTexture(data->renderer, SDL_PIXELFORMAT_RGBA32,
                                           SDL_TEXTUREACCESS_STATIC, 1, 1);
    if (white) {
        Uint8 wpx[4] = { 255, 255, 255, 255 };
        SDL_UpdateTexture(white, NULL, wpx, 4);
        SDL_SetTextureBlendMode(white, SDL_BLENDMODE_BLEND);
    }

    SDL_Texture *prev = SDL_GetRenderTarget(data->renderer);

    int fill_mid = -1, tex_mid = -1;

    // Variant 1: 50% white via solid FillRect (draw color) over black.
    SDL_SetRenderTarget(data->renderer, lin);
    SDL_SetRenderDrawColor(data->renderer, 0, 0, 0, 255);
    SDL_RenderClear(data->renderer);
    SDL_SetRenderDrawBlendMode(data->renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(data->renderer, 255, 255, 255, 128);
    SDL_RenderFillRect(data->renderer, NULL);
    SDL_SetRenderDrawBlendMode(data->renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderTarget(data->renderer, srgb);
    SDL_SetTextureBlendMode(lin, SDL_BLENDMODE_NONE);
    SDL_RenderTexture(data->renderer, lin, NULL, NULL);
    SDL_Surface *s1 = SDL_RenderReadPixels(data->renderer, NULL);
    if (s1) {
        Uint8 r, g, b, a;
        if (SDL_ReadSurfacePixel(s1, 0, 0, &r, &g, &b, &a))
            fill_mid = r;
        SDL_DestroySurface(s1);
    }

    // Variant 2: 50% white via textured blit with alpha-mod (the glyph path).
    if (white) {
        SDL_SetRenderTarget(data->renderer, lin);
        SDL_SetRenderDrawColor(data->renderer, 0, 0, 0, 255);
        SDL_RenderClear(data->renderer);
        SDL_SetTextureAlphaMod(white, 128);
        SDL_SetTextureColorMod(white, 255, 255, 255);
        SDL_RenderTexture(data->renderer, white, NULL, NULL);
        SDL_SetRenderTarget(data->renderer, srgb);
        SDL_RenderTexture(data->renderer, lin, NULL, NULL);
        SDL_Surface *s2 = SDL_RenderReadPixels(data->renderer, NULL);
        if (s2) {
            Uint8 r, g, b, a;
            if (SDL_ReadSurfacePixel(s2, 0, 0, &r, &g, &b, &a))
                tex_mid = r;
            SDL_DestroySurface(s2);
        }
    }

    SDL_SetRenderTarget(data->renderer, prev);

    vlog("Linear-blend self-check (50%% white over black): fill=%d texture=%d "
         "(expect ~188 linear-correct, ~128 if gamma-incorrect)\n",
         fill_mid, tex_mid);

    if (white)
        SDL_DestroyTexture(white);
    SDL_DestroyTexture(lin);
    SDL_DestroyTexture(srgb);
}

// Encode linear_target onto `out` (a texture, or NULL for the window).
// The linear target is grow-only and may be larger than the destination: copy
// only the used region 1:1 (same size + NEAREST scale = exact copy, so the
// linear->sRGB re-encode is byte-identical). A NULL/NULL blit would scale the
// whole oversized target into the destination.
static void blit_linear_to_output(RendererSdl3Data *data, SDL_Texture *out,
                                  float used_w, float used_h)
{
    SDL_FlushRenderer(data->renderer);
    SDL_SetRenderTarget(data->renderer, out);
    SDL_SetTextureBlendMode(data->linear_target, SDL_BLENDMODE_NONE);
    SDL_FRect used = { 0.0f, 0.0f, used_w, used_h };
    SDL_RenderTexture(data->renderer, data->linear_target, &used, &used);
}

// Draw the already-populated scene into the linear-light target, plus the
// panel chrome layer, and encode the result onto the sRGB destination: `dst`
// (a texture target) or, when dst == NULL, whatever render target is
// currently bound (SDL window or PNG export target). Falls back to drawing
// straight into the destination (legacy sRGB) when the float target is
// unavailable — the fallback lives here and nowhere else, so no caller can
// end up compositing gamma-incorrectly by choice.
//
// THE RENDER PATH: this is the only sanctioned way to draw a TerminalBackend's
// visible grid to any destination — main frame, pager overlay and panel
// content all go through it, which is what makes linear-light compositing
// ubiquitous rather than a per-caller convention. render_visible_cells() with
// populate_only == false is reachable only from here; the no-draw atlas pass
// (populate_atlas) is the only other caller of render_visible_cells.
//
// Panels composite INTO the linear frame, not on top of the encoded output:
// after the terminal scene, the panel layer (background rects, accent stripes,
// pre-rendered content textures, close buttons) is drawn into the same linear
// target while it is bound — SDL linearizes the draw colors on this path, and
// the content textures were themselves sRGB-encoded by render_scene, so the
// single blit-out re-encode covers text, chrome and antialiased edges in one
// gamma-correct pass.
//
// With a texture destination, the scene is composited into the top-left
// region of the shared grow-only linear target matching the destination's
// pixel size, then copied 1:1 (NEAREST, same size) so the linear->sRGB
// re-encode is byte-identical.
static void render_scene(RendererSdl3Data *data, TerminalBackend *term,
                         int display_rows, int display_cols,
                         bool cursor_visible, bool with_sixel, int scroll_offset,
                         bool with_panels, SDL_Color clear_color, SDL_Texture *dst,
                         SDL_Texture *grid_layer)
{
    SDL_Texture *prev = SDL_GetRenderTarget(data->renderer);
    SDL_Texture *out = dst ? dst : prev; // sRGB destination being encoded onto
    int out_w = 0, out_h = 0;
    // Every scene pass overwrites linear_target; whoever drew the window
    // scene sets the flag again afterwards.
    data->scene_valid = false;
    bool linear = ensure_linear_target(data, &out_w, &out_h);

    // Texture destinations must fit inside the window-sized linear target.
    // (Panels and PNG canvases always do; guard anyway.)
    if (linear && dst) {
        float dw, dh;
        SDL_GetTextureSize(dst, &dw, &dh);
        if (dw > out_w || dh > out_h)
            linear = false;
    }

    if (linear) {
        // Flush any pending commands from the previous frame and invalidate
        // cached pipeline state.  After a swapchain rebuild (e.g. fullscreen
        // toggle), NVK frees the old VkPipeline objects.  If the SDL3 GPU
        // backend still holds a cached pipeline reference from the previous
        // frame's render pass, the BindGraphicsPipeline inside
        // SDL_SetRenderTarget's internal command-queue flush will dereference
        // a freed handle and SIGSEGV.  SDL_FlushRenderer submits the pending
        // command queue and invalidates all cached state so SDL will prepare
        // fresh state for the new render pass, avoiding the stale-pipeline
        // bind.
        SDL_FlushRenderer(data->renderer);
        SDL_SetRenderTarget(data->renderer, data->linear_target);
    } else if (dst) {
        SDL_FlushRenderer(data->renderer);
        SDL_SetRenderTarget(data->renderer, dst);
    }

    SDL_SetRenderDrawColor(data->renderer, clear_color.r, clear_color.g,
                           clear_color.b, clear_color.a);
    SDL_RenderClear(data->renderer);
    if (with_sixel) {
        lottie_prepare(data, term);
        render_images(data, term, true);    /* kitty z<0 behind text */
        render_lottie_layer(data, term, 1); /* background lottie */
    }
    /* Text grid: blit the cached grid layer when the caller built one (the
     * window path during animation), else draw it fresh into the scene. The
     * layer was rendered source-over into transparency, so its RGB is already
     * premultiplied by coverage — blit it with the premultiplied blend mode
     * (a straight-alpha blend would multiply coverage in twice and darken the
     * text). Empty cells are transparent, so the background image / Lottie
     * drawn above shows through exactly as a fresh draw would. */
    if (grid_layer) {
        SDL_FRect r = { 0, 0, (float)out_w, (float)out_h };
        SDL_SetTextureBlendMode(grid_layer, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
        SDL_RenderTexture(data->renderer, grid_layer, &r, &r);
        SDL_SetTextureBlendMode(grid_layer, SDL_BLENDMODE_NONE);
    } else {
        render_visible_cells(data, term, display_rows, display_cols, cursor_visible, false, scroll_offset, 0, display_rows);
    }
    if (with_sixel) {
        render_lottie_layer(data, term, 0); /* foreground lottie */
        render_images(data, term, false);   /* sixel/iTerm2 + kitty z>=0 on top */
    }

    // Panel chrome layer — composited in the same light space as the scene.
    if (with_panels)
        render_panels_into_linear(data);

    if (linear) {
        float used_w = (float)out_w, used_h = (float)out_h;
        if (dst) {
            // Texture destination: the region is the destination's own size.
            SDL_GetTextureSize(dst, &used_w, &used_h);
        }
        blit_linear_to_output(data, out, used_w, used_h);
        // Texture destination: restore the caller's target binding so the
        // next render pass draws where the caller expects (a stale texture
        // binding here silently swallows every subsequent frame).
        if (dst)
            SDL_SetRenderTarget(data->renderer, prev);
    } else if (dst) {
        // Legacy sRGB fallback for a texture destination: restore the
        // caller's target binding (content was drawn directly into dst).
        SDL_FlushRenderer(data->renderer);
        SDL_SetRenderTarget(data->renderer, prev);
    }
}

// --- Top notification panel (pure-SDL3 path) ---------------------------------
//
// The renderer draws the panel; panel_active defaults false and the
// panel draw is a no-op when inactive.

// Display width of one panel line in cells. The line is measured with the
// same cluster rules the embedded terminal uses to lay it out; invalid UTF-8
// (never produced by the panel callers) falls back to one cell per byte so
// the line still gets an indent rather than none.
static int panel_line_width(const char *s)
{
    if (!s)
        return 0;
    int w = cfr_utf8_display_width(s, strlen(s));
    return w < 0 ? (int)strlen(s) : w;
}

// Build ANSI content for a panel terminal with background color, title (bold),
// and body text. With PANEL_FLAG_CENTER_TEXT each non-empty line is indented
// so its cell width is centered in the panel's `term_cols` content grid.
// Returns a heap buffer the caller frees; NULL on failure.
static char *rend_sdl3_panel_build_ansi(const char *title, const char *body,
                                        int term_cols, bool center)
{
    const char *panel_bg = "\x1b[48;2;38;38;44m";
    const char *clear = "\x1b[2J\x1b[H";
    const char *title_fmt = "\x1b[1m\x1b[38;2;236;236;241m%s\x1b[22m\x1b[39m";
    const char *body_fmt = "\x1b[38;2;190;190;198m%s\x1b[39m";

    int title_indent = center ? panel_line_indent(term_cols, panel_line_width(title)) : 0;
    int body_indent = center ? panel_line_indent(term_cols, panel_line_width(body)) : 0;

    // Escape sequences + separators + NUL; generous headroom over the sum of
    // literal lengths so no per-snprintf truncation bookkeeping is needed.
    // The indent bytes are counted separately (at most half a grid per line).
    size_t overhead = strlen(panel_bg) + strlen(clear) + strlen(title_fmt) +
                      strlen(body_fmt) + 64;
    size_t cap = overhead + (title ? strlen(title) : 0) + (body ? strlen(body) : 0) +
                 (size_t)title_indent + (size_t)body_indent + 1;

    char *buf = malloc(cap);
    if (!buf)
        return NULL;
    int len = snprintf(buf, cap, "%s%s", clear, panel_bg);
    if (len < 0 || (size_t)len >= cap) {
        free(buf);
        return NULL;
    }
    if (title) {
        for (int i = 0; i < title_indent; i++)
            buf[len++] = ' ';
        int n = snprintf(buf + len, cap - (size_t)len, title_fmt, title);
        if (n < 0 || (size_t)n >= cap - (size_t)len) {
            free(buf);
            return NULL;
        }
        len += n;
    }
    if (body) {
        int n = 0;
        if (title) {
            n = snprintf(buf + len, cap - (size_t)len, "\r\n");
            if (n < 0 || (size_t)n >= cap - (size_t)len) {
                free(buf);
                return NULL;
            }
        }
        len += n;
        for (int i = 0; i < body_indent; i++)
            buf[len++] = ' ';
        n = snprintf(buf + len, cap - (size_t)len, body_fmt, body);
        if (n < 0 || (size_t)n >= cap - (size_t)len) {
            free(buf);
            return NULL;
        }
        len += n;
    }

    return buf;
}

// Build terminal for a panel slot by rendering to texture

// Close "×" bitmap is now shared via rend_make_close_x_bitmap() in rend_common.c.
// Build a `size`×`size` white texture holding an anti-aliased "×". SDL's 2D
// renderer can't antialias geometry, so we bake coverage into the alpha channel
// (analytic distance-to-segment) and blit the texture — the SDL-recommended way
// to get smooth edges. The glyph is white; callers tint it via SDL_SetTextureColorMod.
static SDL_Texture *make_close_x_texture(SDL_Renderer *r, int size)
{
    if (size <= 0)
        return NULL;
    uint8_t *buf = calloc((size_t)size * size, 4);
    if (!buf)
        return NULL;

    rend_make_close_x_bitmap(buf, size);

    SDL_Texture *tex = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32,
                                         SDL_TEXTUREACCESS_STATIC, size, size);
    if (tex) {
        SDL_UpdateTexture(tex, NULL, buf, size * 4);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    }
    free(buf);
    return tex;
}

// Draw the active panel layer — background rects, accent stripes, pre-rendered
// content textures and close buttons — onto whatever target is currently
// bound. Called from inside render_scene's linear pass (and its legacy sRGB
// fallback branch uses the same helper through the bound target), so panel
// chrome composites in the same light space as the terminal scene instead of
// being blitted over the encoded frame. Draw colors are linearized by SDL on
// the linear target; the content textures are sRGB-encoded already, so the
// frame's single blit-out re-encode covers them exactly.
static void render_panels_into_linear(RendererSdl3Data *data)
{
    for (int i = 0; i < PORTTY_PANEL_MAX; i++) {
        PanelState *ps = &data->panels.panels[i];
        PanelRender *pr = &data->panel_renders[i];
        if (!ps->active || !pr->tex)
            continue;

        // Panel background rect
        SDL_FRect bg_rect = { (float)ps->px, (float)ps->py, (float)ps->pw, (float)ps->ph };
        SDL_SetRenderDrawColor(data->renderer, 38, 38, 44, 255);
        SDL_RenderFillRect(data->renderer, &bg_rect);

        // Accent stripe (if enabled)
        if (panel_show_accent(ps->flags)) {
            uint8_t ar, ag, ab;
            switch (ps->level) {
            case PORTTY_PANEL_LEVEL_ERROR:
                ar = 235; /* Sriracha */
                ag = 66;
                ab = 104;
                break;
            case PORTTY_PANEL_LEVEL_WARNING:
                ar = 245; /* Mustard */
                ag = 239;
                ab = 52;
                break;
            default:
                ar = 71; /* Thunder */
                ag = 118;
                ab = 255;
                break;
            }
            int accent_px = panel_accent_px(ps->px, data->cell_width);
            int accent_w = panel_accent_w(data->cell_width);
            SDL_FRect accent_rect = { (float)accent_px, (float)ps->py,
                                      (float)accent_w, (float)ps->ph };
            SDL_SetRenderDrawColor(data->renderer, ar, ag, ab, 255);
            SDL_RenderFillRect(data->renderer, &accent_rect);
        }

        // Panel content texture at the offset position
        int text_x = panel_term_px(ps->px, data->cell_width, panel_show_accent(ps->flags));
        int text_y = panel_term_py(ps->py, data->cell_height);
        SDL_FRect tex_dst = { (float)text_x, (float)text_y, (float)pr->w, (float)pr->h };
        SDL_RenderTexture(data->renderer, pr->tex, NULL, &tex_dst);

        // Close button (if enabled)
        if (panel_show_close(ps->flags) && ps->close_size > 0) {
            SDL_Texture *close_tex = make_close_x_texture(data->renderer, ps->close_size);
            if (close_tex) {
                uint8_t lum = ps->close_hover ? 245 : 170;
                SDL_SetTextureColorMod(close_tex, lum, lum, lum);
                SDL_FRect close_dst = { (float)ps->close_px,
                                        (float)ps->close_py,
                                        (float)ps->close_size, (float)ps->close_size };
                SDL_RenderTexture(data->renderer, close_tex, NULL, &close_dst);
                SDL_DestroyTexture(close_tex);
            }
        }
    }
}

// Build terminal and content texture for a panel slot based on PanelState.
// The embedded terminal is sized via embedded_term_ensure (recreated when the
// panel's grid size changes — one correct size check owning the terminal), and
// the content texture is recreated alongside it when its pixel size changes —
// the second half of the same size check that used to be an always-false
// condition, so a reused slot (e.g. the link-hint pill across different-length
// URLs) now gets a texture matching the new panel size.
// The content itself is rendered through render_scene — the one sanctioned,
// gamma-correct path — so panel text composites in linear light exactly like
// the main terminal instead of blending coverage in sRGB (the "thin font" bug).
static void build_panel_terminal(RendererSdl3Data *data, int slot)
{
    if (slot < 0 || slot >= PORTTY_PANEL_MAX)
        return;

    PanelState *ps = &data->panels.panels[slot];
    PanelRender *pr = &data->panel_renders[slot];

    if (!ps->active || !data->font || data->cell_width <= 0 || data->cell_height <= 0 ||
        !font_has_style(data->font, FONT_STYLE_NORMAL))
        return;

    // Terminal size = panel size minus decoration cells
    int term_cols = panel_term_cols(ps->cols, panel_show_accent(ps->flags));
    int term_rows = panel_term_rows(ps->rows);
    if (term_cols <= 0 || term_rows <= 0)
        return;

    // Terminal pixel size
    int term_w = term_cols * data->cell_width;
    int term_h = term_rows * data->cell_height;

    // Ensure the embedded terminal exists at exactly the requested grid size
    // (recreated on mismatch; content is re-fed below either way).
    if (!embedded_term_ensure(&pr->et, term_cols, term_rows,
                              data->cell_width, data->cell_height))
        return;

    // Feed ANSI content (bg color, bold title, body), centered when the panel
    // asks for it (the resize geometry readout does; notification and link
    // panels keep their left-aligned layout with accent/close chrome).
    char *ansi = rend_sdl3_panel_build_ansi(ps->title, ps->body, term_cols,
                                            panel_center_text(ps->flags));
    if (!ansi)
        return;
    embedded_term_feed(&pr->et, ansi);
    free(ansi);

    // Ensure the content texture exists at exactly the terminal's pixel size.
    // On the linear-light path the texture is a RGBA64_FLOAT / SRGB_LINEAR
    // target like the shared linear target itself: render_scene's blit-out
    // writes linear values into it (no encode — the destination is
    // linear-tagged), and the panel layer blit into the frame's linear target
    // is then linear->linear, exact. An sRGB-tagged texture here would be
    // sampled without decode on the linear path and double-encoded at the
    // frame blit-out. The legacy sRGB fallback keeps a plain RGBA32 texture:
    // content is drawn directly into it and blitted within sRGB space.
    if (pr->tex && (pr->w != term_w || pr->h != term_h)) {
        SDL_DestroyTexture(pr->tex);
        pr->tex = NULL;
    }
    if (!pr->tex) {
        if (data->linear_ok) {
            SDL_PropertiesID props = SDL_CreateProperties();
            if (!props)
                return;
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                                  SDL_PIXELFORMAT_RGBA64_FLOAT);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER,
                                  SDL_COLORSPACE_SRGB_LINEAR);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,
                                  SDL_TEXTUREACCESS_TARGET);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, term_w);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, term_h);
            pr->tex = SDL_CreateTextureWithProperties(data->renderer, props);
            SDL_DestroyProperties(props);
        } else {
            pr->tex = SDL_CreateTexture(data->renderer, SDL_PIXELFORMAT_RGBA32,
                                        SDL_TEXTUREACCESS_TARGET, term_w, term_h);
        }
        pr->w = term_w;
        pr->h = term_h;
    }
    if (!pr->tex)
        return;
    SDL_SetTextureBlendMode(pr->tex, SDL_BLENDMODE_NONE);

    // First, populate the atlas with panel glyphs (may differ from the main
    // terminal's; panel build runs after the main atlas work is complete).
    populate_atlas(data, pr->et.term, term_rows, term_cols, false, 0, 0, term_rows);

    // Render the panel content through the one sanctioned gamma-correct path.
    // No panel chrome layer inside the content texture — the chrome is drawn
    // by render_panels_into_linear as part of the frame.
    SDL_Color panel_bg = { 38, 38, 44, 255 };
    render_scene(data, pr->et.term, term_rows, term_cols, false, false, 0, false,
                 panel_bg, pr->tex, NULL);
}

// Two-phase atlas populate (shared by sdl3_draw_terminal and sdl3_render_to_png):
// insert glyphs with no draw calls, then flush staging to the GPU. The caller
// must have called rend_sdl3_atlas_begin_frame first; on return the atlas is
// ready for the draw pass. Doing the upload while the render queue is empty
// avoids the implicit flush inside SDL_UpdateTexture interfering with in-flight
// draw commands.
//
// Room for a new glyph comes from the entries this frame has not touched, so a
// single pass leaves the atlas complete — recycling never disturbs what the
// pass has already staged. Only a full reset of the atlas, which happens when
// nothing is recyclable and the frame's own glyphs fill it, discards that work
// and makes the pass start over.
// Returns true if the atlas dropped anything during the pass.
static bool populate_atlas(RendererSdl3Data *data, TerminalBackend *term,
                           int rows, int cols, bool cursor_visible, int scroll_offset,
                           int row_begin, int row_end)
{
    data->atlas.packing.eviction_occurred = false;
    data->atlas.packing.reset_occurred = false;
    render_visible_cells(data, term, rows, cols, cursor_visible, true, scroll_offset, row_begin, row_end);

    // A reset is bounded: if the frame does not fit the atlas even after two
    // restarts, the cells that did not make it stay blank for this frame.
    int restarts = 0;
    while (data->atlas.packing.reset_occurred && restarts < 2) {
        restarts++;
        data->atlas.packing.reset_occurred = false;
        rend_sdl3_atlas_flush(&data->atlas);
        render_visible_cells(data, term, rows, cols, cursor_visible, true, scroll_offset, row_begin, row_end);
    }

    rend_sdl3_atlas_flush(&data->atlas);
    return data->atlas.packing.eviction_occurred || restarts > 0;
}

void rend_sdl3_draw_terminal(RendererSdl3Data *data, TerminalBackend *term,
                             bool cursor_visible)
{
    if (!data || !term)
        return;

    // Internal pager overlay: when set, draw it full-screen in place of the
    // host terminal. scroll_offset already holds the overlay's view position
    // (stashed/restored by rend_sdl3_set_overlay / rend_sdl3_clear_overlay), and
    // the overlay has no cursor of its own.
    if (data->scroll.overlay) {
        term = data->scroll.overlay;
        cursor_visible = false;
    }

    if (!font_has_style(data->font, FONT_STYLE_NORMAL)) {
        vlog("Renderer draw terminal failed: invalid parameters\n");
        return;
    }

    if (verbose && !data->linear_selfcheck_done) {
        data->linear_selfcheck_done = true;
        if (data->linear_ok)
            linear_blend_selfcheck(data);
    }

    rend_sdl3_atlas_begin_frame(&data->atlas);

    // A scrollback purge (RIS from `reset`, ED 3) can leave the offset
    // pointing past the end; clamp before drawing.
    rend_scroll_clamp(&data->scroll, term);

    int term_rows, term_cols;
    terminal_get_dimensions(term, &term_rows, &term_cols);
    int display_rows = data->height / data->cell_height;
    int display_cols = data->width / data->cell_width;
    if (display_rows > term_rows)
        display_rows = term_rows;
    if (display_cols > term_cols)
        display_cols = term_cols;

    /* The text grid is cached in a transparent linear layer (grid_target).
     * Grid-content damage re-renders the damaged rows and their overhang
     * margins; a full invalidation (or first build / growth) re-renders every
     * row; an animation tick re-blits the layer untouched. The legacy sRGB
     * fallback has no float layer and draws the grid fresh in the scene
     * pass. */
    int out_w = 0, out_h = 0;
    bool have_out = SDL_GetCurrentRenderOutputSize(data->renderer, &out_w, &out_h);

    bool evicted = false;
    bool use_grid_cache = false;
    if (data->linear_ok && have_out) {
        bool rebuild;
        bool full_clear;
        int rb = 0, re = display_rows;
        if (!data->grid_valid || data->grid_w < out_w || data->grid_h < out_h) {
            rebuild = true;
            full_clear = true;
        } else if (data->grid_damage_pending) {
            rend_grid_damage_rows(data->gd_top, data->gd_bottom, display_rows,
                                  &rb, &re);
            rebuild = rb < re;
            full_clear = false;
            data->grid_damage_pending = false;
        } else {
            rebuild = false;
            full_clear = false;
        }

        if (rebuild) {
            int clear_begin = rb, clear_end = re;
            int draw_begin = rb, draw_end = re;
            if (!full_clear) {
                rend_grid_redraw_ranges(rb, re, display_rows, &clear_begin,
                                        &clear_end, &draw_begin, &draw_end);
            }
            evicted = populate_atlas(data, term, display_rows, display_cols, cursor_visible, data->scroll.scroll_offset, draw_begin, draw_end);
            if (ensure_grid_target(data, out_w, out_h)) {
                SDL_Texture *prev = SDL_GetRenderTarget(data->renderer);
                SDL_FlushRenderer(data->renderer);
                SDL_SetRenderTarget(data->renderer, data->grid_target);
                SDL_SetRenderDrawBlendMode(data->renderer, SDL_BLENDMODE_NONE);
                SDL_SetRenderDrawColor(data->renderer, 0, 0, 0, 0);
                if (full_clear) {
                    SDL_RenderClear(data->renderer);
                } else {
                    int band_top = clear_begin * data->cell_height;
                    int band_bottom = clear_end * data->cell_height;
                    if (clear_end >= display_rows)
                        band_bottom = data->grid_h;
                    SDL_Rect clip = { 0, band_top, data->grid_w, band_bottom - band_top };
                    SDL_FRect band = { 0.0f, (float)band_top, (float)data->grid_w,
                                       (float)(band_bottom - band_top) };
                    SDL_SetRenderClipRect(data->renderer, &clip);
                    SDL_RenderFillRect(data->renderer, &band);
                }
                render_visible_cells(data, term, display_rows, display_cols, cursor_visible, false, data->scroll.scroll_offset, draw_begin, draw_end);
                SDL_FlushRenderer(data->renderer);
                if (!full_clear)
                    SDL_SetRenderClipRect(data->renderer, NULL);
                SDL_SetRenderTarget(data->renderer, prev);
                data->grid_valid = true;
                data->grid_damage_pending = false;
                use_grid_cache = true;
            }
        } else {
            use_grid_cache = data->grid_valid;
        }
    } else {
        /* Legacy path: populate the atlas; render_scene draws the grid. */
        evicted = populate_atlas(data, term, display_rows, display_cols, cursor_visible, data->scroll.scroll_offset, 0, display_rows);
    }

    // Build textures for dirty panels BEFORE the scene pass: panel content
    // builds composite into the shared grow-only linear target, which the scene
    // pass below overwrites for its own frame. Panel glyphs also share the
    // atlas with the main terminal (build after its atlas work; also rebuild
    // when atlas eviction occurred — panel glyphs may have been evicted).
    for (int i = 0; i < PORTTY_PANEL_MAX; i++) {
        PanelState *ps = &data->panels.panels[i];
        if (ps->active && (ps->dirty || evicted)) {
            build_panel_terminal(data, i);
            ps->dirty = false;
        }
    }

    // Draw the scene gamma-correct (linear-light), with the panel chrome layer
    // composited into the same linear frame, and draw sixel images.
    SDL_Color bg = { data->colors.bg_r, data->colors.bg_g, data->colors.bg_b, data->colors.bg_a };
    render_scene(data, term, display_rows, display_cols, cursor_visible, true,
                 data->scroll.scroll_offset, true, bg, NULL,
                 use_grid_cache ? data->grid_target : NULL);

    // linear_target now holds this frame, unless the legacy sRGB path drew
    // straight to the window.
    if (data->linear_ok && data->linear_target && !SDL_GetRenderTarget(data->renderer) &&
        have_out) {
        data->scene_valid = true;
        data->scene_w = out_w;
        data->scene_h = out_h;
    }
}

bool rend_sdl3_present_held(RendererSdl3Data *data)
{
    if (!data || !data->scene_valid || !data->linear_target ||
        SDL_GetRenderTarget(data->renderer))
        return false;
    int w = 0, h = 0;
    if (!SDL_GetCurrentRenderOutputSize(data->renderer, &w, &h) ||
        w != data->scene_w || h != data->scene_h) {
        data->scene_valid = false;
        return false;
    }
    blit_linear_to_output(data, NULL, (float)w, (float)h);
    return true;
}

void rend_sdl3_present(RendererSdl3Data *data)
{
    if (!data)
        return;

    SDL_RenderPresent(data->renderer);
    (void)rend_gpu_upload_flush(&data->upload);
}

void rend_sdl3_log_stats(RendererSdl3Data *data)
{
    if (!data)
        return;

    rend_sdl3_atlas_log_stats(&data->atlas);
}

void rend_sdl3_resize(RendererSdl3Data *data, int width, int height)
{
    if (data)
        rend_sdl3_invalidate_grid(data);
    if (!data)
        return;

    data->width = width;
    data->height = height;
    // Rebuild active panels on resize (dirty flag set by recompute_layout)
    panel_mgr_recompute_layout(&data->panels);
}

bool rend_sdl3_get_cell_size(RendererSdl3Data *data, int *cell_width, int *cell_height)
{
    if (!data)
        return false;
    if (data->cell_width <= 0 || data->cell_height <= 0)
        return false;
    *cell_width = data->cell_width;
    *cell_height = data->cell_height;
    return true;
}

bool rend_sdl3_get_diag(RendererSdl3Data *data, PorttyDiag *out)
{
    if (!data || !out)
        return false;
    out->backend_name = SDL_GetRendererName(data->renderer);
    out->linear_light = data->linear_ok;
    out->glyph_shader = (data->glyph_shader != NULL);
    out->content_scale = data->content_scale;
    out->pixel_width = data->width;
    out->pixel_height = data->height;
    out->cell_width = data->cell_width;
    out->cell_height = data->cell_height;
    out->font_path = data->font_path;
    out->hinting = data->hint_name;
    out->gpu_device = data->gpu_name[0] ? data->gpu_name : NULL;
    out->gpu_driver = data->gpu_driver[0] ? data->gpu_driver : NULL;
    out->gpu_driver_libre = data->gpu_driver_libre;
    out->graphics_api = rend_infer_graphics_api(data->gpu_driver);
    // Display diagnostics filled by backend
    out->display_session = NULL;
    out->display_xwayland = NULL;
    out->display_screen = NULL;
    out->display_dpi = NULL;
    out->display_scale = NULL;
    out->display_physical = NULL;
    return true;
}

void rend_sdl3_scroll(RendererSdl3Data *data, TerminalBackend *term, int delta)
{
    if (data)
        rend_sdl3_invalidate_grid(data);
    if (!data)
        return;
    rend_scroll(&data->scroll, term, delta);
}

void rend_sdl3_reset_scroll(RendererSdl3Data *data)
{
    if (data)
        rend_sdl3_invalidate_grid(data);
    if (!data)
        return;
    rend_reset_scroll(&data->scroll);
}

int rend_sdl3_get_scroll_offset(RendererSdl3Data *data)
{
    if (!data)
        return 0;
    return rend_get_scroll_offset(&data->scroll);
}

void rend_sdl3_set_overlay(RendererSdl3Data *data, TerminalBackend *overlay)
{
    if (data)
        rend_sdl3_invalidate_grid(data);
    if (!data || !overlay)
        return;
    rend_set_overlay(&data->scroll, overlay);
}

void rend_sdl3_clear_overlay(RendererSdl3Data *data)
{
    if (data)
        rend_sdl3_invalidate_grid(data);
    if (!data)
        return;
    rend_clear_overlay(&data->scroll);
}

bool rend_sdl3_has_overlay(RendererSdl3Data *data)
{
    if (!data)
        return false;
    return rend_has_overlay(&data->scroll);
}

TerminalBackend *rend_sdl3_get_overlay(RendererSdl3Data *data)
{
    if (!data)
        return NULL;
    return data->scroll.overlay;
}

void rend_sdl3_panel_show(RendererSdl3Data *data, int id, int col, int row, int cols, int rows,
                          const char *title, const char *body, PorttyPanelLevel level,
                          unsigned int flags)
{
    if (data)
        data->scene_valid = false;
    if (!data)
        return;

    // Locate the slot the show will land in (same search order as
    // panel_mgr_show), then let panel_mgr_show apply the state change. The
    // index pairing matters across hide/show: panels.panels[i] is rendered
    // through panel_renders[i], and reserved ids keep that render slot's
    // texture and embedded terminal alive while hidden.
    int slot = -1;
    for (int i = 0; i < PORTTY_PANEL_MAX; i++) {
        if (data->panels.panels[i].active && data->panels.panels[i].id == id) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (int i = 0; i < PORTTY_PANEL_MAX; i++) {
            if (!data->panels.panels[i].active) {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0)
        return;

    panel_mgr_set_cell_size(&data->panels, data->cell_width, data->cell_height);
    PanelState *ps = panel_mgr_show(&data->panels, id, col, row, cols, rows, title, body, level, flags);
    if (!ps)
        return;

    // Panel texture will be built during draw pass when dirty flag is checked
    (void)slot;
}

void rend_sdl3_panel_hide(RendererSdl3Data *data, int id)
{
    if (data)
        data->scene_valid = false;
    if (!data)
        return;

    for (int i = 0; i < PORTTY_PANEL_MAX; i++) {
        if (data->panels.panels[i].active && data->panels.panels[i].id == id) {
            // Reserved (negative) ids — the link-hint pill, the resize
            // overlay, and the notification panel — are hidden and re-shown
            // constantly (pointer motion between links, every resize frame).
            // Their slot keeps its embedded terminal and content texture, so
            // a re-show only re-feeds the ANSI instead of rebuilding the
            // terminal and reallocating the GPU texture.
            // build_panel_terminal recreates any of them when a re-show
            // needs a different size, and panels_free_all releases them at
            // renderer teardown.
            if (id >= 0)
                panel_free_slot(data, i);
            panel_mgr_hide(&data->panels, id);
            break;
        }
    }
}

int rend_sdl3_panel_hit_test(RendererSdl3Data *data, int px, int py, bool *close_btn)
{
    if (!data)
        return 0;
    return panel_mgr_hit_test(&data->panels, px, py, close_btn);
}

void rend_sdl3_panel_set_hover(RendererSdl3Data *data, int id, bool hovered)
{
    if (data)
        data->scene_valid = false;
    if (!data)
        return;
    panel_mgr_set_hover(&data->panels, id, hovered);
}

SDL_Surface *rend_sdl3_render_offscreen(RendererSdl3Data *data, TerminalBackend *term,
                                        int img_w, int img_h, int scroll_offset)
{
    if (!data || !term || img_w <= 0 || img_h <= 0)
        return NULL;

    if (!font_has_style(data->font, FONT_STYLE_NORMAL)) {
        fprintf(stderr, "ERROR: No font loaded for offscreen render\n");
        return NULL;
    }

    if (verbose && !data->linear_selfcheck_done) {
        data->linear_selfcheck_done = true;
        if (data->linear_ok)
            linear_blend_selfcheck(data);
    }

    // Get terminal dimensions
    int term_rows, term_cols;
    terminal_get_dimensions(term, &term_rows, &term_cols);

    vlog("Offscreen render: %d cols x %d rows = %dx%d pixels (scroll %d)\n",
         term_cols, term_rows, img_w, img_h, scroll_offset);

    // render_images() culls against data->width/height (the hidden 1x1
    // window). Point them at the render canvas for this pass. Scroll is
    // save/restored too: lottie/sixel placement reads data->scroll directly,
    // not the render_scene parameter.
    int saved_w = data->width, saved_h = data->height;
    int saved_scroll = data->scroll.scroll_offset;
    data->width = img_w;
    data->height = img_h;
    data->scroll.scroll_offset = scroll_offset;

    // Create offscreen render target texture
    SDL_Texture *target = SDL_CreateTexture(data->renderer,
                                            SDL_PIXELFORMAT_RGBA32,
                                            SDL_TEXTUREACCESS_TARGET,
                                            img_w, img_h);
    if (!target) {
        fprintf(stderr, "ERROR: Failed to create offscreen texture: %s\n", SDL_GetError());
        data->width = saved_w;
        data->height = saved_h;
        data->scroll.scroll_offset = saved_scroll;
        return NULL;
    }

    // Redirect rendering to offscreen texture
    if (!SDL_SetRenderTarget(data->renderer, target)) {
        fprintf(stderr, "ERROR: Failed to set render target: %s\n", SDL_GetError());
        SDL_DestroyTexture(target);
        data->width = saved_w;
        data->height = saved_h;
        data->scroll.scroll_offset = saved_scroll;
        return NULL;
    }

    rend_sdl3_atlas_begin_frame(&data->atlas);
    populate_atlas(data, term, term_rows, term_cols, false, scroll_offset, 0, term_rows);

    // Draw the scene gamma-correct (linear-light) into `target`
    // so the capture matches on-screen output, including sixel images.
    // Panels are window chrome and are not part of an offscreen render.
    // The surface is read back right after the pass, so Lottie uploads land
    // now instead of being parked until a present that never comes.
    SDL_Color bg = { data->colors.bg_r, data->colors.bg_g, data->colors.bg_b, data->colors.bg_a };
    bool defer = data->lottie_defer;
    data->lottie_defer = false;
    render_scene(data, term, term_rows, term_cols, false, true, scroll_offset, false, bg, NULL, NULL);
    data->lottie_defer = defer;

    data->width = saved_w;
    data->height = saved_h;
    data->scroll.scroll_offset = saved_scroll;

    // Read pixels back from the render target
    SDL_Surface *surface = SDL_RenderReadPixels(data->renderer, NULL);

    // Restore default render target
    SDL_SetRenderTarget(data->renderer, NULL);

    if (!surface) {
        fprintf(stderr, "ERROR: Failed to read pixels: %s\n", SDL_GetError());
        SDL_DestroyTexture(target);
        return NULL;
    }

    // Convert surface to RGBA32 if needed
    SDL_Surface *rgba_surface = SDL_ConvertSurface(surface, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(surface);

    if (!rgba_surface) {
        fprintf(stderr, "ERROR: Failed to convert surface to RGBA: %s\n", SDL_GetError());
        SDL_DestroyTexture(target);
        return NULL;
    }

    SDL_DestroyTexture(target);
    return rgba_surface;
}

int rend_sdl3_render_to_png(RendererSdl3Data *data, TerminalBackend *term,
                            const char *output_path)
{
    if (!data || !term || !output_path)
        return -1;

    if (!font_has_style(data->font, FONT_STYLE_NORMAL)) {
        fprintf(stderr, "ERROR: No font loaded for PNG render\n");
        return -1;
    }

    // Get terminal dimensions
    int term_rows, term_cols;
    terminal_get_dimensions(term, &term_rows, &term_cols);

    // Find the rightmost non-empty column across all rows so multi-row
    // outputs (e.g. -P --exec) aren't trimmed to row 0's width. Symbol-class
    // codepoints rendered through a text font are anchored on the baseline
    // at natural width and may overhang the cell — bump the canvas by one
    // column whenever the rightmost glyph is symbol-class so the overhang
    // is preserved in the snapshot.
    int last_col = 0;
    bool last_is_symbol_overhang = false;
    for (int row = 0; row < term_rows; row++) {
        for (int col = 0; col < term_cols; col++) {
            TerminalCell cell;
            if (terminal_get_cell(term, row, col, &cell) == 0 && cell.cp != 0) {
                int end = col + (cell.width > 0 ? cell.width : 1);
                if (end > last_col) {
                    last_col = end;
                    last_is_symbol_overhang = rend_is_symbol_cell_cp(cell.cp);
                } else if (end == last_col && rend_is_symbol_cell_cp(cell.cp)) {
                    last_is_symbol_overhang = true;
                }
            }
        }
    }
    if (last_col <= 0)
        last_col = 1;

    int render_cols = last_col + (last_is_symbol_overhang ? 1 : 0);
    int render_rows = term_rows;

    int img_w = render_cols * data->cell_width;
    int img_h = render_rows * data->cell_height;

    // Expand the canvas to cover any sixel images so they aren't cropped
    // away by the text-content bounding box (a sixel-only output has no
    // text to size from).
    {
        int sc = 0;
        const CfrImage *si = terminal_get_images(term, &sc);
        for (int i = 0; i < sc; i++) {
            if (si[i].row < 0)
                continue; // anchored in scrollback, above the snapshot
            int right = si[i].col * data->cell_width + si[i].width_px;
            int bottom = si[i].row * data->cell_height + si[i].height_px;
            if (right > img_w)
                img_w = right;
            if (bottom > img_h)
                img_h = bottom;
        }
    }

    vlog("PNG render: %d cols x %d rows = %dx%d pixels\n",
         render_cols, render_rows, img_w, img_h);

    // The PNG snapshot starts at the top of the scrollback, not the live
    // viewport.
    SDL_Surface *rgba_surface =
        rend_sdl3_render_offscreen(data, term, img_w, img_h, 0);
    if (!rgba_surface)
        return -1;

    // Write PNG
    int rc = png_write_rgba(output_path, (const uint8_t *)rgba_surface->pixels,
                            rgba_surface->w, rgba_surface->h);

    SDL_DestroySurface(rgba_surface);

    if (rc == 0) {
        vlog("STATUS: png_output=%s (%dx%d)\n", output_path, img_w, img_h);
    } else {
        fprintf(stderr, "ERROR: Failed to write PNG to %s\n", output_path);
    }

    return rc;
}

void rend_sdl3_set_content_scale(RendererSdl3Data *data, float scale)
{
    if (data)
        rend_sdl3_invalidate_grid(data);
    if (!data)
        return;
    if (scale > 0.0f) {
        data->content_scale = scale;
        vlog("Content scale set to %.2f\n", scale);
    }
}

void rend_sdl3_set_display_scale(RendererSdl3Data *data, float scale)
{
    if (data)
        rend_sdl3_invalidate_grid(data);
    if (!data)
        return;
    if (scale > 0.0f)
        data->display_scale = scale;
}

int rend_sdl3_process_pty_data(RendererSdl3Data *data, TerminalBackend *term,
                               const char *data_bytes, size_t len)
{
    terminal_consume_pushed_rows(term);
    terminal_process_input(term, data_bytes, len);
    int pushed = terminal_consume_pushed_rows(term);
    if (pushed > 0 && rend_sdl3_get_scroll_offset(data) > 0)
        rend_sdl3_scroll(data, term, pushed);
    return pushed;
}
