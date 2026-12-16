/*
 * portty — Clipboard read consent policy: modes, one-time passwords, constant-time comparison
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "clip_policy.h"

#include <string.h>

void portty_clip_policy_init(PorttyClipPolicy *p, PorttyClipReadMode mode,
                             uint64_t (*now_ms)(void *),
                             int (*rnd)(void *, unsigned char *, size_t),
                             void *ud)
{
    if (!p)
        return;
    p->mode = mode;
    p->otp[0] = '\0';
    p->otp_expires_ms = 0;
    p->now_ms = now_ms;
    p->random_bytes = rnd;
    p->ud = ud;
}

void portty_clip_policy_revoke(PorttyClipPolicy *p)
{
    if (!p)
        return;
    p->otp[0] = '\0';
    p->otp_expires_ms = 0;
}

const char *portty_clip_policy_issue(PorttyClipPolicy *p)
{
    if (!p)
        return NULL;
    portty_clip_policy_revoke(p);
    if (p->mode == PORTTY_CLIP_READ_OFF || !p->random_bytes)
        return NULL;
    unsigned char raw[16];
    if (p->random_bytes(p->ud, raw, sizeof(raw)) != 0)
        return NULL;
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(raw); i++) {
        p->otp[i * 2] = hex[raw[i] >> 4];
        p->otp[i * 2 + 1] = hex[raw[i] & 0x0fu];
    }
    p->otp[sizeof(raw) * 2] = '\0';
    uint64_t now = p->now_ms ? p->now_ms(p->ud) : 0;
    p->otp_expires_ms = now + PORTTY_CLIP_OTP_TTL_MS;
    return p->otp;
}

static bool constant_time_equal(const char *a, const char *b)
{
    size_t la = strlen(a);
    size_t lb = strlen(b);
    unsigned char diff = (unsigned char)(la != lb);
    size_t n = la > lb ? la : lb;
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = i < la ? (unsigned char)a[i] : 0;
        unsigned char cb = i < lb ? (unsigned char)b[i] : 0;
        diff = (unsigned char)(diff | (ca ^ cb));
    }
    return diff == 0;
}

bool portty_clip_policy_allows(PorttyClipPolicy *p, bool list_only,
                               const char *password)
{
    if (!p)
        return false;
    if (p->mode == PORTTY_CLIP_READ_OFF)
        return false;
    if (p->mode == PORTTY_CLIP_READ_ALWAYS)
        return true;
    if (list_only)
        return true;
    if (p->otp[0] == '\0')
        return false;
    if (!password || password[0] == '\0')
        return false;
    uint64_t now = p->now_ms ? p->now_ms(p->ud) : 0;
    if (now > p->otp_expires_ms)
        return false;
    if (!constant_time_equal(password, p->otp))
        return false;
    portty_clip_policy_revoke(p);
    return true;
}

PorttyClipReadMode portty_clip_read_mode_parse(const char *s, bool *ok)
{
    if (ok)
        *ok = true;
    if (s) {
        if (strcmp(s, "off") == 0)
            return PORTTY_CLIP_READ_OFF;
        if (strcmp(s, "paste") == 0)
            return PORTTY_CLIP_READ_PASTE;
        if (strcmp(s, "always") == 0)
            return PORTTY_CLIP_READ_ALWAYS;
    }
    if (ok)
        *ok = false;
    return PORTTY_CLIP_READ_PASTE;
}

const char *portty_clip_read_mode_name(PorttyClipReadMode m)
{
    switch (m) {
    case PORTTY_CLIP_READ_OFF:
        return "off";
    case PORTTY_CLIP_READ_ALWAYS:
        return "always";
    case PORTTY_CLIP_READ_PASTE:
    default:
        return "paste";
    }
}
