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

/* The settle fallback is for programs that do not use synchronized output.
 * Once the session has seen DECSET 2026, frames have their own boundary and
 * the fallback is off; a zero settle or max_hold disables it from startup
 * (`present_settle = false`). */
static bool settle_active(const PresentHold *g)
{
    return !g->sync_seen && g->cfg.settle_ns > 0 && g->cfg.max_hold_ns > 0;
}

/* A chunk after a quiet spell starts a new burst, even when the previous one
 * was never presented (it produced nothing to draw): the cap counts from the
 * first chunk that is still waiting. */
static void note_output(PresentHold *g, uint64_t now_ns)
{
    if (!settle_active(g) || !g->pending ||
        now_ns - g->last_output_ns >= g->cfg.settle_ns)
        g->burst_start_ns = now_ns;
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
        g->sync_seen = true;
        g->sync_start_ns = now_ns;
        return;
    }
    note_output(g, now_ns);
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
    if (settle_active(g) && g->pending) {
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
