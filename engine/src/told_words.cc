// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/told_words.h>

#include <algorithm>
#include <cstdint>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>

#include <cxxime/dict.h>
#include <cxxime/mixed_align.h>
#include <cxxime/word_gap.h>

namespace cxxime {
namespace {

constexpr std::size_t kShortestDictionaryWord = 4, kLongestDictionaryWord = 8;  // characters
constexpr std::size_t kLongestSyllable = 6;                                      // letters
constexpr std::size_t kBegunCharacters = 2;

std::size_t characters(std::string_view text) {
    return static_cast<std::size_t>(
        std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

std::vector<std::string> syllables_of(std::string_view reading) {
    std::vector<std::string> syllables(1);
    for (const char c : reading) {
        if (c == ':') syllables.emplace_back();
        else syllables.back() += c;
    }
    return syllables;
}

// A stretch of the places and one way to read it, in the order the words are told.
struct Stretch {
    std::size_t length = 0, first = 0;
    std::vector<std::string> syllables;
    bool operator<(const Stretch& other) const {
        return std::tie(other.length, first, syllables) < std::tie(length, other.first, other.syllables);
    }
};

// Finds where a reading stands in the places.
class Finder {
public:
    explicit Finder(const std::vector<ReadPlace>& places) : places_(places) {
        for (std::size_t i = 0; i < places.size(); ++i) {
            for (const std::string& syllable : places[i]) starts_[syllable].push_back(i);
        }
    }

    // `length`: characters of the word. The reading may be letters without separators.
    void find(std::string_view reading, std::size_t length, std::set<Stretch>* found) {
        const std::size_t colon = reading.find(':');
        const bool separated = colon != std::string_view::npos;
        for (std::size_t end = separated ? colon : 1; end <= (std::min)(reading.size(), kLongestSyllable); ++end) {
            const auto starts = starts_.find(reading.substr(0, end));
            if (starts != starts_.end()) {
                for (const std::size_t first : starts->second) {
                    stretch_ = {length, first, {std::string(starts->first)}};
                    if (first + length <= places_.size()) go_on(reading, end, separated, found);
                }
            }
            if (separated) break;
        }
    }

private:
    void go_on(std::string_view reading, std::size_t at, bool separated, std::set<Stretch>* found) {
        const std::size_t read = stretch_.syllables.size();
        if (read == stretch_.length) {
            if (at == reading.size()) found->insert(stretch_);
            return;
        }
        if (separated && (at >= reading.size() || reading[at++] != ':')) return;
        for (const std::string& syllable : places_[stretch_.first + read]) {
            if (reading.compare(at, syllable.size(), syllable) != 0) continue;
            stretch_.syllables.push_back(syllable);
            go_on(reading, at + syllable.size(), separated, found);
            stretch_.syllables.pop_back();
        }
    }

    const std::vector<ReadPlace>& places_;
    std::unordered_map<std::string_view, std::vector<std::size_t>> starts_;
    Stretch stretch_;
};

// Adds the words of these stretches, `words_of` giving those of one. At most `most`.
template <class WordsOf>
void tell(const std::set<Stretch>& stretches, std::size_t most, const WordsOf& words_of, std::vector<std::string>* words) {
    for (const Stretch& stretch : stretches) {
        for (const Candidate& word : words_of(stretch.syllables)) {
            if (most == 0) return;
            if (characters(word.text) != stretch.length) continue;
            if (std::find(words->begin(), words->end(), word.text) != words->end()) continue;
            words->push_back(word.text);
            --most;
        }
    }
}

}  // namespace

std::vector<ReadPlace> places_of_text(std::string_view text, const CharReadings& readings) {
    std::vector<ReadPlace> places;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t begin = at;
        utf8_code_point_at(text, &at);
        const std::vector<std::string>* found = readings.find(text.substr(begin, at - begin));
        places.push_back(found != nullptr ? *found : ReadPlace());
    }
    return places;
}

void tell_own_words(const Dict& dict, const std::vector<ReadPlace>& places, bool learned, std::size_t most,
                    std::vector<std::string>* words) {
    if (most == 0) return;
    // One pass over the user's words: there are few, and they change with every commit.
    std::set<Stretch> found;
    Finder finder(places);
    dict.visit_user_words(learned, [&](std::string_view text, std::string_view reading) {
        const std::size_t length = characters(text);
        if (length >= 2) finder.find(reading, length, &found);
    });
    tell(found, most, [&](const auto& syllables) { return dict.own_words_read_as(syllables, learned); }, words);
}

void tell_dictionary_words(const Dict& dict, const std::vector<ReadPlace>& places, std::size_t most,
                           std::vector<std::string>* words) {
    if (most == 0) return;
    std::set<Stretch> found;
    Stretch stretch;
    const auto go_on = [&](auto&& self, const Dict::WordRange& range) -> void {
        const std::size_t read = stretch.syllables.size(), next = stretch.first + read;
        if (read >= kShortestDictionaryWord && !dict.words_of(range).empty()) {
            stretch.length = read;
            found.insert(stretch);
        }
        if (read == kLongestDictionaryWord || next == places.size()) return;
        for (const std::string& syllable : places[next]) {
            const Dict::WordRange longer = dict.narrowed(range, dict.syllable_to_id(syllable));
            if (longer.empty()) continue;
            stretch.syllables.push_back(syllable);
            self(self, longer);
            stretch.syllables.pop_back();
        }
    };
    for (stretch.first = 0; stretch.first < places.size(); ++stretch.first) go_on(go_on, dict.all_words());
    const auto words_of = [&](const std::vector<std::string>& syllables) {
        Dict::WordRange range = dict.all_words();
        for (const std::string& syllable : syllables) range = dict.narrowed(range, dict.syllable_to_id(syllable));
        return dict.words_of(range);
    };
    tell(found, most, words_of, words);
}

std::string rest_of_word(std::string_view word, std::string_view before) {
    if (word.empty()) return {};
    for (std::size_t length = (std::min)(before.size(), word.size() - 1); length > 0; --length) {
        if ((static_cast<unsigned char>(word[length]) & 0xC0) == 0x80) continue;  // inside a character
        const std::string_view begun = word.substr(0, length);
        if (before.substr(before.size() - length) == begun && characters(begun) >= kBegunCharacters) {
            return std::string(word.substr(length));
        }
    }
    return {};
}

std::vector<std::string> own_words_begun(const Dict& dict, std::string_view before, bool learned, std::size_t most) {
    std::vector<std::string> words;
    if (most == 0) return words;
    struct Begun {
        std::string text, reading;
        std::size_t typed = 0;  // bytes of it
        int frequency = -1;     // -1: no own word
    };
    std::vector<Begun> found;
    dict.visit_user_words(learned, [&](std::string_view text, std::string_view reading) {
        const std::size_t rest = rest_of_word(text, before).size();
        if (rest > 0) found.push_back({std::string(text), std::string(reading), text.size() - rest});
    });
    for (Begun& word : found) {
        for (const Candidate& own : dict.own_words_read_as(syllables_of(word.reading), learned)) {
            if (own.text == word.text) word.frequency = own.frequency;
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const Begun& a, const Begun& b) {
        return a.typed != b.typed ? a.typed > b.typed : a.frequency > b.frequency;
    });
    for (const Begun& word : found) {
        if (words.size() == most) break;
        if (word.frequency < 0 || std::find(words.begin(), words.end(), word.text) != words.end()) continue;
        words.push_back(word.text);
    }
    return words;
}

}  // namespace cxxime
