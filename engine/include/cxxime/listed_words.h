// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The Chinese words of the user's enabled word lists (自定义词表), those the system dictionary has too: they are the user's
// own words (Dict::is_own_word). Only looked up here; what they add to the candidates is ExtensionLexicon's.
#ifndef CXXIME_LISTED_WORDS_H_
#define CXXIME_LISTED_WORDS_H_

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include <cxxime/word_list.h>

namespace cxxime {

class Dict;

// For imported lists: takes out the words `system` uses this often or more, under any reading (我的). A file may hold
// 100,000 everyday words: told to the model, they spoil ordinary sentences; protected, they stop 改错.
void remove_common_words(const Dict& system, int common, std::vector<ExtensionWord>* words);

class ListedWords {
public:
    // The code of each: its syllables "a:li", or empty (known by its text only). One given twice is `imported` only when
    // both are.
    explicit ListedWords(std::vector<ExtensionWord> words);

    // Some of the words, in the order of their readings.
    struct Range {
        std::size_t first = 0, last = 0;
        bool empty() const { return first == last; }
    };
    Range all() const { return {0, words_.size()}; }
    // Those of `among` read as `reading`, and those that are read so and go on behind it.
    Range read_as(const Range& among, std::string_view reading) const;
    Range going_on(const Range& among, std::string_view reading) const;
    const ExtensionWord& at(std::size_t index) const { return words_[index]; }

    // The places of My words (not of an imported list).
    const std::vector<std::uint32_t>& mine() const { return mine_; }

    // One for each reading of the text.
    std::vector<const ExtensionWord*> with_text(std::string_view text) const;
    bool contains(std::string_view text) const { return !with_text(text).empty(); }
    // The longer words that begin with `text`.
    std::vector<const ExtensionWord*> begun_with(std::string_view text) const;

private:
    std::vector<ExtensionWord> words_;    // by reading, then text
    std::vector<std::uint32_t> by_text_;  // their places
    std::vector<std::uint32_t> mine_;
};

}  // namespace cxxime

#endif  // CXXIME_LISTED_WORDS_H_
