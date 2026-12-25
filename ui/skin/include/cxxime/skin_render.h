// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Offscreen rendering of the candidate window with a skin, for the skin tool's preview and for
// tests: the real CandidateWindow (never shown) lays out and draws the box, and the shadow and
// decorations are placed and composed as the windows around it would be. Coordinates are those of
// an imaginary monitor at (0, 0), in physical pixels.
#ifndef CXXIME_SKIN_RENDER_H_
#define CXXIME_SKIN_RENDER_H_

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include <windows.h>

#include <cxxime/candidate.h>
#include <cxxime/config.h>
#include <cxxime/mixed_layout.h>
#include <cxxime/skin_draw.h>
#include <cxxime/skin_placement.h>

namespace cxxime {

struct SkinPreviewState {
    std::string layout = "horizontal";  // or "vertical"
    UINT dpi = 96;
    CandidatePage page;  // page.highlighted: the selected candidate
    int page_current = 1, page_total = 1;
    std::string preedit;
    // Bytes of the preedit; npos: at its end.
    std::size_t preedit_cursor = std::string::npos;
    std::size_t converted_prefix = 0;
    bool syllable_boundaries = false;  // the ' in the preedit separate syllables
    bool letter_labels = false;
    int hovered = -1;          // candidate under the mouse
    bool above_caret = false;  // the caret is at the bottom of the screen
    bool high_contrast = false;
    MixedView mixed;           // open: the line of 混输 over the page
    MixedTexts mixed_texts;
    ExpandedCandidateView expanded;  // issue #69: open (horizontal), or closed with its button
    SIZE monitor = {1920, 1080};
};

struct SkinPreviewDecoration {
    std::string id;
    bool back_layer = false;
    RECT rect{}, visible{};
    SkinHideReason hidden = SkinHideReason::kShown;
};

struct SkinPreview {
    SkinBitmap box;     // the candidate window
    SkinBitmap window;  // the box with its shadow and decorations
    RECT box_rect{}, window_rect{}, caret_rect{}, monitor_rect{}, shadow_rect{};
    bool layered = false;  // the box has per-pixel alpha
    bool above_caret = false;
    std::string font;      // the font in use
    std::vector<SkinPreviewDecoration> decorations;
};

// `config` is a loaded configuration without a skin (themes loaded); `skin` (may be null) is put
// on a copy of it for state.layout, choosing the theme by SkinPackage::base.
bool render_skin_preview(const Config& config, std::shared_ptr<const SkinPackage> skin,
                         const SkinPreviewState& state, SkinPreview* preview,
                         std::string* error = nullptr);

}  // namespace cxxime

#endif  // CXXIME_SKIN_RENDER_H_
