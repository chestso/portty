/*
 * portty — Panel state management tests
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "test_helpers.h"
#include "portty_panel.h"
#include <string.h>

static void test_panel_init(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);
    ASSERT_EQ(mgr.cell_w, 10);
    ASSERT_EQ(mgr.cell_h, 20);
    ASSERT_EQ(panel_mgr_active_count(&mgr), 0);
}

static void test_panel_show_and_find(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    PanelState *p = panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "Test", "Body", PORTTY_PANEL_LEVEL_INFO, 0);
    ASSERT_NOT_NULL(p);
    ASSERT_TRUE(p->active);
    ASSERT_EQ(p->id, 1);
    ASSERT_EQ(p->col, 5);
    ASSERT_EQ(p->row, 3);
    ASSERT_EQ(p->cols, 20);
    ASSERT_EQ(p->rows, 4);
    ASSERT_EQ(p->level, PORTTY_PANEL_LEVEL_INFO);
    ASSERT_STR_EQ(p->title, "Test");
    ASSERT_STR_EQ(p->body, "Body");
    ASSERT_FALSE(p->close_hover);

    PanelState *found = panel_mgr_find(&mgr, 1);
    ASSERT_EQ(found, p);
    ASSERT_EQ(panel_mgr_active_count(&mgr), 1);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_hide(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    panel_mgr_show(&mgr, 1, 0, 0, 10, 2, "Title", "Body", PORTTY_PANEL_LEVEL_WARNING, 0);
    ASSERT_EQ(panel_mgr_active_count(&mgr), 1);

    panel_mgr_hide(&mgr, 1);
    ASSERT_EQ(panel_mgr_active_count(&mgr), 0);
    ASSERT_NULL(panel_mgr_find(&mgr, 1));
}

static void test_panel_hide_all(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    panel_mgr_show(&mgr, 1, 0, 0, 10, 2, "A", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    panel_mgr_show(&mgr, 2, 5, 5, 10, 2, "C", "D", PORTTY_PANEL_LEVEL_WARNING, 0);
    panel_mgr_show(&mgr, 3, 10, 10, 10, 2, "E", "F", PORTTY_PANEL_LEVEL_ERROR, 0);
    ASSERT_EQ(panel_mgr_active_count(&mgr), 3);

    panel_mgr_hide_all(&mgr);
    ASSERT_EQ(panel_mgr_active_count(&mgr), 0);
}

static void test_panel_max_limit(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    for (int i = 0; i < PORTTY_PANEL_MAX; i++) {
        PanelState *p = panel_mgr_show(&mgr, i + 1, 0, 0, 10, 2, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
        ASSERT_NOT_NULL(p);
    }
    ASSERT_EQ(panel_mgr_active_count(&mgr), PORTTY_PANEL_MAX);

    PanelState *overflow = panel_mgr_show(&mgr, 999, 0, 0, 10, 2, "X", "Y", PORTTY_PANEL_LEVEL_INFO, 0);
    ASSERT_NULL(overflow);
    ASSERT_EQ(panel_mgr_active_count(&mgr), PORTTY_PANEL_MAX);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_update_existing(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    panel_mgr_show(&mgr, 1, 0, 0, 10, 2, "Old", "Old", PORTTY_PANEL_LEVEL_INFO, 0);
    panel_mgr_show(&mgr, 1, 5, 5, 20, 4, "New", "New", PORTTY_PANEL_LEVEL_ERROR, 0);

    ASSERT_EQ(panel_mgr_active_count(&mgr), 1);
    PanelState *p = panel_mgr_find(&mgr, 1);
    ASSERT_NOT_NULL(p);
    ASSERT_EQ(p->col, 5);
    ASSERT_EQ(p->row, 5);
    ASSERT_EQ(p->cols, 20);
    ASSERT_EQ(p->rows, 4);
    ASSERT_EQ(p->level, PORTTY_PANEL_LEVEL_ERROR);
    ASSERT_STR_EQ(p->title, "New");
    ASSERT_STR_EQ(p->body, "New");

    panel_mgr_hide_all(&mgr);
}

static void test_panel_layout_computation(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    PanelState *p = panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    ASSERT_EQ(p->px, 50);
    ASSERT_EQ(p->py, 60);
    ASSERT_EQ(p->pw, 200);
    ASSERT_EQ(p->ph, 80);
    ASSERT_EQ(p->close_size, 20);
    ASSERT_EQ(p->close_px, 230);
    ASSERT_EQ(p->close_py, 60);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_recompute_layout(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    PanelState *p = panel_mgr_find(&mgr, 1);
    ASSERT_EQ(p->px, 50);

    panel_mgr_set_cell_size(&mgr, 15, 25);
    ASSERT_EQ(p->px, 75);
    ASSERT_EQ(p->py, 75);
    ASSERT_EQ(p->pw, 300);
    ASSERT_EQ(p->ph, 100);
    ASSERT_EQ(p->close_size, 25);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_hit_test_body(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);

    bool close_btn = false;
    int hit = panel_mgr_hit_test(&mgr, 100, 100, &close_btn);
    ASSERT_EQ(hit, 1);
    ASSERT_FALSE(close_btn);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_hit_test_close_button(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    PanelState *p = panel_mgr_find(&mgr, 1);

    bool close_btn = false;
    int hit = panel_mgr_hit_test(&mgr, p->close_px + 5, p->close_py + 5, &close_btn);
    ASSERT_EQ(hit, 1);
    ASSERT_TRUE(close_btn);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_hit_test_outside(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);

    bool close_btn = false;
    int hit = panel_mgr_hit_test(&mgr, 1000, 1000, &close_btn);
    ASSERT_EQ(hit, 0);
    ASSERT_FALSE(close_btn);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_hit_test_multiple(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    panel_mgr_show(&mgr, 1, 0, 0, 10, 2, "A", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    panel_mgr_show(&mgr, 2, 5, 3, 10, 2, "C", "D", PORTTY_PANEL_LEVEL_WARNING, 0);

    bool close_btn = false;
    int hit = panel_mgr_hit_test(&mgr, 60, 70, &close_btn);
    ASSERT_EQ(hit, 2);
    ASSERT_FALSE(close_btn);

    hit = panel_mgr_hit_test(&mgr, 10, 10, &close_btn);
    ASSERT_EQ(hit, 1);
    ASSERT_FALSE(close_btn);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_hover(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    panel_mgr_show(&mgr, 1, 0, 0, 10, 2, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    PanelState *p = panel_mgr_find(&mgr, 1);
    ASSERT_FALSE(p->close_hover);

    panel_mgr_set_hover(&mgr, 1, true);
    ASSERT_TRUE(p->close_hover);

    panel_mgr_set_hover(&mgr, 1, false);
    ASSERT_FALSE(p->close_hover);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_grid_to_pixel(void)
{
    int px, py;
    panel_grid_to_pixel(10, 20, 5, 3, &px, &py);
    ASSERT_EQ(px, 50);
    ASSERT_EQ(py, 60);

    panel_grid_to_pixel(15, 25, 0, 0, &px, &py);
    ASSERT_EQ(px, 0);
    ASSERT_EQ(py, 0);
}

static void test_panel_pixel_to_grid(void)
{
    int col, row;
    panel_pixel_to_grid(10, 20, 50, 60, &col, &row);
    ASSERT_EQ(col, 5);
    ASSERT_EQ(row, 3);

    panel_pixel_to_grid(10, 20, 0, 0, &col, &row);
    ASSERT_EQ(col, 0);
    ASSERT_EQ(row, 0);

    panel_pixel_to_grid(10, 20, 99, 99, &col, &row);
    ASSERT_EQ(col, 9);
    ASSERT_EQ(row, 4);
}

static void test_panel_null_strings(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    PanelState *p = panel_mgr_show(&mgr, 1, 0, 0, 10, 2, NULL, NULL, PORTTY_PANEL_LEVEL_INFO, 0);
    ASSERT_NOT_NULL(p);
    ASSERT_NULL(p->title);
    ASSERT_NULL(p->body);

    panel_mgr_hide(&mgr, 1);
    ASSERT_EQ(panel_mgr_active_count(&mgr), 0);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_center_in_grid(void)
{
    int col, row;

    // Odd remainder rounds down: (80-17)/2 = 31, (24-4)/2 = 10.
    panel_center_in_grid(80, 24, 17, 4, &col, &row);
    ASSERT_EQ(col, 31);
    ASSERT_EQ(row, 10);

    // Even fit is exact: (100-20)/2 = 40, (50-10)/2 = 20.
    panel_center_in_grid(100, 50, 20, 10, &col, &row);
    ASSERT_EQ(col, 40);
    ASSERT_EQ(row, 20);

    // Larger than the grid clamps to the top-left corner.
    panel_center_in_grid(10, 5, 40, 20, &col, &row);
    ASSERT_EQ(col, 0);
    ASSERT_EQ(row, 0);

    // Equal size centers at the origin.
    panel_center_in_grid(20, 10, 20, 10, &col, &row);
    ASSERT_EQ(col, 0);
    ASSERT_EQ(row, 0);

    // NULL outputs are tolerated.
    panel_center_in_grid(80, 24, 17, 4, NULL, NULL);
}

static void test_panel_show_identical_is_noop(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    PanelState *p = panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    ASSERT_NOT_NULL(p);
    ASSERT_TRUE(p->dirty);

    // Simulate the renderer having consumed the rebuild.
    p->dirty = false;

    // A repeat show with identical content must not re-flag the slot.
    PanelState *again = panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    ASSERT_EQ(again, p);
    ASSERT_FALSE(p->dirty);
    ASSERT_EQ(panel_mgr_active_count(&mgr), 1);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_show_change_marks_dirty(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    PanelState *p = panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    p->dirty = false;

    // Any changed field re-flags the slot for rebuild.
    panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B2", PORTTY_PANEL_LEVEL_INFO, 0);
    ASSERT_TRUE(p->dirty);
    ASSERT_STR_EQ(p->body, "B2");

    p->dirty = false;
    panel_mgr_show(&mgr, 1, 6, 3, 20, 4, "T", "B2", PORTTY_PANEL_LEVEL_INFO, 0);
    ASSERT_TRUE(p->dirty);
    ASSERT_EQ(p->col, 6);

    p->dirty = false;
    panel_mgr_show(&mgr, 1, 6, 3, 20, 4, "T", "B2", PORTTY_PANEL_LEVEL_ERROR, 0);
    ASSERT_TRUE(p->dirty);
    ASSERT_EQ(p->level, PORTTY_PANEL_LEVEL_ERROR);

    p->dirty = false;
    panel_mgr_show(&mgr, 1, 6, 3, 20, 4, "T", "B2", PORTTY_PANEL_LEVEL_ERROR, PANEL_FLAG_NO_ACCENT);
    ASSERT_TRUE(p->dirty);
    ASSERT_EQ(p->flags, PANEL_FLAG_NO_ACCENT);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_show_identical_keeps_hover(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    PanelState *p = panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    panel_mgr_set_hover(&mgr, 1, true);
    ASSERT_TRUE(p->close_hover);

    // A no-op show must not clobber the hover highlight.
    panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    ASSERT_TRUE(p->close_hover);

    // A content change drops it (the close button may have moved).
    panel_mgr_show(&mgr, 1, 2, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    ASSERT_FALSE(p->close_hover);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_set_cell_size_same_is_noop(void)
{
    PanelManager mgr;
    panel_mgr_init(&mgr, 10, 20);

    PanelState *p = panel_mgr_show(&mgr, 1, 5, 3, 20, 4, "T", "B", PORTTY_PANEL_LEVEL_INFO, 0);
    p->dirty = false;

    panel_mgr_set_cell_size(&mgr, 10, 20);
    ASSERT_FALSE(p->dirty);
    ASSERT_EQ(p->px, 50);

    panel_mgr_set_cell_size(&mgr, 15, 25);
    ASSERT_TRUE(p->dirty);
    ASSERT_EQ(p->px, 75);

    panel_mgr_hide_all(&mgr);
}

static void test_panel_notification_rect(void)
{
    // The strip spans the grid at the top edge, two content rows plus the
    // decoration padding, regardless of how wide the notification text is.
    PanelRect r = panel_notification_rect(80, 24);
    ASSERT_EQ(r.col, 0);
    ASSERT_EQ(r.row, 0);
    ASSERT_EQ(r.cols, 80);
    ASSERT_EQ(r.rows, 2 + PANEL_DECORATION_ROWS);

    // A grid shorter than the strip clamps the height.
    r = panel_notification_rect(80, 2);
    ASSERT_EQ(r.cols, 80);
    ASSERT_EQ(r.rows, 2);
    ASSERT_EQ(r.row, 0);

    // A degenerate grid yields an empty rectangle.
    r = panel_notification_rect(0, 0);
    ASSERT_EQ(r.cols, 0);
    ASSERT_EQ(r.rows, 0);
}

static void test_panel_elide_front(void)
{
    char out[64];

    // Short text is copied verbatim.
    panel_elide_front("/tmp/x.json", 32, out, sizeof(out));
    ASSERT_STR_EQ(out, "/tmp/x.json");

    // Long text keeps its tail and is marked with an ellipsis.
    panel_elide_front("/home/user/.local/state/portty/dumps/portty-state.json", 20,
                      out, sizeof(out));
    ASSERT_EQ(strlen(out), 20);
    ASSERT_TRUE(strncmp(out, "\xE2\x80\xA6", 3) == 0);
    ASSERT_TRUE(strstr(out, "portty-state.json") != NULL);

    // The cut never splits a UTF-8 codepoint.
    panel_elide_front("/tmp/\xC3\xA4\xC3\xB6\xC3\xBC/x.json", 12, out, sizeof(out));
    ASSERT_EQ(strlen(out), 12);
    ASSERT_TRUE(strstr(out, "\xC3\xBC") != NULL);
    ASSERT_TRUE(strstr(out, "\xC3\xA4") == NULL);

    // No room for the ellipsis: the text is dropped rather than mangled.
    panel_elide_front("/tmp/x.json", 2, out, sizeof(out));
    ASSERT_STR_EQ(out, "");

    // A NULL source is handled.
    panel_elide_front(NULL, 32, out, sizeof(out));
    ASSERT_STR_EQ(out, "");
}

static void test_panel_line_indent(void)
{
    // A line that fills the content grid starts at column 0.
    ASSERT_EQ(panel_line_indent(14, 14), 0);

    // A shorter line is indented by half the leftover cells; an odd leftover
    // leaves the extra cell on the right.
    ASSERT_EQ(panel_line_indent(14, 8), 3);
    ASSERT_EQ(panel_line_indent(14, 9), 2);

    // A line wider than the grid (or a zero/negative grid width or line
    // width) gets no indent, so it starts at column 0 and never wraps behind
    // the border.
    ASSERT_EQ(panel_line_indent(14, 20), 0);
    ASSERT_EQ(panel_line_indent(0, 5), 0);
    ASSERT_EQ(panel_line_indent(10, 0), 0);
    ASSERT_EQ(panel_line_indent(10, -3), 0);
}

int main(void)
{
    RUN_TEST(test_panel_init);
    RUN_TEST(test_panel_show_and_find);
    RUN_TEST(test_panel_hide);
    RUN_TEST(test_panel_hide_all);
    RUN_TEST(test_panel_max_limit);
    RUN_TEST(test_panel_update_existing);
    RUN_TEST(test_panel_layout_computation);
    RUN_TEST(test_panel_recompute_layout);
    RUN_TEST(test_panel_hit_test_body);
    RUN_TEST(test_panel_hit_test_close_button);
    RUN_TEST(test_panel_hit_test_outside);
    RUN_TEST(test_panel_hit_test_multiple);
    RUN_TEST(test_panel_hover);
    RUN_TEST(test_panel_grid_to_pixel);
    RUN_TEST(test_panel_pixel_to_grid);
    RUN_TEST(test_panel_null_strings);
    RUN_TEST(test_panel_center_in_grid);
    RUN_TEST(test_panel_show_identical_is_noop);
    RUN_TEST(test_panel_show_change_marks_dirty);
    RUN_TEST(test_panel_show_identical_keeps_hover);
    RUN_TEST(test_panel_set_cell_size_same_is_noop);
    RUN_TEST(test_panel_notification_rect);
    RUN_TEST(test_panel_elide_front);
    RUN_TEST(test_panel_line_indent);

    TEST_SUMMARY();
}
