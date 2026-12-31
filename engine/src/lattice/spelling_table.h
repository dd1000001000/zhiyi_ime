// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Every way to type a syllable: keys -> syllable, how it is read and what that costs. One table holds all of them, a
// slip of the finger like a whole syllable, so the search has one rule for reading keys and every input method is a
// table (spelling_rules.h fills it).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "lattice/syllables.h"
#include "lattice/word_index.h"

namespace cxxime::lattice {

enum class ReadAs : std::uint8_t {
    kFull,        // typed in full
    kFuzzy,       // a fuzzy spelling the user turned on
    kInitial,     // only its initial
    kOpen,        // the last syllable: only its initial so far
    kUnfinished,  // the last syllable: typed in part so far
    kSlip,        // one key wrong
    kLetter,      // a letter of a letter word: the u of U盘 (letter_units.h)
};

enum class Slip : std::uint8_t {
    kNone,
    kSwapped,   // two keys in the wrong order
    kBeside,    // the key left or right of the right one
    kDiagonal,  // the key above or below
    kMissing,   // a key left out
    kExtra,     // a key too many
    kSound,     // z for zh, in for ing (a fuzzy pair the user has not turned on)
    kAcross,    // two keys swapped, the last of one syllable and the first of the next: nhiao, ni hao
};

// Only the initial of a syllable was typed.
inline bool is_initial(ReadAs read_as) { return read_as == ReadAs::kInitial || read_as == ReadAs::kOpen; }

// The mark of "er" typed as r (huar): the character is 儿.
inline constexpr std::uint16_t kErhuaMark = 0xFFFF;

// The marks of a letter of an aux code typed right after the syllable (vfj: vf + j): a code of the character begins with
// it. `code_letter`: 0 for another mark.
inline constexpr std::uint16_t kCodeLetterMarks = 0xFE00;
inline std::uint16_t code_letter_mark(char letter) { return static_cast<std::uint16_t>(kCodeLetterMarks + letter); }
inline char code_letter(std::uint16_t mark) {
    return mark > kCodeLetterMarks && mark != kErhuaMark ? static_cast<char>(mark - kCodeLetterMarks) : '\0';
}

inline bool is_in_full(ReadAs read_as) { return read_as == ReadAs::kFull || read_as == ReadAs::kFuzzy; }

struct Spelling {
    SyllableId syllable = kNoSyllable;
    ReadAs read_as = ReadAs::kFull;
    Slip slip = Slip::kNone;
    std::uint8_t wrong_key = 0;  // of a slip: which of the keys typed (kSwapped: and the next; kMissing: the one before)
    bool first_key = false;      // a slip on the syllable's first key
    std::uint16_t mark = 0;      // a tone or code typed with the syllable, which the character must take; 0: none
    bool inside = false;         // only after another syllable of its word
    float price = 0.0f;
};

class SpellingTable {
public:
    // Adds a way to type a syllable, `last` one that only the last syllable of an input may be typed. The cheapest one
    // is kept of the same keys, syllable and mark.
    void add(std::string_view keys, const Spelling& spelling, bool last = false);

    // What the keys spell, as any syllable or as the last one only.
    Run<Spelling> anywhere(std::string_view keys) const { return find(anywhere_, keys); }
    Run<Spelling> last_only(std::string_view keys) const { return find(last_, keys); }

    // The keys that type a syllable in full, the first way where there are several; empty: none.
    const std::string& keys_of(SyllableId syllable) const;
    // Every syllable typed in full may have one of its letters behind it: bit 0 of `letters_of` is a. `last`: only the last
    // syllable of an input.
    void add_code_letters(const std::function<std::uint32_t(SyllableId)>& letters_of, double price, bool last);
    void set_keys_of(SyllableId syllable, std::string keys) { keys_of_[syllable] = std::move(keys); }

    std::size_t size() const { return size_; }
    std::size_t most_keys() const { return most_keys_; }  // of one syllable
    // Whether two keys swapped over the joint of two syllables are read too: the one slip that is no row of a syllable.
    bool reads_swapped_joints = true;

private:
    using Rows = std::unordered_map<std::string, std::vector<Spelling>>;  // by the keys
    static Run<Spelling> find(const Rows& rows, std::string_view keys);

    Rows anywhere_;
    Rows last_;
    std::unordered_map<SyllableId, std::string> keys_of_;
    std::size_t size_ = 0;
    std::size_t most_keys_ = 0;
};

}  // namespace cxxime::lattice
