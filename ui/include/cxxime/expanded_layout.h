// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_EXPANDED_LAYOUT_H_
#define CXXIME_EXPANDED_LAYOUT_H_

#include <string>
#include <vector>

#include <windows.h>

#include <cxxime/candidate.h>
#include <cxxime/input_limits.h>
#include <cxxime/layout.h>
#include <cxxime/render_context.h>

namespace cxxime {

struct LayoutConfig;

// Issue #69 (dev/design/issue69/contract.md): the expanded candidate panel of the horizontal
// layout. Every row is a row of equal cells, `view.columns` a row, a long candidate cut in the
// middle; the columns line up from row 0 (the page the closed bar shows, user 12-17) down to the
// `grid_rows` rows under it. Row 0's learning mode translations go under their cells. Only the
// highlight's row has labels ("1." ...), the other rows keep their room. The whole
// panel scrolls (user 12-16): grid_rows + 1 rows from first_row on, row 0 only while first_row
// is 0. A column at the right holds the close button (top) and, under it, a scroll bar when the
// list has more rows than show.
struct ExpandedLayoutRequest {
    const std::vector<Candidate>* row0 = nullptr;  // the page shown (CandidatePage::candidates)
    const ExpandedCandidateView* view = nullptr;   // open, with its cells
    std::string font_name;
    int font_size = 14;
    const LayoutConfig* cfg = nullptr;             // scaled; row_spacing is the grid's row gap,
                                                   // expanded_cell_min_width the narrowest cell
    UINT dpi = USER_DEFAULT_SCREEN_DPI;
    bool letter_labels = false;
    GlassLayout glass;
    int min_gloss_lines = 0;                       // row 0's learning mode lines (as horizontal)
    // The closed bar's page_total: the panel is at least as wide as the closed bar with its page
    // arrows and button.
    int page_total = 1;
    // The panel's width, fixed while it is open (no jitter while it scrolls, #81): 0 on the
    // first frame after opening (computed: the widest of row 0's bar and columns * the
    // narrowest cell, at most cfg->max_width), then the width that frame returned.
    int panel_width = 0;
    // Grid rows to show under row 0: kExpandedVisibleGridRows, fewer (>= kExpandedMinGridRows)
    // when the window has no room by the caret; the panel shows one row more (row 0 counted).
    int grid_rows = kExpandedVisibleGridRows;
    // The first row to show, row 0 counted (0: the bar on top): view->scroll_row, or the last
    // frame's when the window shows fewer rows than the engine assumes. The layout moves it as
    // little as keeps the highlight's row on screen and the rows inside the cells and the list
    // (ExpandedLayout::first_row).
    int first_row = 0;
};

struct ExpandedLayout {
    // Row 0's candidates when it shows (index = their place on the page, global_index -1), then
    // the cells shown (index = their place in this vector, global_index set), row by row.
    std::vector<CandidateRect> rects;
    int row0_count = 0;     // row 0's candidates (the window's visible count), shown or not
    bool row0_shown = true; // row 0 is on screen (first_row 0): its rects come first
    int highlighted = -1;   // the highlight's place in rects (-1: not on screen)
    int width = 0;          // the window content's width (== panel_width)
    int height = 0;
    int row_height = 0;
    int gloss_lines = 0;    // the closed bar's (row 0's cells may wrap to more)
    int panel_width = 0;    // to pass back while the panel stays open
    int first_row = 0;      // the rows shown: first_row .. first_row + grid_rows (0 = row 0)
    int grid_rows = 0;      // the rows shown less one (the grid rows under row 0)
    int grid_row_pitch = 0; // what one more grid row adds to the height
    RECT expand_button{};   // the close button at the top of the right column
    RECT scrollbar_track{}; // empty: no scroll bar (every known row shown)
    RECT scrollbar_thumb{};
};

ExpandedLayout calculate_expanded_layout(HDC hdc, const ExpandedLayoutRequest& request);

// The open / close button's width: a page arrow's (its height too). The closed bar puts it after
// the page arrows when view.expandable; the open panel at row 0's right end.
int expanded_button_width(UINT dpi, bool glass);

} // namespace cxxime

#endif // CXXIME_EXPANDED_LAYOUT_H_
