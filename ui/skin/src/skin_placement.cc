// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/skin_placement.h>

#include <algorithm>
#include <cmath>

namespace cxxime {
namespace {

constexpr int kCaretLineMarginPx = 2;

int pixels(double dips, float scale) { return static_cast<int>(std::lround(dips * scale)); }

}  // namespace

const char* skin_hide_reason_name(SkinHideReason reason) {
    switch (reason) {
    case SkinHideReason::kShown: return "";
    case SkinHideReason::kOtherPlacement: return "placement";
    case SkinHideReason::kNoCaret: return "no_caret";
    case SkinHideReason::kCaretLine: return "caret_line";
    case SkinHideReason::kOffScreen: return "off_screen";
    }
    return "";
}

RECT skin_decoration_rect(const SkinDecoration& decoration, const RECT& box, float scale) {
    const int width = (std::max)(1, pixels(decoration.width, scale));
    const int height = (std::max)(1, pixels(decoration.height, scale));
    const double anchor_x = box.left + skin_point_x(decoration.anchor) * (box.right - box.left);
    const double anchor_y = box.top + skin_point_y(decoration.anchor) * (box.bottom - box.top);
    const LONG left = static_cast<LONG>(std::lround(
        anchor_x - skin_point_x(decoration.pivot) * width + decoration.offset_x * scale));
    const LONG top = static_cast<LONG>(std::lround(
        anchor_y - skin_point_y(decoration.pivot) * height + decoration.offset_y * scale));
    return {left, top, left + width, top + height};
}

std::vector<SkinDecorationPlacement> place_skin_decorations(
    const std::vector<SkinDecoration>& decorations, const RECT& box, float scale,
    bool above_caret, const RECT* caret, const RECT& monitor) {
    std::vector<SkinDecorationPlacement> result;
    result.reserve(decorations.size());
    for (std::size_t index = 0; index < decorations.size(); ++index) {
        const SkinDecoration& decoration = decorations[index];
        SkinDecorationPlacement placement;
        placement.index = index;
        placement.rect = skin_decoration_rect(decoration, box, scale);
        if (!(above_caret ? decoration.above_caret : decoration.below_caret)) {
            placement.reason = SkinHideReason::kOtherPlacement;
        } else if (!caret) {
            placement.reason = SkinHideReason::kNoCaret;
        } else if (decoration.hide_on_caret_overlap &&
                   placement.rect.top < caret->bottom + kCaretLineMarginPx &&
                   placement.rect.bottom > caret->top - kCaretLineMarginPx) {
            placement.reason = SkinHideReason::kCaretLine;
        } else if (!IntersectRect(&placement.visible, &placement.rect, &monitor)) {
            placement.reason = SkinHideReason::kOffScreen;
        }
        result.push_back(placement);
    }
    return result;
}

RECT skin_shadow_rect(const SkinShadow& shadow, const RECT& box, float scale) {
    const int blur = static_cast<int>(std::ceil(shadow.blur * scale));
    const int x = pixels(shadow.offset_x, scale);
    const int y = pixels(shadow.offset_y, scale);
    return {box.left + x - blur, box.top + y - blur, box.right + x + blur, box.bottom + y + blur};
}

}  // namespace cxxime
