// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Puts the words of the chart together: for every key the best beginnings of a sentence that end there, each a word
// after an earlier beginning. The score is ln P by the language model after the text before the caret, less the prices
// of how the keys were read, plus what the user's own picks gain.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "lattice/lattice_tables.h"
#include "lattice/word_chart.h"

namespace cxxime::lattice {

// A beginning of a sentence: its last word and the beginning before that.
struct Sentence {
    std::int32_t before = -1;  // -1: no words yet
    FoundWord found;
    std::uint16_t words = 0;
    std::uint8_t slips = 0;
    bool initials = false;
    bool by_initials = true;  // only the initial of every syllable
    bool letters = false;  // a word with letters among them
    bool coded = false;    // a word with a letter of an aux code
    // The last two words for the language model (-1: none, or not known to it) and what it keeps about them.
    std::int32_t u = -1;
    std::int32_t v = -1;
    std::int64_t history = -1;
    float language = 0.0f;
    float price = 0.0f;
    float bonus = 0.0f;
    float left_over = 0.0f;  // of a first word: for the keys after it, which will cost something too
    float score() const { return language - price + bonus; }
};

class SentenceSearch {
public:
    explicit SentenceSearch(std::shared_ptr<const LatticeTables> tables);

    void set_context(const std::string& context);
    // Reads the keys; what an earlier call read of the same keys is kept. `closed`: a separator was typed after them, so
    // the last syllable is not being typed any more. `has_code`: for the codes among the keys, empty without any. False
    // when `cancel` became true: then there is no result, and the keys read so far are kept for the next call.
    bool read(const std::vector<Key>& keys, bool closed, HasCode has_code, const std::atomic<bool>* cancel);

    // The sentences for all the keys, best first. When not all can be read, those for as many as can: what these keys
    // would give alone, and so for the words below.
    const std::vector<Sentence>& sentences() const { return sentences_; }
    // The words from the first key to an earlier one than the last whose left keys can be read, best first by their
    // scores less left_over.
    std::vector<Sentence> first_words() const;
    // The same with those to the last key, and all of them: nothing the limits left out is missing. Slips are not read.
    // Behind them the words that go on after the last key. Their steps are in `chart`, which this fills. Slower, for
    // the later pages.
    std::vector<Sentence> all_first_words(WordChart* chart) const;

    // Whether syllables may be typed by their initial anywhere. If not, a sentence is so only from end to end, to make a
    // word of the same text as likely as it is (readings_of); it is none to show.
    bool initials_inside() const { return initials_inside_; }

    const Sentence& at(std::int32_t index) const { return kept_[index]; }
    const WordChart& chart() const { return chart_; }
    const LatticeTables& tables() const { return *tables_; }

private:
    void cut(std::size_t keys);
    void add_key(const Key& key, bool last);
    bool reads_whole_syllables(const std::vector<Key>& keys, bool closed) const;
    void extend(Place from, const std::vector<FoundWord>& words, std::vector<Sentence>* sentences) const;
    std::vector<bool> readable_rests() const;
    void count_whole_bonus(std::vector<Sentence>* sentences) const;
    void count_as_split(std::size_t keys, std::size_t first, std::vector<Sentence>* words) const;
    std::vector<Sentence> best_of(std::vector<Sentence> sentences, int limit, double gap) const;
    void keep(Place place, const std::vector<Sentence>& sentences);
    std::vector<Sentence> sorted_first_words(const std::vector<std::vector<FoundWord>>& found) const;
    std::string_view text_of(const FoundWord& found) const;

    std::shared_ptr<const LatticeTables> tables_;
    WordChart chart_;
    std::vector<Key> keys_;
    HasCode has_code_;
    std::vector<Sentence> kept_;                    // the beginnings of all places, after one another
    std::vector<std::vector<std::int32_t>> ends_;  // by place: which of them end there
    std::vector<std::size_t> marks_;               // by the number of keys: how many were kept before it
    std::vector<Sentence> sentences_;
    bool closed_ = false;
    bool initials_inside_ = true;  // LatticeTables::initials_apart: not for these keys
    bool slips_ = true;  // whether the result has readings with slips
};

}  // namespace cxxime::lattice
