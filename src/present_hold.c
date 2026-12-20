/*
 * portty — Present hold: when a dirty screen may be presented
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "present_hold.h"

void phold_init(PresentHold *g, const PresentHoldConfig *cfg)
{
    *g = (PresentHold){ .cfg = *cfg };
}

/* A chunk after a quiet spell starts a new burst, even when the previous one
 * was never presented (it produced nothing to draw): the cap counts from the
 * first chunk that is still waiting, and a boundary belongs to one burst. */
static void note_output(PresentHold *g, uint64_t now_ns)
{
    if (!g->pending || now_ns - g->last_output_ns >= g->cfg.settle_ns) {
        g->burst_start_ns = now_ns;
        g->boundary = false;
    }
    g->pending = true;
    g->last_output_ns = now_ns;
}

void phold_output(PresentHold *g, uint64_t now_ns)
{
    note_output(g, now_ns);
}

void phold_set_sync(PresentHold *g, bool active, uint64_t now_ns)
{
    if (active == g->syncing)
        return;
    g->syncing = active;
    if (active) {
        g->sync_start_ns = now_ns;
        return;
    }
    note_output(g, now_ns);
    g->boundary = true;
}

bool phold_syncing(const PresentHold *g)
{
    return g->syncing;
}

bool phold_sync_expired(const PresentHold *g, uint64_t now_ns)
{
    return g->syncing && now_ns >= g->sync_start_ns + g->cfg.sync_timeout_ns;
}

void phold_presented(PresentHold *g, uint64_t now_ns)
{
    g->pending = false;
    g->boundary = false;
    g->last_present_ns = now_ns;
}

void phold_set_flooding(PresentHold *g, bool flooding)
{
    g->flooding = flooding;
}

uint64_t phold_release_ns(const PresentHold *g)
{
    if (g->syncing)
        return g->sync_start_ns + g->cfg.sync_timeout_ns;
    uint64_t at = 0;
    if (g->pending && !g->boundary) {
        uint64_t settled = g->last_output_ns + g->cfg.settle_ns;
        uint64_t capped = g->burst_start_ns + g->cfg.max_hold_ns;
        at = settled < capped ? settled : capped;
    }
    if (g->flooding) {
        uint64_t spaced = g->last_present_ns + g->cfg.flood_interval_ns;
        if (spaced > at)
            at = spaced;
    }
    return at;
}
