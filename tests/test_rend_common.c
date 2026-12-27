/*
 * portty — Shared GPU-agnostic renderer helper tests
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#include "test_helpers.h"
#include "../src/rend_common.h"
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Forward declarations */
static void test_nf_translate_known_mappings(void);
static void test_downscale_output_fits_cell_box(void);
static void test_apply_glyph_layout_passthrough(void);
static void test_apply_glyph_layout_center_only(void);
static void test_apply_glyph_layout_downscale_centered(void);
static void test_resolve_cell_style_normal_default(void);
static void test_resolve_cell_style_bold_italic_cascade(void);
static void test_resolve_cell_style_bold_loads_when_only_bold_present(void);
static void test_resolve_cell_style_emoji_overrides_bold(void);
static void test_resolve_cell_style_emoji_falls_back_when_glyph_missing(void);
static void test_plan_glyph_sets_emoji_flags(void);
static void test_plan_glyph_emoji_square_clamps_avail(void);
static void test_plan_glyph_regional_passes_through(void);
static void test_plan_glyph_box_matches_cell(void);
static void test_plan_glyph_box_wide_fallback_keeps_width_fit(void);
static void test_plan_glyph_box_symbol_class_height_only(void);
static void test_plan_glyph_box_dingbat_is_symbol_class(void);
static void test_plan_glyph_box_math_operator_keeps_width_fit(void);

/* Content-scale comparison — decides whether a display-scale change needs
 * a font reload. */
static void test_content_scale_changed(void);
static void test_content_scale_unchanged(void);

/* Image minification: pick integer box-reduction factors, then average the
 * crop. The GPU sampler's 2x2 tap aliases on a large shrink; the renderer
 * reduces first and leaves it a sub-2x residual. */
static void test_shrink_factors_small_box(void);
static void test_shrink_factors_near_match(void);
static void test_shrink_factors_independent_axes(void);
static void test_shrink_factors_degenerate(void);
static void test_rgba_downscale_box_average(void);
static void test_rgba_downscale_identity(void);
static void test_rgba_downscale_stride_region(void);
static void test_rgba_downscale_drops_partial_block(void);
static void test_rgba_downscale_premultiplied_alpha(void);
static void test_rgba_downscale_linear_light(void);
static void test_linearize_rgba64_roundtrip(void);
static void test_linear_upload_lut_matches_rgba16f(void);

/* Cursor shape geometry inside the cursor's cell box. */
static void test_cursor_shape_rect(void);

/* Grid-damage rect to cached-layer rebuild rows. The increment of the
 * inclusive upper bound must not overflow: full-screen marks use INT_MAX. */
static void test_grid_damage_rows_full_screen(void);
static void test_grid_damage_rows_partial(void);
static void test_grid_damage_rows_off_screen(void);

/* Damaged rows to the wider clear and draw ranges used when rebuilding part
 * of the cached grid layer; the margins carry glyph overhang across rows. */
static void test_grid_redraw_ranges_middle(void);
static void test_grid_redraw_ranges_first_row(void);
static void test_grid_redraw_ranges_last_row(void);
static void test_grid_redraw_ranges_all_rows(void);
static void test_grid_redraw_ranges_empty(void);
static void test_grid_redraw_ranges_one_row_display(void);

/* Fallback route cache — the covering font and its glyph id are resolved
 * once per codepoint. */
static void test_route_resolved_once_per_codepoint(void);
static void test_route_negative_entry_cached(void);
static void test_route_survives_face_eviction(void);
static void test_route_dies_with_state(void);
static void test_notdef_count_all_zero(void);
static void test_notdef_count_mixed(void);
static void test_notdef_count_none(void);
static void test_notdef_count_null(void);
static void test_drawable_count(void);
static void test_cluster_styled_covers(void);
static void test_cluster_falls_to_normal(void);
static void test_cluster_falls_to_fontconfig(void);
static void test_cluster_partial_prefers_full_cover(void);
static void test_cluster_best_effort(void);
static void test_cluster_nothing_drawable(void);
static void test_cluster_memoised(void);
static void test_cluster_key_includes_style(void);
static void test_cluster_over_capacity(void);
static void test_cluster_survives_face_eviction(void);
static void test_cluster_dies_with_state(void);
static void test_cluster_zwj_not_notdef(void);
static void test_fallback_variant_identities_distinct(void);
static void test_fallback_emphasis_applied_on_every_load(void);
static void test_color_fallback_not_synthesised(void);

/* Helpers exported by font_stubs.c for testing the policy functions in
 * rend_common.c that consult the FontBackend for style/emoji decisions. */
FontBackend make_test_font_backend(void);
void test_font_set_loaded_styles(uint32_t mask);
void test_font_reset(void);
bool test_font_get_box(FontStyle style, int *width, int *height,
                       bool *height_only_fit);
void test_font_set_glyph(uint32_t cp, uint32_t glyph_id);
void test_font_set_face_glyph(void *face_tag, uint32_t cp, uint32_t gid);
void test_font_set_face_color(void *face_tag, bool color);
int test_shape_count(void);
int test_emphasis_call_count(void);
bool test_emphasis_applied(void);
void test_resolve_add_route(uint32_t cp, const char *path);
int test_resolve_query_count(void);
void test_resolve_reset(void);

/* Helper: a letter 'A' trivially falls through the bold/italic cascade. */
#define TEST_LATIN_A ((uint32_t)'A')
/* Helper: lightning emoji, which the test stubs claim is in the emoji font. */
#define TEST_EMOJI_CP ((uint32_t)0x26A1)

static void test_nf_translate_known_mappings(void)
{
    ASSERT_EQ(rend_nf_translate_codepoint(0xF900), 0xF0401);
    ASSERT_EQ(rend_nf_translate_codepoint(0xF901), 0xF0402);
    ASSERT_EQ(rend_nf_translate_codepoint(0xFAFF), 0xF0600);
}

static void test_nf_translate_outside_range_unchanged(void)
{
    ASSERT_EQ(rend_nf_translate_codepoint(0xF899), 0xF899);
    ASSERT_EQ(rend_nf_translate_codepoint(0xFB00), 0xFB00);
    ASSERT_EQ(rend_nf_translate_codepoint(0x41), 0x41);
    ASSERT_EQ(rend_nf_translate_codepoint(0x1F600), 0x1F600);
}

static void test_nf_translate_unmapped_in_range_unchanged(void)
{
    // 0xF907 is skipped in the map (not present between 0xF906 and 0xF908)
    ASSERT_EQ(rend_nf_translate_codepoint(0xF907), 0xF907);
}

static void test_srgb_roundtrip(void)
{
    // Black and white should round-trip exactly
    ASSERT_EQ(rend_linear_to_srgb(rend_srgb_to_linear(0)), 0);
    ASSERT_EQ(rend_linear_to_srgb(rend_srgb_to_linear(255)), 255);

    // A mid-gray value should round-trip within rounding error (<=1)
    uint8_t mid = 128;
    uint8_t out = rend_linear_to_srgb(rend_srgb_to_linear(mid));
    int diff = out > mid ? out - mid : mid - out;
    ASSERT_TRUE(diff <= 1);
}

static void test_srgb_linear_monotonic(void)
{
    float prev = rend_srgb_to_linear(0);
    for (int i = 1; i <= 255; i++) {
        float cur = rend_srgb_to_linear((uint8_t)i);
        ASSERT_TRUE(cur > prev);
        prev = cur;
    }
}

static void test_display_row_to_unified_no_scroll(void)
{
    // With scroll_offset 0, display rows map 1:1 to visible rows.
    ASSERT_EQ(rend_display_row_to_unified(0, 0), 0);
    ASSERT_EQ(rend_display_row_to_unified(0, 10), 10);
    ASSERT_EQ(rend_display_row_to_unified(0, 23), 23);
}

static void test_display_row_to_unified_with_scrollback(void)
{
    // scroll_offset 3 means 3 scrollback rows are visible above the viewport.
    // display_row 0 is the topmost visible row, which is scrollback row 2.
    ASSERT_EQ(rend_display_row_to_unified(3, 0), -3);
    ASSERT_EQ(rend_display_row_to_unified(3, 1), -2);
    ASSERT_EQ(rend_display_row_to_unified(3, 2), -1);
    // After scrollback is exhausted, display rows map to visible rows starting at 0.
    ASSERT_EQ(rend_display_row_to_unified(3, 3), 0);
    ASSERT_EQ(rend_display_row_to_unified(3, 4), 1);
}

static void test_live_row_to_display_row_no_scroll(void)
{
    // Without scrolling, live rows map 1:1 to display rows.
    ASSERT_EQ(rend_live_row_to_display_row(0, 0), 0);
    ASSERT_EQ(rend_live_row_to_display_row(0, 5), 5);
    ASSERT_EQ(rend_live_row_to_display_row(0, 23), 23);
}

static void test_live_row_to_display_row_partial_scroll(void)
{
    // Scrolled back 1 line: a live row still on screen shifts down by 1.
    // This is the regression case for `clear` leaving the prompt on row 0
    // with scrollback preserved — the cursor must stay visible.
    ASSERT_EQ(rend_live_row_to_display_row(1, 0), 1);
    ASSERT_EQ(rend_live_row_to_display_row(1, 4), 5);
}

static void test_live_row_to_display_row_scrolled_out(void)
{
    // A live row pushed above the viewport by scrolling is not visible.
    ASSERT_EQ(rend_live_row_to_display_row(1, -1), -1);
    ASSERT_EQ(rend_live_row_to_display_row(3, -2), -1);
    // Row -1 of the live screen can never be scrolled into view.
    ASSERT_EQ(rend_live_row_to_display_row(0, -1), -1);
}

static void test_scroll_clamp_after_scrollback_purge(void)
{
    // RIS (`reset`) / ED 3 purge scrollback; the stored offset must clamp
    // down to the new count instead of pointing past the end (blank rows).
    RendScrollState st = { 0 };
    st.scroll_offset = 5;
    rend_scroll_clamp(&st, NULL); // stub: scrollback lines = 0
    ASSERT_EQ(st.scroll_offset, 0);
    // No-op when the offset is already within bounds.
    st.scroll_offset = 0;
    rend_scroll_clamp(&st, NULL);
    ASSERT_EQ(st.scroll_offset, 0);
}

