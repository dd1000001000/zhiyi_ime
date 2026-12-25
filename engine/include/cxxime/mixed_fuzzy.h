// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 模糊音 in 混输, for 全拼 and 双拼: what the typed syllables may stand for with the user's pairs (engine.fuzzy_groups), and
// which of these readings makes the likeliest words of the dictionary. zongguo: zhong guo.
#ifndef CXXIME_MIXED_FUZZY_H_
#define CXXIME_MIXED_FUZZY_H_

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <cxxime/fuzzy_pinyin.h>
#include <cxxime/mixed_keys.h>

namespace cxxime {

class Dict;

class MixedFuzzy {
public:
    // `pinyin`: the spellings of 全拼, whatever is typed with. `cost`: ln, what each changed syllable takes off
    // (playground.uni.mixed.fuzzy_cost). None is owned.
    MixedFuzzy(const PinyinResourceSet& pinyin, const Dict& dict, std::uint16_t groups, double cost);
    // Fills `fuzzy` and `standard` of the syllables.
    void read(MixedReading* reading);

private:
    const std::vector<std::string>& others(const std::string& syllable);
    void read_run(MixedUnit* units, std::size_t count) const;

    const FuzzyPinyin pinyin_;
    const Dict& dict_;
    const double cost_;
    double ln_total_ = 0.0;
    std::unordered_map<std::string, std::vector<std::string>> others_;  // of each syllable asked for
};

}  // namespace cxxime

#endif  // CXXIME_MIXED_FUZZY_H_
