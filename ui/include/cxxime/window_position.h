// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_WINDOW_POSITION_H_
#define CXXIME_WINDOW_POSITION_H_


#include <windows.h>

namespace cxxime {

// Between the caret and the candidate box.
constexpr int kCandidateCaretGapPx = 4;

enum class CandidatePlacementSide {
    Unset,
    Below,
    Above,
};

struct CandidateWindowPlacement {
    POINT position = {};
    CandidatePlacementSide side = CandidatePlacementSide::Unset;
};

// A negative width or height is treated as zero.
POINT clamp_window_position_to_work_area(int x, int y, int width, int height,
                                         const RECT& work_area);

// keep_side (issue #69, the expanded panel while open): previous_side stays even when the window
// does not fit there (it is then held inside the work area).
CandidateWindowPlacement calculate_candidate_window_position(
    const RECT& caret_rect, int width, int height, int caret_gap,
    const RECT& work_area, CandidatePlacementSide previous_side, bool keep_side = false);

// Issue #69: the grid rows of the expanded panel as it opens. `full_height` is the window with
// `wanted` grid rows, each row `row_pitch` of it. On the side the window is on (below the caret
// when unset) as many rows as fit, at least `min_rows`; only when `min_rows` do not fit below the
// caret but fit above it does the window go above. Above the caret it grows up, its bottom kept.
struct ExpandedPanelFit {
    int grid_rows = 0;
    CandidatePlacementSide side = CandidatePlacementSide::Below;
};
ExpandedPanelFit fit_expanded_panel(const RECT& caret_rect, int full_height, int row_pitch,
                                    int wanted, int min_rows, int caret_gap,
                                    const RECT& work_area, CandidatePlacementSide side);

bool logical_screen_rect_to_physical(HWND window, const RECT& source, RECT* result);
// The same for a caret as the program's `view` gives it (null: it has none), also where its view refuses.
bool transform_caret_to_physical(HWND view, RECT* caret);
bool rect_covers_monitor(const RECT& rect, const RECT& monitor_rect);

} // namespace cxxime

#endif // CXXIME_WINDOW_POSITION_H_
