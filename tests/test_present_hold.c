/*
 * portty — Present hold tests
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "test_helpers.h"
#include "../src/present_hold.h"

#define MS 1000000ULL

static PresentHold make(void)
{
    PresentHoldConfig cfg = {
        .settle_ns = 2 * MS,
        .max_hold_ns = 12 * MS,
        .flood_interval_ns = 12 * MS,
        .sync_timeout_ns = 1000 * MS,
    };
    PresentHold g;
    phold_init(&g, &cfg);
    return g;
}

/* The host's rule: present at the release time, or at once if it has passed. */
static bool may_present(const PresentHold *g, uint64_t now)
{
    return phold_release_ns(g) <= now;
}

static void test_idle_presents_at_once(void)
{
    PresentHold g = make();
    ASSERT_TRUE(may_present(&g, 1000 * MS));
}

static void test_a_chunk_holds_the_present_for_the_settle_window(void)
{
    PresentHold g = make();
    phold_output(&g, 100 * MS);
    ASSERT_FALSE(may_present(&g, 100 * MS));
    ASSERT_FALSE(may_present(&g, 101 * MS + 999999));
    ASSERT_TRUE(may_present(&g, 102 * MS));
}

/* One application write arrives as chunks a scheduler wake-up apart: the
 * present waits for the last of them. */
static void test_chunks_of_one_write_present_once(void)
{
    PresentHold g = make();
    uint64_t t = 100 * MS;
    for (int i = 0; i < 10; i++, t += 1 * MS) {
        phold_output(&g, t);
        ASSERT_FALSE(may_present(&g, t)); /* never between two chunks */
    }
    uint64_t last = t - 1 * MS;
    ASSERT_EQ(phold_release_ns(&g), last + 2 * MS);
}

static void test_a_continuous_stream_is_capped(void)
{
    PresentHold g = make();
    for (uint64_t t = 100 * MS; t < 112 * MS; t += 1 * MS)
        phold_output(&g, t);
    /* A chunk every millisecond never goes quiet, but the hold ends 12 ms
     * after the first one. */
    ASSERT_EQ(phold_release_ns(&g), 112 * MS);
}

static void test_the_cap_restarts_after_a_present(void)
{
    PresentHold g = make();
    for (uint64_t t = 100 * MS; t < 112 * MS; t += 1 * MS)
        phold_output(&g, t);
    phold_presented(&g, 112 * MS);
    ASSERT_TRUE(may_present(&g, 112 * MS)); /* nothing unpresented */
    phold_output(&g, 112 * MS + 500000);
    ASSERT_EQ(phold_release_ns(&g), 112 * MS + 500000 + 2 * MS);
}

static void test_separate_writes_are_separate_frames(void)
{
    PresentHold g = make();
    phold_output(&g, 100 * MS);
    phold_presented(&g, 102 * MS);
    phold_output(&g, 130 * MS);
    ASSERT_EQ(phold_release_ns(&g), 132 * MS);
}

/* Output that drew nothing is never presented; it must not leave the next
 * burst counting its cap from the stale start. */
static void test_an_unpresented_burst_does_not_age_the_next_one(void)
{
    PresentHold g = make();
    phold_output(&g, 100 * MS);
    phold_output(&g, 500 * MS);
    ASSERT_EQ(phold_release_ns(&g), 502 * MS);
}

static void test_flooding_spaces_presents(void)
{
    PresentHold g = make();
    phold_presented(&g, 100 * MS);
    phold_set_flooding(&g, true);
    ASSERT_FALSE(may_present(&g, 105 * MS));
    ASSERT_TRUE(may_present(&g, 112 * MS));
    phold_set_flooding(&g, false);
    ASSERT_TRUE(may_present(&g, 105 * MS));
}

static void test_flooding_and_settling_both_apply(void)
{
    PresentHold g = make();
    phold_presented(&g, 100 * MS);
    phold_set_flooding(&g, true);
    phold_output(&g, 111 * MS + 500000);
    ASSERT_EQ(phold_release_ns(&g), 113 * MS + 500000); /* settle is later */
}

