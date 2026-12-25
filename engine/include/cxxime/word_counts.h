// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The words 混输 cuts a sentence with (mixed_align.h) and how often each is written: data/words.zh-Hans.tsv and
// data/words.zh-Hant.tsv, made by data/tools/build_word_lists.py.
#ifndef CXXIME_WORD_COUNTS_H_
#define CXXIME_WORD_COUNTS_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/script_convert.h>

namespace cxxime {

class WordCounts {
public:
    // The list of a script: read when first asked for, let go with the last one who holds it. nullptr: no such file.
    static std::shared_ptr<const WordCounts> shared(bool traditional);
    // The contents of a file. `converter`: the Traditional list, which has one form of each character. nullptr: not a list.
    static std::shared_ptr<const WordCounts> parse(std::string text, std::shared_ptr<const ScriptConverter> converter = nullptr);

    // The text in the forms of the list (裏 -> 裡): what log_p takes.
    std::string in_list_forms(std::string_view text) const;
    // log10 P of a word; a character that is not in the list counts once. nullopt: any other text that is not in it.
    std::optional<double> log_p(std::string_view word) const;
    std::size_t size() const { return lines_.size(); }

private:
    std::string_view word_at(std::uint32_t line) const;

    std::string text_;                  // the file: "word<TAB>count" lines, sorted
    std::vector<std::uint32_t> lines_;  // where each begins
    double log_total_ = 0.0;
    std::shared_ptr<const ScriptConverter> converter_;
};

}  // namespace cxxime

#endif  // CXXIME_WORD_COUNTS_H_
