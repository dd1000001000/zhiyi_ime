// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#pragma once

#include <iterator>
#include <vector>

#include <cxxime/config.h>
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

// The choices of the list: 0 Custom, then the regions, then the user's saved presets
// (engine.fuzzy_presets). Preserve manual choices across focus changes. Only an external change
// to the mask starts a new session. Empty settings always open as Custom.
struct FuzzyRegionSelection {
    int region = 0;
    int custom = 0;

    // The mask of choice `index`; -1 for Custom or a choice that is not there.
    static int mask_of(int index, const std::vector<FuzzyPreset>& saved) {
        if (index > 0 && index < kFuzzyRegionCount) return kFuzzyRegions[index].mask;
        const int at = index - kFuzzyRegionCount;
        if (at >= 0 && at < static_cast<int>(saved.size())) return saved[at].groups;
        return -1;
    }

    int groups(const std::vector<FuzzyPreset>& saved) const {
        const int mask = mask_of(region, saved);
        return mask < 0 ? custom : mask;
    }

    void manual(int mask) {
        region = 0;
        custom = mask;
    }

    void refresh(int mask, const std::vector<FuzzyPreset>& saved) {
        if (mask == groups(saved)) return;
        manual(mask);
        if (!mask) return;
        const int count = kFuzzyRegionCount + static_cast<int>(saved.size());
        for (int i = 1; i < count; ++i) {
            if (mask_of(i, saved) == mask) {
                region = i;
                return;
            }
        }
    }
};

}  // namespace cxxime::settings