static void test_clamp_pixel_to_viewport(void)
{
    int x = -5, y = -10;
    rend_clamp_pixel_to_viewport(&x, &y, 100, 50);
    ASSERT_EQ(x, 0);
    ASSERT_EQ(y, 0);

    x = 150;
    y = 60;
    rend_clamp_pixel_to_viewport(&x, &y, 100, 50);
    ASSERT_EQ(x, 99);
    ASSERT_EQ(y, 49);

    x = 50;
    y = 25;
    rend_clamp_pixel_to_viewport(&x, &y, 100, 50);
    ASSERT_EQ(x, 50);
    ASSERT_EQ(y, 25);
}

static void test_grid_damage_rows_full_screen(void)
{
    // A full-screen mark unions INT_MAX into the rect. The rebuild range is
    // derived from the inclusive bottom, so INT_MAX + 1 would wrap negative
    // and make the whole rebuild look empty (the screen would stay stale).
    int rb = -1, re = -1;
    rend_grid_damage_rows(0, INT_MAX, 30, &rb, &re);
    ASSERT_EQ(rb, 0);
    ASSERT_EQ(re, 30);

    // No visible rows at all still yields an empty range.
    rend_grid_damage_rows(0, INT_MAX, 0, &rb, &re);
    ASSERT_EQ(rb, 0);
    ASSERT_EQ(re, 0);
}

static void test_grid_damage_rows_partial(void)
{
    int rb = -1, re = -1;

    // Inclusive bounds become a half-open [begin, end) range.
    rend_grid_damage_rows(1, 1, 30, &rb, &re);
    ASSERT_EQ(rb, 1);
    ASSERT_EQ(re, 2);

    // The last visible row does not run past the display.
    rend_grid_damage_rows(0, 29, 30, &rb, &re);
    ASSERT_EQ(rb, 0);
    ASSERT_EQ(re, 30);

    // A rect that starts above the viewport (scrollback) is clipped.
    rend_grid_damage_rows(-5, 2, 30, &rb, &re);
    ASSERT_EQ(rb, 0);
    ASSERT_EQ(re, 3);
}

static void test_grid_damage_rows_off_screen(void)
{
    int rb = -1, re = -1;

    // Entirely below the viewport: nothing to re-render.
    rend_grid_damage_rows(35, 40, 30, &rb, &re);
    ASSERT_EQ(rb, 30);
    ASSERT_EQ(re, 30);

    // Straddling the bottom edge clips to the visible rows.
    rend_grid_damage_rows(28, 40, 30, &rb, &re);
    ASSERT_EQ(rb, 28);
    ASSERT_EQ(re, 30);

    // Entirely in scrollback (negative rows): nothing visible.
    rend_grid_damage_rows(-5, -1, 30, &rb, &re);
    ASSERT_EQ(rb, 0);
    ASSERT_EQ(re, 0);
}

static void test_grid_redraw_ranges_middle(void)
{
    int cb = -1, ce = -1, db = -1, de = -1;
    rend_grid_redraw_ranges(10, 11, 30, &cb, &ce, &db, &de);
    ASSERT_EQ(cb, 9);
    ASSERT_EQ(ce, 12);
    ASSERT_EQ(db, 8);
    ASSERT_EQ(de, 13);
}

static void test_grid_redraw_ranges_first_row(void)
{
    int cb = -1, ce = -1, db = -1, de = -1;
    rend_grid_redraw_ranges(0, 1, 30, &cb, &ce, &db, &de);
    ASSERT_EQ(cb, 0);
    ASSERT_EQ(ce, 2);
    ASSERT_EQ(db, 0);
    ASSERT_EQ(de, 3);
}

static void test_grid_redraw_ranges_last_row(void)
{
    int cb = -1, ce = -1, db = -1, de = -1;
    rend_grid_redraw_ranges(29, 30, 30, &cb, &ce, &db, &de);
    ASSERT_EQ(cb, 28);
    ASSERT_EQ(ce, 30);
    ASSERT_EQ(db, 27);
    ASSERT_EQ(de, 30);
}

static void test_grid_redraw_ranges_all_rows(void)
{
    int cb = -1, ce = -1, db = -1, de = -1;
    rend_grid_redraw_ranges(0, 30, 30, &cb, &ce, &db, &de);
    ASSERT_EQ(cb, 0);
    ASSERT_EQ(ce, 30);
    ASSERT_EQ(db, 0);
    ASSERT_EQ(de, 30);
}

static void test_grid_redraw_ranges_empty(void)
{
    int cb = -1, ce = -1, db = -1, de = -1;
    rend_grid_redraw_ranges(5, 5, 30, &cb, &ce, &db, &de);
    ASSERT_EQ(cb, 0);
    ASSERT_EQ(ce, 0);
    ASSERT_EQ(db, 0);
    ASSERT_EQ(de, 0);

    // A range whose end precedes its start is empty too.
    rend_grid_redraw_ranges(7, 4, 30, &cb, &ce, &db, &de);
    ASSERT_EQ(cb, 0);
    ASSERT_EQ(ce, 0);
    ASSERT_EQ(db, 0);
    ASSERT_EQ(de, 0);
}

static void test_grid_redraw_ranges_one_row_display(void)
{
    int cb = -1, ce = -1, db = -1, de = -1;
    rend_grid_redraw_ranges(0, 1, 1, &cb, &ce, &db, &de);
    ASSERT_EQ(cb, 0);
    ASSERT_EQ(ce, 1);
    ASSERT_EQ(db, 0);
    ASSERT_EQ(de, 1);
}

/* Helper: a letter 'A' trivially falls through the bold/italic cascade. */
#define TEST_LATIN_A ((uint32_t)'A')
/* Helper: ⚡ which the test stubs claim is in the emoji font. */
#define TEST_EMOJI_CP ((uint32_t)0x26A1)

static void test_resolve_cell_style_normal_default(void)
{
    // No SGR bits, no emoji glyph: stays on NORMAL.
    FontBackend fb = make_test_font_backend();
    test_font_set_loaded_styles(0); // nothing loaded — all queries false
    uint32_t cps[] = { TEST_LATIN_A };
    RendCellStyle s = rend_resolve_cell_style(&fb, false, false, cps, 1);
    ASSERT_EQ(s.style, FONT_STYLE_NORMAL);
    ASSERT_FALSE(s.use_emoji);
    test_font_reset();
}

static void test_resolve_cell_style_bold_italic_cascade(void)
{
    // bold+italic SGR with only NORMAL loaded: cascade prefers NORMAL
    // (no BOLD_ITALIC, no BOLD, no ITALIC). Confirms the cascade tolerates
    // a partial backend install.
    FontBackend fb = make_test_font_backend();
    test_font_set_loaded_styles(1u << FONT_STYLE_NORMAL);
    uint32_t cps[] = { TEST_LATIN_A };
    RendCellStyle s = rend_resolve_cell_style(&fb, true, true, cps, 1);
    ASSERT_EQ(s.style, FONT_STYLE_NORMAL);
    ASSERT_FALSE(s.use_emoji);
    test_font_reset();
}

static void test_resolve_cell_style_bold_loads_when_only_bold_present(void)
{
    // Cascade should grab BOLD when BOLD_ITALIC isn't loaded but BOLD is.
    test_font_reset();
    test_font_set_loaded_styles((1u << FONT_STYLE_NORMAL) | (1u << FONT_STYLE_BOLD));
    FontBackend fb = make_test_font_backend();
    uint32_t cps[] = { TEST_LATIN_A };
    RendCellStyle s = rend_resolve_cell_style(&fb, true, true, cps, 1);
    ASSERT_EQ(s.style, FONT_STYLE_BOLD);
}

static void test_resolve_cell_style_emoji_overrides_bold(void)
{
    // Even when the SGR cascade picks BOLD, an emoji-presentation
    // codepoint whose char also lives in the emoji font forces
    // FONT_STYLE_EMOJI. The stub claims ⚡ has a glyph in emoji.
    test_font_reset();
    test_font_set_loaded_styles((1u << FONT_STYLE_NORMAL) |
                                (1u << FONT_STYLE_BOLD) |
                                (1u << FONT_STYLE_EMOJI));
    FontBackend fb = make_test_font_backend();
    uint32_t cps[] = { TEST_EMOJI_CP };
    RendCellStyle s = rend_resolve_cell_style(&fb, true, false, cps, 1);
    ASSERT_EQ(s.style, FONT_STYLE_EMOJI);
    ASSERT_TRUE(s.use_emoji);
}

static void test_resolve_cell_style_emoji_falls_back_when_glyph_missing(void)
{
    // Emoji font loaded but the emoji codepoint has no glyph in the
    // stub (returns 0). Helper stays on whatever the cascade picked.
    FontBackend fb = make_test_font_backend();
    test_font_set_loaded_styles((1u << FONT_STYLE_NORMAL) | (1u << FONT_STYLE_EMOJI));
    uint32_t cps[] = { TEST_LATIN_A }; // not in the emoji stub
    RendCellStyle s = rend_resolve_cell_style(&fb, false, false, cps, 1);
    ASSERT_EQ(s.style, FONT_STYLE_NORMAL);
    ASSERT_FALSE(s.use_emoji);
    test_font_reset();
}

static void test_plan_glyph_sets_emoji_flags(void)
{
    // For an emoji-style glyph that's color-baked, downscale_glyph must
    // be true (the 4x emoji pipeline is the only place that may resample)
    // and center_horizontally false.
    FontBackend fb = make_test_font_backend();
    test_font_set_loaded_styles(1u << FONT_STYLE_EMOJI);
    uint32_t cps[] = { TEST_EMOJI_CP };
    RendGlyphPlan p = { 0 };
    rend_plan_glyph(&fb, FONT_STYLE_EMOJI, true, cps, 1,
                    8, 16, 1, /*fg*/ 255, 128, 64, &p);
    ASSERT_TRUE(p.downscale_glyph);
    ASSERT_FALSE(p.center_horizontally);
    ASSERT_TRUE(p.color_baked);
    ASSERT_EQ(p.render_r, 255);
    ASSERT_EQ(p.render_g, 128);
    ASSERT_EQ(p.render_b, 64);
    ASSERT_TRUE(p.color_key != 0);
    test_font_reset();
}

