/*
 * portty — Present hold: hold a present while PTY output is still arriving
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef PRESENT_HOLD_H
#define PRESENT_HOLD_H

#include <stdbool.h>
#include <stdint.h>

/*
 * When a dirty screen may be presented.
 *
 * A terminal cannot see where an application's write ends: a large write()
 * crosses the PTY as a series of ~4 KiB reads, and the pause between two reads
 * is scheduler latency, not a boundary. A present that lands in such a pause
 * shows a half-painted frame. The only boundary the protocol defines is
 * DECSET 2026; for everything else the hold trades a bounded delay for
 * coherence, the way every terminal that paints from a frame clock does.
 *
 * The hold delays a present while output is still arriving:
 *
 *   - a burst is a run of output chunks less than `settle_ns` apart; a present
 *     waits until the burst has been quiet for `settle_ns`;
 *   - a burst never holds a present longer than `max_hold_ns` from its first
 *     unpresented chunk, so a continuous stream still produces frames;
 *   - while the host is draining a backlog (flooding), presents are also at
 *     least `flood_interval_ns` apart.
 *
 * Everything is a decision, not an action: the hold reads no clock, owns no
 * timer and links no SDL. The host reports events with a timestamp and asks
 * phold_release_ns() when the next present may happen; if that is in the
 * future the host arms one wake for it. Every time is a nanosecond count on
 * one monotonic clock.
 */

typedef struct
{
    uint64_t settle_ns;         /* quiet time that ends a burst */
    uint64_t max_hold_ns;       /* longest a burst may delay a present */
    uint64_t flood_interval_ns; /* minimum present spacing while flooding */
} PresentHoldConfig;

typedef struct
{
    PresentHoldConfig cfg;
    bool pending;            /* output seen since the last present */
    bool flooding;           /* the host is draining a backlog */
    uint64_t burst_start_ns; /* first unpresented chunk of the current burst */
    uint64_t last_output_ns;
    uint64_t last_present_ns;
} PresentHold;

void phold_init(PresentHold *g, const PresentHoldConfig *cfg);

/* A chunk of child output was parsed at `now_ns`. */
void phold_output(PresentHold *g, uint64_t now_ns);

/* A frame reached the screen at `now_ns`; it carried all output so far. */
void phold_presented(PresentHold *g, uint64_t now_ns);

/* The host entered or left backlog draining. */
void phold_set_flooding(PresentHold *g, bool flooding);

/* Earliest time a dirty screen may be presented. A value at or before the
 * caller's "now" means present immediately. */
uint64_t phold_release_ns(const PresentHold *g);

#endif /* PRESENT_HOLD_H */
