// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_MIXED_WORD_LIST_INTERNAL_H_
#define CXXIME_MIXED_WORD_LIST_INTERNAL_H_

#include <cstddef>
#include <string_view>
#include <vector>

namespace cxxime::word_list_detail {

// The same headings, CSV quoting, weights and syllables as the text reader.
struct Heading {
    bool found = false;
    std::vector<std::size_t> columns;  // word, pinyin and optional weight
    bool translations = false;
    bool weights = false;
};

enum class PlainRow { kInvalid, kPinyin, kEnglish, kWeight };
Heading text_heading(std::string_view line);
PlainRow plain_row(std::string_view line, const Heading& heading);

}  // namespace cxxime::word_list_detail

#endif  // CXXIME_MIXED_WORD_LIST_INTERNAL_H_
