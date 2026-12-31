// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_MIXED_WORD_LIST_H_
#define CXXIME_MIXED_WORD_LIST_H_

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

struct MixedWordRow {
    std::size_t line;   // One-based physical line in the original file.
    std::string text;   // Original UTF-8, without BOM or line ending.
    std::string kind;   // word (including a heading), follower, emoji, self, choose or invalid.
    bool heading = false;  // Keep with ordinary rows only when there is data under it.
};

// For .txt, .tsv and .csv. A follower or exposed contact starts a mixed preview. On false
// rows is cleared and the normal importer can process the original bytes unchanged.
// Keep repeated rows for the respective importers to count. Show "choose" rows for confirmation.
bool split_mixed_word_list(std::string_view bytes, std::vector<MixedWordRow>* rows);

}  // namespace cxxime

#endif  // CXXIME_MIXED_WORD_LIST_H_
