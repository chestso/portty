/*
 * portty — SDL_GPU texture upload staging
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef REND_SDL3_UPLOAD_H
#define REND_SDL3_UPLOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <SDL3/SDL.h>

// Host staging for texture uploads the renderer owns.
//
// SDL_UpdateTexture stages through a transfer buffer it creates and releases
// on every call. A surface that is re-uploaded every tick (a playing Lottie)
// pays for that allocation plus a full CPU copy of the pixels. This module
// keeps one transfer buffer for the renderer's lifetime: the caller writes the
// pixels straight into the mapping (no copy at all) and the commit records a
// GPU copy into the texture.
//
// SDL cycles the transfer buffer when an earlier copy may still be reading it,
// so the caller never has to track in-flight frames. The mapping only holds
// still until the next rend_gpu_upload_begin().
//
// Only textures the GPU renderer created can be written: the SDL_GPUTexture
// behind an SDL_Texture is reachable through SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER,
// and the texture's format (RGBA32, RGBA64_FLOAT, ...) decides the source
// texel size, exactly as it does for SDL_UpdateTexture.
typedef struct RendGpuUpload
{
    SDL_GPUDevice *device; // renderer's device; NULL on the software renderer
    SDL_GPUTransferBuffer *transfer;
    size_t capacity;               // grow-only
    uint8_t *mapping;              // non-NULL between begin and commit/abort
    SDL_GPUCommandBuffer *pending; // recorded copy waiting for flush()
    bool warned;                   // a staging failure is logged once
} RendGpuUpload;

// Acquire the renderer's GPU device. available() stays false on the software
// renderer or when the device cannot be queried.
void rend_gpu_upload_init(RendGpuUpload *upload, SDL_Renderer *renderer);

// Flush, unmap and release the staging buffer. Safe on a zeroed struct.
void rend_gpu_upload_quit(RendGpuUpload *upload);

bool rend_gpu_upload_available(const RendGpuUpload *upload);

// Map at least `bytes` of host memory the GPU will copy from. Returns NULL
// when unavailable or when a mapping is already active.
uint8_t *rend_gpu_upload_begin(RendGpuUpload *upload, size_t bytes);

// Copy the mapping into `texture`'s top-left w x h region. The region must fit
// the texture and `bytes` passed to begin(). Consumes the mapping whether it
// succeeds or not.
//
// `defer` records the copy and leaves it queued for rend_gpu_upload_flush(),
// which the host calls after the frame is presented. That keeps the copy's GPU
// time inside the next refresh instead of between two frames, at the cost of
// the texture showing the previous upload for one frame. Without `defer` the
// copy is submitted at once, for the first upload of a texture: the frame
// about to be drawn has no earlier pixels to show.
bool rend_gpu_upload_commit(RendGpuUpload *upload, SDL_Texture *texture,
                            int w, int h, bool defer);

// Submit a copy parked by rend_gpu_upload_commit(defer=true). Returns true
// when a copy was submitted, which means the frame already on screen predates
// it: the host must draw (and present) one more frame.
bool rend_gpu_upload_flush(RendGpuUpload *upload);

// Drop the mapping without uploading.
void rend_gpu_upload_abort(RendGpuUpload *upload);

// Whether `pixels` is the active mapping (the caller wrote straight into it).
bool rend_gpu_upload_owns(const RendGpuUpload *upload, const void *pixels);

#endif /* REND_SDL3_UPLOAD_H */
