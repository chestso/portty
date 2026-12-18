/*
 * portty — text/uri-list parsing for dropped file paths
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "uri_list.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* Percent-decode src[0..len) into a newly allocated string. Invalid escape
 * sequences stay literal; a decoded NUL makes the path invalid. */
static char *percent_decode(const char *src, size_t len)
{
    char *out = malloc(len + 1);
    if (!out)
        return NULL;
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        if (src[i] == '%' && i + 2 < len) {
            int hi = hex_value(src[i + 1]);
            int lo = hex_value(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                unsigned char byte = (unsigned char)((hi << 4) | lo);
                if (byte == '\0') {
                    free(out);
                    return NULL;
                }
                out[j++] = (char)byte;
                i += 2;
                continue;
            }
        }
        out[j++] = src[i];
    }
    out[j] = '\0';
    return out;
}

static bool ascii_prefix(const char *s, size_t len, const char *prefix)
{
    size_t plen = strlen(prefix);
    if (len < plen)
        return false;
    for (size_t i = 0; i < plen; i++) {
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)prefix[i]))
            return false;
    }
    return true;
}

/* Turn one text/uri-list line into a local path, or NULL when it is not a
 * local file URI. */
static char *line_to_local_path(const char *line, size_t len)
{
    while (len > 0 && (line[0] == ' ' || line[0] == '\t')) {
        line++;
        len--;
    }
    while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\t'))
        len--;
    if (len == 0 || line[0] == '#')
        return NULL;

    const char *path = NULL;
    size_t path_len = 0;

    if (line[0] == '/') {
        /* Some sources put an already-local absolute path in the list. */
        path = line;
        path_len = len;
    } else if (ascii_prefix(line, len, "file:")) {
        size_t pos = 5;
        if (pos < len && line[pos] == '/') {
            if (pos + 1 < len && line[pos + 1] == '/') {
                pos += 2;
                /* Empty authority or localhost only; a remote host is not a
                 * local file. */
                size_t host_start = pos;
                while (pos < len && line[pos] != '/')
                    pos++;
                size_t host_len = pos - host_start;
                bool local_host =
                    host_len == 0 ||
                    (host_len == 9 &&
                     ascii_prefix(line + host_start, host_len, "localhost"));
                if (!local_host || pos >= len)
                    return NULL;
            }
            /* file:/path or file:///path: pos is the leading '/'. */
            path = line + pos;
            path_len = len - pos;
        } else {
            /* file:path without an absolute path is not a local file. */
            return NULL;
        }
    } else {
        return NULL;
    }

    if (path_len == 0 || path[0] != '/')
        return NULL;
    return percent_decode(path, path_len);
}

char **uri_list_parse(const char *text, size_t len, size_t *out_n)
{
    if (out_n)
        *out_n = 0;
    if (!text || !out_n)
        return NULL;

    char **paths = NULL;
    size_t count = 0;
    size_t cap = 0;
    size_t i = 0;
    while (i < len) {
        size_t start = i;
        while (i < len && text[i] != '\r' && text[i] != '\n')
            i++;
        size_t line_len = i - start;
        while (i < len && (text[i] == '\r' || text[i] == '\n'))
            i++;

        char *path = line_to_local_path(text + start, line_len);
        if (!path)
            continue;
        if (count == cap) {
            size_t new_cap = cap ? cap * 2 : 4;
            char **grown = realloc(paths, new_cap * sizeof(*paths));
            if (!grown) {
                free(path);
                uri_list_free(paths, count);
                return NULL;
            }
            paths = grown;
            cap = new_cap;
        }
        paths[count++] = path;
    }

    if (count == 0) {
        free(paths);
        return NULL;
    }
    *out_n = count;
    return paths;
}

void uri_list_free(char **paths, size_t n)
{
    if (!paths)
        return;
    for (size_t i = 0; i < n; i++)
        free(paths[i]);
    free(paths);
}
