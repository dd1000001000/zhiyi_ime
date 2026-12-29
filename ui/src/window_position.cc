// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/window_position.h>

#include <algorithm>
#include <cmath>
#include <limits>

#include "dpi_awareness.h"

namespace {

LONG clamp_to_long(long long value) {
    return static_cast<LONG>(
        (std::max)(static_cast<long long>((std::numeric_limits<LONG>::min)()),
                   (std::min)(value,
                              static_cast<long long>((std::numeric_limits<LONG>::max)()))));
}

bool ensure_rect_end_after_start(LONG start, LONG* end) {
    if (!end) {
        return false;
    }
    if (*end > start) {
        return true;
    }
    if (start == (std::numeric_limits<LONG>::max)()) {
        return false;
    }
    *end = start + 1;
    return true;
}

} // namespace

namespace cxxime {

POINT clamp_window_position_to_work_area(int x, int y, int width, int height,
                                         const RECT& work_area) {
    const long long maximum_x =
        (std::max)(static_cast<long long>(work_area.left),
                   static_cast<long long>(work_area.right) - (std::max)(width, 0));
    const long long maximum_y =
        (std::max)(static_cast<long long>(work_area.top),
                   static_cast<long long>(work_area.bottom) - (std::max)(height, 0));
    const long long clamped_x = (std::max)(static_cast<long long>(work_area.left),
        (std::min)(static_cast<long long>(x), maximum_x));
    const long long clamped_y = (std::max)(static_cast<long long>(work_area.top),
        (std::min)(static_cast<long long>(y), maximum_y));
    return {static_cast<LONG>(clamped_x), static_cast<LONG>(clamped_y)};
}

CandidateWindowPlacement calculate_candidate_window_position(
    const RECT& caret_rect, int width, int height, int caret_gap, const RECT& work_area,
    CandidatePlacementSide previous_side, bool keep_side) {
    const int window_width = (std::max)(0, width);
    const int window_height = (std::max)(0, height);
    const int gap = (std::max)(0, caret_gap);
    const long long below_y = static_cast<long long>(caret_rect.bottom) + gap;
    const long long above_y = static_cast<long long>(caret_rect.top) - gap - window_height;
    const bool below_fits =
        below_y >= work_area.top && below_y + window_height <= work_area.bottom;
    const bool above_fits =
        above_y >= work_area.top && above_y + window_height <= work_area.bottom;

    CandidatePlacementSide side = previous_side;
    if (side == CandidatePlacementSide::Unset) {
        if (below_fits) {
            side = CandidatePlacementSide::Below;
        } else if (above_fits) {
            side = CandidatePlacementSide::Above;
        } else {
            const long long available_below =
                (std::max)(0LL, static_cast<long long>(work_area.bottom) - below_y);
            const long long available_above =
                (std::max)(0LL, static_cast<long long>(caret_rect.top) - gap - work_area.top);
            side = available_below >= available_above ? CandidatePlacementSide::Below
                                                      : CandidatePlacementSide::Above;
        }
    } else if (keep_side) {
        // The expanded panel does not jump to the other side while it is open.
    } else if (side == CandidatePlacementSide::Below && !below_fits && above_fits) {
        side = CandidatePlacementSide::Above;
    } else if (side == CandidatePlacementSide::Above && !above_fits && below_fits) {
        side = CandidatePlacementSide::Below;
    }

    const long long requested_y = side == CandidatePlacementSide::Above ? above_y : below_y;
    const POINT position = clamp_window_position_to_work_area(
        caret_rect.left, clamp_to_long(requested_y), window_width, window_height, work_area);
    return {position, side};
}

ExpandedPanelFit fit_expanded_panel(const RECT& caret_rect, int full_height, int row_pitch,
                                    int wanted, int min_rows, int caret_gap,
                                    const RECT& work_area, CandidatePlacementSide side) {
    const int gap = (std::max)(0, caret_gap);
    min_rows = (std::clamp)(min_rows, 1, (std::max)(1, wanted));
    const auto height = [&](int rows) {
        return static_cast<long long>(full_height) - static_cast<long long>(wanted - rows) *
                                                         (std::max)(0, row_pitch);
    };
    const auto fits_below = [&](int rows) {
        return static_cast<long long>(caret_rect.bottom) + gap + height(rows) <= work_area.bottom;
    };
    const auto fits_above = [&](int rows) {
        return static_cast<long long>(caret_rect.top) - gap - height(rows) >= work_area.top;
    };
    const auto most_rows = [&](auto fits) {
        for (int rows = wanted; rows >= min_rows; --rows) {
            if (fits(rows)) return rows;
        }
        return 0;
    };
    if (side == CandidatePlacementSide::Above) {
        const int rows = most_rows(fits_above);
        return {rows > 0 ? rows : min_rows, CandidatePlacementSide::Above};
    }
    if (const int rows = most_rows(fits_below)) return {rows, CandidatePlacementSide::Below};
    if (const int rows = most_rows(fits_above)) return {rows, CandidatePlacementSide::Above};
    return {min_rows, CandidatePlacementSide::Below};
}

// By the window's rectangle as its program sees it and as it is. LogicalToPhysicalPointForPerMonitorDPI
// refuses some points inside a window on a monitor of another scale (QQ Music on the second monitor).
bool logical_screen_rect_to_physical(HWND window, const RECT& source, RECT* result) {
    if (!result || !window || source.right < source.left || source.bottom < source.top) {
        return false;
    }
    RECT logical = {};
    RECT physical = {};
    {
        ScopedDpiAwarenessContext program(GetWindowDpiAwarenessContext(window));
        if (!GetWindowRect(window, &logical)) return false;
    }
    {
        ScopedDpiAwarenessContext screen(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (!GetWindowRect(window, &physical)) return false;
    }
    if (EqualRect(&logical, &physical)) {
        *result = source;
    } else {
        const LONG width = logical.right - logical.left;
        const LONG height = logical.bottom - logical.top;
        if (width <= 0 || height <= 0) return false;
        const double scale_x = static_cast<double>(physical.right - physical.left) / width;
        const double scale_y = static_cast<double>(physical.bottom - physical.top) / height;
        const auto x = [&](LONG value) {
            return physical.left + std::lround((static_cast<double>(value) - logical.left) * scale_x);
        };
        const auto y = [&](LONG value) {
            return physical.top + std::lround((static_cast<double>(value) - logical.top) * scale_y);
        };
        *result = {x(source.left), y(source.top), x(source.right), y(source.bottom)};
    }
    return ensure_rect_end_after_start(result->left, &result->right) &&
           ensure_rect_end_after_start(result->top, &result->bottom);
}

bool transform_caret_to_physical(HWND view, RECT* caret) {
    if (!view) {
        // Some views have no window (the chat box of classic QQ 9.7, #50). The TSF side then
        // places the caret against the foreground window, so convert by the same window. If
        // that fails too, show the caret as it came (screen coordinates; exact at 100% scale)
        // rather than no candidate window at all.
        if (!caret) {
            return false;
        }
        RECT transformed = {};
        const HWND foreground = GetForegroundWindow();
        if (foreground &&
            logical_screen_rect_to_physical(foreground, *caret, &transformed)) {
            *caret = transformed;
        }
        return true;
    }
    RECT transformed = {};
    if (caret && logical_screen_rect_to_physical(view, *caret, &transformed)) {
        *caret = transformed;
        return true;
    }

    // UWP input sites can reject cross-process DPI conversion even while their
    // foreground root remains a valid screen-coordinate conversion target.
    const HWND root = GetAncestor(view, GA_ROOT);
    if (root == view || !caret ||
        !logical_screen_rect_to_physical(root, *caret, &transformed)) {
        return false;
    }
    *caret = transformed;
    return true;
}

bool rect_covers_monitor(const RECT& rect, const RECT& monitor_rect) {
    return rect.right > rect.left && rect.bottom > rect.top &&
           monitor_rect.right > monitor_rect.left &&
           monitor_rect.bottom > monitor_rect.top &&
           rect.left <= monitor_rect.left && rect.top <= monitor_rect.top &&
           rect.right >= monitor_rect.right && rect.bottom >= monitor_rect.bottom;
}

} // namespace cxxime
