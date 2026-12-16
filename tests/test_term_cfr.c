/*
 * portty — Coffer terminal backend bridging tests
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

/*
 * test_term_cfr — covers the TerminalBackend bridge for coffer.
 *
 * Two regressions motivated this file:
 *   1. Wrap-aware selection (double-click on a soft-wrapped word) reads
 *      `terminal_get_line_continuation` in unified row coordinates, so the
 *      backend has to translate negative rows to scrollback lookups AND
 *      flip bvt's "this row wraps into the next" flag into libvterm's
 *      "this row continues from the previous" semantic.
 *   2. Resize must re-wrap content — bvt's reflow path is always on.
 */

#include "test_helpers.h"

#include "common.h"
#include "term.h"
#include "term_cfr.h"

#include <stdlib.h>
#include <string.h>

extern TerminalBackend terminal_backend_cfr;

static void feed(TerminalBackend *t, const char *s)
{
    terminal_process_input(t, s, strlen(s));
}

/* Soft-wrap in visible space: typing "abcdef" into 5 cols puts "abcde" on
 * row 0 and "f" on row 1. Selection scanning right from row 0 col 4 must
 * cross into row 1 — that requires `get_line_continuation(row=1)` to
 * return true (libvterm semantics: "row 1 continues from row 0"). */
static void test_visible_wrap_continuation(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 5;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "abcdef");

    ASSERT_FALSE(terminal_get_line_continuation(&t, 0));
    ASSERT_TRUE(terminal_get_line_continuation(&t, 1));

    terminal_destroy(&t);
}

/* When a wrapped line scrolls off, the wrap relationship has to survive.
 * In unified coords the boundary is row 0 (visible) ↔ row -1 (most recent
 * scrollback). Scrolling "abcde\n...content..." until "abcde" is gone:
 * the row that used to be row 0 is now sb_row=k-1, and the wrap from it
 * into the next row must still be reachable. */
static void test_scrollback_wrap_continuation(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 5;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    /* "abcdef" wraps row 0 → row 1. Then push lots of newlines so both
     * rows scroll into history. */
    feed(&t, "abcdef");
    for (int i = 0; i < 5; ++i)
        feed(&t, "\r\nx");

    /* Walk scrollback from most recent (-1) backwards until we find the
     * wrap. Selection logic does the same when scanning across the
     * visible/scrollback boundary. */
    bool found_wrap = false;
    for (int row = -1; row >= -10; --row) {
        if (terminal_get_line_continuation(&t, row)) {
            found_wrap = true;
            break;
        }
    }
    ASSERT_TRUE(found_wrap);
    terminal_destroy(&t);
}

/* Resize wider → bvt should re-wrap "abcdef" from two rows into one. */
static void test_resize_grows_and_reflows(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 5;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        cfg.reflow = true;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "abcdef");
    /* Confirm initial wrap. */
    ASSERT_TRUE(terminal_get_line_continuation(&t, 1));

    terminal_resize(&t, 10, 2);

    /* "abcdef" should now sit on a single row 0, no wrap. */
    TerminalCell c0, c5;
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &c0), 0);
    ASSERT_EQ(terminal_get_cell(&t, 0, 5, &c5), 0);
    ASSERT_EQ(c0.cp, (uint32_t)'a');
    ASSERT_EQ(c5.cp, (uint32_t)'f');
    ASSERT_FALSE(terminal_get_line_continuation(&t, 1));

    terminal_destroy(&t);
}

/* Resize narrower → a single-row "abcdefghij" wraps into two rows. */
static void test_resize_shrinks_and_reflows(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 10;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        cfg.reflow = true;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "abcdefghij");
    ASSERT_FALSE(terminal_get_line_continuation(&t, 1));

    terminal_resize(&t, 5, 2);

    TerminalCell c5;
    ASSERT_EQ(terminal_get_cell(&t, 1, 0, &c5), 0);
    ASSERT_EQ(c5.cp, (uint32_t)'f');
    ASSERT_TRUE(terminal_get_line_continuation(&t, 1));

    terminal_destroy(&t);
}

/* The 7-codepoint ZWJ family 👨‍👩‍👧‍👦 used to truncate at the renderer
 * boundary because TerminalCell stored at most 6 codepoints inline. After
 * step 17, the cell carries (cp, grapheme_id) and the caller fetches the
 * full sequence via terminal_cell_get_grapheme. Verify all 7 cps survive. */
static void test_long_cluster_survives_accessor(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    /* U+1F468 ZWJ U+1F469 ZWJ U+1F467 ZWJ U+1F466 — 7 codepoints. */
    feed(&t,
         "\xf0\x9f\x91\xa8\xe2\x80\x8d"
         "\xf0\x9f\x91\xa9\xe2\x80\x8d"
         "\xf0\x9f\x91\xa7\xe2\x80\x8d"
         "\xf0\x9f\x91\xa6");

    TerminalCell cell;
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &cell), 0);
    ASSERT_EQ(cell.cp, (uint32_t)0x1F468);
    ASSERT_TRUE(cell.grapheme_id != 0);

    uint32_t cps[16];
    size_t n = terminal_cell_get_grapheme(&t, 0, 0, cps, 16);
    ASSERT_EQ(n, (size_t)7);
    ASSERT_EQ(cps[0], (uint32_t)0x1F468);
    ASSERT_EQ(cps[1], (uint32_t)0x200D);
    ASSERT_EQ(cps[2], (uint32_t)0x1F469);
    ASSERT_EQ(cps[3], (uint32_t)0x200D);
    ASSERT_EQ(cps[4], (uint32_t)0x1F467);
    ASSERT_EQ(cps[5], (uint32_t)0x200D);
    ASSERT_EQ(cps[6], (uint32_t)0x1F466);

    terminal_destroy(&t);
}

/* A VS15 (U+FE0E) request over a base UTS #51 gives a text glyph — ⚡︎
 * (U+26A1 is Wide, so the bare codepoint and ⚡️ are two cells) — takes
 * ONE cell, and the bridge must report it that way: the renderer walks
 * rows by `cell.width`, and the grid's columns are what the app's own
 * layout arithmetic agrees with. */
static void test_vs15_cluster_takes_one_cell(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 8;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    /* ⚡ + VS15, then A: the bolt owns column 0 alone. */
    feed(&t, "\xe2\x9a\xa1\xef\xb8\x8e"
             "A");

    TerminalCell bolt, next;
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &bolt), 0);
    ASSERT_EQ(bolt.cp, (uint32_t)0x26A1);
    ASSERT_EQ(bolt.width, 1);
    ASSERT_EQ(terminal_get_cell(&t, 0, 1, &next), 0);
    ASSERT_EQ(next.cp, (uint32_t)'A');
    ASSERT_EQ(next.width, 1);
    terminal_destroy(&t);

    /* Control: the same base without the selector stays two cells, so the
     * next character lands in column 2. */
    t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 8;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "\xe2\x9a\xa1"
             "A");
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &bolt), 0);
    ASSERT_EQ(bolt.cp, (uint32_t)0x26A1);
    ASSERT_EQ(bolt.width, 2);
    ASSERT_EQ(terminal_get_cell(&t, 0, 2, &next), 0);
    ASSERT_EQ(next.cp, (uint32_t)'A');
    terminal_destroy(&t);
}

