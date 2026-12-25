// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Signs the 0.5B model cannot write: its vocabulary was cut to Chinese, English and their marks. 混输 (mixed_align.cc) and
// 改错 (text_correction.cc) leave them as the user wrote them.
#ifndef CXXIME_KEPT_SIGNS_H_
#define CXXIME_KEPT_SIGNS_H_

#include <algorithm>
#include <iterator>
#include <string_view>

namespace cxxime {

// Everything but ASCII, the usual Chinese characters, blanks, and the marks of Chinese and English text: ¥ € ° ± ㎡, emoji,
// kana, Korean, ï ü ñ, 𠮷.
inline bool is_kept_sign(char32_t c) {
    struct Range {
        char32_t first, last;
    };
    static constexpr Range kWritten[] = {
        {0x0000, 0x00A0}, {0x00B7, 0x00B7},  // ·
        {0x2000, 0x200C}, {0x2010, 0x201F},  // – — ‘ ’ “ ”; not U+200D, which joins emoji
        {0x2026, 0x202F}, {0x205F, 0x2060},  // …
        {0x3000, 0x303F}, {0x30FB, 0x30FB},  // 、。《》「」 ・
        {0x4E00, 0x9FFF}, {0xFEFF, 0xFEFF}, {0xFF01, 0xFF65},  // full width
        {0xFFFC, 0xFFFC},                    // an object in the text
    };
    return std::none_of(std::begin(kWritten), std::end(kWritten),
                        [&](const Range& range) { return c >= range.first && c <= range.last; });
}

// Two keys that are one operator of code. Not --, which is often a dash.
inline bool is_code_operator(char32_t first, char32_t second) {
    static constexpr std::u32string_view kOperators[] = {U"&&", U"||", U"==", U"!=", U"<=", U">=", U"=>", U"->", U"+=", U"-=",
                                                         U"*=", U"/=", U"++", U"<<", U">>", U"::", U"**"};
    return std::any_of(std::begin(kOperators), std::end(kOperators),
                       [&](std::u32string_view text) { return text[0] == first && text[1] == second; });
}

}  // namespace cxxime

#endif  // CXXIME_KEPT_SIGNS_H_
