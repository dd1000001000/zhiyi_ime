// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the search gives out: a text and how the typed keys were read for it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "lattice/sentence_search.h"

namespace cxxime::lattice {

struct ReadSyllable {
    std::string syllable;  // "hao"
    std::size_t end = 0;   // the input byte after it, separators included
    ReadAs read_as = ReadAs::kFull;
    Slip slip = Slip::kNone;
    std::uint16_t mark = 0;  // the tone typed (Spelling::mark)
};

struct ReadWord {
    std::string text;
    std::string syllables;                                      // "ni:hao"
    std::uint8_t layer = 0;                                     // of LatticeTables::words: 0 the dictionary
    std::uint32_t entry = 0;                                    // in the dictionary file, or of the user words given
    std::uint32_t dictionary_entry = WordIndex::kNoEntry;  // the same word in the dictionary, when it has it
};

struct Reading {
    std::string text;
    std::vector<ReadWord> words;
    std::vector<ReadSyllable> syllables;  // of all words
    std::size_t consumed = 0;             // input bytes, separators after the last syllable included
    std::vector<std::size_t> corrected_keys;  // of slips: the input bytes read as other keys, ascending
    // The score and its parts: score = language - price + bonus.
    double score = 0.0;
    double language = 0.0;  // ln P by the n-gram model after the context
    double price = 0.0;     // of the ways its keys were read, and of its words after the first
    double in_full = 0.0;   // the part of `price` that syllables typed in full cost: a zhuyin one without its tone
    double bonus = 0.0;     // for the user's picks
    double left_over = 0.0;  // of a word that leaves keys for later: what they will cost
    bool longer = false;     // one word that goes on after the keys
    // Its place among all readings of the input, whole ones and first words.
    double place() const { return score - left_over; }

    // One word, of the dictionary or the user's, with every key typed as it is spelled.
    bool is_word_in_full() const { return words.size() == 1 && price <= in_full + 1e-3 && !longer; }
    // One word, only the initial of each of its syllables typed.
    bool is_word_by_initials() const;
    // The letters of aux codes typed after its syllables, in order (Spelling::mark).
    std::string code_letters() const;
    // Whether any syllable was read in this way.
    bool has(ReadAs read_as) const;
};

// The input as keys, and where each is in it.
struct TypedKeys {
    std::vector<Key> keys;
    std::vector<std::size_t> bytes;  // of each key
    std::size_t input_size = 0;
    bool closed = false;  // a separator was typed at the end

    // The input byte after the first `count` keys and the separators after them.
    std::size_t end_of(std::size_t count) const { return count < bytes.size() ? bytes[count] : input_size; }
};
// A code typed in the input, for the character whose syllable ends at the byte `at`.
struct TypedCode {
    std::size_t at = 0;
    std::string code;
};
TypedKeys typed_keys(std::string_view input, char separator, const std::vector<TypedCode>& codes = {});

// The readings of sentences found in `search`, best first, each text once: a text that is also one word is given as the
// word when that is read no dearer, as likely as the likelier of the two. `chart` holds the steps of their last words.
std::vector<Reading> readings_of(const std::vector<Sentence>& sentences, const SentenceSearch& search,
                                 const WordChart& chart, const TypedKeys& typed);

}  // namespace cxxime::lattice