/* SGR 53 (overline) and SGR 21 (double underline) cross the bridge as
 * attribute state, not just as engine-side bookkeeping: the renderer reads
 * `attrs.overline` for its span pass and `attrs.underline == 2` to pick the
 * double rule. */
static void test_attrs_overline_and_double_underline(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 8;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "\x1b[53mX\x1b[0m\x1b[21mY");

    TerminalCell over, dbl;
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &over), 0);
    ASSERT_EQ(over.attrs.overline, 1);
    ASSERT_EQ(over.attrs.underline, 0);
    ASSERT_EQ(terminal_get_cell(&t, 0, 1, &dbl), 0);
    ASSERT_EQ(dbl.attrs.underline, 2);
    ASSERT_EQ(dbl.attrs.overline, 0);
    terminal_destroy(&t);
}

/* The cell-width contract the child environment declares (common.h's
 * PORTTY_WIDTH_CONTRACT, exported as PORTTY_WIDTH): the declaration and
 * the grid behavior must agree, because a TUI (nacre) sizes its columns
 * from the variable. This pins the full vector, not just VS15-on-⚡. */
static void test_width_contract_declared(void)
{
    ASSERT_TRUE(strcmp(PORTTY_WIDTH_CONTRACT, "uts51") == 0);

    static const struct
    {
        const char *text;
        uint32_t cp;
        int width;
    } v[] = {
        { "\xe2\x9a\xa1", 0x26A1, 2 },                         /* ⚡ */
        { "\xe2\x9a\xa1\xef\xb8\x8e", 0x26A1, 1 },             /* ⚡︎ */
        { "\xe2\x9a\xa1\xef\xb8\x8f", 0x26A1, 2 },             /* ⚡️ */
        { "\xe2\xad\x90\xef\xb8\x8e", 0x2B50, 1 },             /* ⭐︎ */
        { "\xe2\x9d\xa4\xef\xb8\x8e", 0x2764, 1 },             /* ❤︎ */
        { "\xe2\x9d\xa4\xef\xb8\x8f", 0x2764, 2 },             /* ❤️ */
        { "\xe2\x9c\x8f\xef\xb8\x8f", 0x270F, 2 },             /* ✏️ */
        { "\xe4\xb8\xad\xef\xb8\x8e", 0x4E2D, 2 },             /* 中︎ */
        { "\xf0\x9f\x98\x80\xef\xb8\x8e", 0x1F600, 2 },        /* 😀︎ */
        { "\xe2\x9a\xa1\xef\xb8\x8f\xef\xb8\x8e", 0x26A1, 1 }, /* last wins */
        { "\xe2\x9a\xa1\xef\xb8\x8e\xef\xb8\x8f", 0x26A1, 2 },
    };

    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        TerminalBackend t = terminal_backend_cfr;
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 8;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
        feed(&t, v[i].text);

        TerminalCell c;
        ASSERT_EQ(terminal_get_cell(&t, 0, 0, &c), 0);
        ASSERT_EQ(c.cp, v[i].cp);
        ASSERT_EQ(c.width, v[i].width);
        terminal_destroy(&t);
    }
}

/* BEL reaches the host hook. The engine reports it through callbacks.bell and
 * the bridge forwards it to whatever the application installed — portty hangs
 * its visual bell off this. */
static int g_bell_count;

static void on_bell(void *user)
{
    int *count = user;
    (*count)++;
    g_bell_count = *count;
}

static void test_bell_reaches_host_callback(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };

    int bells = 0;
    g_bell_count = 0;
    terminal_set_bell_callback(&t, on_bell, &bells);

    feed(&t, "a\ab");
    ASSERT_EQ(bells, 1);
    ASSERT_EQ(g_bell_count, 1);

    /* BEL is a control character, not content. */
    TerminalCell c;
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &c), 0);
    ASSERT_EQ(c.cp, (uint32_t)'a');
    ASSERT_EQ(terminal_get_cell(&t, 0, 1, &c), 0);
    ASSERT_EQ(c.cp, (uint32_t)'b');

    /* Clearing the hook stops delivery. */
    terminal_set_bell_callback(&t, NULL, NULL);
    feed(&t, "\a");
    ASSERT_EQ(bells, 1);

    terminal_destroy(&t);
}

/* Spaces between words must round-trip through the clipboard. Typed spaces
 * land as cp=0x20, width=1 cells and were always preserved — this guards
 * the simple case while the harder cases (TAB, CUF) sit below. */
static void test_selection_preserves_spaces(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "hello world");

    terminal_selection_start(&t, 0, 0, TERM_SELECT_CHAR);
    terminal_selection_update(&t, 0, 10);

    char *text = terminal_selection_get_text(&t);
    ASSERT_NOT_NULL(text);
    ASSERT_STR_EQ(text, "hello world");
    free(text);

    terminal_destroy(&t);
}

static void test_selection_across_rows(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 4;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "hello world\r\nfoo bar\r\nbaz");

    terminal_selection_start(&t, 0, 0, TERM_SELECT_CHAR);
    terminal_selection_update(&t, 2, 2);
    char *text = terminal_selection_get_text(&t);
    ASSERT_NOT_NULL(text);
    ASSERT_STR_EQ(text, "hello world\nfoo bar\nbaz");
    free(text);

    terminal_destroy(&t);
}

/* TAB advances the cursor by 8 columns without writing anything; the cells
 * between the cursor's old and new positions stay cleared (cp=0, width=0).
 * The selection-extraction logic must treat those as spaces, not skip them. */
static void test_selection_with_tab(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 40;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "foo\tbar");

    terminal_selection_start(&t, 0, 0, TERM_SELECT_CHAR);
    terminal_selection_update(&t, 0, 10);
    char *text = terminal_selection_get_text(&t);
    ASSERT_NOT_NULL(text);
    /* TAB stops at column 8 → "foo" + 5 spaces + "bar". */
    ASSERT_STR_EQ(text, "foo     bar");
    free(text);

    terminal_destroy(&t);
}

/* CSI <n> C (CUF) is a common way for shells/applications to position
 * content with gaps; the gap cells must round-trip as spaces. */
static void test_selection_after_cursor_movement(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "foo\x1b[5Cbar");

    terminal_selection_start(&t, 0, 0, TERM_SELECT_CHAR);
    terminal_selection_update(&t, 0, 10);
    char *text = terminal_selection_get_text(&t);
    ASSERT_NOT_NULL(text);
    ASSERT_STR_EQ(text, "foo     bar");
    free(text);

    terminal_destroy(&t);
}

/* OSC-8 hyperlink: cells written between an opening OSC-8 and its empty
 * close share a non-zero hyperlink key; cells outside the link have key 0;
 * the URI bytes round-trip through terminal_cell_get_hyperlink. */
