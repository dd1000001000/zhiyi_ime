// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_LAYOUT_H_
#define CXXIME_LAYOUT_H_

#include <string>
#include <vector>

#include <windows.h>

#include <cxxime/render_context.h>

namespace cxxime {

struct Candidate;
struct LayoutConfig;

struct LayoutResult {
    std::vector<CandidateRect> rects;
    int width = 0;
    int height = 0;
    int row_height = 0;  // measured font height in pixels
    int gloss_lines = 0;  // horizontal: lines of learning mode translations under the candidates
};

struct PageNavigationMetrics {
    int button_width = 0;
    int gap = 0;
    int leading_gap = 0;
    // The glass look (NOTES §2): 22 x 28 DIP buttons after a 1 px line `separator_offset` pixels
    // right of the last pill. 0 = the old look (the row's height, no line).
    int button_height = 0;
    int separator_offset = 0;
};

PageNavigationMetrics candidate_page_navigation_metrics(UINT dpi, bool glass = false);

// The glass look's layout (User 2026-12-09, dev/candidate_glass/NOTES.md §2) on top of the
// LayoutConfig values it comes with (glass_layout_config): labels and annotations measured in
// their smaller fonts, and the window's edge `edge` pixels outside the pills rather than the
// margin after the content.
struct GlassLayout {
    bool enabled = false;
    int edge = 0;  // physical pixels
};

// Returns the automatic candidate-window width limit in physical pixels.
int calculate_auto_candidate_window_max_width(int work_area_width, float dpi_scale);

// Weasel-style: measure label + text separately, compute sub-rects, highlight = Inflate(text_bounds, hilite_padding)
// page_total: when > 1, reserve space for page nav buttons in horizontal layout
// Learning mode translations go under their candidates, wrapped onto more lines when long; the
// page gets the lines its longest one needs, at least `min_gloss_lines` (the window keeps the
// height while typing; the row is centred in lines it does not need). No translation on the page and min_gloss_lines 0: no gloss lines.
// expand_button_width > 0 (issue #69): room for the expanded panel's open / close button after
// the page arrows, kept like theirs.
LayoutResult calculate_horizontal_layout(HDC hdc,
    const std::vector<Candidate>& candidates,
    const std::string& font_name, int font_size,
    const LayoutConfig& cfg, int page_total = 1, UINT dpi = USER_DEFAULT_SCREEN_DPI,
    bool letter_labels = false, const GlassLayout& glass = {}, int min_gloss_lines = 0,
    int expand_button_width = 0);

// A learning mode translation in lines at most `width` pixels wide in `font`: broken after a
// space or around a CJK character, inside a word only when the word alone is wider.
std::vector<std::wstring> wrap_gloss_lines(HDC hdc, HFONT font, const std::wstring& text,
                                           int width);

LayoutResult calculate_vertical_layout(HDC hdc,
    const std::vector<Candidate>& candidates,
    const std::string& font_name, int font_size,
    const LayoutConfig& cfg, UINT dpi = USER_DEFAULT_SCREEN_DPI, bool letter_labels = false,
    const GlassLayout& glass = {});

} // namespace cxxime
#endif
