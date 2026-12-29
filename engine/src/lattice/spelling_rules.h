// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Makes the spelling table of an input method from its spellings file (spellings_index.h): full pinyin, any shuangpin
// scheme and jyutping alike. The file says how each syllable is typed in full, with its fuzzy spellings and initials;
// the parts typed so far and the slips follow from that by the same rules for all.
#pragma once

#include <cstdint>
#include <memory>
#include <string_view>

#include <cxxime/lattice_config.h>
#include <cxxime/spellings_index.h>

#include "lattice/spelling_table.h"

namespace cxxime::lattice {

// The pairs of Mandarin that are also a common mistake of people who do not turn them on as fuzzy.
inline constexpr std::uint16_t kMandarinSoundSlips =
    kFuzzyZZh | kFuzzyCCh | kFuzzySSh | kFuzzyNL | kFuzzyAnAng | kFuzzyEnEng | kFuzzyInIng;

struct SpellingOptions {
    std::uint16_t fuzzy_groups = 0;  // FuzzyGroup bits the user turned on
    bool initials = true;            // a syllable may be typed by its initial (off: jyutping's 只打聲母)
    bool slips = true;
    // With slips: the FuzzyGroup bits read as a slip when not turned on. The bits mean other pairs in jyutping, so each
    // language says its own.
    std::uint16_t sound_slips = 0;
    char erhua_key = 0;  // 儿 at the end of a word by this key alone: r in 花儿 "huar" (0: not at all)
};

std::shared_ptr<const SpellingTable> spelling_table_of(const SpellingsIndex& file, const Syllables& syllables,
                                                       const SpellingOptions& options, const LatticeConfig& config);

// Adds the slips of one whole spelling, `right`, to a table: for a method that fills its table itself. They keep its
// syllable and mark, and pay its price too. `alphabet`: the method's keys; a slip onto any other key is none.
void add_slips(SpellingTable& table, std::string_view keys, const Spelling& right, std::string_view alphabet,
               const LatticeConfig& config);

}  // namespace cxxime::lattice