static void test_hyperlink_basic(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 40;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    /* OSC 8 ; ; https://charm.land ST  Charm  OSC 8 ; ; ST */
    feed(&t,
         "\x1b]8;;https://charm.land\x1b\\"
         "Charm"
         "\x1b]8;;\x1b\\"
         " plain");

    TerminalCell c0, c4, c5;
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &c0), 0); /* 'C' */
    ASSERT_EQ(terminal_get_cell(&t, 0, 4, &c4), 0); /* 'm' */
    ASSERT_EQ(terminal_get_cell(&t, 0, 5, &c5), 0); /* ' ' (outside link) */
    ASSERT_EQ(c0.cp, (uint32_t)'C');
    ASSERT_EQ(c4.cp, (uint32_t)'m');
    ASSERT_TRUE(c0.hyperlink_key != 0);
    ASSERT_EQ(c0.hyperlink_key, c4.hyperlink_key); /* same URI: same key */
    ASSERT_EQ(c5.hyperlink_key, UINT64_C(0));

    char uri[256];
    size_t n = terminal_cell_get_hyperlink(&t, 0, 0, uri, sizeof(uri));
    ASSERT_EQ(n, strlen("https://charm.land"));
    ASSERT_STR_EQ(uri, "https://charm.land");

    /* Outside the link returns 0 / empty. */
    n = terminal_cell_get_hyperlink(&t, 0, 5, uri, sizeof(uri));
    ASSERT_EQ(n, (size_t)0);

    terminal_destroy(&t);
}

/* Hyperlink identity comes from the URI, not from the page that stores the
 * cell. Different links on different pages must not compare equal, and the
 * same URI must keep its identity when it appears on another page. */
static void test_hyperlink_keys_are_content_based_across_pages(void)
{
    TerminalBackend t = terminal_backend_cfr;
    CfrConfig cfg = CFR_CONFIG_DEFAULTS;
    cfg.cols = 80;
    cfg.rows = 2;
    cfg.scrollback = 128;
    cfg.cell_w_px = 10;
    cfg.cell_h_px = 20;
    ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);

    enum
    {
        link_rows = 70
    }; /* crosses coffer's 64-row scrollback pages */
    for (int i = 0; i <= link_rows; i++) {
        int link = i == link_rows ? 0 : i;
        char seq[160];
        snprintf(seq, sizeof(seq),
                 "\x1b]8;;https://example.com/%d\x1b\\X\x1b]8;;\x1b\\\r\n",
                 link);
        feed(&t, seq);
    }

    int sb = terminal_get_scrollback_lines(&t);
    uint64_t keys[link_rows + 1] = { 0 };
    int count = 0;
    bool distinct = true;
    for (int row = -sb; row < 2; row++) {
        TerminalCell cell;
        if (terminal_get_cell(&t, row, 0, &cell) != 0 ||
            cell.cp != (uint32_t)'X' || cell.hyperlink_key == 0)
            continue;
        if (count <= link_rows) {
            for (int i = 0; i < count; i++)
                if (keys[i] == (uint64_t)cell.hyperlink_key &&
                    !(count == link_rows && i == 0))
                    distinct = false;
            keys[count++] = cell.hyperlink_key;
        }
    }
    bool same_uri_matches = count == link_rows + 1 &&
                            keys[0] == keys[link_rows];
    terminal_destroy(&t);

    ASSERT_EQ(count, link_rows + 1);
    /* The repeated URI is the sole repeated key. */
    ASSERT_TRUE(distinct);
    ASSERT_TRUE(same_uri_matches);
}

/* A live-grid intern-table rebuild may assign fresh page-local ids. The
 * identity exposed by the host stays stable, and the URI stays readable. */
static void test_hyperlink_key_survives_grid_rebuild(void)
{
    TerminalBackend t = terminal_backend_cfr;
    CfrConfig cfg = CFR_CONFIG_DEFAULTS;
    cfg.cols = 20;
    cfg.rows = 2;
    cfg.scrollback = 0;
    cfg.cell_w_px = 10;
    cfg.cell_h_px = 20;
    ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);

    for (int i = 0; i < 10; i++) {
        char seq[160];
        snprintf(seq, sizeof(seq),
                 "\x1b]8;;https://temporary.example/%d\x1b\\x", i);
        feed(&t, seq);
    }
    feed(&t, "\x1b]8;;https://persistent.example\x1b\\P\x1b]8;;\x1b\\");

    TerminalCell cell;
    ASSERT_EQ(terminal_get_cell(&t, 0, 10, &cell), 0);
    uint64_t before = cell.hyperlink_key;

    /* Leave only the persistent link, then force coffer to collect the live
     * page's style table with more than 4096 distinct pens. */
    feed(&t, "\x1b[0m\x1b[1;1H          ");
    for (int i = 0; i < 5000; i++) {
        char seq[96];
        snprintf(seq, sizeof(seq), "\x1b[2;1H\x1b[38;2;%d;%d;1mX",
                 i & 255, (i >> 8) & 255);
        feed(&t, seq);
    }

    ASSERT_EQ(terminal_get_cell(&t, 0, 10, &cell), 0);
    uint64_t after = cell.hyperlink_key;
    char uri[64];
    size_t n = terminal_cell_get_hyperlink(&t, 0, 10, uri, sizeof(uri));
    terminal_destroy(&t);

    ASSERT_TRUE(before != 0);
    ASSERT_EQ(after, before);
    ASSERT_EQ(n, strlen("https://persistent.example"));
    ASSERT_STR_EQ(uri, "https://persistent.example");
}

/* Scheme allow-list refuses dangerous URIs and accepts safe ones. */
static void test_hyperlink_safety(void)
{
    ASSERT_TRUE(terminal_hyperlink_is_safe("https://example.com"));
    ASSERT_TRUE(terminal_hyperlink_is_safe("HTTP://example.com")); /* case-insensitive scheme */
    ASSERT_TRUE(terminal_hyperlink_is_safe("mailto:hi@example.com"));
    /* file:// is allowed — tools emit file:///abs links to local files. */
    ASSERT_TRUE(terminal_hyperlink_is_safe("file:///home/user/x.c"));
    ASSERT_TRUE(terminal_hyperlink_is_safe("FILE:///home/user/x.c")); /* case-insensitive */
    ASSERT_FALSE(terminal_hyperlink_is_safe("javascript:alert(1)"));
    ASSERT_FALSE(terminal_hyperlink_is_safe("data:text/html,<script>"));
    ASSERT_FALSE(terminal_hyperlink_is_safe(""));
    ASSERT_FALSE(terminal_hyperlink_is_safe(NULL));
}

/* Hover state setter/getter is a plain field on TerminalBackend, owned by the
 * application: the hint panel and the pointer cursor are derived from it, so
 * only portty_app_clear_hover() may clear it. PTY input and resize must leave
 * it alone — clearing it here used to leave the panel up and the pointer
 * cursor stuck, because the app could no longer see the key had changed. */
