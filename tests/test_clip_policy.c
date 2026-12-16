/*
 * portty — Clipboard read consent policy tests
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "clip_policy.h"
#include "os_compat.h"
#include "test_helpers.h"
#include <string.h>

typedef struct
{
    uint64_t now;
    int rng_calls;
    int rng_fail;
    unsigned char fill;
} Fake;

static uint64_t fake_now(void *ud)
{
    return ((Fake *)ud)->now;
}

static int fake_rng(void *ud, unsigned char *out, size_t n)
{
    Fake *f = ud;
    f->rng_calls++;
    if (f->rng_fail)
        return -1;
    for (size_t i = 0; i < n; i++)
        out[i] = (unsigned char)(f->fill + i);
    return 0;
}

static void init_policy(PorttyClipPolicy *p, PorttyClipReadMode mode, Fake *f)
{
    portty_clip_policy_init(p, mode, fake_now, fake_rng, f);
}

/* issue returns 32 lowercase hex chars from the injected bytes and
 * replaces any previous password. */
static void test_issue_format_and_replace(void)
{
    Fake f = { .now = 1000, .fill = 0 };
    PorttyClipPolicy p;
    init_policy(&p, PORTTY_CLIP_READ_PASTE, &f);

    const char *otp = portty_clip_policy_issue(&p);
    ASSERT_NOT_NULL(otp);
    ASSERT_EQ(strlen(otp), 32);
    ASSERT_STR_EQ(otp, "000102030405060708090a0b0c0d0e0f");

    char old[33];
    memcpy(old, otp, sizeof(old));
    f.fill = 0xa0;
    const char *otp2 = portty_clip_policy_issue(&p);
    ASSERT_NOT_NULL(otp2);
    ASSERT_STR_EQ(otp2, "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf");
    ASSERT_TRUE(strcmp(old, otp2) != 0);

    /* The replaced password no longer works; the new one does. */
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, old));
    ASSERT_TRUE(portty_clip_policy_allows(&p, false, otp2));
}

/* PASTE: list requests are always allowed; a data request needs the
 * current OTP, a wrong or empty password does not consume it, and a
 * successful match consumes it. */
static void test_paste_policy(void)
{
    Fake f = { .now = 5000, .fill = 0x10 };
    PorttyClipPolicy p;
    init_policy(&p, PORTTY_CLIP_READ_PASTE, &f);

    ASSERT_TRUE(portty_clip_policy_allows(&p, true, ""));
    ASSERT_TRUE(portty_clip_policy_allows(&p, true, NULL));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, ""));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, NULL));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, "nope"));

    const char *otp = portty_clip_policy_issue(&p);
    ASSERT_NOT_NULL(otp);
    char real[33];
    memcpy(real, otp, sizeof(real));

    ASSERT_FALSE(portty_clip_policy_allows(&p, false, ""));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, NULL));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, "wrong-password"));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, "short"));

    /* The OTP survived every wrong attempt and is single use. */
    ASSERT_TRUE(portty_clip_policy_allows(&p, false, real));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, real));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, real));

    /* List requests still work after the OTP is consumed. */
    ASSERT_TRUE(portty_clip_policy_allows(&p, true, NULL));
}

/* A password right before the TTL expires works only within the TTL. */
static void test_otp_ttl(void)
{
    Fake f = { .now = 10000, .fill = 0x22 };
    PorttyClipPolicy p;
    init_policy(&p, PORTTY_CLIP_READ_PASTE, &f);

    const char *otp = portty_clip_policy_issue(&p);
    ASSERT_NOT_NULL(otp);
    char real[33];
    memcpy(real, otp, sizeof(real));

    f.now += PORTTY_CLIP_OTP_TTL_MS + 1;
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, real));
}

/* A new issue invalidates the previous password even inside the TTL. */
static void test_issue_invalidates_old(void)
{
    Fake f = { .now = 20000, .fill = 0x30 };
    PorttyClipPolicy p;
    init_policy(&p, PORTTY_CLIP_READ_PASTE, &f);

    const char *first = portty_clip_policy_issue(&p);
    ASSERT_NOT_NULL(first);
    char old[33];
    memcpy(old, first, sizeof(old));
    f.fill = 0x40;
    const char *second = portty_clip_policy_issue(&p);
    ASSERT_NOT_NULL(second);
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, old));
    ASSERT_TRUE(portty_clip_policy_allows(&p, false, second));
}

/* OFF: nothing is allowed and issue refuses. */
static void test_off_policy(void)
{
    Fake f = { .now = 1000, .fill = 0x50 };
    PorttyClipPolicy p;
    init_policy(&p, PORTTY_CLIP_READ_OFF, &f);

    ASSERT_NULL(portty_clip_policy_issue(&p));
    ASSERT_FALSE(portty_clip_policy_allows(&p, true, ""));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, ""));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, "anything"));
    ASSERT_FALSE(portty_clip_policy_allows(&p, true, NULL));
    ASSERT_EQ(f.rng_calls, 0);
}

