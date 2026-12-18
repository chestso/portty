/*
 * portty — Terminal-control sanitizing for pasted payloads interface
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef PORTTY_PASTE_SANITIZE_H
#define PORTTY_PASTE_SANITIZE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Strip terminal control characters from a paste payload before it is
 * written to the PTY: every C0 control except tab, LF and CR, DEL, and
 * the C1 controls U+0080-U+009F (both as valid UTF-8 and as bare bytes).
 * Valid UTF-8 sequences are preserved intact, including continuation
 * bytes in 0x80-0x9f; malformed high bytes are dropped.
 *
 * Returns a malloc'd NUL-terminated buffer, or NULL when data is NULL,
 * len is 0, or allocation fails. *out_len receives the byte length
 * excluding the NUL terminator; a nonempty payload containing only
 * stripped controls yields an empty string with *out_len == 0. */
char *paste_sanitize(const char *data, size_t len, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* PORTTY_PASTE_SANITIZE_H */