/* While the application holds synchronized output nothing presents, however
 * long the output has been quiet. */
static void test_sync_holds_the_present_until_it_expires(void)
{
    PresentHold g = make();
    phold_set_sync(&g, true, 100 * MS);
    phold_output(&g, 100 * MS);
    ASSERT_FALSE(may_present(&g, 150 * MS)); /* well past the settle window */
    ASSERT_FALSE(may_present(&g, 1099 * MS));
    ASSERT_FALSE(phold_sync_expired(&g, 1099 * MS));
    ASSERT_EQ(phold_release_ns(&g), 1100 * MS);
    ASSERT_TRUE(phold_sync_expired(&g, 1100 * MS));
}

/* The end marker is the application's frame boundary: present at once, even
 * inside the settle window that would otherwise hold the chunk. */
static void test_sync_end_presents_at_once(void)
{
    PresentHold g = make();
    phold_set_sync(&g, true, 100 * MS);
    phold_output(&g, 120 * MS);
    phold_set_sync(&g, false, 120 * MS);
    phold_output(&g, 120 * MS); /* the chunk that carried the end marker */
    ASSERT_TRUE(may_present(&g, 120 * MS));
    ASSERT_FALSE(phold_sync_expired(&g, 5000 * MS));
}

/* A whole frame inside one chunk never shows a hold, and its end presents at
 * once. */
static void test_sync_inside_one_chunk_releases_at_once(void)
{
    PresentHold g = make();
    phold_set_sync(&g, true, 100 * MS);
    phold_set_sync(&g, false, 100 * MS);
    phold_output(&g, 100 * MS);
    ASSERT_TRUE(may_present(&g, 100 * MS));
}

/* Once the session has seen synchronized output, the settle fallback is off
 * for the rest of it: plain output presents at once. */
static void test_sync_seen_disables_settle_for_the_session(void)
{
    PresentHold g = make();
    phold_set_sync(&g, true, 100 * MS);
    phold_set_sync(&g, false, 100 * MS);
    phold_output(&g, 100 * MS);
    phold_presented(&g, 100 * MS);
    phold_output(&g, 300 * MS);
    ASSERT_EQ(phold_release_ns(&g), 0);
    ASSERT_TRUE(may_present(&g, 300 * MS));
}

/* The latch is per session, not per frame: a present does not bring the
 * settle window back. */
static void test_sync_seen_survives_a_present(void)
{
    PresentHold g = make();
    phold_set_sync(&g, true, 100 * MS);
    phold_set_sync(&g, false, 100 * MS);
    phold_output(&g, 100 * MS);
    phold_presented(&g, 101 * MS);
    phold_output(&g, 101 * MS + 500000);
    ASSERT_EQ(phold_release_ns(&g), 0);
    ASSERT_TRUE(may_present(&g, 101 * MS + 500000));
}

/* After the session latch, flood spacing still spaces presents. */
static void test_sync_seen_flood_spacing_still_applies(void)
{
    PresentHold g = make();
    phold_set_sync(&g, true, 100 * MS);
    phold_set_sync(&g, false, 100 * MS);
    phold_output(&g, 100 * MS);
    phold_presented(&g, 100 * MS);
    phold_set_flooding(&g, true);
    phold_output(&g, 105 * MS);
    ASSERT_FALSE(may_present(&g, 105 * MS));
    ASSERT_EQ(phold_release_ns(&g), 112 * MS);
    ASSERT_TRUE(may_present(&g, 112 * MS));
}

/* The latch disables only the settle fallback; a later synchronized frame is
 * still held until its end marker or the watchdog. */
