/*
 * portty — Clipboard read consent policy interface
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef CLIP_POLICY_H
#define CLIP_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* How OSC 5522 clipboard reads are answered (`clipboard_read`):
 *   OFF    never — the terminal does not install coffer's callbacks;
 *   PASTE  a type list is always answered; a data read needs the
 *          one-time password issued for the user's paste keypress;
 *   ALWAYS any program on the pty may read the clipboard. */
typedef enum
{
    PORTTY_CLIP_READ_OFF = 0,
    PORTTY_CLIP_READ_PASTE,
    PORTTY_CLIP_READ_ALWAYS,
} PorttyClipReadMode;

typedef struct
{
    PorttyClipReadMode mode;
    char otp[33];            /* 32 hex chars + NUL; "" = none */
    uint64_t otp_expires_ms; /* 0 when none */
    uint64_t (*now_ms)(void *ud);
    int (*random_bytes)(void *ud, unsigned char *out, size_t n);
    void *ud;
} PorttyClipPolicy;

#define PORTTY_CLIP_OTP_TTL_MS 30000

void portty_clip_policy_init(PorttyClipPolicy *p, PorttyClipReadMode mode,
                             uint64_t (*now_ms)(void *),
                             int (*rnd)(void *, unsigned char *, size_t),
                             void *ud);

/* Make a new password (replacing any earlier one) and return it, valid
 * for PORTTY_CLIP_OTP_TTL_MS. NULL when the mode is OFF or the RNG
 * failed (and then no password is held). */
const char *portty_clip_policy_issue(PorttyClipPolicy *p);

/* Forget the password. */
void portty_clip_policy_revoke(PorttyClipPolicy *p);

/* May this read be answered? OFF: never. ALWAYS: yes. PASTE: a list
 * request is always allowed; a data request is allowed iff `password`
 * equals the current unexpired OTP — and a successful match CONSUMES it
 * (single use). A wrong or empty password does not consume. Comparison
 * runs in constant time. */
bool portty_clip_policy_allows(PorttyClipPolicy *p, bool list_only,
                               const char *password);

PorttyClipReadMode portty_clip_read_mode_parse(const char *s, bool *ok);
const char *portty_clip_read_mode_name(PorttyClipReadMode m);

#endif /* CLIP_POLICY_H */
