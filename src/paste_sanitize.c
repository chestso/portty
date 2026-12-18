/*
 * portty — Terminal-control sanitizing for pasted payloads
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "paste_sanitize.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

/* Decode one valid UTF-8 sequence at s (available bytes: avail). Returns
 * its length in 1-4 and stores the codepoint in *cp, or 0 when the bytes
 * at s do not start a valid sequence. */
static size_t utf8_decode(const unsigned char *s, size_t avail, uint32_t *cp)
{
    unsigned char b = s[0];
    size_t need;
    uint32_t value;
    uint32_t min;

    if (b >= 0xc2 && b <= 0xdf) {
        need = 2;
        value = b & 0x1f;
        min = 0x80;
    } else if (b >= 0xe0 && b <= 0xef) {
        need = 3;
        value = b & 0x0f;
        min = 0x800;
    } else if (b >= 0xf0 && b <= 0xf4) {
        need = 4;
        value = b & 0x07;
        min = 0x10000;
    } else {
        return 0;
    }

    if (avail < need)
        return 0;
    for (size_t i = 1; i < need; i++) {
        unsigned char c = s[i];
        if ((c & 0xc0) != 0x80)
            return 0;
        value = (value << 6) | (c & 0x3f);
    }
    if (value < min || value > 0x10ffff)
        return 0;
    if (value >= 0xd800 && value <= 0xdfff)
        return 0;
    *cp = value;
    return need;
}

char *paste_sanitize(const char *data, size_t len, size_t *out_len)
{
    if (out_len)
        *out_len = 0;
    if (!data || len == 0)
        return NULL;

    char *out = malloc(len + 1);
    if (!out)
        return NULL;

    const unsigned char *in = (const unsigned char *)data;
    size_t j = 0;
    for (size_t i = 0; i < len;) {
        unsigned char b = in[i];
        if (b == '\t' || b == '\n' || b == '\r' ||
            (b >= 0x20 && b <= 0x7e)) {
            out[j++] = (char)b;
            i++;
            continue;
        }
        if (b < 0x80) {
            /* C0 controls other than tab/LF/CR, and DEL, are stripped. */
            i++;
            continue;
        }
        uint32_t cp = 0;
        size_t n = utf8_decode(in + i, len - i, &cp);
        if (n == 0) {
            /* Bare C1 byte, stray continuation or malformed UTF-8: drop. */
            i++;
            continue;
        }
        if (cp >= 0x80 && cp <= 0x9f) {
            /* C1 control (UTF-8 encoded U+0080-U+009F). */
            i += n;
            continue;
        }
        for (size_t k = 0; k < n; k++)
            out[j++] = (char)in[i + k];
        i += n;
    }
    out[j] = '\0';
    if (out_len)
        *out_len = j;
    return out;
}
