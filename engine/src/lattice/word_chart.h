// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Finds the words that the typed keys spell, for every stretch of keys, key by key: a word over keys 3-8 is one over
// keys 3-6 and one more syllable. A key adds the stretches that end at it and changes nothing before it, so the chart
// is cut back for Backspace and continued.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "lattice/lattice_tables.h"

namespace cxxime::lattice {

// A place in the keys where a syllable ends: 2 * the keys before it, and 1 more when the last two of them are swapped
// over the joint (nhiao, ni hao: after "nhi" the first syllable has read n and i, the next one starts with the h).
using Place = std::uint32_t;
inline Place place_after(std::size_t keys, bool across = false) { return static_cast<Place>(2 * keys + across); }
inline std::size_t keys_before(Place place) { return place / 2; }
inline bool is_across(Place place) { return (place & 1) != 0; }

// A key of the input.
struct Key {
    char key = 0;
    bool wall = false;  // a separator was typed before it, or a code: no syllable reaches over it
    std::vector<std::string> codes;  // typed after it: of the character whose syllable ends here
    bool operator==(const Key& other) const { return key == other.key && wall == other.wall && codes == other.codes; }
};
// Whether a character has a code typed after its syllable. Empty: no codes in the input.
using HasCode = std::function<bool(std::string_view character, const std::string& code)>;

// One syllable of a word as it was read.
struct Step {
    std::int32_t before = -1;  // the word's syllable before it; -1: none
    Place from = 0;
    Place to = 0;
    Spelling how;
};

struct FoundWord {
    const IndexedWord* word = nullptr;
    std::uint8_t layer = 0;  // of LatticeTables::words
    bool slip = false;
    bool initials = false;
    bool letter = false;  // a word with letters: U盘
    bool longer = false;  // it goes on after the keys: only its first syllables were typed
    float price = 0.0f;
    std::int32_t last_step = -1;
    bool by_initials = false;  // only the initial of every syllable
    bool coded = false;        // with a letter of an aux code after a syllable
};

class WordChart {
public:
    // `complete`: no limit on places and words, and no slips: for the full list of the words from the first key.
    explicit WordChart(std::shared_ptr<const LatticeTables> tables, bool complete = false);

    // Codes are binding, and an input that has any is read as typed: no slips. Before the first key.
    void set_codes(HasCode has_code) { has_code_ = std::move(has_code); }
    // Whether a word that is not the first may have some syllables typed by their initial, not all. Before the first key.
    void set_initials_inside(bool allowed) { initials_inside_ = allowed; }
    // Takes one more key.
    void add_key(const Key& key);
    void cut(std::size_t keys);  // back to the first `keys` keys

    // The words from `start` to the last key, for every start in rising order after each key: later keys go on from what
    // this finds. `across`: those that end with two keys swapped over the joint. `last`, when asked for: those whose
    // last syllable is only begun (the end of the input).
    void find(Place start, std::vector<FoundWord>* words, std::vector<FoundWord>* across, std::vector<FoundWord>* last);
    // Again, the words from the first key to an earlier one.
    std::vector<FoundWord> found(std::size_t keys) const;
    // The words that begin with all the keys and go on after them, the best `limit` ones. After find(0, ...).
    std::vector<FoundWord> longer_words(std::size_t limit) const;

    // Whether a syllable read so can have the codes after these keys: a character has them, and it is typed in full when
    // the keys can be read so (the code after "zhen" is of no 你, which "zhe n" would be).
    bool takes_codes(const Spelling& how, std::size_t keys) const;

    const Step& step(std::int32_t index) const { return steps_[index]; }
    // Whether a syllable read with a key left out has that very key after it, alone, as the next syllable (up to
    // `next_end`): the n of "riben" is that of 日本, not a word after "ribe". More keys may be one: "zhon gu" of 中国.
    bool left_out_key_is(std::int32_t last_step, Place next_end) const;
    Place first_syllable_end(const FoundWord& word) const;

private:
    // A place in a word tree that a stretch of keys leads to.
    struct Token {
        WordIndex::Node node = WordIndex::kRoot;
        std::uint8_t layer = 0;
        bool slip = false;      // a slip was read
        bool whole = true;      // every syllable typed in full
        bool letter = false;    // a letter of a letter word was read
        bool initials = false;
        bool by_initials = true;  // every syllable by its initial
        bool marked = false;
        float price = 0.0f;
        std::int32_t last_step = -1;
        std::uint64_t codes = 0;  // the letters of aux codes, by syllable; 0: none
    };
    struct NewToken {
        Token token;
        Step step;
    };
    struct TokenRange {
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
    };
    // A syllable that ends at the last key.
    struct Ending {
        Place from;
        Run<Spelling> spellings;
    };
    struct Mark {  // the sizes before a key was taken, to cut back to
        std::size_t tokens = 0;
        std::size_t steps = 0;
    };

    std::string keys_from(Place place) const;
    TokenRange read(Place start, const std::vector<Ending>& endings, bool across, std::size_t limit);
    void read_syllable(const Token& token, const Ending& ending, bool across);
    TokenRange keep_best(std::size_t limit);
    std::vector<FoundWord> words_of(TokenRange tokens, std::size_t limit) const;
    std::vector<const Step*> steps_of(const Token& token) const;
    // `longer`: the text goes on after the syllables read.
    float mark_price(const Token& token, std::string_view text, bool longer = false) const;
    bool has_codes(const Token& token, std::string_view text) const;
    bool reads_slips() const { return !complete_ && !has_code_; }
    std::size_t word_limit(Place start) const;

    std::shared_ptr<const LatticeTables> tables_;
    const bool complete_;
    HasCode has_code_;
    bool initials_inside_ = true;
    std::string keys_;
    std::vector<std::vector<std::string>> codes_;  // by the number of keys
    std::vector<bool> in_full_;                    // by the number of keys: they can be read as typed in full
    std::vector<std::size_t> walls_;  // by the number of keys: the last wall inside them
    std::vector<Token> tokens_;
    std::vector<Step> steps_;
    std::vector<std::vector<TokenRange>> cells_;  // [the place it ends][the place it starts]
    std::vector<Mark> marks_;                     // by the number of keys
    // For the last key:
    std::vector<Ending> endings_, endings_across_, endings_last_;
    TokenRange begun_;  // from the first key, the last syllable only begun
    std::vector<Token> roots_;
    Place start_ = 0;  // of the words being read
    std::vector<NewToken> new_tokens_;
};

}  // namespace cxxime::lattice
