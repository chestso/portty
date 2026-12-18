/*
 * portty — text/uri-list parsing for dropped file paths tests
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

/*
 * test_uri_list — text/uri-list parsing for dropped file paths.
 *
 * A file drop arrives as text/uri-list lines; only local file URIs become
 * pasted paths, with percent escapes decoded and comments/other schemes
 * ignored.
 */

#include "test_helpers.h"

#include "../src/uri_list.h"

#include <stdlib.h>
#include <string.h>

static void check_one(const char *text, const char *want)
{
    size_t n = 99;
    char **paths = uri_list_parse(text, strlen(text), &n);
    ASSERT_NOT_NULL(paths);
    ASSERT_EQ(n, 1);
    ASSERT_STR_EQ(paths[0], want);
    uri_list_free(paths, n);
}

static void test_file_uri_forms(void)
{
    check_one("file:///tmp/a.txt", "/tmp/a.txt");
    check_one("file:/tmp/b.txt", "/tmp/b.txt");
    check_one("file://localhost/tmp/c.txt", "/tmp/c.txt");
    check_one("FILE:///tmp/upper.txt", "/tmp/upper.txt");
}

static void test_multiple_lines_and_comments(void)
{
    const char *text = "# a comment\r\n"
                       "\r\n"
                       "file:///tmp/a.txt\r\n"
                       "file:///tmp/b.txt\n";
    size_t n = 0;
    char **paths = uri_list_parse(text, strlen(text), &n);
    ASSERT_NOT_NULL(paths);
    ASSERT_EQ(n, 2);
    ASSERT_STR_EQ(paths[0], "/tmp/a.txt");
    ASSERT_STR_EQ(paths[1], "/tmp/b.txt");
    uri_list_free(paths, n);
}

static void test_percent_decoding(void)
{
    check_one("file:///tmp/a%20b.txt", "/tmp/a b.txt");
    check_one("file:///tmp/caf%C3%A9", "/tmp/caf\xc3\xa9");
    // An invalid escape stays literal rather than dropping bytes.
    check_one("file:///tmp/a%zz", "/tmp/a%zz");
}

static void test_local_path_passthrough(void)
{
    check_one("/tmp/already-local.txt", "/tmp/already-local.txt");
    check_one("  /tmp/trimmed.txt  ", "/tmp/trimmed.txt");
}

static void test_rejected_lines(void)
{
    const char *text = "http://example.com/a\n"
                       "file://remote/tmp/b\n"
                       "file:///tmp/bad%00name\n"
                       "relative/path\n"
                       "# file:///tmp/comment\n";
    size_t n = 99;
    char **paths = uri_list_parse(text, strlen(text), &n);
    ASSERT_NULL(paths);
    ASSERT_EQ(n, 0);
}

static void test_empty_input(void)
{
    size_t n = 99;
    ASSERT_NULL(uri_list_parse(NULL, 0, &n));
    ASSERT_EQ(n, 0);
    n = 99;
    ASSERT_NULL(uri_list_parse("", 0, &n));
    ASSERT_EQ(n, 0);
    n = 99;
    ASSERT_NULL(uri_list_parse("# only a comment\n", 18, &n));
    ASSERT_EQ(n, 0);
    uri_list_free(NULL, 0);
}

int main(int argc, char *argv[])
{
    test_parse_args(argc, argv);

    RUN_TEST(test_file_uri_forms);
    RUN_TEST(test_multiple_lines_and_comments);
    RUN_TEST(test_percent_decoding);
    RUN_TEST(test_local_path_passthrough);
    RUN_TEST(test_rejected_lines);
    RUN_TEST(test_empty_input);

    TEST_SUMMARY();
}