static void test_plan_glyph_emoji_square_clamps_avail(void)
{
    // avail_w is columns_to_consume * cell_w; for emoji the helper
    // clamps avail_w to the smaller axis so we get a square atlas entry.
    // cell_w = 14, cell_h = 24, columns_to_consume = 2 -> avail_w starts
    // at 28. avail_h = 24. expect avail_w clamped down to 24.
    FontBackend fb = make_test_font_backend();
    test_font_set_loaded_styles(1u << FONT_STYLE_EMOJI);
    uint32_t cps[] = { TEST_EMOJI_CP };
    RendGlyphPlan p = { 0 };
    rend_plan_glyph(&fb, FONT_STYLE_EMOJI, true, cps, 1,
                    14, 24, 2, 255, 255, 255, &p);
    ASSERT_EQ(p.avail_w, 24);
    ASSERT_EQ(p.avail_h, 24);
    test_font_reset();
}

static void test_plan_glyph_regional_passes_through(void)
{
    // A regional indicator codepoint routes through rend_plan_glyph and
    // gets the now-uniform cache=avail paths. The plan no longer
    // wraps regional codepoints in a square clamp — FreeType's output
    // is the font's intent (same principle applied to NF / symbol-class
    // glyphs in commits 848b5df and dbfda7a).
    test_font_reset();
    test_font_set_loaded_styles(1u << FONT_STYLE_EMOJI);
    FontBackend fb = make_test_font_backend();
    uint32_t cps[] = { 0x1F1FA }; // regional indicator letter
    RendGlyphPlan p = { 0 };
    rend_plan_glyph(&fb, FONT_STYLE_EMOJI, true, cps, 1,
                    14, 24, 2, 255, 255, 255, &p);
    // Emoji square clamp pulls avail_w down to avail_h=24; cache_w /
    // cache_h track avail without further reduction.
    ASSERT_EQ(p.avail_w, 24);
    ASSERT_EQ(p.avail_h, 24);
    ASSERT_EQ(p.cache_w, 24);
    ASSERT_EQ(p.cache_h, 24);
}

static void test_plan_glyph_box_matches_cell(void)
{
    // A plain 1-cell letter hands every style the whole cell box and asks
    // for nothing special.
    test_font_reset();
    test_font_set_loaded_styles(1u << FONT_STYLE_NORMAL);
    FontBackend fb = make_test_font_backend();
    uint32_t cps[] = { TEST_LATIN_A };
    RendGlyphPlan p = { 0 };
    rend_plan_glyph(&fb, FONT_STYLE_NORMAL, false, cps, 1,
                    11, 21, 1, 255, 255, 255, &p);
    ASSERT_FALSE(p.symbol_cell);
    ASSERT_FALSE(p.height_only_fit);
    for (int s = 0; s < FONT_STYLE_COUNT; s++) {
        int w = 0, h = 0;
        bool hof = true;
        ASSERT_TRUE(test_font_get_box((FontStyle)s, &w, &h, &hof));
        ASSERT_EQ(w, 11);
        ASSERT_EQ(h, 21);
        ASSERT_FALSE(hof);
    }
    test_font_reset();
}

static void test_plan_glyph_box_wide_fallback_keeps_width_fit(void)
{
    // Wide (2-cell) fallback text keeps the width-fit policy: the box is
    // twice the cell width and height_only_fit stays off, so a CJK glyph too
    // wide for its slot is still scaled to fit.
    test_font_reset();
    test_font_set_loaded_styles(1u << FONT_STYLE_NORMAL);
    FontBackend fb = make_test_font_backend();
    uint32_t cps[] = { 0x4E00 }; // 一
    RendGlyphPlan p = { 0 };
    rend_plan_glyph(&fb, FONT_STYLE_NORMAL, false, cps, 1,
                    11, 21, 2, 255, 255, 255, &p);
    ASSERT_FALSE(p.symbol_cell);
    ASSERT_FALSE(p.height_only_fit);
    int w = 0, h = 0;
    bool hof = true;
    ASSERT_TRUE(test_font_get_box(FONT_STYLE_FALLBACK, &w, &h, &hof));
    ASSERT_EQ(w, 22);
    ASSERT_EQ(h, 21);
    ASSERT_FALSE(hof);
    test_font_reset();
}

static void test_plan_glyph_box_symbol_class_height_only(void)
{
    // ❖ U+2756 is Geometric Shapes: symbol-class, so the rasterizer is told
    // to allow horizontal overhang and scale only on vertical overflow.
    test_font_reset();
    test_font_set_loaded_styles(1u << FONT_STYLE_NORMAL);
    FontBackend fb = make_test_font_backend();
    uint32_t cps[] = { 0x2756 };
    RendGlyphPlan p = { 0 };
    rend_plan_glyph(&fb, FONT_STYLE_NORMAL, false, cps, 1,
                    11, 21, 1, 255, 255, 255, &p);
    ASSERT_TRUE(p.symbol_cell);
    ASSERT_TRUE(p.height_only_fit);
    ASSERT_TRUE(p.center_horizontally);
    int w = 0, h = 0;
    bool hof = false;
    ASSERT_TRUE(test_font_get_box(FONT_STYLE_FALLBACK, &w, &h, &hof));
    ASSERT_EQ(w, 11);
    ASSERT_EQ(h, 21);
    ASSERT_TRUE(hof);
    test_font_reset();
}

static void test_plan_glyph_box_dingbat_is_symbol_class(void)
{
    // ✶ U+2736 is Dingbats, which reaches the symbol class through the emoji
    // presentation band (U+2600–27BF), so it gets height-only fitting like
    // the Geometric Shapes glyphs.
    test_font_reset();
    test_font_set_loaded_styles(1u << FONT_STYLE_NORMAL);
    FontBackend fb = make_test_font_backend();
    uint32_t cps[] = { 0x2736 };
    RendGlyphPlan p = { 0 };
    rend_plan_glyph(&fb, FONT_STYLE_NORMAL, false, cps, 1,
                    11, 21, 1, 255, 255, 255, &p);
    ASSERT_TRUE(p.symbol_cell);
    ASSERT_TRUE(p.height_only_fit);
    test_font_reset();
}

static void test_plan_glyph_box_math_operator_keeps_width_fit(void)
{
    // ∀ U+2200 (Mathematical Operators) is not symbol-class: only the bands
    // in rend_is_symbol_cell_cp qualify, so ordinary fallback text keeps the
    // width-fit policy.
    test_font_reset();
    test_font_set_loaded_styles(1u << FONT_STYLE_NORMAL);
    FontBackend fb = make_test_font_backend();
    uint32_t cps[] = { 0x2200 };
    RendGlyphPlan p = { 0 };
    rend_plan_glyph(&fb, FONT_STYLE_NORMAL, false, cps, 1,
                    11, 21, 1, 255, 255, 255, &p);
    ASSERT_FALSE(p.symbol_cell);
    ASSERT_FALSE(p.height_only_fit);
    ASSERT_FALSE(p.center_horizontally);
    int w = 0, h = 0;
    bool hof = true;
    ASSERT_TRUE(test_font_get_box(FONT_STYLE_FALLBACK, &w, &h, &hof));
    ASSERT_FALSE(hof);
    test_font_reset();
}

/* Build a shaped run from parallel arrays. */
static ShapedGlyphs make_run(const uint32_t *ids, const int *advances, int n)
{
    ShapedGlyphs run;
    memset(&run, 0, sizeof(run));
    run.num_glyphs = n;
    run.glyph_ids = (uint32_t *)ids;
    run.x_advances = (int *)advances;
    return run;
}

/* A two-component run the font has no ligature for (🐦‍🟥 in a font that
 * composes neither) must spread its glyphs across the cluster's two cells
 * instead of piling them on one spot. Equal advances → one cell each. */
static void test_layout_shaped_run_two_components(void)
{
    uint32_t ids[3] = { 506, 1, 2280 };
    int advances[3] = { 1275, 0, 1275 };
    ShapedGlyphs run = make_run(ids, advances, 3);

    RendRunGlyphSlot slots[8];
    int n = rend_layout_shaped_run(&run, 20, 10, 2, slots, 8);

    ASSERT_EQ(n, 2);
    /* The zero-advance ZWJ placeholder (gid 1) gets no slot; the two real
     * components land in the first and second cell. */
    ASSERT_EQ(slots[0].index, 0);
    ASSERT_EQ(slots[0].x, 0);
    ASSERT_EQ(slots[0].slot_cells, 1);
    ASSERT_EQ(slots[1].index, 2);
    ASSERT_EQ(slots[1].x, 10);
    ASSERT_EQ(slots[1].slot_cells, 1);
}

/* A composed run (one glyph) needs no distribution — the caller keeps its
 * single-glyph placement. */
static void test_layout_shaped_run_single_glyph(void)
{
    uint32_t ids[1] = { 508 };
    int advances[1] = { 1275 };
    ShapedGlyphs run = make_run(ids, advances, 1);

    RendRunGlyphSlot slots[8];
    ASSERT_EQ(rend_layout_shaped_run(&run, 20, 10, 2, slots, 8), 1);
    ASSERT_EQ(slots[0].x, 0);
}

/* Unequal advances get advance-proportional origins and budgets. */
static void test_layout_shaped_run_proportional(void)
{
    uint32_t ids[2] = { 10, 20 };
    int advances[2] = { 300, 100 };
    ShapedGlyphs run = make_run(ids, advances, 2);

    RendRunGlyphSlot slots[8];
    int n = rend_layout_shaped_run(&run, 20, 10, 2, slots, 8);

    ASSERT_EQ(n, 2);
    ASSERT_EQ(slots[0].x, 0);          /* 20 * 0 / 400 */
    ASSERT_EQ(slots[1].x, 15);         /* 20 * 300 / 400 */
    ASSERT_EQ(slots[0].slot_cells, 2); /* 15px slot → 2 cells */
    ASSERT_EQ(slots[1].slot_cells, 1);
}

/* A three-glyph run in a two-cell cluster clamps every slot to the cluster's
 * own budget — the run must not claim a third cell it doesn't occupy. */
