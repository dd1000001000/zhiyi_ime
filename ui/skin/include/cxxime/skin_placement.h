// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Where a skin's decorations and shadow go around the candidate box. Pure functions, used by the
// windows around the box and by the offscreen preview. All rectangles are physical pixels; the
// box's own place never depends on them.
#ifndef CXXIME_SKIN_PLACEMENT_H_
#define CXXIME_SKIN_PLACEMENT_H_

#include <cstddef>
#include <vector>

#include <windows.h>

#include <cxxime/skin_package.h>

namespace cxxime {

enum class SkinHideReason {
    kShown,
    kOtherPlacement,  // "placements" leaves out this side of the caret
    kNoCaret,         // there is no caret rectangle to trust
    kCaretLine,       // "caret_overlap": "hide" and it would cover the caret's line
    kOffScreen,       // nothing of it is in the work area of the box's monitor
};

// "", "placement", "no_caret", "caret_line", "off_screen".
const char* skin_hide_reason_name(SkinHideReason reason);

// The decoration's rectangle for a box, wherever the monitor and the caret are.
RECT skin_decoration_rect(const SkinDecoration& decoration, const RECT& box, float scale);

struct SkinDecorationPlacement {
    std::size_t index = 0;  // in the list given
    RECT rect{};            // as placed
    RECT visible{};         // cut to the work area; empty when not shown
    SkinHideReason reason = SkinHideReason::kShown;

    bool shown() const { return reason == SkinHideReason::kShown; }
};

// `caret` is null when there is none to trust: every decoration is then hidden. The caret's line
// is the caret rectangle's height, 2 pixels more on each side, across the whole screen.
std::vector<SkinDecorationPlacement> place_skin_decorations(
    const std::vector<SkinDecoration>& decorations, const RECT& box, float scale,
    bool above_caret, const RECT* caret, const RECT& monitor);

// What the shadow of a box covers.
RECT skin_shadow_rect(const SkinShadow& shadow, const RECT& box, float scale);

}  // namespace cxxime

#endif  // CXXIME_SKIN_PLACEMENT_H_