/* ALWAYS: every read is allowed without a password. */
static void test_always_policy(void)
{
    Fake f = { .now = 1000, .fill = 0x60 };
    PorttyClipPolicy p;
    init_policy(&p, PORTTY_CLIP_READ_ALWAYS, &f);

    ASSERT_TRUE(portty_clip_policy_allows(&p, true, NULL));
    ASSERT_TRUE(portty_clip_policy_allows(&p, false, NULL));
    ASSERT_TRUE(portty_clip_policy_allows(&p, false, ""));
    ASSERT_TRUE(portty_clip_policy_allows(&p, false, "whatever"));
    ASSERT_NOT_NULL(portty_clip_policy_issue(&p));
}

/* An RNG failure returns NULL and leaves no password held. */
static void test_rng_failure(void)
{
    Fake f = { .now = 1000, .rng_fail = 1 };
    PorttyClipPolicy p;
    init_policy(&p, PORTTY_CLIP_READ_PASTE, &f);

    ASSERT_NULL(portty_clip_policy_issue(&p));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, ""));
    ASSERT_EQ(f.rng_calls, 1);

    /* A previously issued password is dropped by a failed replacement. */
    f.rng_fail = 0;
    const char *otp = portty_clip_policy_issue(&p);
    ASSERT_NOT_NULL(otp);
    char real[33];
    memcpy(real, otp, sizeof(real));
    f.rng_fail = 1;
    ASSERT_NULL(portty_clip_policy_issue(&p));
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, real));
}

/* revoke forgets the password; list requests stay allowed. */
static void test_revoke(void)
{
    Fake f = { .now = 1000, .fill = 0x70 };
    PorttyClipPolicy p;
    init_policy(&p, PORTTY_CLIP_READ_PASTE, &f);

    const char *otp = portty_clip_policy_issue(&p);
    ASSERT_NOT_NULL(otp);
    char real[33];
    memcpy(real, otp, sizeof(real));
    portty_clip_policy_revoke(&p);
    ASSERT_FALSE(portty_clip_policy_allows(&p, false, real));
    ASSERT_TRUE(portty_clip_policy_allows(&p, true, NULL));
}

/* The mode name/parse round trip, and a bad string reports ok == false. */
static void test_mode_parse_and_name(void)
{
    const char *names[] = { "off", "paste", "always" };
    PorttyClipReadMode modes[] = { PORTTY_CLIP_READ_OFF,
                                   PORTTY_CLIP_READ_PASTE,
                                   PORTTY_CLIP_READ_ALWAYS };
    for (int i = 0; i < 3; i++) {
        bool ok = false;
        ASSERT_EQ(portty_clip_read_mode_parse(names[i], &ok), modes[i]);
        ASSERT_TRUE(ok);
        ASSERT_STR_EQ(portty_clip_read_mode_name(modes[i]), names[i]);
    }
    bool ok = true;
    (void)portty_clip_read_mode_parse("speaker", &ok);
    ASSERT_FALSE(ok);
    ok = true;
    (void)portty_clip_read_mode_parse(NULL, &ok);
    ASSERT_FALSE(ok);
}

/* os_random_bytes is a smoke test only: two draws differ and neither is
 * all zero. */
static void test_os_random_smoke(void)
{
    unsigned char a[16] = { 0 };
    unsigned char b[16] = { 0 };
    ASSERT_EQ(os_random_bytes(a, sizeof(a)), 0);
    ASSERT_EQ(os_random_bytes(b, sizeof(b)), 0);
    ASSERT_TRUE(memcmp(a, b, sizeof(a)) != 0);
    unsigned char or_a = 0, or_b = 0;
    for (size_t i = 0; i < sizeof(a); i++) {
        or_a |= a[i];
        or_b |= b[i];
    }
    ASSERT_TRUE(or_a != 0);
    ASSERT_TRUE(or_b != 0);
}

int main(int argc, char **argv)
{
    test_parse_args(argc, argv);

    RUN_TEST(test_issue_format_and_replace);
    RUN_TEST(test_paste_policy);
    RUN_TEST(test_otp_ttl);
    RUN_TEST(test_issue_invalidates_old);
    RUN_TEST(test_off_policy);
    RUN_TEST(test_always_policy);
    RUN_TEST(test_rng_failure);
    RUN_TEST(test_revoke);
    RUN_TEST(test_mode_parse_and_name);
    RUN_TEST(test_os_random_smoke);

    TEST_SUMMARY();
}
