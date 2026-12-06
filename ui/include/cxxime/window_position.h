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

CandidateWindowPlacement calculate_candidate_window_position(
    const RECT& caret_rect, int width, int height, int caret_gap,
    const RECT& monitor_rect, CandidatePlacementSide previous_side);

bool logical_screen_rect_to_physical(HWND window, const RECT& source, RECT* result);
bool rect_covers_monitor(const RECT& rect, const RECT& monitor_rect);

} // namespace cxxime

#endif // CXXIME_WINDOW_POSITION_H_