static void test_layout_shaped_run_clamps_to_cluster_cells(void)
{
    uint32_t ids[3] = { 1, 2, 3 };
    int advances[3] = { 100, 100, 100 };
    ShapedGlyphs run = make_run(ids, advances, 3);

    RendRunGlyphSlot slots[8];
    int n = rend_layout_shaped_run(&run, 20, 10, 2, slots, 8);

    ASSERT_EQ(n, 3);
    for (int i = 0; i < n; i++)
        ASSERT_TRUE(slots[i].slot_cells <= 2);
}

/* Nothing drawable (all notdef, or no advance at all) → no slots, so the
 * caller falls back to its own placement instead of drawing nothing. */
static void test_layout_shaped_run_nothing_drawable(void)
{
    uint32_t ids[2] = { 0, 0 };
    int advances[2] = { 100, 100 };
    ShapedGlyphs run = make_run(ids, advances, 2);

    RendRunGlyphSlot slots[8];
    ASSERT_EQ(rend_layout_shaped_run(&run, 20, 10, 2, slots, 8), 0);

    uint32_t ids2[2] = { 5, 6 };
    int advances2[2] = { 0, 0 };
    ShapedGlyphs run2 = make_run(ids2, advances2, 2);
    ASSERT_EQ(rend_layout_shaped_run(&run2, 20, 10, 2, slots, 8), 0);
}

static void test_content_scale_changed(void)
{
    // A window moving from a 1x display to a 2x one.
    ASSERT_TRUE(rend_content_scale_changed(1.0f, 2.0f));
    ASSERT_TRUE(rend_content_scale_changed(2.0f, 1.0f));
    // A compositor scale that moves by a whole step.
    ASSERT_TRUE(rend_content_scale_changed(1.0f, 1.5f));
    // The user's --dpi-scale folds in: 1x compositor with a 2x user scale
    // is the same content scale as a 2x compositor with no user scale.
    ASSERT_TRUE(rend_content_scale_changed(2.0f, 1.0f));
}
static void test_content_scale_unchanged(void)
{
    ASSERT_FALSE(rend_content_scale_changed(1.0f, 1.0f));
    ASSERT_FALSE(rend_content_scale_changed(2.0f, 2.0f));
    // Compositor jitter: a hair below the epsilon is not a change.
    ASSERT_FALSE(rend_content_scale_changed(1.0f, 1.001f));
    ASSERT_FALSE(rend_content_scale_changed(2.0f, 2.0f - REND_CONTENT_SCALE_EPSILON / 2.0f));
}

/* The fallback route cache: a codepoint's covering font and its glyph id
 * are resolved once and memoised for the life of the fallback state. */