static void test_hyperlink_hover_state(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };

    ASSERT_EQ(terminal_hovered_hyperlink(&t), UINT64_C(0));
    terminal_set_hovered_hyperlink(&t, UINT64_C(0x123456789abcdef0));
    ASSERT_EQ(terminal_hovered_hyperlink(&t), UINT64_C(0x123456789abcdef0));

    feed(&t, "x"); /* the engine does not touch the app's hover state */
    ASSERT_EQ(terminal_hovered_hyperlink(&t), UINT64_C(0x123456789abcdef0));

    terminal_resize(&t, 30, 4);
    ASSERT_EQ(terminal_hovered_hyperlink(&t), UINT64_C(0x123456789abcdef0));

    terminal_set_hovered_hyperlink(&t, 0); /* the app tears it down */
    ASSERT_EQ(terminal_hovered_hyperlink(&t), UINT64_C(0));

    terminal_destroy(&t);
}

/* term_cfr_new yields a heap-allocated, independent (PTY-less) terminal that
 * parses content — including OSC 8 hyperlinks — exactly like the shared global.
 * This is what the internal pager builds its overlay from. */
static void test_cfr_new_independent(void)
{
    CfrConfig cfg = CFR_CONFIG_DEFAULTS;
    cfg.cols = 40;
    cfg.rows = 4;
    cfg.cell_w_px = 10;
    cfg.cell_h_px = 20;
    TerminalBackend *t = term_cfr_new(&cfg);
    ASSERT_NOT_NULL(t);

    int rows = 0, cols = 0;
    terminal_get_dimensions(t, &rows, &cols);
    ASSERT_EQ(cols, 40);
    ASSERT_EQ(rows, 4);

    feed(t, "\x1b]8;;https://x.example\x1b\\Z\x1b]8;;\x1b\\");

    TerminalCell c;
    ASSERT_TRUE(terminal_get_cell(t, 0, 0, &c) >= 0);
    ASSERT_EQ((unsigned)c.cp, (unsigned)'Z');
    ASSERT_TRUE(c.hyperlink_key != 0);

    char uri[64];
    size_t n = terminal_cell_get_hyperlink(t, 0, 0, uri, sizeof(uri));
    ASSERT_TRUE(n > 0);
    ASSERT_STR_EQ(uri, "https://x.example");

    terminal_destroy(t);
    free(t);
}

/* Selecting a full row that ends in NULL cells (no soft-wrap) must drop the
 * trailing run rather than padding the clipboard with spaces. */
static void test_selection_strips_trailing_null_cells(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "hi");

    terminal_selection_start(&t, 0, 0, TERM_SELECT_CHAR);
    terminal_selection_update(&t, 0, 19);
    char *text = terminal_selection_get_text(&t);
    ASSERT_NOT_NULL(text);
    ASSERT_STR_EQ(text, "hi");
    free(text);

    terminal_destroy(&t);
}

/* TUIs paint full-width regions by writing real space cells (cp=0x20) with a
 * styled background — those land as ordinary content but should still be
 * stripped on copy at hard line boundaries, the same way trailing NULLs are. */
static void test_selection_strips_trailing_real_spaces(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "hi                  ");

    terminal_selection_start(&t, 0, 0, TERM_SELECT_CHAR);
    terminal_selection_update(&t, 0, 19);
    char *text = terminal_selection_get_text(&t);
    ASSERT_NOT_NULL(text);
    ASSERT_STR_EQ(text, "hi");
    free(text);

    terminal_destroy(&t);
}

/* Trailing-strip must not eat interior NULL gaps left by TAB/CUF. Selecting a
 * full row of "foo\tbar" + trailing NULLs keeps the inter-word spaces and
 * drops only the run past "bar". */
static void test_selection_keeps_interior_spaces_on_full_row(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 40;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "foo\tbar");

    terminal_selection_start(&t, 0, 0, TERM_SELECT_CHAR);
    terminal_selection_update(&t, 0, 39);
    char *text = terminal_selection_get_text(&t);
    ASSERT_NOT_NULL(text);
    ASSERT_STR_EQ(text, "foo     bar");
    free(text);

    terminal_destroy(&t);
}

/* Wide CJK chars must not have their right-half continuation cell turn into
 * a space — the width-2 advance should skip past it. */
static void test_selection_skips_wide_continuation(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    /* "中x" — '中' is a 2-cell CJK char (U+4E2D, UTF-8 e4 b8 ad). */
    feed(&t, "\xe4\xb8\xad"
             "x");

    terminal_selection_start(&t, 0, 0, TERM_SELECT_CHAR);
    terminal_selection_update(&t, 0, 5);
    char *text = terminal_selection_get_text(&t);
    ASSERT_NOT_NULL(text);
    ASSERT_STR_EQ(text, "\xe4\xb8\xad"
                        "x");
    free(text);

    terminal_destroy(&t);
}

/* ------------------------------------------------------------------ */
/* Alt-screen resize regression tests                                 */
/*                                                                    */
/* Motivating crash: leaving alt screen after a resize restored a grid */
/* allocated at the old (smaller) dimensions while vt->cols reflected */
/* the new (larger) size.  cfr_get_cell overflowed the page's cells   */
/* array → heap-buffer-overflow (ASan).  The coffer fix reflows   */
/* the restored grid to match current dimensions.                    */
/* ------------------------------------------------------------------ */

/* Enter alt screen, resize wider, exit alt screen.                   */
/* Before the fix, reading cells at col >= old_cols overflowed.       */
static void test_altscreen_resize_wider_readable(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 10;
        cfg.rows = 24;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        cfg.reflow = true;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    feed(&t, "ABCDEFGHIJ");

    /* Enter alt screen, resize wider (10 -> 20 cols), exit. */
    feed(&t, "\x1b[?1049h");
    terminal_resize(&t, 20, 24);
    feed(&t, "\x1b[?1049l");

    int rows, cols;
    terminal_get_dimensions(&t, &rows, &cols);
    ASSERT_EQ(cols, 20);

    /* Every cell in the grid must be readable without overflow. */
    TerminalCell cell;
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            ASSERT_EQ(terminal_get_cell(&t, r, c, &cell), 0);
        }
    }

    /* Content reflowed into 20-col grid: "ABCDEFGHIJ" on row 0 cols 0-9. */
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &cell), 0);
    ASSERT_EQ(cell.cp, (uint32_t)'A');
    ASSERT_EQ(terminal_get_cell(&t, 0, 9, &cell), 0);
    ASSERT_EQ(cell.cp, (uint32_t)'J');

    terminal_destroy(&t);
}

