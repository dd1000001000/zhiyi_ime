// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Letter words (U盘, B站, 卡拉OK; data/pinyin_letter_words.tsv, docs/candidate-ordering.md §1.7):
// each Latin letter of such a word is a unit of its own, named by the letter in lowercase
// (U盘 = u:pan, 卡拉OK = ka:la:o:k). a, e and o are pinyin syllables already and stay syllables.
//
// A letter's spelling is the letter key alone, listed as an abbreviation (kAbbreviation): every
// place that ranks readings treats it as one initial (ln 0.5), so B站 competes with 保障 for "bz"
// by frequency. The places that ask whether a unit was typed in full count it as typed in full
// (spelling_types_unit_in_full, spellings_index.h).
//
// The same rule is data/tools/letter_units.py (keep the two alike). Only inline functions, no
// other header: engine/src/laya uses it too.
#ifndef CXXIME_LETTER_UNITS_H_
#define CXXIME_LETTER_UNITS_H_

#include <string_view>

namespace cxxime {

// Whether a syllable name is a letter unit: one lowercase letter that is not a, e or o.
inline bool is_letter_unit(std::string_view unit) {
    return unit.size() == 1 && unit[0] >= 'a' && unit[0] <= 'z' && unit[0] != 'a' && unit[0] != 'e' &&
           unit[0] != 'o';
}

// Whether a word's syllables ("u:pan") have a letter unit.
inline bool has_letter_unit(std::string_view syllables) {
    while (!syllables.empty()) {
        const std::size_t colon = syllables.find(':');
        if (is_letter_unit(syllables.substr(0, colon))) return true;
        if (colon == std::string_view::npos) break;
        syllables.remove_prefix(colon + 1);
    }
    return false;
}

}  // namespace cxxime

#endif  // CXXIME_LETTER_UNITS_H_