static void test_route_resolved_once_per_codepoint(void)
{
    test_resolve_reset();
    test_font_reset();
    test_resolve_add_route(0x1234, "/fonts/a.ttf");
    test_font_set_glyph(0x1234, 77);

    FontBackend fb = make_test_font_backend();
    FontResolveBackend resolve = { 0 };
    FontOptions opts = { 0 };
    RendFallbackState *st = calloc(1, sizeof(*st));
    rend_fallback_init(st);

    RendRoute r1 = rend_route_get(st, &fb, &resolve, 0x1234, false, false, 12.0f, &opts, 10);
    RendRoute r2 = rend_route_get(st, &fb, &resolve, 0x1234, false, false, 12.0f, &opts, 10);

    // The resolver is consulted once; the second call is served from the
    // route table.
    ASSERT_EQ(test_resolve_query_count(), 1);
    ASSERT_NOT_NULL(r1.identity);
    ASSERT_TRUE(r1.identity == r2.identity);
    ASSERT_EQ(r1.glyph_id, 77);
    ASSERT_EQ(r2.glyph_id, 77);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_route_negative_entry_cached(void)
{
    test_resolve_reset();
    test_font_reset();

    FontBackend fb = make_test_font_backend();
    FontResolveBackend resolve = { 0 };
    FontOptions opts = { 0 };
    RendFallbackState *st = calloc(1, sizeof(*st));
    rend_fallback_init(st);

    // No font covers this codepoint — the negative answer is memoised too.
    RendRoute r1 = rend_route_get(st, &fb, &resolve, 0x9999, false, false, 12.0f, &opts, 10);
    RendRoute r2 = rend_route_get(st, &fb, &resolve, 0x9999, false, false, 12.0f, &opts, 10);

    ASSERT_EQ(test_resolve_query_count(), 1);
    ASSERT_NULL(r1.identity);
    ASSERT_EQ(r1.glyph_id, 0);
    ASSERT_NULL(r2.identity);
    ASSERT_EQ(r2.glyph_id, 0);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_route_survives_face_eviction(void)
{
    test_resolve_reset();
    test_font_reset();

    // More distinct paths than the pool holds, so the oldest face is
    // evicted while the routes live on.
    const int n = REND_MAX_LOADED_FALLBACKS + 1;
    uint32_t cps[REND_MAX_LOADED_FALLBACKS + 1];
    for (int i = 0; i < n; i++) {
        cps[i] = 0x2000 + i;
        char path[64];
        snprintf(path, sizeof(path), "/fonts/f%d.ttf", i);
        test_resolve_add_route(cps[i], path);
        test_font_set_glyph(cps[i], (uint32_t)(100 + i));
    }

    FontBackend fb = make_test_font_backend();
    FontResolveBackend resolve = { 0 };
    FontOptions opts = { 0 };
    RendFallbackState *st = calloc(1, sizeof(*st));
    rend_fallback_init(st);

    RendRoute first[REND_MAX_LOADED_FALLBACKS + 1];
    for (int i = 0; i < n; i++)
        first[i] = rend_route_get(st, &fb, &resolve, cps[i], false, false, 12.0f, &opts, 10);

    for (int i = 0; i < n; i++) {
        RendRoute again =
            rend_route_get(st, &fb, &resolve, cps[i], false, false, 12.0f, &opts, 10);
        ASSERT_EQ(test_resolve_query_count(), n);
        ASSERT_TRUE(first[i].identity != NULL);
        ASSERT_TRUE(first[i].identity == again.identity);
        ASSERT_EQ(first[i].glyph_id, again.glyph_id);
        ASSERT_EQ(again.glyph_id, (uint32_t)(100 + i));
    }

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_route_dies_with_state(void)
{
    test_resolve_reset();
    test_font_reset();
    test_resolve_add_route(0x1234, "/fonts/a.ttf");
    test_font_set_glyph(0x1234, 77);

    FontBackend fb = make_test_font_backend();
    FontResolveBackend resolve = { 0 };
    FontOptions opts = { 0 };
    RendFallbackState *st = calloc(1, sizeof(*st));
    rend_fallback_init(st);

    RendRoute r1 = rend_route_get(st, &fb, &resolve, 0x1234, false, false, 12.0f, &opts, 10);
    ASSERT_NOT_NULL(r1.identity);
    ASSERT_EQ(r1.glyph_id, 77);

    // The route cache lives inside the fallback state, so a fresh state
    // asks the resolver again and resolves the codepoint from scratch.
    rend_fallback_destroy(st, &fb);
    rend_fallback_init(st);
    RendRoute r2 = rend_route_get(st, &fb, &resolve, 0x1234, false, false, 12.0f, &opts, 10);
    ASSERT_EQ(test_resolve_query_count(), 2);
    ASSERT_NOT_NULL(r2.identity);
    ASSERT_EQ(r2.glyph_id, 77);

    // The fresh state owns its own identity records: two live records never
    // share an address.
    test_resolve_add_route(0x5678, "/fonts/b.ttf");
    test_font_set_glyph(0x5678, 88);
    RendRoute r3 = rend_route_get(st, &fb, &resolve, 0x5678, false, false, 12.0f, &opts, 10);
    ASSERT_NOT_NULL(r3.identity);
    ASSERT_TRUE(r2.identity != r3.identity);
    ASSERT_EQ(r3.glyph_id, 88);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_notdef_count_all_zero(void)
{
    uint32_t ids[3] = { 10, 20, 30 };
    ShapedGlyphs run = make_run(ids, NULL, 3);
    ASSERT_EQ(rend_shaped_notdef_count(&run), 0);
}

static void test_notdef_count_mixed(void)
{
    uint32_t ids[4] = { 10, 0, 0, 30 };
    ShapedGlyphs run = make_run(ids, NULL, 4);
    ASSERT_EQ(rend_shaped_notdef_count(&run), 2);
}

static void test_notdef_count_none(void)
{
    uint32_t ids[2] = { 0, 0 };
    ShapedGlyphs run = make_run(ids, NULL, 2);
    ASSERT_EQ(rend_shaped_notdef_count(&run), 2);
}

static void test_notdef_count_null(void)
{
    ASSERT_EQ(rend_shaped_notdef_count(NULL), 0);
    ASSERT_EQ(rend_shaped_drawable_count(NULL), 0);
}

static void test_drawable_count(void)
{
    uint32_t ids[4] = { 10, 0, 20, 0 };
    ShapedGlyphs run = make_run(ids, NULL, 4);
    ASSERT_EQ(rend_shaped_drawable_count(&run), 2);
    uint32_t zeros[2] = { 0, 0 };
    ShapedGlyphs empty = make_run(zeros, NULL, 2);
    ASSERT_EQ(rend_shaped_drawable_count(&empty), 0);
}

/* Cluster route tests. Thai base+mark fixtures: U+0E27 (ว) + U+0E31 (ั). */
#define THAI_BASE ((uint32_t)0x0E27)
#define THAI_MARK ((uint32_t)0x0E31)

static void cluster_setup(FontBackend *fb, RendFallbackState *st,
                          FontResolveBackend *resolve)
{
    test_resolve_reset();
    test_font_reset();
    test_font_set_loaded_styles((1u << FONT_STYLE_NORMAL) |
                                (1u << FONT_STYLE_BOLD) |
                                (1u << FONT_STYLE_ITALIC) |
                                (1u << FONT_STYLE_BOLD_ITALIC));
    *fb = make_test_font_backend();
    memset(resolve, 0, sizeof(*resolve));
    rend_fallback_init(st);
}

static void test_cluster_styled_covers(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_BASE, 10);
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_MARK, 11);

    uint32_t cps[] = { THAI_BASE, THAI_MARK };
    RendCellStyle cs = { FONT_STYLE_NORMAL, false };
    const RendClusterRoute *route =
        rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);

    ASSERT_NOT_NULL(route);
    ASSERT_EQ(route->style, FONT_STYLE_NORMAL);
    ASSERT_NULL(route->identity);
    ASSERT_EQ(route->num_glyphs, 2);
    ASSERT_EQ(route->glyph_ids[0], 10);
    ASSERT_EQ(route->glyph_ids[1], 11);
    ASSERT_EQ(test_shape_count(), 1);
    ASSERT_EQ(test_resolve_query_count(), 0);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_falls_to_normal(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    // The bold face covers nothing; the NORMAL face covers the cluster.
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_BASE, 10);
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_MARK, 11);

    uint32_t cps[] = { THAI_BASE, THAI_MARK };
    RendCellStyle cs = { FONT_STYLE_BOLD, false };
    const RendClusterRoute *route =
        rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);

    ASSERT_NOT_NULL(route);
    ASSERT_EQ(route->style, FONT_STYLE_NORMAL);
    ASSERT_NULL(route->identity);
    ASSERT_EQ(route->num_glyphs, 2);
    ASSERT_EQ(route->glyph_ids[0], 10);
    ASSERT_EQ(test_shape_count(), 2);
    ASSERT_EQ(test_resolve_query_count(), 0);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_falls_to_fontconfig(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    // Styled and NORMAL are all-.notdef; only the fontconfig face covers.
    test_resolve_add_route(THAI_BASE, "/fonts/thai.ttf");
    test_resolve_add_route(THAI_MARK, "/fonts/thai.ttf");

    FontOptions opts = { 0 };
    RendRoute pre = rend_route_get(st, &fb, &resolve, THAI_BASE, true, false, 12.0f,
                                   &opts, 10);
    ASSERT_NOT_NULL(pre.identity);
    ASSERT_TRUE(pre.identity->bold);
    void *fallback_face = fb.font_data[FONT_STYLE_FALLBACK];
    ASSERT_NOT_NULL(fallback_face);
    test_font_set_face_glyph(fallback_face, THAI_BASE, 21);
    test_font_set_face_glyph(fallback_face, THAI_MARK, 22);

    uint32_t cps[] = { THAI_BASE, THAI_MARK };
    RendCellStyle cs = { FONT_STYLE_BOLD, false };
    const RendClusterRoute *route =
        rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);

    ASSERT_NOT_NULL(route);
    ASSERT_EQ(route->style, FONT_STYLE_FALLBACK);
    ASSERT_NOT_NULL(route->identity);
    ASSERT_TRUE(route->identity == pre.identity);
    ASSERT_EQ(route->num_glyphs, 2);
    ASSERT_EQ(route->glyph_ids[0], 21);
    ASSERT_EQ(route->glyph_ids[1], 22);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_partial_prefers_full_cover(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    // NORMAL covers the base only; the fallback covers the whole cluster.
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_BASE, 10);
    test_resolve_add_route(THAI_BASE, "/fonts/thai.ttf");
    test_resolve_add_route(THAI_MARK, "/fonts/thai.ttf");

    FontOptions opts = { 0 };
    rend_route_get(st, &fb, &resolve, THAI_BASE, false, false, 12.0f, &opts, 10);
    void *fallback_face = fb.font_data[FONT_STYLE_FALLBACK];
    test_font_set_face_glyph(fallback_face, THAI_BASE, 21);
    test_font_set_face_glyph(fallback_face, THAI_MARK, 22);

    uint32_t cps[] = { THAI_BASE, THAI_MARK };
    RendCellStyle cs = { FONT_STYLE_NORMAL, false };
    const RendClusterRoute *route =
        rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);

    ASSERT_NOT_NULL(route);
    ASSERT_EQ(route->style, FONT_STYLE_FALLBACK);
    ASSERT_EQ(route->num_glyphs, 2);
    ASSERT_EQ(route->glyph_ids[0], 21);
    ASSERT_EQ(route->glyph_ids[1], 22);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_best_effort(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    // No face covers both: NORMAL draws the base, the fallback the mark.
    // Both draw one glyph; the earliest in the chain (NORMAL) wins.
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_BASE, 10);
    test_resolve_add_route(THAI_BASE, "/fonts/thai.ttf");
    test_resolve_add_route(THAI_MARK, "/fonts/thai.ttf");

    FontOptions opts = { 0 };
    rend_route_get(st, &fb, &resolve, THAI_MARK, false, false, 12.0f, &opts, 10);
    void *fallback_face = fb.font_data[FONT_STYLE_FALLBACK];
    test_font_set_face_glyph(fallback_face, THAI_MARK, 22);

    uint32_t cps[] = { THAI_BASE, THAI_MARK };
    RendCellStyle cs = { FONT_STYLE_NORMAL, false };
    const RendClusterRoute *route =
        rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);

    ASSERT_NOT_NULL(route);
    ASSERT_EQ(route->style, FONT_STYLE_NORMAL);
    ASSERT_EQ(route->num_glyphs, 2);
    ASSERT_EQ(route->glyph_ids[0], 10);
    ASSERT_EQ(route->glyph_ids[1], 0);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_nothing_drawable(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    uint32_t cps[] = { THAI_BASE, THAI_MARK };
    RendCellStyle cs = { FONT_STYLE_NORMAL, false };
    const RendClusterRoute *route =
        rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);

    ASSERT_NOT_NULL(route);
    ASSERT_EQ(route->num_glyphs, 0);
    ASSERT_NULL(route->identity);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_memoised(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_BASE, 10);
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_MARK, 11);

    uint32_t cps[] = { THAI_BASE, THAI_MARK };
    RendCellStyle cs = { FONT_STYLE_NORMAL, false };
    const RendClusterRoute *r1 =
        rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);
    int shapes = test_shape_count();
    int queries = test_resolve_query_count();
    const RendClusterRoute *r2 =
        rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);

    ASSERT_TRUE(r1 == r2);
    ASSERT_EQ(test_shape_count(), shapes);
    ASSERT_EQ(test_resolve_query_count(), queries);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_key_includes_style(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_BASE, 10);
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_MARK, 11);
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_BOLD], THAI_BASE, 30);
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_BOLD], THAI_MARK, 31);

    uint32_t cps[] = { THAI_BASE, THAI_MARK };
    RendCellStyle normal = { FONT_STYLE_NORMAL, false };
    RendCellStyle bold = { FONT_STYLE_BOLD, false };
    const RendClusterRoute *r1 =
        rend_cluster_route(st, &fb, &resolve, cps, 2, normal, 12.0f, NULL, 10);
    const RendClusterRoute *r2 =
        rend_cluster_route(st, &fb, &resolve, cps, 2, bold, 12.0f, NULL, 10);

    ASSERT_TRUE(r1 != r2);
    ASSERT_EQ(r1->glyph_ids[0], 10);
    ASSERT_EQ(r2->glyph_ids[0], 30);
    ASSERT_EQ(r2->glyph_ids[1], 31);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_over_capacity(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    void *normal_face = fb.font_data[FONT_STYLE_NORMAL];
    int total = REND_CLUSTER_STORE_LIMIT + 100;
    for (int i = 0; i < total; i++) {
        uint32_t base = 0x10000 + (uint32_t)i;
        test_font_set_face_glyph(normal_face, base, 10);
        test_font_set_face_glyph(normal_face, THAI_MARK, 11);
        uint32_t cps[] = { base, THAI_MARK };
        RendCellStyle cs = { FONT_STYLE_NORMAL, false };
        const RendClusterRoute *route =
            rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);
        ASSERT_NOT_NULL(route);
        ASSERT_EQ(route->num_glyphs, 2);
        ASSERT_EQ(route->glyph_ids[0], 10);
    }
    ASSERT_EQ(st->cluster_count, REND_CLUSTER_STORE_LIMIT);

    // Past the limit, resolve still works (via the scratch ring) without
    // growing the table.
    uint32_t extra[] = { 0x1FFFF, THAI_MARK };
    RendCellStyle cs = { FONT_STYLE_NORMAL, false };
    test_font_set_face_glyph(normal_face, 0x1FFFF, 10);
    const RendClusterRoute *route =
        rend_cluster_route(st, &fb, &resolve, extra, 2, cs, 12.0f, NULL, 10);
    ASSERT_NOT_NULL(route);
    ASSERT_EQ(route->num_glyphs, 2);
    ASSERT_EQ(route->glyph_ids[0], 10);
    ASSERT_EQ(st->cluster_count, REND_CLUSTER_STORE_LIMIT);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_survives_face_eviction(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    // More distinct fallback paths than the pool holds, so faces are
    // evicted while the cluster routes live on.
    const int n = REND_MAX_LOADED_FALLBACKS + 1;
    RendFallbackIdentity *identities[REND_MAX_LOADED_FALLBACKS + 1];
    void *faces[REND_MAX_LOADED_FALLBACKS + 1];
    uint32_t bases[REND_MAX_LOADED_FALLBACKS + 1];
    FontOptions opts = { 0 };
    for (int i = 0; i < n; i++) {
        bases[i] = 0x3000 + (uint32_t)i;
        char path[64];
        snprintf(path, sizeof(path), "/fonts/f%d.ttf", i);
        test_resolve_add_route(bases[i], path);
        RendRoute pre = rend_route_get(st, &fb, &resolve, bases[i], false, false, 12.0f,
                                       &opts, 10);
        ASSERT_NOT_NULL(pre.identity);
        identities[i] = pre.identity;
        faces[i] = fb.font_data[FONT_STYLE_FALLBACK];
        test_font_set_face_glyph(faces[i], bases[i], (uint32_t)(100 + i));
    }

    RendCellStyle cs = { FONT_STYLE_NORMAL, false };
    for (int i = 0; i < n; i++) {
        uint32_t cps[] = { bases[i], bases[i] };
        const RendClusterRoute *route =
            rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);
        ASSERT_NOT_NULL(route);
        ASSERT_EQ(route->style, FONT_STYLE_FALLBACK);
        ASSERT_TRUE(route->identity == identities[i]);
        ASSERT_EQ(route->num_glyphs, 2);
        ASSERT_EQ(route->glyph_ids[0], (uint32_t)(100 + i));
        ASSERT_EQ(route->glyph_ids[1], (uint32_t)(100 + i));
    }

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_dies_with_state(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_BASE, 10);
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_MARK, 11);

    uint32_t cps[] = { THAI_BASE, THAI_MARK };
    RendCellStyle cs = { FONT_STYLE_NORMAL, false };
    const RendClusterRoute *r1 =
        rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);
    ASSERT_NOT_NULL(r1);
    int shapes = test_shape_count();

    rend_fallback_destroy(st, &fb);
    rend_fallback_init(st);
    const RendClusterRoute *r2 =
        rend_cluster_route(st, &fb, &resolve, cps, 2, cs, 12.0f, NULL, 10);
    ASSERT_NOT_NULL(r2);
    ASSERT_TRUE(test_shape_count() > shapes);
    ASSERT_EQ(r2->glyph_ids[0], 10);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_cluster_zwj_not_notdef(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    // A joiner between base and mark: the stub shapes it to a non-zero
    // invisible glyph, so the cluster still counts as covered by NORMAL.
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_BASE, 10);
    test_font_set_face_glyph(fb.font_data[FONT_STYLE_NORMAL], THAI_MARK, 11);

    uint32_t cps[] = { THAI_BASE, 0x200D, THAI_MARK };
    RendCellStyle cs = { FONT_STYLE_NORMAL, false };
    const RendClusterRoute *route =
        rend_cluster_route(st, &fb, &resolve, cps, 3, cs, 12.0f, NULL, 10);

    ASSERT_NOT_NULL(route);
    ASSERT_EQ(route->style, FONT_STYLE_NORMAL);
    ASSERT_EQ(route->num_glyphs, 3);
    ASSERT_TRUE(route->glyph_ids[1] != 0);
    ASSERT_EQ(test_resolve_query_count(), 0);

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_fallback_variant_identities_distinct(void)
{
    RendFallbackState *st = calloc(1, sizeof(*st));
    rend_fallback_init(st);

    void *regular = rend_fallback_key(st, "/fonts/a.ttf", false, false);
    void *bold = rend_fallback_key(st, "/fonts/a.ttf", true, false);
    void *italic = rend_fallback_key(st, "/fonts/a.ttf", false, true);
    void *bold_italic = rend_fallback_key(st, "/fonts/a.ttf", true, true);
    ASSERT_NOT_NULL(regular);
    ASSERT_NOT_NULL(bold);
    ASSERT_NOT_NULL(italic);
    ASSERT_NOT_NULL(bold_italic);
    ASSERT_TRUE(regular != bold);
    ASSERT_TRUE(regular != italic);
    ASSERT_TRUE(bold != bold_italic);
    ASSERT_TRUE(rend_fallback_key(st, "/fonts/a.ttf", true, false) == bold);
    ASSERT_TRUE(rend_fallback_key(st, "/fonts/a.ttf", false, false) == regular);

    FontBackend font;
    memset(&font, 0, sizeof(font));
    rend_fallback_destroy(st, &font);
    free(st);
}