/* Enter alt screen, resize narrower, exit alt screen.                */
/* The restored 20-col grid must reflow into 10 cols, wrapping the    */
/* 20-char line across two rows instead of truncating it.             */
/*                                                                     */
/* With scrollback, the 1-row-at-20-cols line wraps to 2 rows at     */
/* 10 cols.  Verify that 'K' (the 11th character) is present in the    */
/* grid or recent scrollback — not silently dropped by truncation.     */
static void test_altscreen_resize_narrower_reflows(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 5;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        cfg.reflow = true;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    /* 20 characters — fits one row at 20 cols. */
    feed(&t, "ABCDEFGHIJKLMNOPQRST");

    feed(&t, "\x1b[?1049h");
    terminal_resize(&t, 10, 5);
    feed(&t, "\x1b[?1049l");

    int rows, cols;
    terminal_get_dimensions(&t, &rows, &cols);
    ASSERT_EQ(cols, 10);

    /* 'K' must survive reflow — it cannot be silently truncated. */
    TerminalCell c;
    bool found_k = false;
    for (int r = 0; r < rows && !found_k; r++) {
        for (int cc = 0; cc < cols && !found_k; cc++) {
            if (terminal_get_cell(&t, r, cc, &c) == 0 && c.cp == (uint32_t)'K')
                found_k = true;
        }
    }
    if (!found_k) {
        int sb = terminal_get_scrollback_lines(&t);
        for (int s = 0; s < sb && !found_k; s++) {
            for (int cc = 0; cc < cols && !found_k; cc++) {
                if (terminal_get_cell(&t, -(s + 1), cc, &c) == 0 &&
                    c.cp == (uint32_t)'K')
                    found_k = true;
            }
        }
    }
    ASSERT_TRUE(found_k);

    /* 'A' must also survive. */
    bool found_a = false;
    for (int r = 0; r < rows && !found_a; r++) {
        for (int cc = 0; cc < cols && !found_a; cc++) {
            if (terminal_get_cell(&t, r, cc, &c) == 0 && c.cp == (uint32_t)'A')
                found_a = true;
        }
    }
    ASSERT_TRUE(found_a);

    terminal_destroy(&t);
}

/* Captures the bytes the terminal would send to the PTY — that is how
 * key encodings reach the child. */
static char g_out[256];
static size_t g_out_len;

static void capture_output(const char *data, size_t len, void *user)
{
    (void)user;
    if (g_out_len + len >= sizeof(g_out))
        return;
    memcpy(g_out + g_out_len, data, len);
    g_out_len += len;
    g_out[g_out_len] = '\0';
}

static void clear_output(void)
{
    g_out_len = 0;
    g_out[0] = '\0';
}

/* ── OSC 5522 clipboard read hooks ── */

typedef struct
{
    bool allowed_result;
    int allowed_calls;
    bool last_list_only;
    bool last_primary;
    char last_password[64];
    char last_name[64];
    int mimes_calls;
    int data_calls;
    int release_calls;
} ClipReadHost;

static bool clip_host_allowed(bool list_only, const char *password,
                              const char *name, bool primary, void *user)
{
    ClipReadHost *h = user;
    h->allowed_calls++;
    h->last_list_only = list_only;
    h->last_primary = primary;
    snprintf(h->last_password, sizeof(h->last_password), "%s",
             password ? password : "");
    snprintf(h->last_name, sizeof(h->last_name), "%s", name ? name : "");
    return h->allowed_result;
}

static char *clip_host_mimes(bool primary, void *user)
{
    (void)primary;
    ClipReadHost *h = user;
    h->mimes_calls++;
    return strdup("text/plain");
}

static void *clip_host_data(const char *mime, bool primary, size_t *len,
                            void *user)
{
    (void)primary;
    ClipReadHost *h = user;
    h->data_calls++;
    if (strcmp(mime, "text/plain") != 0)
        return NULL;
    char *copy = strdup("hi");
    if (copy)
        *len = 2;
    return copy;
}

static void clip_host_release(void *p, void *user)
{
    ClipReadHost *h = user;
    h->release_calls++;
    free(p);
}

static void install_clip_read(TerminalBackend *t, ClipReadHost *h)
{
    TerminalClipboardReadOps ops = {
        .allowed = clip_host_allowed,
        .mimes = clip_host_mimes,
        .data = clip_host_data,
        .release = clip_host_release,
        .user = h,
    };
    terminal_set_clipboard_read(t, &ops);
}

/* A list request through the wrapper reaches the installed hooks and
 * emits OK, the base64 list plus a trailing newline, and DONE. */
static void test_clipboard_list_request(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 4;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    terminal_set_output_callback(&t, capture_output, NULL);
    ClipReadHost h = { .allowed_result = true };
    install_clip_read(&t, &h);
    clear_output();

    feed(&t, "\x1b]5522;type=read;Lg==\x1b\\");

    ASSERT_EQ(h.allowed_calls, 1);
    ASSERT_TRUE(h.last_list_only);
    ASSERT_FALSE(h.last_primary);
    ASSERT_STR_EQ(h.last_password, "");
    ASSERT_STR_EQ(h.last_name, "");
    ASSERT_STR_EQ(g_out,
                  "\x1b]5522;type=read:status=OK\x1b\\"
                  "\x1b]5522;type=read:status=DATA:mime=Lg==;"
                  "dGV4dC9wbGFpbgo=\x1b\\"
                  "\x1b]5522;type=read:status=DONE\x1b\\");
    ASSERT_EQ(h.mimes_calls, 1);
    ASSERT_EQ(h.release_calls, 1);
    terminal_destroy(&t);
}

/* With CSI ? 5522 h fed, events are active and a paste event emits
 * OK/DATA/DONE carrying the password; without the mode it emits nothing. */
static void test_clipboard_paste_event(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 4;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    terminal_set_output_callback(&t, capture_output, NULL);
    ClipReadHost h = { .allowed_result = true };
    install_clip_read(&t, &h);

    ASSERT_FALSE(terminal_clipboard_events_active(&t));
    clear_output();
    ASSERT_FALSE(terminal_clipboard_paste_event(&t, false, "pw"));
    ASSERT_STR_EQ(g_out, "");
    ASSERT_EQ(h.mimes_calls, 0);

    feed(&t, "\x1b[?5522h");
    ASSERT_TRUE(terminal_clipboard_events_active(&t));
    clear_output();
    ASSERT_TRUE(terminal_clipboard_paste_event(&t, false, "pw"));
    ASSERT_STR_EQ(g_out,
                  "\x1b]5522;type=read:status=OK:pw=cHc=\x1b\\"
                  "\x1b]5522;type=read:status=DATA:mime=Lg==:pw=cHc=;"
                  "dGV4dC9wbGFpbgo=\x1b\\"
                  "\x1b]5522;type=read:status=DONE:pw=cHc=\x1b\\");
    ASSERT_EQ(h.mimes_calls, 1);
    ASSERT_EQ(h.release_calls, 1);
    terminal_destroy(&t);
}

/* Uninstalled (no hooks, or after a NULL install) DECRQM ?5522 answers 0
 * and a read request is not answered. */
