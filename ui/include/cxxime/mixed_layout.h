// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 混输: where the candidate window draws the parts of a MixedView. Measuring only, no window: both renderers draw the
// same list of shapes and texts.
#ifndef CXXIME_MIXED_LAYOUT_H_
#define CXXIME_MIXED_LAYOUT_H_

#include <string>
#include <vector>

#include <windows.h>

#include <cxxime/mixed_view.h>
#include <cxxime/render_context.h>

namespace cxxime {

// The words of the hint row in the UI language (data/ui.*.json, "mixed.*"); English when a table lacks one.
struct MixedTexts {
    std::wstring convert = L"Convert";
    std::wstring commit = L"Insert";
    std::wstring change = L"Change word";
    std::wstring correct = L"Fix letters";
    std::wstring letters = L"Back to letters";
    std::wstring done = L"Done";
    std::wstring cancel = L"Cancel";
    std::wstring loading = L"Waiting for the advanced model";
    std::wstring not_used = L"Advanced model not used this time";
    std::wstring starting = L"The plugin is still starting";
};

struct MixedLayoutRequest {
    const MixedView* view = nullptr;
    const MixedTexts* texts = nullptr;
    const LayoutConfig* cfg = nullptr;  // scaled to `dpi`; max_width: where long lines wrap
    std::wstring font_name;
    int font_size = 14;        // the sentence or the letters
    int small_font_size = 12;  // the keys and the hint row
    UINT dpi = USER_DEFAULT_SCREEN_DPI;
    int min_width = 0;         // the window is not narrower
    int caret_width = 1;
    bool list_below = false;   // the words of a group follow: a divider and its room
};

// What a part is; mixed_color gives its colour.
enum class MixedPaint {
    kText, kKeys, kHint, kPillText,                    // texts
    kPill, kKeysFocus, kChanged,                       // filled behind the text
    kCaret, kUnsure, kFixed, kDivider, kKeyBox,        // filled over it; kKeyBox: an outline
};

struct MixedShape {
    MixedPaint paint;
    RECT rect{};
    int radius = 0;
};

struct MixedText {
    MixedPaint paint;
    RECT rect{};
    std::wstring text;
    bool small_font = false;
};

struct MixedLayout {
    int width = 0;   // of the window
    int height = 0;  // without the window's margins; with a list below: how far it moves down
    int font_px = 0, small_font_px = 0;  // the sizes measured
    std::vector<MixedShape> behind;
    std::vector<MixedText> texts;
    std::vector<MixedShape> over;
};

MixedLayout calculate_mixed_layout(HDC hdc, const MixedLayoutRequest& request);

// The window became wider (the list, its page arrows): the dividers go to its right margin.
void set_mixed_width(MixedLayout* layout, int width, int margin);

// The colour of a part, with alpha (GDI mixes it with the background).
Color mixed_color(const RenderContext& ctx, MixedPaint paint);

}  // namespace cxxime

#endif  // CXXIME_MIXED_LAYOUT_H_
