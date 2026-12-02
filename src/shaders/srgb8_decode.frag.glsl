#version 450

// portty — 8-bit sRGB upload decode for the linear-light target
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thomas Christensen
//
// Bound (via SDL_GPURenderState) around the Lottie draws whose frame is
// uploaded as RGBA8 sRGB instead of the CPU-linearized RGBA16F staging
// buffer. SDL samples an RGBA32 texture without decoding while the renderer
// output is sRGB (it only promotes such a texture to *_UNORM_SRGB when the
// output colorspace is SRGB_LINEAR), so the decode happens here and the
// fragment matches what SDL's own shader produces for the 16-bit upload:
//
//   * RGB and alpha are looked up in a 256-entry table that carries the
//     linear values rend_linearize_rgba16f() writes, half-float rounding
//     included, so the linear target receives the same numbers either way;
//   * the result is multiplied by the vertex color exactly as SDL's shader
//     does (texture color/alpha mod), and the blend mode is unchanged.
//
// The texture is sampled NEAREST at 1:1 (render_lottie_layer draws the raster
// at its own device-pixel size), so the lookup always sees an exact 8-bit
// level. SDR only: SDL's own shader would additionally scale RGB by the
// renderer's SDR white point, which is 1.0 on this path.
//
// SPIR-V resource model (see SDL_gpu.h):
//   set 2 = sampled textures (binding 0 = the active draw texture)
//   set 3 = uniform buffers   (binding 0 = our table = fragment uniform slot 0)

layout(location = 0) in vec4 v_color; // vertex color = texture color/alpha mod
layout(location = 1) in vec2 v_uv;

layout(location = 0) out vec4 o_color;

layout(set = 2, binding = 0) uniform sampler2D u_tex;

layout(std140, set = 3, binding = 0) uniform Params {
    vec4 rgb_lut[64];   // 256 sRGB8 -> linear values, four levels per vec4
    vec4 alpha_lut[64]; // 256 alpha levels -> linear values
} u;

// Dynamic indexing into a vec4 is legal, but a ternary chain keeps every
// backend on the same scalar-select path.
float pick(vec4 v, int i)
{
    return (i == 0) ? v.x : (i == 1) ? v.y : (i == 2) ? v.z : v.w;
}

void main()
{
    vec4 t = texture(u_tex, v_uv);
    ivec4 b = ivec4(t * 255.0 + 0.5); // UNORM8 levels are k/255

    o_color = vec4(pick(u.rgb_lut[b.r >> 2], b.r & 3),
                   pick(u.rgb_lut[b.g >> 2], b.g & 3),
                   pick(u.rgb_lut[b.b >> 2], b.b & 3),
                   pick(u.alpha_lut[b.a >> 2], b.a & 3)) * v_color;
}
