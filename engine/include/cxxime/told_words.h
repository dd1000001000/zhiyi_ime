// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The words the 0.5B model is told beside its input (uni::Prompt::words): the one way 混输, 改错 and 高级联想 choose them.
// Only words that fit are told: others make its answers worse.
#ifndef CXXIME_TOLD_WORDS_H_
#define CXXIME_TOLD_WORDS_H_

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

class CharReadings;
class Dict;

// The toneless syllables one character can be read as. Empty: no word goes over this place.
using ReadPlace = std::vector<std::string>;

// `text` without the little words at its ends (我 的 了 是 叫 …): 林晓梅 of 叫林晓梅, nothing of 我叫. Another text than
// `text`: that is a piece of a sentence, no word.
std::string_view without_little_words(std::string_view text);

// The places of a text: each character as the dictionary reads it.
std::vector<ReadPlace> places_of_text(std::string_view text, const CharReadings& readings);

// The user's own words (Dict::is_own_word) that read a stretch of `places`: those of imported lists behind the others
// (a list may have a word for every place), the longest first, then in the order of the places, then the most used. At most `most` are added to `words`. `learned`: those the program learned too
// (candidate_learning).
void tell_own_words(const Dict& dict, const std::vector<ReadPlace>& places, bool learned, std::size_t most,
                    std::vector<std::string>* words);
// The built-in dictionary's words of 4 to 8 characters, in the same way.
void tell_dictionary_words(const Dict& dict, const std::vector<ReadPlace>& places, std::size_t most,
                           std::vector<std::string>* words);

// The user's own words that begin with the end of `before` (two characters or more) and go on: those of imported
// lists behind the others, those with the most of it first.
std::vector<std::string> own_words_begun(const Dict& dict, std::string_view before, bool learned, std::size_t most);
// What is left of such a word: 智能 of 具身智能 after 具身. Empty: `before` does not end with a beginning of it.
std::string rest_of_word(std::string_view word, std::string_view before);

}  // namespace cxxime

#endif  // CXXIME_TOLD_WORDS_H_
