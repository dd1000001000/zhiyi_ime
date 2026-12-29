// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Two models that each give the same words a score, made one (dev/design/local-model/scoring-interface.md): the
// present model of word choice or next words, and the 0.5B of 高级模型 or the user's own model in its place. Also what
// the 0.5B reads as the typed input.
#ifndef CXXIME_WORD_SCORES_H_
#define CXXIME_WORD_SCORES_H_

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace cxxime {

struct Config;
class Dict;

// ln P of a word up to a constant the whole list shares; nullopt: no opinion.
using Score = std::optional<double>;

// One ln p per word, summing to 1 over all scored words. Words both scored: each side is made a softmax over just
// these, and the two are averaged, `weight_b` for b. A word one side scored keeps that side's value on the same scale.
// Neither: nullopt. NaN and infinities are no opinion. Lists of different lengths: `a` alone counts.
std::vector<Score> average_scores(const std::vector<Score>& a, const std::vector<Score>& b, double weight_b);

// Best first, unscored ones last, ties in their order.
std::vector<std::size_t> order_by_score(const std::vector<Score>& scores);

// What the choice LoRA reads as the typed input, in the units it was trained with, joined by spaces.
std::string pinyin_units(const std::string& keys);     // "woshizh" -> "wo shi zh"; ' separates; the longest syllable first
// Typed full pinyin, cut where the words of `dict` are most likely (issue #106): "keneng" -> "ke neng", not "ken eng". Only
// the system's words count, so that the training data can be cut by the same code. What is one syllable stays one (xian).
std::string pinyin_units(const std::string& keys, const Dict& dict);
std::string zhuyin_units(const std::string& symbols);  // "ㄋㄧˇ ㄏㄠˇ" -> "su3 cl3" (the 大千 keys, whatever the layout)
// "pc" with "pin:cap" -> "p c": how much of each of the word's syllables was typed. Keys that are not their
// beginnings (the lazy sounds): the syllables in full. `syllables` are joined by ' or :.
std::string jyutping_units(const std::string& keys, const std::string& syllables);

// The name 高级模型 has for the shape table in use: "wubi", "hant_wubi", "cangjie3", "cangjie5", "quick", "array"; "" for
// an imported table and for the methods that are none.
std::string table_scheme(const Config& config);

// A word a source of next words proposes.
struct ProposedWord {
    std::string text;
    Score ln_p;
    bool mark = false;  // a punctuation mark: only the source scores it
};
// Two sources that each propose words of their own: those of `other` join `pool`, and what is returned is `other`'s score
// of every word there, `second` of next_words_page. A word only one side has counts as next to impossible for the other:
// as "no opinion", one common word far down a list would make all the others of that list look likely. A mark both have
// stays the pool's.
std::vector<Score> join_proposed(std::vector<ProposedWord>* pool, const std::vector<ProposedWord>& other);
// The page of next words. `second`: the 0.5B's scores of the words of `pool` that are no marks, in their order.
// 64-bit only (next_words_page.cc).
std::vector<std::string> next_words_page(const Config& config, const std::vector<ProposedWord>& pool,
                                         const std::vector<Score>& second, std::size_t count);

}  // namespace cxxime

#endif  // CXXIME_WORD_SCORES_H_