static void test_clipboard_read_uninstalled(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 20;
        cfg.rows = 4;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };
    terminal_set_output_callback(&t, capture_output, NULL);

    clear_output();
    feed(&t, "\x1b[?5522$p");
    ASSERT_STR_EQ(g_out, "\x1b[?5522;0$y");
    clear_output();
    feed(&t, "\x1b]5522;type=read;Lg==\x1b\\");
    ASSERT_STR_EQ(g_out, "");
    ASSERT_FALSE(terminal_clipboard_events_active(&t));
    ASSERT_FALSE(terminal_clipboard_paste_event(&t, false, "pw"));

    ClipReadHost h = { .allowed_result = true };
    install_clip_read(&t, &h);
    clear_output();
    feed(&t, "\x1b[?5522$p");
    ASSERT_STR_EQ(g_out, "\x1b[?5522;2$y");

    terminal_set_clipboard_read(&t, NULL);
    clear_output();
    feed(&t, "\x1b[?5522$p");
    ASSERT_STR_EQ(g_out, "\x1b[?5522;0$y");
    clear_output();
    feed(&t, "\x1b]5522;type=read;Lg==\x1b\\");
    ASSERT_STR_EQ(g_out, "");
    ASSERT_EQ(h.allowed_calls, 0);
    terminal_destroy(&t);
}

/* A program that pushes the kitty keyboard protocol and dies without
 * popping it leaves the flags set: every Ctrl+key is then sent as
 * CSI-u, which a shell cannot read. The input-state reset pops them. */
static void test_reset_input_state_restores_key_encoding(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 80;
        cfg.rows = 24;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };

    terminal_set_output_callback(&t, capture_output, NULL);

    feed(&t, "\x1b[>1u"); /* push the disambiguate flag */
    ASSERT_EQ(terminal_get_kitty_kb_flags(&t), 1);

    clear_output();
    terminal_send_key_code(&t, 'a', 0, TERM_MOD_CTRL);
    ASSERT_STR_EQ(g_out, "\x1b[97;5u");

    terminal_reset_input_state(&t);
    ASSERT_EQ(terminal_get_kitty_kb_flags(&t), 0);

    clear_output();
    terminal_send_key_code(&t, 'a', 0, TERM_MOD_CTRL);
    ASSERT_STR_EQ(g_out, "\x01");

    terminal_destroy(&t);
}

/* The input-state reset only touches the key encodings — the screen
 * stays as it is. */
static void test_reset_input_state_keeps_screen(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 80;
        cfg.rows = 24;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };

    feed(&t, "hello");
    terminal_reset_input_state(&t);

    TerminalCell c;
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &c), 0);
    ASSERT_EQ(c.cp, (uint32_t)'h');

    terminal_destroy(&t);
}

/* The full reset (RIS) clears the screen — like the shell command
 * `reset`. */
static void test_reset_clears_screen(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 80;
        cfg.rows = 24;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };

    feed(&t, "hello");
    terminal_reset(&t);

    TerminalCell c;
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &c), 0);
    ASSERT_EQ(c.cp, 0);

    terminal_destroy(&t);
}

/* With no seeds, the cursor style is the engine default (blinking
 * block) and the cursor color getter reports "unset". */
static void test_cursor_style_defaults(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 10;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };

    ASSERT_EQ(terminal_get_cursor_shape(&t), TERMINAL_CURSOR_BLOCK);
    ASSERT_TRUE(terminal_get_cursor_blink(&t));
    uint32_t rgb = 0;
    ASSERT_FALSE(terminal_get_cursor_color(&t, &rgb));

    terminal_destroy(&t);
}

/* Config seeds for the cursor style and the dynamic colors (xterm OSC
 * 10/11/12), and what DECSCUSR 7 / RIS restore to. */
static void test_style_and_color_seeds(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 10;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        cfg.cursor_shape = CFR_CURSOR_BAR;
        cfg.cursor_blink = 0; /* steady */
        cfg.fg_color = (CfrColorValue){ true, 0x112233 };
        cfg.bg_color = (CfrColorValue){ true, 0x445566 };
        cfg.cursor_color = (CfrColorValue){ true, 0x778899 };
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };

    ASSERT_EQ(terminal_get_cursor_shape(&t), TERMINAL_CURSOR_BAR);
    ASSERT_FALSE(terminal_get_cursor_blink(&t));
    uint32_t rgb = 0;
    ASSERT_TRUE(terminal_get_cursor_color(&t, &rgb));
    ASSERT_EQ(rgb, 0x778899u);
    uint32_t fg = 0, bg = 0;
    terminal_get_default_colors(&t, &fg, &bg);
    ASSERT_EQ(fg, 0x112233u);
    ASSERT_EQ(bg, 0x445566u);

    /* Apps move away from the seeds... */
    feed(&t, "\x1b[3 q");
    feed(&t, "\x1b]10;#ffffff\x1b\\");
    feed(&t, "\x1b]12;#00ff00\x1b\\");
    ASSERT_EQ(terminal_get_cursor_shape(&t), TERMINAL_CURSOR_UNDERLINE);
    terminal_get_default_colors(&t, &fg, &bg);
    ASSERT_EQ(fg, 0xffffffu);
    ASSERT_TRUE(terminal_get_cursor_color(&t, &rgb));
    ASSERT_EQ(rgb, 0x00ff00u);

    /* ... and RIS returns everything to the seeds. */
    feed(&t, "\x1b"
             "c");
    ASSERT_EQ(terminal_get_cursor_shape(&t), TERMINAL_CURSOR_BAR);
    ASSERT_FALSE(terminal_get_cursor_blink(&t));
    terminal_get_default_colors(&t, &fg, &bg);
    ASSERT_EQ(fg, 0x112233u);
    ASSERT_EQ(bg, 0x445566u);
    ASSERT_TRUE(terminal_get_cursor_color(&t, &rgb));
    ASSERT_EQ(rgb, 0x778899u);

    terminal_destroy(&t);
}

/* OSC 10/11 changes flow into the bridge's color cache: default-colored
 * cells convert with the new value and the host is told to repaint. */
static void test_dynamic_colors_follow_osc(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 10;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };

    feed(&t, "X");
    TerminalCell cell;
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &cell), 0);
    uint32_t fg = 0, bg = 0;
    terminal_get_default_colors(&t, &fg, &bg);
    ASSERT_TRUE(cell.fg.is_default);
    ASSERT_EQ(cell.fg.r, (fg >> 16) & 0xffu);
    ASSERT_EQ(cell.bg.r, (bg >> 16) & 0xffu);

    terminal_clear_redraw(&t);
    feed(&t, "\x1b]11;#102030\x1b\\");
    ASSERT_TRUE(terminal_needs_redraw(&t));
    terminal_get_default_colors(&t, &fg, &bg);
    ASSERT_EQ(bg, 0x102030u);
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &cell), 0);
    ASSERT_TRUE(cell.bg.is_default);
    ASSERT_EQ(cell.bg.r, 0x10);
    ASSERT_EQ(cell.bg.g, 0x20);
    ASSERT_EQ(cell.bg.b, 0x30);

    terminal_destroy(&t);
}