static void test_sync_can_begin_again_after_latch(void)
{
    PresentHold g = make();
    phold_set_sync(&g, true, 100 * MS);
    phold_set_sync(&g, false, 100 * MS);
    phold_output(&g, 100 * MS);
    phold_presented(&g, 101 * MS);
    phold_set_sync(&g, true, 300 * MS);
    phold_output(&g, 300 * MS);
    ASSERT_FALSE(may_present(&g, 350 * MS));
    ASSERT_EQ(phold_release_ns(&g), 1300 * MS);
    ASSERT_TRUE(phold_sync_expired(&g, 1300 * MS));
}

/* present_settle = false: no settle wait from startup; flood spacing still
 * applies. */
static void test_present_settle_off_presents_at_once(void)
{
    PresentHoldConfig cfg = {
        .settle_ns = 0,
        .max_hold_ns = 0,
        .flood_interval_ns = 12 * MS,
        .sync_timeout_ns = 1000 * MS,
    };
    PresentHold g;
    phold_init(&g, &cfg);
    phold_output(&g, 100 * MS);
    ASSERT_EQ(phold_release_ns(&g), 0);
    ASSERT_TRUE(may_present(&g, 100 * MS));

    phold_presented(&g, 102 * MS);
    phold_set_flooding(&g, true);
    phold_output(&g, 111 * MS + 500000);
    ASSERT_EQ(phold_release_ns(&g), 114 * MS); /* 102 + 12 */
}

/* present_settle = false does not touch the synchronized-output hold. */
static void test_present_settle_off_still_holds_sync(void)
{
    PresentHoldConfig cfg = {
        .settle_ns = 0,
        .max_hold_ns = 0,
        .flood_interval_ns = 12 * MS,
        .sync_timeout_ns = 1000 * MS,
    };
    PresentHold g;
    phold_init(&g, &cfg);
    phold_set_sync(&g, true, 100 * MS);
    phold_output(&g, 100 * MS);
    ASSERT_FALSE(may_present(&g, 500 * MS));
    ASSERT_EQ(phold_release_ns(&g), 1100 * MS);
}

/* Synchronized output outranks flood spacing: no present while held. */
static void test_sync_wins_over_flooding(void)
{
    PresentHold g = make();
    phold_presented(&g, 100 * MS);
    phold_set_flooding(&g, true);
    phold_set_sync(&g, true, 101 * MS);
    ASSERT_FALSE(may_present(&g, 500 * MS));
    phold_set_sync(&g, false, 600 * MS);
    phold_output(&g, 600 * MS);
    ASSERT_TRUE(may_present(&g, 600 * MS)); /* spacing long since over */
}

int main(int argc, char *argv[])
{
    test_parse_args(argc, argv);

    RUN_TEST(test_idle_presents_at_once);
    RUN_TEST(test_a_chunk_holds_the_present_for_the_settle_window);
    RUN_TEST(test_chunks_of_one_write_present_once);
    RUN_TEST(test_a_continuous_stream_is_capped);
    RUN_TEST(test_the_cap_restarts_after_a_present);
    RUN_TEST(test_separate_writes_are_separate_frames);
    RUN_TEST(test_an_unpresented_burst_does_not_age_the_next_one);
    RUN_TEST(test_flooding_spaces_presents);
    RUN_TEST(test_flooding_and_settling_both_apply);
    RUN_TEST(test_sync_holds_the_present_until_it_expires);
    RUN_TEST(test_sync_end_presents_at_once);
    RUN_TEST(test_sync_inside_one_chunk_releases_at_once);
    RUN_TEST(test_sync_seen_disables_settle_for_the_session);
    RUN_TEST(test_sync_seen_survives_a_present);
    RUN_TEST(test_sync_seen_flood_spacing_still_applies);
    RUN_TEST(test_sync_can_begin_again_after_latch);
    RUN_TEST(test_present_settle_off_presents_at_once);
    RUN_TEST(test_present_settle_off_still_holds_sync);
    RUN_TEST(test_sync_wins_over_flooding);

    TEST_SUMMARY();
}
