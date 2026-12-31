// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_EXPANDED_CELLS_H_
#define CXXIME_EXPANDED_CELLS_H_

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace cxxime {

// Issue #69 (user 12-17): the expanded panel's cells. One cell holds kExpandedCellUnits display
// units (three Chinese characters); a longer candidate takes as many cells side by side as it
// needs (WeChat style), at most a whole row, where it is cut in the middle if still too wide.
// The engine decides the spans and the rows; the window sizes a cell so the units fit.
constexpr int kExpandedCellUnits = 6;

// A code point's display units: 2 for the wide ones (CJK, kana, hangul, fullwidth forms, emoji),
// else 1.
inline int display_units(std::uint32_t cp) {
    const bool wide = (cp >= 0x1100 && cp <= 0x115F) ||   // hangul jamo
                      (cp >= 0x2600 && cp <= 0x27BF) ||   // symbols and dingbats (emoji)
                      (cp >= 0x2E80 && cp <= 0xA4CF) ||   // CJK, kana, CJK punctuation
                      (cp >= 0xAC00 && cp <= 0xD7A3) ||   // hangul syllables
                      (cp >= 0xF900 && cp <= 0xFAFF) ||   // CJK compatibility
                      (cp >= 0xFE30 && cp <= 0xFE4F) ||   // CJK compatibility forms
                      (cp >= 0xFF00 && cp <= 0xFF60) ||   // fullwidth forms
                      (cp >= 0xFFE0 && cp <= 0xFFE6) ||
                      (cp >= 0x1F000 && cp <= 0x1FAFF) || // emoji
                      (cp >= 0x20000 && cp <= 0x3FFFD);   // CJK extensions
    return wide ? 2 : 1;
}

// The display units of UTF-8 text.
inline int display_units(const std::string& utf8) {
    int units = 0;
    std::size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char lead = static_cast<unsigned char>(utf8[i]);
        std::size_t length = 1;
        std::uint32_t cp = lead;
        if (lead >= 0xF0) {
            length = 4;
            cp = lead & 0x07;
        } else if (lead >= 0xE0) {
            length = 3;
            cp = lead & 0x0F;
        } else if (lead >= 0xC0) {
            length = 2;
            cp = lead & 0x1F;
        }
        for (std::size_t k = 1; k < length && i + k < utf8.size(); ++k) {
            cp = (cp << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3F);
        }
        units += display_units(cp);
        i += length;
    }
    return units;
}

// The comment (the hint in parentheses: a pinyin reading, aux code letters, ...) is drawn
// smaller than the text (user 12-17: "实 (shi)" takes one cell): it counts at this percentage of
// the text size, the glass look's annotation font (kGlassAnnotationScale, 0.74). A skin that
// draws it larger gets wider cells instead (calculate_expanded_layout), so a count always fits.
constexpr int kExpandedHintPercent = 74;

// A comment character's advance in thousandths of an em at the text size: printable ASCII as
// Microsoft YaHei UI (the default font) draws it plus 50 for the pixel rounding of a small font;
// the middle dot the same; a pinyin vowel with a tone mark (and ü) as its plain vowel; anything
// else a full em (CJK and the rest). The window checks its own font against these numbers.
inline int expanded_hint_advance(std::uint32_t cp) {
    static constexpr short kAscii[95] = {
        296, 313, 436, 638, 586, 890, 870, 256, 334, 334, 455, 742, 241, 433, 241, 427,
        586, 586, 586, 586, 586, 586, 586, 586, 586, 586, 241, 241, 742, 742, 742, 483,
        1031, 704, 627, 669, 762, 550, 531, 744, 773, 294, 396, 635, 513, 977, 813, 815,
        612, 815, 653, 577, 573, 747, 676, 1018, 645, 604, 620, 334, 416, 334, 742, 448,
        295, 553, 639, 501, 640, 567, 347, 640, 616, 266, 267, 544, 266, 937, 616, 636,
        639, 640, 382, 463, 373, 616, 525, 790, 507, 529, 492, 334, 269, 334, 742};
    constexpr int kMargin = 50;
    switch (cp) {  // the tone marks of pinyin, and ü
    case 0x0101: case 0x00E1: case 0x01CE: case 0x00E0: cp = 'a'; break;
    case 0x0113: case 0x00E9: case 0x011B: case 0x00E8: cp = 'e'; break;
    case 0x012B: case 0x00ED: case 0x01D0: case 0x00EC: cp = 'i'; break;
    case 0x014D: case 0x00F3: case 0x01D2: case 0x00F2: cp = 'o'; break;
    case 0x016B: case 0x00FA: case 0x01D4: case 0x00F9: case 0x00FC:
    case 0x01D6: case 0x01D8: case 0x01DA: case 0x01DC: cp = 'u'; break;
    case 0x00B7: return 241 + kMargin;  // the middle dot of "shi · R"
    default: break;
    }
    if (cp >= 0x20 && cp <= 0x7E) return kAscii[cp - 0x20] + kMargin;
    return 1000 + kMargin;
}

