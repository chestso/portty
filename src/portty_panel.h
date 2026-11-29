/*
 * portty — Panel layout and state management interface
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#ifndef PORTTY_PANEL_H
#define PORTTY_PANEL_H

#include "portty_backend.h"
#include <stdbool.h>

#define PORTTY_PANEL_MAX 8

// Reserved panel IDs (negative to avoid collision with user/script panels)
#define PANEL_ID_LINK_HINT      -1 // OSC-8 URL hover hint pill
#define PANEL_ID_RESIZE_OVERLAY -2 // transient cols x rows readout during a window resize
#define PANEL_ID_NOTIFICATION   -3 // transient notification panel (state dump result, errors)

// Panel decoration flags (bitwise OR)
#define PANEL_FLAG_NO_ACCENT   0x01
#define PANEL_FLAG_NO_CLOSE    0x02
#define PANEL_FLAG_CENTER_TEXT 0x04 // center each title/body line in the content grid

// Cell-based layout constants (all measurements in cells)
#define PANEL_CELL_PAD_LEFT   1
#define PANEL_CELL_PAD_RIGHT  1
#define PANEL_CELL_PAD_TOP    1
#define PANEL_CELL_PAD_BOTTOM 1
#define PANEL_CELL_ACCENT     1
#define PANEL_CELL_GAP        1

// Total decoration cells: accent + gap + right_pad = 3 cols
// Total decoration cells: top_pad + bottom_pad = 2 rows
#define PANEL_DECORATION_COLS (PANEL_CELL_ACCENT + PANEL_CELL_GAP + PANEL_CELL_PAD_RIGHT)
#define PANEL_DECORATION_ROWS (PANEL_CELL_PAD_TOP + PANEL_CELL_PAD_BOTTOM)

typedef struct
{
    bool active;
    bool dirty; // Texture needs rebuild
    int id;
    int col, row;
    int cols, rows;
    PorttyPanelLevel level;
    unsigned int flags; // PANEL_FLAG_* bits
    char *title;
    char *body;
    bool close_hover;

    int px, py;
    int pw, ph;
    int close_px, close_py, close_size;
} PanelState;

typedef struct
{
    PanelState panels[PORTTY_PANEL_MAX];
    int cell_w, cell_h;
} PanelManager;

// A panel's cell rectangle.
typedef struct
{
    int col, row;
    int cols, rows;
} PanelRect;

void panel_mgr_init(PanelManager *mgr, int cell_w, int cell_h);

// Update the cell metrics used for pixel layout. A call with unchanged
// metrics is a no-op (it does not mark active panels for rebuild).
void panel_mgr_set_cell_size(PanelManager *mgr, int cell_w, int cell_h);

// Show or update the panel with the given id. If a panel with that id is
// already active and every field matches, this is a no-op: the panel keeps
// its dirty flag and close-button hover, and no strings are reallocated.
// Otherwise the panel's fields are updated (only strings that changed are
// reallocated) and it is marked for rebuild.
PanelState *panel_mgr_show(PanelManager *mgr, int id,
                           int col, int row, int cols, int rows,
                           const char *title, const char *body,
                           PorttyPanelLevel level, unsigned int flags);

void panel_mgr_hide(PanelManager *mgr, int id);
void panel_mgr_hide_all(PanelManager *mgr);

PanelState *panel_mgr_find(PanelManager *mgr, int id);

int panel_mgr_hit_test(PanelManager *mgr, int px, int py, bool *close_btn);

void panel_mgr_set_hover(PanelManager *mgr, int id, bool hovered);

int panel_mgr_active_count(PanelManager *mgr);

void panel_mgr_recompute_layout(PanelManager *mgr);

void panel_grid_to_pixel(int cell_w, int cell_h,
                         int col, int row, int *px, int *py);

// Center a panel_cols x panel_rows panel within a term_cols x term_rows grid,
// returning the top-left cell. A panel larger than the grid clamps to cell 0
// so its top-left corner stays on screen.
void panel_center_in_grid(int term_cols, int term_rows,
                          int panel_cols, int panel_rows,
                          int *out_col, int *out_row);

// Cell rectangle of the OSC-8 link hint for a link on `link_row`. The strip
// spans the grid's full width and is one content row tall plus the decoration
// padding, so only its row tracks the link: the row above it when that fits,
// otherwise the row below, otherwise bottom-aligned. A link_row outside the
// grid clamps into it.
PanelRect panel_link_hint_rect(int term_cols, int term_rows, int link_row);

// Cell rectangle of the notification panel. The strip spans the grid's full
// width at the top edge and is two content rows tall (a title row and a body
// row) plus the decoration padding. The content stays left-aligned in the
// content grid; the embedded terminal owns line direction, so a future BiDi
// pass can lay RTL lines out from the other edge without moving the rectangle.
PanelRect panel_notification_rect(int term_cols, int term_rows);

// Shorten `text` to at most `max_bytes` bytes, keeping the tail (the
// informative end of a path) and marking the cut with a leading ellipsis.
// Never splits a UTF-8 codepoint. Writes a NUL-terminated string into `out`.
void panel_elide_front(const char *text, size_t max_bytes,
                       char *out, size_t out_n);

// Leading indent (in cells) that centers a line `line_cols` cells wide in a
// panel content grid `term_cols` cells wide. 0 when the line already fills
// or overflows the grid (it must start at column 0 so it does not wrap).
int panel_line_indent(int term_cols, int line_cols);

void panel_pixel_to_grid(int cell_w, int cell_h,
                         int px, int py, int *col, int *row);

// Compute terminal size from panel size (in cells)
static inline int panel_term_cols(int panel_cols, bool show_accent)
{
    int decor = PANEL_CELL_GAP + PANEL_CELL_PAD_RIGHT;
    if (show_accent)
        decor += PANEL_CELL_ACCENT;
    return panel_cols - decor;
}

static inline int panel_term_rows(int panel_rows)
{
    return panel_rows - PANEL_DECORATION_ROWS;
}

// Compute terminal pixel position within panel
static inline int panel_term_px(int panel_px, int cell_w, bool show_accent)
{
    int offset = PANEL_CELL_GAP;
    if (show_accent)
        offset += PANEL_CELL_ACCENT;
    return panel_px + offset * cell_w;
}

static inline int panel_term_py(int panel_py, int cell_h)
{
    return panel_py + PANEL_CELL_PAD_TOP * cell_h;
}

// Compute accent stripe pixel geometry
static inline int panel_accent_px(int panel_px, int cell_w)
{
    (void)cell_w;
    return panel_px;
}

static inline int panel_accent_w(int cell_w)
{
    return cell_w / 2;
}

// Helper: check if accent stripe should be shown
static inline bool panel_show_accent(unsigned int flags)
{
    return (flags & PANEL_FLAG_NO_ACCENT) == 0;
}

// Helper: check if close button should be shown
static inline bool panel_show_close(unsigned int flags)
{
    return (flags & PANEL_FLAG_NO_CLOSE) == 0;
}

// Helper: check if panel lines should be centered
static inline bool panel_center_text(unsigned int flags)
{
    return (flags & PANEL_FLAG_CENTER_TEXT) != 0;
}

#endif
