/*
 * portty — SDL_GPU glyph-coverage shader plumbing
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

// SDL_GPU fragment-shader plumbing. Keeps the SDL_gpu / SDL_GPURenderState
// calls out of rend_sdl3.c. See rend_sdl3_shader.h,
// src/shaders/glyph_coverage.frag.glsl and src/shaders/srgb8_decode.frag.glsl.

#include "rend_sdl3_shader.h"

#include <stdlib.h>
#include <string.h>

#include "common.h"
#include "shaders/glyph_coverage_frag_spv.h"
#include "shaders/srgb8_decode_frag_spv.h"

// Fragment uniform block (set 3, binding 0). Mirrors the Params block in
// glyph_coverage.frag.glsl. Kept to one vec4 so std140 alignment is trivial.
typedef struct
{
    float gamma;
    float contrast; // already divided by 100
    float bg_luma;  // 0..1
    float _pad;
} GlyphCurveUniforms;

// Mirrors the Params block in srgb8_decode.frag.glsl: two arrays of vec4 with
// a 16-byte std140 stride, so four consecutive 8-bit levels share one vec4.
typedef struct
{
    float rgb_lut[64][4];
    float alpha_lut[64][4];
} Srgb8DecodeUniforms;

struct RendShaderState
{
    SDL_Renderer *renderer;
    SDL_GPUDevice *device;
    SDL_GPUShader *shader;
    SDL_GPURenderState *state;
    float gamma;
    float contrast;     // already divided by 100
    float last_bg_luma; // -1 forces the first uniform push
};

struct RendDecodeShader
{
    SDL_Renderer *renderer;
    SDL_GPUDevice *device;
    SDL_GPUShader *shader;
    SDL_GPURenderState *state;
};

// One SPIR-V fragment shader with the resource model every portty shader
// uses: one sampled texture (set 2, binding 0 = the active draw texture) and
// one fragment uniform buffer (set 3, binding 0). Returns NULL with the
// reason logged; `what` names the shader in those messages.
static SDL_GPUShader *create_frag_shader(SDL_Renderer *renderer,
                                         SDL_GPUDevice **out_device,
                                         const unsigned char *spv,
                                         unsigned spv_len, const char *what)
{
    SDL_GPUDevice *device = SDL_GetGPURendererDevice(renderer);
    if (!device) {
        vlog("%s: renderer has no GPU device, using fallback\n", what);
        return NULL;
    }

    SDL_GPUShaderFormat fmts = SDL_GetGPUShaderFormats(device);
    if (!(fmts & SDL_GPU_SHADERFORMAT_SPIRV)) {
        vlog("%s: SPIR-V unsupported on this GPU backend, using fallback\n",
             what);
        return NULL;
    }

    SDL_GPUShaderCreateInfo sci;
    memset(&sci, 0, sizeof(sci));
    sci.code = spv;
    sci.code_size = spv_len;
    sci.entrypoint = "main";
    sci.format = SDL_GPU_SHADERFORMAT_SPIRV;
    sci.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    sci.num_samplers = 1;        // set 2, binding 0 = the active draw texture
    sci.num_uniform_buffers = 1; // set 3, binding 0 = the parameters

    SDL_GPUShader *shader = SDL_CreateGPUShader(device, &sci);
    if (!shader) {
        vlog("%s: SDL_CreateGPUShader failed (%s), using fallback\n", what,
             SDL_GetError());
        return NULL;
    }

    if (out_device)
        *out_device = device;
    return shader;
}

static SDL_GPURenderState *create_render_state(SDL_Renderer *renderer,
                                               SDL_GPUShader *shader,
                                               const char *what)
{
    SDL_GPURenderStateCreateInfo rsci;
    memset(&rsci, 0, sizeof(rsci));
    rsci.fragment_shader = shader;

    SDL_GPURenderState *state = SDL_CreateGPURenderState(renderer, &rsci);
    if (!state)
        vlog("%s: SDL_CreateGPURenderState failed (%s), using fallback\n", what,
             SDL_GetError());
    return state;
}

RendShaderState *rend_shader_create(SDL_Renderer *renderer, float gamma, float contrast)
{
    if (!renderer)
        return NULL;

    // Neutral curve: nothing to apply, so the baked path (identity) is fine and
    // we avoid the shader entirely.
    if (gamma == 1.0f && contrast == 0.0f) {
        vlog("Glyph shader: neutral curve, using fallback (no shader)\n");
        return NULL;
    }

    const char *env = SDL_getenv("PORTTY_GLYPH_SHADER");
    if (env && strcmp(env, "0") == 0) {
        vlog("Glyph shader: disabled via PORTTY_GLYPH_SHADER=0\n");
        return NULL;
    }

    SDL_GPUDevice *device = NULL;
    SDL_GPUShader *shader =
        create_frag_shader(renderer, &device, glyph_coverage_frag_spv,
                           glyph_coverage_frag_spv_len, "Glyph shader");
    if (!shader)
        return NULL;

    SDL_GPURenderState *state = create_render_state(renderer, shader, "Glyph shader");
    if (!state) {
        SDL_ReleaseGPUShader(device, shader);
        return NULL;
    }

    RendShaderState *s = calloc(1, sizeof(*s));
    if (!s) {
        SDL_DestroyGPURenderState(state);
        SDL_ReleaseGPUShader(device, shader);
        return NULL;
    }

    s->renderer = renderer;
    s->device = device;
    s->shader = shader;
    s->state = state;
    s->gamma = gamma;
    s->contrast = contrast / 100.0f;
    s->last_bg_luma = -1.0f;
    return s;
}

void rend_shader_destroy(RendShaderState *s)
{
    if (!s)
        return;
    if (s->state)
        SDL_DestroyGPURenderState(s->state);
    if (s->shader)
        SDL_ReleaseGPUShader(s->device, s->shader);
    free(s);
}

void rend_shader_set_bg_luma(RendShaderState *s, float bg_luma)
{
    if (!s || bg_luma == s->last_bg_luma)
        return;
    GlyphCurveUniforms u = { s->gamma, s->contrast, bg_luma, 0.0f };
    SDL_SetGPURenderStateFragmentUniforms(s->state, 0, &u, sizeof(u));
    s->last_bg_luma = bg_luma;
}

void rend_shader_bind(RendShaderState *s)
{
    if (s)
        SDL_SetGPURenderState(s->renderer, s->state);
}

void rend_shader_unbind(RendShaderState *s)
{
    if (s)
        SDL_SetGPURenderState(s->renderer, NULL);
}

// SDL promotes an RGBA8 texture to a *_UNORM_SRGB format when the renderer
// output colorspace is SRGB_LINEAR, which makes the sampler decode it. The
// decode table exists because the output is sRGB and it does not.
static bool renderer_output_is_srgb(SDL_Renderer *renderer)
{
    SDL_PropertiesID props = SDL_GetRendererProperties(renderer);
    if (!props)
        return false;
    SDL_Colorspace cs = (SDL_Colorspace)SDL_GetNumberProperty(
        props, SDL_PROP_RENDERER_OUTPUT_COLORSPACE_NUMBER,
        SDL_COLORSPACE_UNKNOWN);
    return cs == SDL_COLORSPACE_SRGB;
}

RendDecodeShader *rend_decode_shader_create(SDL_Renderer *renderer,
                                            const float rgb_lut[256],
                                            const float alpha_lut[256])
{
    if (!renderer || !rgb_lut || !alpha_lut)
        return NULL;

    const char *env = SDL_getenv("PORTTY_LOTTIE_SHADER");
    if (env && strcmp(env, "0") == 0) {
        vlog("Lottie decode shader: disabled via PORTTY_LOTTIE_SHADER=0\n");
        return NULL;
    }

    if (!renderer_output_is_srgb(renderer)) {
        vlog("Lottie decode shader: renderer output is not sRGB, using the "
             "RGBA16F upload\n");
        return NULL;
    }

    SDL_GPUDevice *device = NULL;
    SDL_GPUShader *shader = create_frag_shader(renderer, &device,
                                               srgb8_decode_frag_spv,
                                               srgb8_decode_frag_spv_len,
                                               "Lottie decode shader");
    if (!shader)
        return NULL;

    SDL_GPURenderState *state =
        create_render_state(renderer, shader, "Lottie decode shader");
    if (!state) {
        SDL_ReleaseGPUShader(device, shader);
        return NULL;
    }

    // Pack the flat tables into the shader's std140 block. One push, at
    // creation: SDL flushes queued commands when this state's uniforms change.
    Srgb8DecodeUniforms u;
    for (int i = 0; i < 256; i++) {
        u.rgb_lut[i >> 2][i & 3] = rgb_lut[i];
        u.alpha_lut[i >> 2][i & 3] = alpha_lut[i];
    }
    if (!SDL_SetGPURenderStateFragmentUniforms(state, 0, &u, sizeof(u))) {
        vlog("Lottie decode shader: uniform push failed (%s), using the "
             "RGBA16F upload\n",
             SDL_GetError());
        SDL_DestroyGPURenderState(state);
        SDL_ReleaseGPUShader(device, shader);
        return NULL;
    }

    RendDecodeShader *s = calloc(1, sizeof(*s));
    if (!s) {
        SDL_DestroyGPURenderState(state);
        SDL_ReleaseGPUShader(device, shader);
        return NULL;
    }

    s->renderer = renderer;
    s->device = device;
    s->shader = shader;
    s->state = state;
    vlog("Lottie upload: GPU sRGB8 decode\n");
    return s;
}

void rend_decode_shader_destroy(RendDecodeShader *s)
{
    if (!s)
        return;
    if (s->state)
        SDL_DestroyGPURenderState(s->state);
    if (s->shader)
        SDL_ReleaseGPUShader(s->device, s->shader);
    free(s);
}

void rend_decode_shader_bind(RendDecodeShader *s)
{
    if (s)
        SDL_SetGPURenderState(s->renderer, s->state);
}

void rend_decode_shader_unbind(RendDecodeShader *s)
{
    if (s)
        SDL_SetGPURenderState(s->renderer, NULL);
}