static void test_fallback_emphasis_applied_on_every_load(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    test_resolve_add_route(THAI_BASE, "/fonts/solo.ttf");
    FontOptions opts = { 0 };
    RendRoute r = rend_route_get(st, &fb, &resolve, THAI_BASE, true, false,
                                 12.0f, &opts, 10);
    ASSERT_NOT_NULL(r.identity);
    int calls = test_emphasis_call_count();
    ASSERT_TRUE(calls >= 1);
    ASSERT_TRUE(test_emphasis_applied());

    // Evict the solo face by loading more paths than the pool holds, then
    // load it again: emphasis must be applied to the fresh load too.
    for (int i = 0; i < REND_MAX_LOADED_FALLBACKS + 2; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/fonts/evict-%d.ttf", i);
        void *key = rend_fallback_key(st, path, false, false);
        ASSERT_NOT_NULL(key);
        ASSERT_TRUE(rend_fallback_ensure(st, &fb,
                                         (RendFallbackIdentity *)key, 12.0f,
                                         &opts, 10));
    }
    int before_reload = test_emphasis_call_count();
    ASSERT_TRUE(rend_fallback_ensure(st, &fb, r.identity, 12.0f, &opts, 10));
    ASSERT_TRUE(test_emphasis_call_count() > before_reload);
    ASSERT_TRUE(test_emphasis_applied());

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

static void test_color_fallback_not_synthesised(void)
{
    FontBackend fb;
    RendFallbackState *st = calloc(1, sizeof(*st));
    FontResolveBackend resolve;
    cluster_setup(&fb, st, &resolve);

    test_resolve_add_route(THAI_BASE, "/fonts/color.ttf");
    FontOptions opts = { 0 };
    RendRoute r = rend_route_get(st, &fb, &resolve, THAI_BASE, true, false,
                                 12.0f, &opts, 10);
    ASSERT_NOT_NULL(r.identity);

    // The face that was just loaded is a color face: emphasis on it must
    // be refused by the backend.
    void *face = fb.font_data[FONT_STYLE_FALLBACK];
    ASSERT_NOT_NULL(face);
    test_font_set_face_color(face, true);
    int before = test_emphasis_call_count();
    ASSERT_TRUE(rend_fallback_ensure(st, &fb, r.identity, 12.0f, &opts, 10));
    ASSERT_TRUE(test_emphasis_call_count() > before);
    ASSERT_FALSE(test_emphasis_applied());

    rend_fallback_destroy(st, &fb);
    free(st);
    test_font_reset();
    test_resolve_reset();
}

/* Block fills the cell box; underline is a bottom band and bar a left
 * column, each 1/8 of the cell dimension with a 2 px floor. */
static void test_cursor_shape_rect(void)
{
    RendCursorRect r = rend_cursor_shape_rect(CURSOR_SHAPE_BLOCK, 20, 40);
    ASSERT_EQ(r.x, 0);
    ASSERT_EQ(r.y, 0);
    ASSERT_EQ(r.w, 20);
    ASSERT_EQ(r.h, 40);

    r = rend_cursor_shape_rect(CURSOR_SHAPE_UNDERLINE, 20, 40);
    ASSERT_EQ(r.x, 0);
    ASSERT_EQ(r.h, 5); /* 40/8 */
    ASSERT_EQ(r.y, 35);
    ASSERT_EQ(r.w, 20);

    /* Small cells keep the 2 px floor. */
    r = rend_cursor_shape_rect(CURSOR_SHAPE_UNDERLINE, 10, 12);
    ASSERT_EQ(r.h, 2);
    ASSERT_EQ(r.y, 10);

    r = rend_cursor_shape_rect(CURSOR_SHAPE_BAR, 20, 40);
    ASSERT_EQ(r.x, 0);
    ASSERT_EQ(r.y, 0);
    ASSERT_EQ(r.w, 2); /* 20/8, floor */
    ASSERT_EQ(r.h, 40);

    r = rend_cursor_shape_rect(CURSOR_SHAPE_BAR, 30, 40);
    ASSERT_EQ(r.w, 3); /* 30/8 */
}

int main(int argc, char *argv[])
{
    test_parse_args(argc, argv);

    RUN_TEST(test_nf_translate_known_mappings);
    RUN_TEST(test_nf_translate_outside_range_unchanged);
    RUN_TEST(test_nf_translate_unmapped_in_range_unchanged);
    RUN_TEST(test_srgb_roundtrip);
    RUN_TEST(test_srgb_linear_monotonic);
    RUN_TEST(test_display_row_to_unified_no_scroll);
    RUN_TEST(test_display_row_to_unified_with_scrollback);
    RUN_TEST(test_live_row_to_display_row_no_scroll);
    RUN_TEST(test_live_row_to_display_row_partial_scroll);
    RUN_TEST(test_live_row_to_display_row_scrolled_out);
    RUN_TEST(test_scroll_clamp_after_scrollback_purge);
    RUN_TEST(test_clamp_pixel_to_viewport);
    RUN_TEST(test_grid_damage_rows_full_screen);
    RUN_TEST(test_grid_damage_rows_partial);
    RUN_TEST(test_grid_damage_rows_off_screen);
    RUN_TEST(test_grid_redraw_ranges_middle);
    RUN_TEST(test_grid_redraw_ranges_first_row);
    RUN_TEST(test_grid_redraw_ranges_last_row);
    RUN_TEST(test_grid_redraw_ranges_all_rows);
    RUN_TEST(test_grid_redraw_ranges_empty);
    RUN_TEST(test_grid_redraw_ranges_one_row_display);
    RUN_TEST(test_downscale_output_fits_cell_box);
    RUN_TEST(test_shrink_factors_small_box);
    RUN_TEST(test_shrink_factors_near_match);
    RUN_TEST(test_shrink_factors_independent_axes);
    RUN_TEST(test_shrink_factors_degenerate);
    RUN_TEST(test_rgba_downscale_box_average);
    RUN_TEST(test_rgba_downscale_identity);
    RUN_TEST(test_rgba_downscale_stride_region);
    RUN_TEST(test_rgba_downscale_drops_partial_block);
    RUN_TEST(test_rgba_downscale_premultiplied_alpha);
    RUN_TEST(test_rgba_downscale_linear_light);
    RUN_TEST(test_linearize_rgba64_roundtrip);
    RUN_TEST(test_linear_upload_lut_matches_rgba16f);
    RUN_TEST(test_apply_glyph_layout_passthrough);
    RUN_TEST(test_apply_glyph_layout_center_only);
    RUN_TEST(test_apply_glyph_layout_downscale_centered);
    RUN_TEST(test_layout_shaped_run_two_components);
    RUN_TEST(test_layout_shaped_run_single_glyph);
    RUN_TEST(test_layout_shaped_run_proportional);
    RUN_TEST(test_layout_shaped_run_clamps_to_cluster_cells);
    RUN_TEST(test_layout_shaped_run_nothing_drawable);
    RUN_TEST(test_resolve_cell_style_normal_default);
    RUN_TEST(test_resolve_cell_style_bold_italic_cascade);
    RUN_TEST(test_resolve_cell_style_bold_loads_when_only_bold_present);
    RUN_TEST(test_resolve_cell_style_emoji_overrides_bold);
    RUN_TEST(test_resolve_cell_style_emoji_falls_back_when_glyph_missing);
    RUN_TEST(test_plan_glyph_sets_emoji_flags);
    RUN_TEST(test_plan_glyph_emoji_square_clamps_avail);
    RUN_TEST(test_plan_glyph_regional_passes_through);
    RUN_TEST(test_plan_glyph_box_matches_cell);
    RUN_TEST(test_plan_glyph_box_wide_fallback_keeps_width_fit);
    RUN_TEST(test_plan_glyph_box_symbol_class_height_only);
    RUN_TEST(test_plan_glyph_box_dingbat_is_symbol_class);
    RUN_TEST(test_plan_glyph_box_math_operator_keeps_width_fit);
    RUN_TEST(test_content_scale_changed);
    RUN_TEST(test_cursor_shape_rect);
    RUN_TEST(test_content_scale_unchanged);
    RUN_TEST(test_route_resolved_once_per_codepoint);
    RUN_TEST(test_route_negative_entry_cached);
    RUN_TEST(test_route_survives_face_eviction);
    RUN_TEST(test_route_dies_with_state);
    RUN_TEST(test_notdef_count_all_zero);
    RUN_TEST(test_notdef_count_mixed);
    RUN_TEST(test_notdef_count_none);
    RUN_TEST(test_notdef_count_null);
    RUN_TEST(test_drawable_count);
    RUN_TEST(test_cluster_styled_covers);
    RUN_TEST(test_cluster_falls_to_normal);
    RUN_TEST(test_cluster_falls_to_fontconfig);
    RUN_TEST(test_cluster_partial_prefers_full_cover);
    RUN_TEST(test_cluster_best_effort);
    RUN_TEST(test_cluster_nothing_drawable);
    RUN_TEST(test_cluster_memoised);
    RUN_TEST(test_cluster_key_includes_style);
    RUN_TEST(test_cluster_over_capacity);
    RUN_TEST(test_cluster_survives_face_eviction);
    RUN_TEST(test_cluster_dies_with_state);
    RUN_TEST(test_cluster_zwj_not_notdef);
    RUN_TEST(test_fallback_variant_identities_distinct);
    RUN_TEST(test_fallback_emphasis_applied_on_every_load);
    RUN_TEST(test_color_fallback_not_synthesised);

    TEST_SUMMARY();
}

// The downscaler contract: result bitmap always fits within (max_w, max_h).
// The +0.5 round can push a stray pixel above the box for awkward source
// ratios; the clamp in rend_common.c keeps it honest so backend placement
// math doesn't have to defend against overflow.
/* -------------------------------------------------------------------------
 * Image minification
 *
 * A GPU sampler minifies with a fixed 2x2 tap, so a large shrink aliases
 * (fine stripes break into moiré). The renderer reduces the crop by integer
 * box factors first and leaves the sampler a sub-2x residual. These lock
 * down the factor choice and the box average itself.
 * ------------------------------------------------------------------------- */

// A 4x shrink from a 800px source leaves the sampler ~1.1x, well inside the
// range where its 2x2 tap does not alias.
static void test_shrink_factors_small_box(void)
{
    int kx = 0, ky = 0;

    rend_pick_shrink_factors(800, 800, 180, 176, &kx, &ky);
    ASSERT_EQ(kx, 4);
    ASSERT_EQ(ky, 5); // 800/176 = 4.5 -> rounds up

    rend_pick_shrink_factors(1000, 1000, 250, 250, &kx, &ky);
    ASSERT_EQ(kx, 4);
    ASSERT_EQ(ky, 4);

    rend_pick_shrink_factors(800, 800, 400, 400, &kx, &ky);
    ASSERT_EQ(kx, 2);
    ASSERT_EQ(ky, 2);
}

// Anything under 2x stays with the sampler — a CPU pass there would only
// soften the image.
static void test_shrink_factors_near_match(void)
{
    int kx = 0, ky = 0;

    rend_pick_shrink_factors(800, 800, 800, 800, &kx, &ky);
    ASSERT_EQ(kx, 1);
    ASSERT_EQ(ky, 1);

    rend_pick_shrink_factors(800, 800, 500, 500, &kx, &ky);
    ASSERT_EQ(kx, 1);
    ASSERT_EQ(ky, 1);

    rend_pick_shrink_factors(800, 800, 401, 401, &kx, &ky);
    ASSERT_EQ(kx, 1);
    ASSERT_EQ(ky, 1);

    rend_pick_shrink_factors(800, 800, 399, 399, &kx, &ky);
    ASSERT_EQ(kx, 2);
    ASSERT_EQ(ky, 2);
}

// A kitty box may be wide and short; each axis gets its own factor.
static void test_shrink_factors_independent_axes(void)
{
    int kx = 0, ky = 0;

    rend_pick_shrink_factors(800, 100, 700, 40, &kx, &ky);
    ASSERT_EQ(kx, 1);
    ASSERT_EQ(ky, 3);

    rend_pick_shrink_factors(100, 800, 40, 700, &kx, &ky);
    ASSERT_EQ(kx, 3);
    ASSERT_EQ(ky, 1);
}

static void test_shrink_factors_degenerate(void)
{
    int kx = 0, ky = 0;

    rend_pick_shrink_factors(100, 100, 0, 0, &kx, &ky);
    ASSERT_EQ(kx, 1);
    ASSERT_EQ(ky, 1);

    rend_pick_shrink_factors(1, 1, 1, 1, &kx, &ky);
    ASSERT_EQ(kx, 1);
    ASSERT_EQ(ky, 1);

    // Missing pointers are allowed.
    rend_pick_shrink_factors(800, 800, 100, 100, NULL, NULL);
}

static void test_rgba_downscale_box_average(void)
{
    // 4x2: a 2x1 horizontal box average per output pixel.
    uint8_t src[4 * 2 * 4];
    static const uint8_t r[8] = { 0, 10, 100, 200, 20, 30, 220, 240 };
    for (int i = 0; i < 8; i++) {
        uint8_t *p = src + i * 4;
        p[0] = r[i];
        p[1] = 100;
        p[2] = 200;
        p[3] = 255;
    }

    int w = 0, h = 0;
    uint8_t *out = rend_downscale_rgba(src, 4, 4, 2, 2, 1, &w, &h);
    ASSERT_NOT_NULL(out);
    ASSERT_EQ(w, 2);
    ASSERT_EQ(h, 2);

    int i = 0;
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 2; x++, i++) {
            ASSERT_EQ(out[i * 4 + 0], (uint8_t)((r[y * 4 + x * 2] +
                                                 r[y * 4 + x * 2 + 1] + 1) /
                                                2));
            ASSERT_EQ(out[i * 4 + 1], 100);
            ASSERT_EQ(out[i * 4 + 2], 200);
            ASSERT_EQ(out[i * 4 + 3], 255);
        }
    }
    free(out);
}

