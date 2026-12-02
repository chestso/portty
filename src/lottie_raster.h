/*
 * portty — Host-side Lottie software rasterizer interface
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */
#ifndef PORTTY_LOTTIE_RASTER_H
#define PORTTY_LOTTIE_RASTER_H

#include <coffer/coffer.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct LottieRaster LottieRaster;

typedef struct
{
    uint64_t handle;
    uint32_t raster_rev;
    int w;
    int h;
    /* Straight-alpha, sRGB-encoded RGBA8 in the buffer the frame was drawn
     * into (the instance's own or the sink's). Valid until the next
     * lottie_raster_sync() or lottie_raster_destroy(). */
    const uint8_t *rgba;
} LottieFrame;

bool lottie_raster_available(void);
LottieRaster *lottie_raster_create(void);
void lottie_raster_destroy(LottieRaster *raster);

// A frame about to be rasterized. The host's sink may hand over a buffer the
// upload path already owns (GPU-visible staging memory, for instance), in
// which case the rasterizer draws straight into it instead of its own.
typedef struct
{
    uint64_t handle;
    uint32_t raster_rev;
    int w;
    int h;
    uint8_t *pixels; /* out: target buffer, NULL keeps the instance's own */
} LottieRasterTarget;

// Per-frame hand-off to the host's upload path. begin() runs before a frame is
// drawn and may set target->pixels; end() runs exactly once afterwards with
// ok=false when the draw failed, so the host can discard the target instead of
// uploading a partial frame. Every call is nested: no second begin() before the
// matching end().
typedef struct
{
    void (*begin)(void *user, LottieRasterTarget *target);
    void (*end)(void *user, const LottieRasterTarget *target, bool ok);
    void *user;
} LottieRasterSink;

// Reconcile the host's scenes with the engine snapshot. A definition revision
// rebuilds the vector scene; a raster revision redraws the current frame.
// Unchanged revisions do no ThorVG work. `sink` may be NULL.
void lottie_raster_sync(LottieRaster *raster, const CfrLottie *anims,
                        int count, const LottieRasterSink *sink);

bool lottie_raster_get(LottieRaster *raster, uint64_t handle,
                       LottieFrame *out);

#endif /* PORTTY_LOTTIE_RASTER_H */
