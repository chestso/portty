/*
 * portty — SDL_GPU texture upload staging
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

// Keeps the SDL_gpu staging calls for re-uploaded textures out of rend_sdl3.c.
// See rend_sdl3_upload.h.

#include "rend_sdl3_upload.h"

#include <string.h>

#include "common.h"

static SDL_GPUTexture *texture_gpu_texture(SDL_Texture *texture,
                                           size_t *bytes_per_pixel)
{
    SDL_PropertiesID props = SDL_GetTextureProperties(texture);
    if (!props)
        return NULL;
    SDL_GPUTexture *gpu = SDL_GetPointerProperty(
        props, SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, NULL);
    SDL_PixelFormat format = (SDL_PixelFormat)SDL_GetNumberProperty(
        props, SDL_PROP_TEXTURE_FORMAT_NUMBER, SDL_PIXELFORMAT_UNKNOWN);
    if (bytes_per_pixel)
        *bytes_per_pixel = SDL_BYTESPERPIXEL(format);
    return gpu;
}

static void upload_warn(RendGpuUpload *upload, const char *what)
{
    if (upload->warned)
        return;
    upload->warned = true;
    vlog("GPU texture upload: %s failed: %s\n", what, SDL_GetError());
}

void rend_gpu_upload_init(RendGpuUpload *upload, SDL_Renderer *renderer)
{
    if (!upload)
        return;
    memset(upload, 0, sizeof(*upload));
    if (!renderer)
        return;
    upload->device = SDL_GetGPURendererDevice(renderer);
}

bool rend_gpu_upload_flush(RendGpuUpload *upload)
{
    if (!upload || !upload->pending)
        return false;
    SDL_GPUCommandBuffer *pending = upload->pending;
    upload->pending = NULL;
    if (!SDL_SubmitGPUCommandBuffer(pending)) {
        upload_warn(upload, "submit");
        return false;
    }
    return true;
}

void rend_gpu_upload_quit(RendGpuUpload *upload)
{
    if (!upload)
        return;
    (void)rend_gpu_upload_flush(upload);
    rend_gpu_upload_abort(upload);
    if (upload->transfer)
        SDL_ReleaseGPUTransferBuffer(upload->device, upload->transfer);
    upload->transfer = NULL;
    upload->capacity = 0;
    upload->device = NULL;
}

bool rend_gpu_upload_available(const RendGpuUpload *upload)
{
    return upload && upload->device;
}

uint8_t *rend_gpu_upload_begin(RendGpuUpload *upload, size_t bytes)
{
    if (!rend_gpu_upload_available(upload) || upload->mapping || bytes == 0)
        return NULL;
    if (bytes > UINT32_MAX)
        return NULL;

    if (!upload->transfer || upload->capacity < bytes) {
        if (upload->transfer)
            SDL_ReleaseGPUTransferBuffer(upload->device, upload->transfer);
        SDL_GPUTransferBufferCreateInfo info;
        SDL_zero(info);
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = (Uint32)bytes;
        upload->transfer = SDL_CreateGPUTransferBuffer(upload->device, &info);
        upload->capacity = upload->transfer ? bytes : 0;
        if (!upload->transfer) {
            upload_warn(upload, "transfer buffer");
            return NULL;
        }
    }

    // cycle=true: SDL rotates to an internal buffer no in-flight copy reads,
    // allocating another one only while the submission queue is deeper.
    upload->mapping =
        SDL_MapGPUTransferBuffer(upload->device, upload->transfer, true);
    if (!upload->mapping) {
        upload_warn(upload, "map");
        return NULL;
    }
    return upload->mapping;
}

void rend_gpu_upload_abort(RendGpuUpload *upload)
{
    if (!upload || !upload->mapping)
        return;
    SDL_UnmapGPUTransferBuffer(upload->device, upload->transfer);
    upload->mapping = NULL;
}

bool rend_gpu_upload_commit(RendGpuUpload *upload, SDL_Texture *texture,
                            int w, int h, bool defer)
{
    // One parked copy at a time: an older one must reach the GPU first.
    (void)rend_gpu_upload_flush(upload);

    if (!upload || !upload->mapping || !texture || w <= 0 || h <= 0) {
        rend_gpu_upload_abort(upload);
        return false;
    }

    size_t bpp = 0;
    SDL_GPUTexture *dst = texture_gpu_texture(texture, &bpp);
    size_t needed = (size_t)w * (size_t)h * bpp;
    if (!dst || bpp == 0 || needed > upload->capacity) {
        rend_gpu_upload_abort(upload);
        return false;
    }

    SDL_UnmapGPUTransferBuffer(upload->device, upload->transfer);
    upload->mapping = NULL;

    SDL_GPUCommandBuffer *cbuf = SDL_AcquireGPUCommandBuffer(upload->device);
    if (!cbuf) {
        upload_warn(upload, "command buffer");
        return false;
    }
    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cbuf);

    SDL_GPUTextureTransferInfo src;
    SDL_zero(src);
    src.transfer_buffer = upload->transfer;
    src.pixels_per_row = (Uint32)w;
    src.rows_per_layer = (Uint32)h;

    SDL_GPUTextureRegion region;
    SDL_zero(region);
    region.texture = dst;
    region.w = (Uint32)w;
    region.h = (Uint32)h;
    region.d = 1;

    SDL_UploadToGPUTexture(pass, &src, &region, false);
    SDL_EndGPUCopyPass(pass);

    if (defer) {
        upload->pending = cbuf;
        return true;
    }
    if (!SDL_SubmitGPUCommandBuffer(cbuf)) {
        upload_warn(upload, "submit");
        return false;
    }
    return true;
}

bool rend_gpu_upload_owns(const RendGpuUpload *upload, const void *pixels)
{
    return upload && upload->mapping && pixels == upload->mapping;
}
