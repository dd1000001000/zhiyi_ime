// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the keys of a zhuyin layout spell, for the candidate search (lattice.h): a syllable's symbols in any order,
// with its tone key or without one, its first symbol alone, its slips and the sounds many people do not tell apart.
// Which key is which symbol is asked of zhuyin_feed, so a layout is only its entry in data/zhuyin_layouts.json.
#pragma once

#include <memory>
#include <string>
#include <string_view>

#include <cxxime/lattice_config.h>
#include <cxxime/spellings_index.h>

#include "lattice/spelling_table.h"
#include "zhuyin_layout.h"

namespace cxxime::lattice {

struct ZhuyinSpellingOptions {
    bool tones_required = false;
    bool initials = true;  // a syllable may be typed by its first symbol
    std::uint16_t sounds = kFuzzyZZh | kFuzzyCCh | kFuzzySSh | kFuzzyNL | kFuzzyEnEng | kFuzzyInIng | kFuzzyLR | kFuzzyFH;
};

// The prices are `config`'s. `pinyin`: the full pinyin spellings, for the sounds alike.
std::shared_ptr<const SpellingTable> zhuyin_spelling_table(const ZhuyinLayout& layout, const SpellingsIndex& pinyin,
                                                           const Syllables& syllables,
                                                           const ZhuyinSpellingOptions& options,
                                                           const LatticeConfig& config);

}  // namespace cxxime::lattice