static void test_rgba_downscale_identity(void)
{
    uint8_t src[2 * 2 * 4] = { 0 };
    int w = 123, h = 456;

    ASSERT_NULL(rend_downscale_rgba(src, 2, 2, 2, 1, 1, &w, &h));
    ASSERT_EQ(w, 0); // nothing produced
    ASSERT_EQ(h, 0);
}

// The crop need not start at the buffer origin: stride and pointer offset
// select it, so a kitty sub-rectangle reduces without a copy.
static void test_rgba_downscale_stride_region(void)
{
    // 4x2 buffer; the right-hand 2x2 region is what gets reduced.
    uint8_t src[4 * 2 * 4];
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 4; x++) {
            uint8_t *p = src + (y * 4 + x) * 4;
            p[0] = (uint8_t)(x < 2 ? 1 : 100 + x * 10 + y);
            p[1] = p[0];
            p[2] = p[0];
            p[3] = 255;
        }
    }

    int w = 0, h = 0;
    uint8_t *out = rend_downscale_rgba(src + 2 * 4, 4, 2, 2, 2, 1, &w, &h);
    ASSERT_NOT_NULL(out);
    ASSERT_EQ(w, 1);
    ASSERT_EQ(h, 2);
    ASSERT_EQ(out[0], (uint8_t)((120 + 130 + 1) / 2)); // x=2,3 of row 0
    ASSERT_EQ(out[4], (uint8_t)((121 + 131 + 1) / 2)); // x=2,3 of row 1
    free(out);
}

// A source that does not divide evenly drops its trailing partial block.
static void test_rgba_downscale_drops_partial_block(void)
{
    uint8_t src[5 * 4];
    static const uint8_t r[5] = { 10, 20, 30, 40, 250 };
    for (int i = 0; i < 5; i++) {
        src[i * 4 + 0] = r[i];
        src[i * 4 + 1] = 0;
        src[i * 4 + 2] = 0;
        src[i * 4 + 3] = 255;
    }

    int w = 0, h = 0;
    uint8_t *out = rend_downscale_rgba(src, 5, 5, 1, 2, 1, &w, &h);
    ASSERT_NOT_NULL(out);
    ASSERT_EQ(w, 2);
    ASSERT_EQ(h, 1);
    ASSERT_EQ(out[0], 15);
    ASSERT_EQ(out[4], 35); // 250 in the dropped fifth column plays no part
    free(out);

    // A factor wider than the image still yields one pixel.
    out = rend_downscale_rgba(src, 5, 2, 1, 10, 1, &w, &h);
    ASSERT_NOT_NULL(out);
    ASSERT_EQ(w, 1);
    ASSERT_EQ(out[0], 15);
    free(out);
}

// A transparent neighbour must not drag the colour toward its own RGB (or
// toward black): the average is premultiplied and divided by the alpha sum.
static void test_rgba_downscale_premultiplied_alpha(void)
{
    uint8_t src[2 * 2 * 4] = {
        0,
        255,
        0,
        0, // fully transparent — its green is irrelevant
        200,
        100,
        50,
        255,
        200,
        100,
        50,
        255,
        200,
        100,
        50,
        255,
    };

    int w = 0, h = 0;
    uint8_t *out = rend_downscale_rgba(src, 2, 2, 2, 2, 2, &w, &h);
    ASSERT_NOT_NULL(out);
    ASSERT_EQ(w, 1);
    ASSERT_EQ(h, 1);
    ASSERT_EQ(out[0], 200);
    ASSERT_EQ(out[1], 100);
    ASSERT_EQ(out[2], 50);
    ASSERT_EQ(out[3], 191); // (255*3 + 2) / 4
    free(out);

    // Fully transparent block: no colour can be recovered.
    uint8_t two[2 * 4] = { 90, 80, 70, 0, 90, 80, 70, 0 };
    out = rend_downscale_rgba(two, 2, 2, 1, 2, 1, &w, &h);
    ASSERT_NOT_NULL(out);
    ASSERT_EQ(out[0], 0);
    ASSERT_EQ(out[1], 0);
    ASSERT_EQ(out[2], 0);
    ASSERT_EQ(out[3], 0);
    free(out);
}