/* OSC 4 palette overrides: an indexed SGR records the index, so a palette
 * change must recolor already-written text. The bridge resolves indexed
 * styles through the live palette on every read. */
static void test_osc4_palette_override(void)
{
    TerminalBackend t = terminal_backend_cfr;
    {
        CfrConfig cfg = CFR_CONFIG_DEFAULTS;
        cfg.cols = 10;
        cfg.rows = 2;
        cfg.cell_w_px = 10;
        cfg.cell_h_px = 20;
        ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    };

    feed(&t, "\x1b[31mR\x1b[38;5;123mK\x1b[38;2;1;2;3mT\x1b[0mU");
    uint32_t red = cfr_default_palette_rgb(1);
    uint32_t cube = cfr_default_palette_rgb(123);

    TerminalCell r, k, tc, u;
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &r), 0);
    ASSERT_FALSE(r.fg.is_default);
    ASSERT_EQ(r.fg.r, (red >> 16) & 0xffu);
    ASSERT_EQ(r.fg.g, (red >> 8) & 0xffu);
    ASSERT_EQ(r.fg.b, red & 0xffu);
    ASSERT_EQ(terminal_get_cell(&t, 0, 1, &k), 0);
    ASSERT_FALSE(k.fg.is_default);
    ASSERT_EQ(k.fg.r, (cube >> 16) & 0xffu);
    ASSERT_EQ(terminal_get_cell(&t, 0, 2, &tc), 0);
    ASSERT_EQ(tc.fg.r, 1);
    ASSERT_EQ(tc.fg.g, 2);
    ASSERT_EQ(tc.fg.b, 3);
    ASSERT_EQ(terminal_get_cell(&t, 0, 3, &u), 0);
    ASSERT_TRUE(u.fg.is_default);
    ASSERT_TRUE(u.bg.is_default);
    ASSERT_TRUE(u.ul_color.is_default);

    /* Override entry 1: the SGR 31 cell recolors, the cube and RGB cells
     * do not. */
    terminal_clear_redraw(&t);
    feed(&t, "\x1b]4;1;rgb:11/22/33\x1b\\");
    terminal_flush_damage(&t);
    ASSERT_TRUE(terminal_needs_redraw(&t));
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &r), 0);
    ASSERT_FALSE(r.fg.is_default);
    ASSERT_EQ(r.fg.r, 0x11);
    ASSERT_EQ(r.fg.g, 0x22);
    ASSERT_EQ(r.fg.b, 0x33);
    ASSERT_EQ(terminal_get_cell(&t, 0, 1, &k), 0);
    ASSERT_EQ(k.fg.r, (cube >> 16) & 0xffu);
    ASSERT_EQ(terminal_get_cell(&t, 0, 2, &tc), 0);
    ASSERT_EQ(tc.fg.r, 1);

    /* Setting the same value again damages nothing. */
    terminal_clear_redraw(&t);
    feed(&t, "\x1b]4;1;rgb:11/22/33\x1b\\");
    terminal_flush_damage(&t);
    ASSERT_FALSE(terminal_needs_redraw(&t));

    /* OSC 104 restores the built-in entry. */
    feed(&t, "\x1b]104;1\x1b\\");
    terminal_flush_damage(&t);
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &r), 0);
    ASSERT_EQ(r.fg.r, (red >> 16) & 0xffu);
    ASSERT_EQ(r.fg.g, (red >> 8) & 0xffu);
    ASSERT_EQ(r.fg.b, red & 0xffu);

    /* RIS restores it too (and clears the screen, so repaint the cell). */
    feed(&t, "\x1b]4;1;rgb:aa/bb/cc\x1b\\");
    feed(&t, "\x1b"
             "c");
    feed(&t, "\x1b[31mR");
    ASSERT_EQ(terminal_get_cell(&t, 0, 0, &r), 0);
    ASSERT_EQ(r.fg.r, (red >> 16) & 0xffu);
    ASSERT_EQ(r.fg.g, (red >> 8) & 0xffu);
    ASSERT_EQ(r.fg.b, red & 0xffu);

    terminal_destroy(&t);
}

/* Unified row accessors resolve a scrollback cell against the page that
 * owns its style, grapheme and hyperlink ids. */
static void test_scrollback_cell_accessors(void)
{
    TerminalBackend t = terminal_backend_cfr;
    CfrConfig cfg = CFR_CONFIG_DEFAULTS;
    cfg.cols = 40;
    cfg.rows = 2;
    cfg.scrollback = 16;
    cfg.cell_w_px = 10;
    cfg.cell_h_px = 20;
    ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);

    feed(&t,
         "\x1b]8;;https://scroll.example\x1b\\"
         "\x1b[1;31m"
         "\xf0\x9f\x91\xa8\xe2\x80\x8d"
         "\xf0\x9f\x91\xa9\xe2\x80\x8d"
         "\xf0\x9f\x91\xa7\xe2\x80\x8d"
         "\xf0\x9f\x91\xa6"
         "\x1b[0m\x1b]8;;\x1b\\"
         "\r\none\r\ntwo\r\nthree");

    int sb = terminal_get_scrollback_lines(&t);
    ASSERT_TRUE(sb > 0);
    int row = -sb;
    TerminalCell cell;
    ASSERT_EQ(terminal_get_cell(&t, row, 0, &cell), 0);
    ASSERT_EQ(cell.cp, (uint32_t)0x1F468);
    ASSERT_EQ(cell.attrs.bold, 1u);
    ASSERT_EQ(cell.fg.r, 0xffu);
    ASSERT_TRUE(cell.hyperlink_key != 0);

    uint32_t cps[16];
    ASSERT_EQ(terminal_cell_get_grapheme(&t, row, 0, cps, 16), (size_t)7);
    ASSERT_EQ(cps[6], (uint32_t)0x1F466);
    char uri[64];
    ASSERT_EQ(terminal_cell_get_hyperlink(&t, row, 0, uri, sizeof(uri)),
              strlen("https://scroll.example"));
    ASSERT_STR_EQ(uri, "https://scroll.example");

    terminal_destroy(&t);
}

/* Every row walks at its own width, independently of the current grid and
 * of the caller's viewport limit. */
