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
 * The settle fallback is for programs that do not use synchronized output:
 *
 *   - a burst is a run of output chunks less than `settle_ns` apart; a present
 *     waits until the burst has been quiet for `settle_ns`;
 *   - a burst never holds a present longer than `max_hold_ns` from its first
 *     unpresented chunk, so a continuous stream still produces frames;
 *   - once the session has seen synchronized output (`sync_seen`), or when
 *     `settle_ns` or `max_hold_ns` is zero (`present_settle = false`), the
 *     fallback is off and an unpresented chunk releases at once;
 *   - while the host is draining a backlog (flooding), presents are also at
 *     least `flood_interval_ns` apart;
 *   - while the application holds synchronized output (DECSET 2026) nothing
 *     presents: the application said where its frame ends. Its end marker
 *     releases the frame at once (subject to flood spacing). A program that
 *     never sends the end marker is cut off after `sync_timeout_ns`:
 *     phold_sync_expired() tells the host to cancel the mode, and the end it
 *     then reports ends the hold.
 *
 * Everything is a decision, not an action: the hold reads no clock, owns no
 * timer and links no SDL. The host reports events with a timestamp and asks
 * phold_release_ns() when the next present may happen; if that is in the
 * future the host arms one wake for it. Every time is a nanosecond count on
 * one monotonic clock.
 */

typedef struct
{
    uint64_t settle_ns;         /* quiet time that ends a burst (0 = fallback off) */
    uint64_t max_hold_ns;       /* longest a burst may delay a present (0 = off) */
    uint64_t flood_interval_ns; /* minimum present spacing while flooding */
    uint64_t sync_timeout_ns;   /* longest a synchronized-output hold may last */
} PresentHoldConfig;

typedef struct
{
    PresentHoldConfig cfg;
    bool pending;   /* output seen since the last present */
    bool flooding;  /* the host is draining a backlog */
    bool syncing;   /* the application holds synchronized output */
    bool sync_seen; /* synchronized output seen this session; settle fallback off */
    uint64_t sync_start_ns;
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

/* Synchronized output began (active) or ended at `now_ns`. The first start
 * also turns the settle fallback off for the session. */
void phold_set_sync(PresentHold *g, bool active, uint64_t now_ns);

/* True while the application holds synchronized output. */
bool phold_syncing(const PresentHold *g);

/* True when a synchronized-output hold has outlasted `sync_timeout_ns`. The
 * host cancels the mode and reports its end through phold_set_sync(). */
bool phold_sync_expired(const PresentHold *g, uint64_t now_ns);

/* Earliest time a dirty screen may be presented. A value at or before the
 * caller's "now" means present immediately. During a synchronized-output
 * hold it is the time the hold expires. With the settle fallback off it is
 * now unless flood spacing delays it. */
uint64_t phold_release_ns(const PresentHold *g);

#endif /* PRESENT_HOLD_H */
