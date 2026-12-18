/*
 * portty — Terminal-control sanitizing for pasted payloads tests
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

/*
 * test_paste_sanitize — pasted payloads lose terminal control bytes.
 *
 * A bracketed paste ends at its own ESC[201~, so a dropped filename or
 * clipboard text carrying ESC or a C1 control could end the paste early
 * and let the rest be read as typed input. The sanitizer strips those
 * controls before the payload reaches the PTY while preserving tabs,
 * line endings and valid UTF-8 (whose continuation bytes overlap the
 * byte values of raw C1 controls).
 */

#include "test_helpers.h"

#include "../src/paste_sanitize.h"

#include <stdlib.h>
#include <string.h>

static void check(const char *in, size_t in_len, const char *want,
                  size_t want_len)
{
    size_t n = 999;
    char *out = paste_sanitize(in, in_len, &n);
    ASSERT_NOT_NULL(out);
    ASSERT_EQ(n, want_len);
    ASSERT_EQ(strlen(out), want_len);
    ASSERT_TRUE(memcmp(out, want, want_len) == 0);
    ASSERT_EQ(out[want_len], '\0');
    free(out);
}

static void test_strips_escape_injection(void)
{
    /* The proven repro: an embedded bracketed-paste end loses its ESC,
     * so the rest rides inside the paste as plain characters. */
    const char *in = "/tmp/evil-\x1b[201~; echo PWNED #";
    const char *want = "/tmp/evil-[201~; echo PWNED #";
    check(in, strlen(in), want, strlen(want));

    check("\x1b", 1, "", 0);
    check("\x1b[201~", 6, "[201~", 5);
}

static void test_keeps_tab_cr_lf_and_printable(void)
{
    const char *in = "a\tb\r\nc ~!";
    check(in, strlen(in), in, strlen(in));
}

static void test_strips_other_c0_and_del(void)
{
    const char in[] = { '\0', '\x01', '\x07', '\x08', '\x0b', '\x0c',
                        '\x0e', '\x1f', '\x7f', 'x' };
    check(in, sizeof(in), "x", 1);
}

static void test_strips_c1_controls_utf8_and_raw(void)
{
    /* U+0080 (C2 80), U+009B (C2 9B) and U+009F (C2 9F) are C1 controls;
     * a bare 0x9b byte is a raw C1 CSI. All disappear. */
    const char *in = "a\xc2\x80"
                     "b\xc2\x9b"
                     "c\xc2\x9f"
                     "d\x9b"
                     "e";
    check(in, 12, "abcde", 5);
}

static void test_preserves_multibyte_utf8(void)
{
    /* Continuation bytes in 0x80-0x9f are ordinary UTF-8 bytes: é (C3 A9),
     * € (E2 82 AC), 中 (E4 B8 AD), emoji U+1F600 (F0 9F 98 80). */
    const char *in = "caf\xc3\xa9 \xe2\x82\xac \xe4\xb8\xad \xf0\x9f\x98\x80";
    check(in, strlen(in), in, strlen(in));
}

static void test_drops_malformed_utf8(void)
{
    /* An incomplete or invalid sequence loses only its malformed bytes. */
    check("a\xc3"
          "b",
          3, "ab", 2);
    check("a\xc0\xaf"
          "b",
          4, "ab", 2);
    check("a\xed\xa0\x80"
          "b",
          5, "ab", 2);
    check("a\xf4\x90\x80\x80"
          "b",
          6, "ab", 2);
}

static void test_nulls_and_empty(void)
{
    size_t n = 999;
    ASSERT_NULL(paste_sanitize(NULL, 0, &n));
    ASSERT_EQ(n, 0);
    n = 999;
    ASSERT_NULL(paste_sanitize("", 0, &n));
    ASSERT_EQ(n, 0);
    n = 999;
    ASSERT_NULL(paste_sanitize("x", 0, &n));
    ASSERT_EQ(n, 0);

    /* out_len may be NULL. */
    char *out = paste_sanitize("x", 1, NULL);
    ASSERT_NOT_NULL(out);
    ASSERT_STR_EQ(out, "x");
    free(out);
}

static void test_nonempty_all_controls_is_empty_string(void)
{
    check("\x00\x07\x1b\xc2\x9b", 6, "", 0);
}

int main(int argc, char *argv[])
{
    test_parse_args(argc, argv);

    RUN_TEST(test_strips_escape_injection);
    RUN_TEST(test_keeps_tab_cr_lf_and_printable);
    RUN_TEST(test_strips_other_c0_and_del);
    RUN_TEST(test_strips_c1_controls_utf8_and_raw);
    RUN_TEST(test_preserves_multibyte_utf8);
    RUN_TEST(test_drops_malformed_utf8);
    RUN_TEST(test_nulls_and_empty);
    RUN_TEST(test_nonempty_all_controls_is_empty_string);

    TEST_SUMMARY();
}