static void test_row_width_and_text_capacity(void)
{
    TerminalBackend t = terminal_backend_cfr;
    CfrConfig cfg = CFR_CONFIG_DEFAULTS;
    cfg.cols = 20;
    cfg.rows = 3;
    cfg.scrollback = 16;
    cfg.reflow = true;
    cfg.cell_w_px = 10;
    cfg.cell_h_px = 20;
    ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    feed(&t, "0123456789ABCDEFGHIJ\r\nx\r\ny\r\nz\r\nw");
    terminal_resize(&t, 10, 3);

    int sb = terminal_get_scrollback_lines(&t);
    ASSERT_TRUE(sb > 0);
    int row = -sb;
    ASSERT_EQ(terminal_get_row_width(&t, row), 20);
    ASSERT_EQ(terminal_get_row_width(&t, 0), 10);

    TerminalCell cell;
    ASSERT_EQ(terminal_get_cell(&t, row, 19, &cell), 0);
    ASSERT_EQ(cell.cp, (uint32_t)'J');

    TerminalRowIter it;
    terminal_row_iter_init(&it, &t, row, 64);
    int cells = 0;
    int last_col = -1;
    while (terminal_row_iter_next(&it)) {
        cells++;
        last_col = it.vt_col;
    }
    ASSERT_EQ(cells, 20);
    ASSERT_EQ(last_col, 19);

    CfrTerm *vt = term_cfr_get_cfr_term(&t);
    size_t cap = cfr_row_text_size(vt, row);
    ASSERT_TRUE(cap > 20);
    char *text = malloc(cap);
    ASSERT_NOT_NULL(text);
    ASSERT_EQ(cfr_row_text(vt, row, text, cap), (size_t)20);
    ASSERT_STR_EQ(text, "0123456789ABCDEFGHIJ");
    free(text);
    terminal_destroy(&t);

    /* History written at ten columns keeps that width when the grid grows. */
    t = terminal_backend_cfr;
    cfg.cols = 10;
    cfg.rows = 2;
    ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    feed(&t, "abc\r\ndef\r\nghi");
    sb = terminal_get_scrollback_lines(&t);
    ASSERT_TRUE(sb > 0);
    row = -sb;
    terminal_resize(&t, 20, 2);
    ASSERT_EQ(terminal_get_row_width(&t, row), 10);
    terminal_row_iter_init(&it, &t, row, 20);
    cells = 0;
    while (terminal_row_iter_next(&it))
        cells++;
    ASSERT_EQ(cells, 10);
    terminal_destroy(&t);
}

/* The host's push count follows output scrolling, including with history
 * disabled, and stays silent while a synchronous resize rewrites history. */
static void test_push_count_tracks_output_only(void)
{
    TerminalBackend t = terminal_backend_cfr;
    CfrConfig cfg = CFR_CONFIG_DEFAULTS;
    cfg.cols = 5;
    cfg.rows = 2;
    cfg.scrollback = 16;
    cfg.reflow = true;
    cfg.cell_w_px = 10;
    cfg.cell_h_px = 20;
    ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    feed(&t, "abcdef\r\nx");
    ASSERT_EQ(terminal_consume_pushed_rows(&t), 1);
    terminal_resize(&t, 10, 2);
    ASSERT_EQ(terminal_consume_pushed_rows(&t), 0);
    terminal_destroy(&t);

    t = terminal_backend_cfr;
    cfg.scrollback = 0;
    ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);
    feed(&t, "a\r\nb\r\nc");
    ASSERT_EQ(terminal_consume_pushed_rows(&t), 1);
    terminal_destroy(&t);
}

/* Double-click selection uses coffer's bounded word scan through the host
 * wrapper, including across thousands of soft-wrapped rows. */
static void test_double_click_word_limit(void)
{
    enum
    {
        word_cols = 10,
        word_rows = 2000,
        word_limit = 4096
    };
    TerminalBackend t = terminal_backend_cfr;
    CfrConfig cfg = CFR_CONFIG_DEFAULTS;
    cfg.cols = word_cols;
    cfg.rows = 4;
    cfg.scrollback = word_rows;
    cfg.cell_w_px = 10;
    cfg.cell_h_px = 20;
    ASSERT_TRUE(terminal_init(&t, &cfg) != NULL);

    size_t len = (size_t)word_cols * word_rows;
    char *line = malloc(len + 1);
    ASSERT_NOT_NULL(line);
    for (size_t i = 0; i < len; i++)
        line[i] = (char)('a' + i % 26);
    line[len] = '\0';
    feed(&t, line);
    free(line);

    int sb = terminal_get_scrollback_lines(&t);
    ASSERT_TRUE(sb > 2 * (word_limit / word_cols));
    TerminalPos click = { .row = -(sb / 2), .col = 3 };
    terminal_selection_start(&t, click.row, click.col, TERM_SELECT_WORD);
    TerminalSelection sel;
    ASSERT_TRUE(terminal_get_selection(&t, &sel));
    long at = (long)(click.row + sb) * word_cols + click.col;
    long start = (long)(sel.start.row + sb) * word_cols + sel.start.col;
    long end = (long)(sel.end.row + sb) * word_cols + sel.end.col;
    ASSERT_EQ(at - start, (long)word_limit);
    ASSERT_EQ(end - at, (long)word_limit);
    terminal_destroy(&t);
}

int main(int argc, char *argv[])
{
    test_parse_args(argc, argv);
    printf("Running term_cfr tests:\n");
    RUN_TEST(test_visible_wrap_continuation);
    RUN_TEST(test_scrollback_wrap_continuation);
    RUN_TEST(test_resize_grows_and_reflows);
    RUN_TEST(test_resize_shrinks_and_reflows);
    RUN_TEST(test_long_cluster_survives_accessor);
    RUN_TEST(test_vs15_cluster_takes_one_cell);
    RUN_TEST(test_attrs_overline_and_double_underline);
    RUN_TEST(test_width_contract_declared);
    RUN_TEST(test_bell_reaches_host_callback);
    RUN_TEST(test_selection_preserves_spaces);
    RUN_TEST(test_selection_across_rows);
    RUN_TEST(test_selection_with_tab);
    RUN_TEST(test_selection_after_cursor_movement);
    RUN_TEST(test_selection_strips_trailing_null_cells);
    RUN_TEST(test_selection_strips_trailing_real_spaces);
    RUN_TEST(test_selection_keeps_interior_spaces_on_full_row);
    RUN_TEST(test_selection_skips_wide_continuation);
    RUN_TEST(test_hyperlink_basic);
    RUN_TEST(test_hyperlink_keys_are_content_based_across_pages);
    RUN_TEST(test_hyperlink_key_survives_grid_rebuild);
    RUN_TEST(test_hyperlink_safety);
    RUN_TEST(test_hyperlink_hover_state);
    RUN_TEST(test_cfr_new_independent);
    RUN_TEST(test_altscreen_resize_wider_readable);
    RUN_TEST(test_altscreen_resize_narrower_reflows);
    RUN_TEST(test_reset_input_state_restores_key_encoding);
    RUN_TEST(test_reset_input_state_keeps_screen);
    RUN_TEST(test_reset_clears_screen);
    RUN_TEST(test_cursor_style_defaults);
    RUN_TEST(test_style_and_color_seeds);
    RUN_TEST(test_dynamic_colors_follow_osc);
    RUN_TEST(test_osc4_palette_override);
    RUN_TEST(test_scrollback_cell_accessors);
    RUN_TEST(test_row_width_and_text_capacity);
    RUN_TEST(test_push_count_tracks_output_only);
    RUN_TEST(test_double_click_word_limit);
    RUN_TEST(test_clipboard_list_request);
    RUN_TEST(test_clipboard_paste_event);
    RUN_TEST(test_clipboard_read_uninstalled);
    TEST_SUMMARY();
    return test_fail_count == 0 ? 0 : 1;
}