// The linear-light reduction averages after the sRGB decode and writes
// 16-bit linear channels, then the scene blit re-encodes. Averaging the sRGB
// bytes instead would darken a downscaled image relative to the GPU path.
static void test_rgba_downscale_linear_light(void)
{
    uint8_t src[2 * 2 * 4];
    for (int i = 0; i < 4; i++) {
        src[i * 4 + 0] = 128;
        src[i * 4 + 1] = 128;
        src[i * 4 + 2] = 128;
        src[i * 4 + 3] = 255;
    }

    int w = 0, h = 0;
    uint8_t *lin = rend_downscale_rgba64(src, 2, 2, 2, 2, 2, &w, &h);
    ASSERT_NOT_NULL(lin);
    uint16_t *px = (uint16_t *)lin;
    ASSERT_EQ(px[0], (uint16_t)(rend_srgb_to_linear(128) * 65535.0f + 0.5f));
    ASSERT_EQ(px[3], 65535);

    uint8_t *srgb = rend_downscale_rgba(src, 2, 2, 2, 2, 2, &w, &h);
    ASSERT_NOT_NULL(srgb);
    ASSERT_EQ(srgb[0], 128);

    free(lin);
    free(srgb);
}

// Every 8-bit sRGB level must survive the decode into the linear upload
// texture and the scene's re-encode. The linear encoding compresses the
// darks, so a linear value held in 8 bits collapses sRGB 13..17 into one
// level and bands a dark gradient; 16 bits per channel keep them distinct.
static void test_linearize_rgba64_roundtrip(void)
{
    uint8_t src[256 * 4];
    uint8_t dst[256 * 8];
    for (int i = 0; i < 256; i++) {
        src[i * 4 + 0] = (uint8_t)i;
        src[i * 4 + 1] = (uint8_t)i;
        src[i * 4 + 2] = (uint8_t)i;
        src[i * 4 + 3] = (uint8_t)i;
    }

    rend_linearize_rgba64(src, dst, 256, 1);
    uint16_t *px = (uint16_t *)dst;
    for (int i = 0; i < 256; i++) {
        ASSERT_EQ(px[i * 4 + 0], (uint16_t)(rend_srgb_to_linear((uint8_t)i) * 65535.0f + 0.5f));
        ASSERT_EQ(px[i * 4 + 1], px[i * 4 + 0]);
        ASSERT_EQ(px[i * 4 + 2], px[i * 4 + 0]);
        ASSERT_EQ(px[i * 4 + 3], (uint16_t)(i * 257));
        ASSERT_EQ(rend_linear_to_srgb(px[i * 4 + 0] / 65535.0f), (uint8_t)i);
    }
}

/* The GPU decode shader replaces the CPU linearize for the 8-bit Lottie
 * upload by looking each level up in rend_linear_upload_lut(). That table
 * has to carry exactly the value the RGBA16F upload writes — half-float
 * rounding included — or an 8-bit upload composites differently from the
 * 16-bit one. Expanded here with an independent conversion so the two
 * cannot agree by construction. */
static float test_half_to_float(uint16_t h)
{
    int sign = (h & 0x8000u) ? -1 : 1;
    int exp = (h >> 10) & 0x1f;
    int mant = h & 0x3ff;

    if (exp == 0)
        return sign * (float)mant * (1.0f / 16777216.0f); /* mant * 2^-24 */
    if (exp == 0x1f)
        return mant ? NAN : sign * INFINITY;
    return sign * ldexpf(1.0f + (float)mant / 1024.0f, exp - 15);
}

static void test_linear_upload_lut_matches_rgba16f(void)
{
    uint8_t src[256 * 4];
    uint8_t dst[256 * 8];
    float rgb[256], alpha[256];

    for (int i = 0; i < 256; i++) {
        src[i * 4 + 0] = (uint8_t)i;
        src[i * 4 + 1] = (uint8_t)i;
        src[i * 4 + 2] = (uint8_t)i;
        src[i * 4 + 3] = (uint8_t)i;
    }

    rend_linearize_rgba16f(src, dst, 256, 1);
    rend_linear_upload_lut(rgb, alpha);

    const uint16_t *px = (const uint16_t *)dst;
    float prev_rgb = -1.0f, prev_alpha = -1.0f;
    for (int i = 0; i < 256; i++) {
        ASSERT_TRUE(rgb[i] == test_half_to_float(px[i * 4 + 0]));
        ASSERT_TRUE(rgb[i] == test_half_to_float(px[i * 4 + 1]));
        ASSERT_TRUE(rgb[i] == test_half_to_float(px[i * 4 + 2]));
        ASSERT_TRUE(alpha[i] == test_half_to_float(px[i * 4 + 3]));

        /* A decode of the sRGB levels, not some other monotone table. */
        ASSERT_TRUE(rgb[i] >= prev_rgb);
        ASSERT_TRUE(alpha[i] >= prev_alpha);
        ASSERT_EQ(rend_linear_to_srgb(rgb[i]), (uint8_t)i);
        prev_rgb = rgb[i];
        prev_alpha = alpha[i];
    }

    ASSERT_TRUE(rgb[0] == 0.0f);
    ASSERT_TRUE(rgb[255] == 1.0f);
    ASSERT_TRUE(alpha[0] == 0.0f);
    ASSERT_TRUE(alpha[255] == 1.0f);
}

static void test_downscale_output_fits_cell_box(void)
{
    int targets[][2] = {
        { 16, 17 }, // square-ish
        { 8, 16 },  // tall
        { 16, 8 },  // wide
        { 1, 1 },   // minimum (degenerate)
        { 64, 65 }, // odd aspect
    };
    int source_sizes[][2] = {
        { 128, 256 }, // 4x emoji pipeline
        { 64, 64 },
        { 33, 33 }, // prime-numbered source — round-up hazard
        { 7, 11 },  // tiny primes
    };
    for (int ti = 0; ti < (int)(sizeof(targets) / sizeof(targets[0])); ti++) {
        int mw = targets[ti][0], mh = targets[ti][1];
        for (int si = 0; si < (int)(sizeof(source_sizes) / sizeof(source_sizes[0])); si++) {
            int sw = source_sizes[si][0], sh = source_sizes[si][1];
            GlyphBitmap src = { 0 };
            src.width = sw;
            src.height = sh;
            src.pixels = calloc((size_t)sw * sh * 4, 1);
            for (int p = 0; p < sw * sh; p++) {
                src.pixels[p * 4 + 0] = 200;
                src.pixels[p * 4 + 3] = 200;
            }
            GlyphBitmap *out = rend_downscale_bitmap(&src, mw, mh);
            if (out) {
                ASSERT_TRUE(out->width <= mw);
                ASSERT_TRUE(out->height <= mh);
                free(out->pixels);
                free(out);
            }
            free(src.pixels);
        }
    }
}

// The downscale-or-center policy helper decides per-cell what to do
// with a freshly rasterized glyph bitmap. The integration tests cover
// the policy decision in render_cell, but the helper's branching is
// small and high-impact — locking the three branches down keeps the
// refactor honest.
static GlyphBitmap *make_alpha_bitmap(int w, int h)
{
    GlyphBitmap *b = calloc(1, sizeof(GlyphBitmap));
    b->width = w;
    b->height = h;
    b->pixels = calloc((size_t)w * h * 4, 1);
    for (int p = 0; p < w * h; p++)
        b->pixels[p * 4 + 3] = 200;
    return b;
}

static void test_apply_glyph_layout_passthrough(void)
{
    // Neither downscale nor center: helper leaves the bitmap untouched
    // and returns NULL. Caller inserts the input bitmap itself.
    GlyphBitmap *b = make_alpha_bitmap(7, 11);
    GlyphBitmap *out = rend_apply_glyph_layout(b, false, false, 16, 16);
    ASSERT_NULL(out);
    ASSERT_FALSE(b->centered);
    ASSERT_EQ(b->x_offset, 0);
    ASSERT_EQ(b->width, 7); // not mutated
    ASSERT_EQ(b->height, 11);
    free(b->pixels);
    free(b);
}

static void test_apply_glyph_layout_center_only(void)
{
    // Center only (no downscale): the bitmap's x_offset is rewritten so a
    // mono font whose FreeType bitmap_left is calibrated against an
    // oversized advance has its ink centered in the cell. The bitmap is
    // returned as NULL — caller inserts the (now-mutated) input.
    GlyphBitmap *b = make_alpha_bitmap(6, 14);
    GlyphBitmap *out = rend_apply_glyph_layout(b, false, true, 16, 16);
    ASSERT_NULL(out);
    ASSERT_FALSE(b->centered);            // center_horizontal sets x_offset, not the centered bit
    ASSERT_EQ(b->x_offset, (16 - 6) / 2); // just the horizontal centering
    ASSERT_EQ(b->width, 6);
    free(b->pixels);
    free(b);
}

static void test_apply_glyph_layout_downscale_centered(void)
{
    // Downscale path: a fresh bitmap is returned (the original is left
    // untouched), centered bit is set on both, fits within max_w x max_h.
    GlyphBitmap *b = make_alpha_bitmap(48, 48);
    GlyphBitmap *out = rend_apply_glyph_layout(b, true, false, 16, 16);
    ASSERT_NOT_NULL(out);
    ASSERT_TRUE(out->centered);
    ASSERT_TRUE(b->centered);
    // Downscale fits (clamp invariant from commit 27b55a2 holds).
    ASSERT_TRUE(out->width <= 16);
    ASSERT_TRUE(out->height <= 16);
    free(out->pixels);
    free(out);
    free(b->pixels);
    free(b);
}
