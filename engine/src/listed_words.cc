// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/listed_words.h>

#include <algorithm>
#include <numeric>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>

#include <cxxime/dict.h>

namespace cxxime {

void remove_common_words(const Dict& system, int common, std::vector<ExtensionWord>* words) {
    if (words->empty()) return;
    const std::unordered_set<std::string_view> texts = system.texts_used(common);
    words->erase(std::remove_if(words->begin(), words->end(), [&](const ExtensionWord& word) { return texts.count(word.text) != 0; }),
                 words->end());
}

ListedWords::ListedWords(std::vector<ExtensionWord> words) : words_(std::move(words)) {
    std::sort(words_.begin(), words_.end(), [](const ExtensionWord& a, const ExtensionWord& b) {
        return std::tie(a.code, a.text, a.imported) < std::tie(b.code, b.text, b.imported);
    });
    words_.erase(std::unique(words_.begin(), words_.end(), [](const ExtensionWord& a, const ExtensionWord& b) {
        return a.code == b.code && a.text == b.text;
    }), words_.end());
    by_text_.resize(words_.size());
    std::iota(by_text_.begin(), by_text_.end(), 0u);
    std::sort(by_text_.begin(), by_text_.end(),
              [&](std::uint32_t a, std::uint32_t b) { return words_[a].text < words_[b].text; });
    for (std::uint32_t i = 0; i < words_.size(); ++i) {
        if (!words_[i].imported) mine_.push_back(i);
    }
}

ListedWords::Range ListedWords::read_as(const Range& among, std::string_view reading) const {
    const auto place = [this](std::size_t at) { return words_.begin() + static_cast<std::ptrdiff_t>(at); };
    const auto first = std::lower_bound(place(among.first), place(among.last), reading,
                                        [](const ExtensionWord& word, std::string_view code) { return word.code < code; });
    const auto last = std::upper_bound(first, place(among.last), reading,
                                       [](std::string_view code, const ExtensionWord& word) { return code < word.code; });
    return {static_cast<std::size_t>(first - words_.begin()), static_cast<std::size_t>(last - words_.begin())};
}

ListedWords::Range ListedWords::going_on(const Range& among, std::string_view reading) const {
    // "a:li" stands between "a:" and "a;", the character behind the separator.
    const std::string begin = std::string(reading) + ':', end = std::string(reading) + ';';
    return {read_as(among, begin).first, read_as(among, end).first};
}

std::vector<const ExtensionWord*> ListedWords::with_text(std::string_view text) const {
    std::vector<const ExtensionWord*> found;
    auto at = std::lower_bound(by_text_.begin(), by_text_.end(), text,
                               [this](std::uint32_t index, std::string_view wanted) { return words_[index].text < wanted; });
    for (; at != by_text_.end() && words_[*at].text == text; ++at) found.push_back(&words_[*at]);
    return found;
}

std::vector<const ExtensionWord*> ListedWords::begun_with(std::string_view text) const {
    std::vector<const ExtensionWord*> found;
    auto at = std::upper_bound(by_text_.begin(), by_text_.end(), text,
                               [this](std::string_view wanted, std::uint32_t index) { return wanted < words_[index].text; });
    for (; at != by_text_.end() && words_[*at].text.compare(0, text.size(), text) == 0; ++at) found.push_back(&words_[*at]);
    return found;
}

}  // namespace cxxime
