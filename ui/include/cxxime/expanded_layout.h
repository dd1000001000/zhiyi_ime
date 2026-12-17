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
// layout. Every row is a row of `view.columns` equal cells, the columns lined up from row 0 down
// (user 12-17). The engine places the candidates (view.places): a long one spans several cells
// (WeChat style), one wider than a whole row is cut in the middle; a comment is drawn whole
// (expanded_unit_width). Row 0 starts at the page's first candidate. Learning mode: only the
// highlight's row shows translations (the view's cells carry them), in a band of gloss lines
// right under that row, the rows after it moved down; the band is as tall on every row, so the
// height stays as the highlight moves (user 12-17). Only the highlight's row has labels ("1." ... by place in the row), the other rows keep their room.
// The whole panel scrolls (user 12-16): grid_rows + 1 rows from first_row on, row 0 only while
// first_row is 0. A column at the right holds the close button (top) and, under it, a scroll bar
// when the list has more rows than show.
struct ExpandedLayoutRequest {
    const std::vector<Candidate>* row0 = nullptr;  // the page shown (CandidatePage::candidates)
    const ExpandedCandidateView* view = nullptr;   // open, with its cells and their places
    std::string font_name;
    int font_size = 14;
    const LayoutConfig* cfg = nullptr;             // scaled; row_spacing is the grid's row gap,
                                                   // expanded_cell_min_width the narrowest cell
                                                   // (max_width does not bound the panel)
    UINT dpi = USER_DEFAULT_SCREEN_DPI;
    bool letter_labels = false;
    GlassLayout glass;
    int min_gloss_lines = 0;                       // the gloss band's least lines (learning
                                                   // mode: the most the window has shown)
    // The closed bar's page_total: the panel is at least as wide as the closed bar with its page
    // arrows and button.
    int page_total = 1;
    // The panel's width, fixed while it is open (no jitter while it scrolls, #81): 0 on the
    // first frame after opening (computed: the wider of the closed bar and columns cells of a
    // label and kExpandedCellUnits units, at least expanded_cell_min_width each), then the width
    // that frame returned.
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
    // The cells shown, row by row (index = their place in this vector): row 0's page candidates
    // first when it shows (global_index -1, their index also their place on the page), then the
    // others (global_index set).
    std::vector<CandidateRect> rects;
    int row0_count = 0;     // the page's candidates (the window's visible count), shown or not
    bool row0_shown = true; // row 0 is on screen (first_row 0): its rects come first
    int highlighted = -1;   // the highlight's place in rects (-1: not on screen)
    int width = 0;          // the window content's width (== panel_width)
    int height = 0;
    int row_height = 0;
    int gloss_lines = 0;    // the gloss band's lines (0: none) under the highlight's row
    int panel_width = 0;    // to pass back while the panel stays open
    int first_row = 0;      // the rows shown: first_row .. first_row + grid_rows (0 = row 0)
    int grid_rows = 0;      // the rows shown less one (the grid rows under row 0)
    int grid_row_pitch = 0; // what one more grid row adds to the height
    RECT expand_button{};   // the close button at the top of the right column
    RECT scrollbar_track{}; // empty: no scroll bar (every known row shown)
    RECT scrollbar_thumb{};
};

ExpandedLayout calculate_expanded_layout(HDC hdc, const ExpandedLayoutRequest& request);

// One display unit of the panel's cells in pixels (a cell holds kExpandedCellUnits): half the
// text font's "中", or more where the comment font draws a character wider than the engine's
// count allows (expanded_hint_advance at kExpandedHintPercent, expanded_cells.h). So any
// candidate the engine counts at `units` fits in its cells, text and comment, in every skin.
int expanded_unit_width(HDC hdc, HFONT text_font, HFONT comment_font);

// The open / close button's width: a page arrow's (its height too). The closed bar puts it after
// the page arrows when view.expandable; the open panel at row 0's right end.
int expanded_button_width(UINT dpi, bool glass);

} // namespace cxxime

#endif // CXXIME_EXPANDED_LAYOUT_H_
