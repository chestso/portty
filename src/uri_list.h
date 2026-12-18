/*
 * portty — text/uri-list parsing for dropped file paths interface
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef PORTTY_URI_LIST_H
#define PORTTY_URI_LIST_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Parse a text/uri-list payload into local file paths. Each CR/LF-delimited
 * line is a URI; blank lines and lines starting with '#' are skipped. Only
 * local file URIs are accepted: file:///path, file:/path, file://localhost/path,
 * and absolute paths already in local form (a leading '/'). Percent escapes
 * are decoded, except %00 which makes the line invalid because a path cannot
 * carry an embedded NUL. Non-file URIs and remote hosts are ignored.
 *
 * Returns a malloc'd array of malloc'd NUL-terminated paths, or NULL when
 * no local file path is found (out_n is set to 0). Free with
 * uri_list_free(). */
char **uri_list_parse(const char *text, size_t len, size_t *out_n);

/* Free a path array returned by uri_list_parse(); NULL is a no-op. */
void uri_list_free(char **paths, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* PORTTY_URI_LIST_H */