// Calls `f(cp)` for each code point of UTF-8 text.
template <class F>
inline void for_each_code_point(const std::string& utf8, F&& f) {
    std::size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char lead = static_cast<unsigned char>(utf8[i]);
        std::size_t length = 1;
        std::uint32_t cp = lead;
        if (lead >= 0xF0) {
            length = 4;
            cp = lead & 0x07;
        } else if (lead >= 0xE0) {
            length = 3;
            cp = lead & 0x0F;
        } else if (lead >= 0xC0) {
            length = 2;
            cp = lead & 0x1F;
        }
        for (std::size_t k = 1; k < length && i + k < utf8.size(); ++k) {
            cp = (cp << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3F);
        }
        f(cp);
        i += length;
    }
}

// The units of a comment as its cell shows it, " (comment)" at kExpandedHintPercent: a unit is
// half an em of the text, so "实 (shi)" is 2 + 4 units and fits one cell. 0 without a comment.
inline int expanded_hint_units(const std::string& comment) {
    if (comment.empty()) return 0;
    long long advance = 0;
    for_each_code_point(" (" + comment + ")",
                        [&](std::uint32_t cp) { advance += expanded_hint_advance(cp); });
    const long long scaled = advance * kExpandedHintPercent;  // in 1/100000 em
    return static_cast<int>((scaled + 49999) / 50000);
}

// A candidate's units as its cell shows it: the text, the comment as " (comment)" (the layout's
// format_comment, drawn smaller: expanded_hint_units) and the recommendation star (2).
inline int expanded_candidate_units(const std::string& text, const std::string& comment,
                                    bool recommended) {
    int units = display_units(text) + expanded_hint_units(comment);
    if (recommended) units += 2;
    return units;
}

// The cells a candidate of `units` takes in a row of `columns`.
inline int expanded_span(int units, int columns) {
    const int span = (units + kExpandedCellUnits - 1) / kExpandedCellUnits;
    return (std::clamp)(span, 1, (std::max)(1, columns));
}

// Number of visible candidates that fit on the first row. The caller supplies
// the displayed units, including any method-specific hint.
template <typename Units>
inline int expanded_first_row_count(int visible, int columns, Units units) {
    int used = 0;
    for (int i = 0; i < visible; ++i) {
        used += expanded_span(units(i), columns);
        if (used > columns) return i;
    }
    return visible;
}

// Greedy rows: each row takes the candidates that fit in `columns` cells, in order; the next one
// starts a new row. Returns each row's first candidate (an index into `spans`). Adding spans at
// the end never moves an earlier candidate.
inline std::vector<int> pack_expanded_rows(const std::vector<int>& spans, int columns, int first_row_limit = 0) {
    std::vector<int> row_first;
    int used = columns;  // a full "row before": the first candidate starts row 0
    for (int i = 0; i < static_cast<int>(spans.size()); ++i) {
        const int span = (std::clamp)(spans[static_cast<std::size_t>(i)], 1, (std::max)(1, columns));
        if (used + span > columns || (i == first_row_limit && row_first.size() == 1)) {
            row_first.push_back(i);
            used = 0;
        }
        used += span;
    }
    return row_first;
}

} // namespace cxxime

#endif // CXXIME_EXPANDED_CELLS_H_
