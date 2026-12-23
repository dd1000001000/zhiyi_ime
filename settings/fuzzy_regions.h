// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#pragma once

#include <iterator>

#include <cxxime/spellings_index.h>

namespace cxxime::settings {

// Suggestions only. Both settings windows save just the editable group bits.
struct FuzzyRegion {
    const char* label;
    int mask;
};
inline constexpr int kRetroflexPairs = kFuzzyZZh | kFuzzyCCh | kFuzzySSh;
inline constexpr int kNasalPairs = kFuzzyEnEng | kFuzzyInIng;
inline constexpr FuzzyRegion kFuzzyRegions[] = {
    {"fuzzy.region_custom", 0},  // keep current checks
    {"fuzzy.region_southwest", kRetroflexPairs | kFuzzyNL | kFuzzyFH | kNasalPairs},
    {"fuzzy.region_huguang", kFuzzyNL | kFuzzyFH | kNasalPairs},
    {"fuzzy.region_east", kRetroflexPairs | kFuzzyAnAng | kNasalPairs},
    {"fuzzy.region_mintai", kRetroflexPairs | kFuzzyFH | kNasalPairs},
    {"fuzzy.region_guangdong", kRetroflexPairs | kFuzzyNL | kNasalPairs},
};
inline constexpr int kFuzzyRegionCount = static_cast<int>(std::size(kFuzzyRegions));

}  // namespace cxxime::settings
