// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_RENDER_CONTEXT_H_
#define CXXIME_RENDER_CONTEXT_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include <cxxime/candidate.h>
#include <cxxime/candidate_presentation.h>

namespace cxxime {

// Candidate label: "1." .. "9.", and "0." for the tenth (selected with the 0 key); "a." "b." ...
// in V mode, whose digits are input.
inline std::wstring candidate_label(int index, bool letters = false) {
    if (letters) return std::wstring(1, static_cast<wchar_t>(L'a' + index)) + L".";
    return std::to_wstring((index + 1) % 10) + L".";
}

struct Color { uint8_t r, g, b, a; };

// User 2026-12-09: the built-in light and dark candidate themes are the glass look
// (dev/candidate_glass/NOTES.md §1). The colours the theme fields below cannot carry: alpha, and
// the parts the old look has no colour for. The theme fields themselves hold the opaque
// fallback's colours (what GDI, the opaque window and everything outside the box use).
struct GlassColors {
    // The colours over the backdrop hold WCAG AA over the worst backdrop (NOTES §1).
    Color tint{255, 255, 255, 179};     // the box over the backdrop (70%; the plan's alpha)
    Color opaque{247, 248, 250, 255};   // the box when the backdrop is off
    Color edge{0, 0, 0, 33};            // 1 px outer line over the backdrop
    Color edge_opaque{0, 0, 0, 38};     // ... over the opaque box
    Color rim{255, 255, 255, 179};      // the inner highlight along the top
    Color annotation{54, 60, 72, 255};  // " (x)" after a candidate
    Color on_highlight_secondary{255, 255, 255, 235};  // label, annotation, gloss on the pill
    Color recommend_from{19, 99, 216, 255}, recommend_to{116, 80, 228, 255};
    Color star_from{35, 82, 172, 255}, star_to{96, 62, 182, 255};
    Color star_selected_from{255, 255, 255, 245}, star_selected_to{255, 255, 255, 245};
    Color glow{156, 104, 255, 13}, glow_selected{255, 255, 255, 77};  // glow ~5% (user 2026-12-09)
    float wash_opacity = 0.10f;          // the gradient under a recommended, unselected candidate
    Color hover{19, 99, 216, 26};
    Color divider{0, 0, 0, 23};
    Color nav{54, 60, 72, 255}, nav_disabled{20, 25, 35, 61};
    Color gloss{54, 60, 72, 255};
    Color aux_error{119, 24, 19, 255};
    Color greyed{81, 86, 96, 255};       // candidates while the aux code matches nothing
};

struct Theme {
    Color background{255, 255, 255, 255};
    Color text{0, 0, 0, 255};               // normal candidate text
    Color comment_text{102, 102, 102, 255}; // normal candidate comment text
    Color label_text{128, 128, 128, 255};   // label "1. " text
    Color preedit_text{128, 128, 128, 255}; // preedit text
    Color preedit_separator{102, 102, 102, 255};
    Color preedit_cursor{0, 120, 215, 255}; // static cursor in popup preedit
    Color hilited_text{255, 255, 255, 255}; // highlighted candidate text
    Color hilited_back{0, 120, 215, 255};   // highlighted candidate background
    Color border{200, 200, 200, 255};       // window/separator border
    Color unsure{176, 96, 0, 255};          // 混输: the dotted line under a word the model is unsure of
    Color prev_page{128, 128, 128, 255};    // page nav arrow color
    Color next_page{128, 128, 128, 255};
    int font_size = 14;
    int preedit_font_size = 12;
    std::wstring font_name = L"Microsoft YaHei UI";
    // The built-in glass look (moon_light / moon_dark without a skin): its metrics, colours and
    // drawing. False for user skins, which keep the look they always had.
    bool glass_style = false;
    bool dark = false;  // the glass look's dark variant
    GlassColors glass;
    // The box wants the DWM backdrop behind it: the glass look, or a skin with "glass": true.
    bool backdrop = false;
};

// The glass look's labels ("1.") and annotations (" (x)") are smaller than the candidates
// (NOTES §2): 80% and 74% of the candidate font, on the candidates' baseline.
inline constexpr float kGlassLabelScale = 0.80f;
inline constexpr float kGlassAnnotationScale = 0.74f;

struct CandidateRect {
    int index;
    // Issue #69: a cell of the expanded panel's grid: its global index (a click selects it by
    // that, ExpandedCandidateView); -1 for the page's own candidates (row 0, `index`).
    int global_index = -1;
    std::wstring label;  // candidate_label()
    // Issue #69: the expanded panel labels only the highlight's row; the others keep the room.
    bool label_hidden = false;
    std::string text;
    std::string comment;
    RECT label_rect{};
    RECT text_rect{};
    RECT comment_rect{};
    RECT highlight_rect{};
    bool recommended = false;  // Laya's pick: sparkle at the top-right corner
    RECT mark_rect{};          // space reserved after the text for the sparkle
    std::string gloss;         // learning mode translation as shown ("n. now · adv. at present")
    // Vertical: a column after the candidates. Horizontal: under the candidate, `gloss` wrapped
    // into lines split by '\n', each `gloss_line_height` tall (0 in the vertical layout).
    RECT gloss_rect{};
    int gloss_line_height = 0;
};

// Where each line of a candidate's translation is drawn: the vertical layout's one line in
// gloss_rect, or the horizontal layout's lines one under another.
inline std::vector<std::pair<std::string, RECT>> gloss_lines(const CandidateRect& rect) {
    std::vector<std::pair<std::string, RECT>> lines;
    if (rect.gloss.empty()) return lines;
    if (rect.gloss_line_height <= 0) {
        lines.push_back({rect.gloss, rect.gloss_rect});
        return lines;
    }
    RECT line = rect.gloss_rect;
    std::size_t start = 0;
    while (start <= rect.gloss.size()) {
        std::size_t end = rect.gloss.find('\n', start);
        if (end == std::string::npos) end = rect.gloss.size();
        line.bottom = line.top + rect.gloss_line_height;
        lines.push_back({rect.gloss.substr(start, end - start), line});
        line.top = line.bottom;
        start = end + 1;
    }
    return lines;
}

// Width reserved after a recommended candidate for its sparkle mark.
inline int recommendation_mark_width(int row_height) { return row_height * 9 / 20; }

// Learning mode translations are drawn at 80% of the candidate font.
inline int gloss_font_point(int font_size) { return (std::max)(8, font_size * 4 / 5); }

// "n. now · adv. at present": the first `count` senses of an encoded translation.
inline std::string gloss_display_text(const std::string& encoded, std::size_t count) {
    std::string text;
    std::size_t used = 0;
    for (const GlossPart& part : decode_candidate_gloss(encoded)) {
        if (used++ == count) break;
        if (!text.empty()) text += " \xC2\xB7 ";  // " · "
        if (!part.label.empty()) text += part.label + " ";
        text += part.text;
    }
    return text;
}

Theme make_light_theme();
Theme make_dark_theme();
Theme get_theme(const std::string& scheme_name);

struct Config;
Theme build_theme_from_config(const Config& cfg);
bool is_dark(const Color& c);  // as a background

struct LayoutConfig;
struct SkinStyle;    // skin_painter.h
class SkinPainter;
struct MixedLayout;  // mixed_layout.h
enum class CandidateHoverTarget { None, Candidate, PreviousPage, NextPage, ExpandButton };
// AuxSuffix / AuxError: the aux-code lead key and letters (F1), in the accent colour, or in the
// warning colour when they match no candidate. Corrected (issue #64): typed keys the highlighted
// candidate reads as other letters, faded and struck through.
enum class PreeditRunKind { Converted, Active, Separator, AuxSuffix, AuxError, Corrected };

// F1 aux codes matching nothing: no theme has a warning colour, so one fixed red.
inline constexpr Color kAuxErrorColor{196, 43, 28, 255};

struct PreeditTextRun {
    std::string text;
    RECT rect{};
    PreeditRunKind kind = PreeditRunKind::Active;
    bool focused = false;
};

struct RenderContext {
    const std::vector<CandidateRect>* rects = nullptr;
    const Theme* theme = nullptr;
    const LayoutConfig* layout_cfg = nullptr;
    std::string preedit;
    size_t preedit_cursor = 0;
    bool preedit_cursor_in_focus = false;
    bool preedit_cursor_emphasized = false;
    Color preedit_cursor_idle{};
    int page_current = 1, page_total = 1;
    int highlighted = -1;
    // Seconds since the Laya recommendation mark appeared while it twinkles; < 0 = steady.
    float sparkle_t = -1.0f;
    CandidateHoverTarget hovered_target = CandidateHoverTarget::None;
    int hovered_candidate_index = -1;
    RECT preedit_rect{};
    RECT preedit_cursor_rect{};
    bool high_contrast = false;
    // F1 aux codes matching nothing: the list is greyed (comment colour) and has no highlight.
    bool candidates_greyed = false;
    std::vector<PreeditTextRun> preedit_runs;
    RECT page_indicator_rect{};
    RECT prev_button_rect{};
    RECT next_button_rect{};
    int preedit_text_height = 0;
    // A user skin: its extra colors (null without a skin or in high contrast), the painter of
    // its images (null when they are not drawn), the DPI scale and the preedit icon's place.
    const SkinStyle* skin = nullptr;
    SkinPainter* painter = nullptr;
    float scale = 1.0f;
    RECT preedit_icon_rect{};
    // A skin's corner_radius is the radius of the box's shape; without a skin the window region
    // keeps taking it as the size of the corner ellipse.
    bool true_corner = false;
    // The glass window (User 2026-12-09, dev/candidate_glass/NOTES.md §3). `translucent`: the
    // backdrop shows through the box, which is filled with `backdrop_tint` (else the theme's opaque
    // colours); text is then grayscale. `draw_edge`: DWM draws no border, the 1 px edge is drawn
    // here. `glass_corner`: the radius of the drawn box (0 when DWM rounds the window or it is
    // square). Page arrows: `nav_separator_x` > 0 draws the line before them (horizontal).
    bool translucent = false;
    bool draw_edge = false;
    float glass_corner = 0.0f;
    Color backdrop_tint{};
    int nav_separator_x = 0;
    // Issue #69, the expanded panel (expanded_layout.h): the button at row 0's right end (empty:
    // none), drawn open (an up arrow, collapses) or closed; the grid's scroll bar (empty track: no
    // bar). The cells are in `rects` after row 0's candidates.
    RECT expand_button_rect{};
    bool expand_button_open = false;
    RECT scrollbar_track_rect{};
    RECT scrollbar_thumb_rect{};
    // 混输: the line being typed, instead of the preedit; null: none.
    const MixedLayout* mixed = nullptr;
    // High contrast: the scroll bar's thumb in the full text colour, no faint track.
    bool scrollbar_solid = false;
};

} // namespace cxxime
#endif
