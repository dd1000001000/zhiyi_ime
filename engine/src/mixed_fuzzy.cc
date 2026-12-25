// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/mixed_fuzzy.h>

#include <algorithm>
#include <cmath>
#include <limits>

#include <cxxime/dict.h>

namespace cxxime {
namespace {
constexpr std::size_t kLongestWord = 4;  // syllables
}  // namespace

MixedFuzzy::MixedFuzzy(const PinyinResourceSet& pinyin, const Dict& dict, std::uint16_t groups, double cost)
    : pinyin_(pinyin, groups, FuzzyGroupUnits{}), dict_(dict), cost_(cost) {
    const CandidateStoreView store = dict.candidate_store();
    double total = 1.0;
    for (std::uint32_t i = 0; i < store.entry_count; ++i) total += (std::max)(0, store.entries[i].frequency);
    ln_total_ = std::log(total);
}

const std::vector<std::string>& MixedFuzzy::others(const std::string& syllable) {
    const auto [kept, added] = others_.try_emplace(syllable);
    if (added) {
        for (const FuzzyReading& reading : pinyin_.readings(syllable)) {
            if (reading.syllable != syllable) kept->second.push_back(reading.syllable);
        }
    }
    return kept->second;
}

void MixedFuzzy::read(MixedReading* reading) {
    std::vector<MixedUnit>& units = reading->units;
    const auto syllable = [&](std::size_t i) { return units[i].kind == MixedUnit::Kind::kSyllable; };
    for (std::size_t i = 0; i < units.size(); ++i) {
        if (syllable(i)) units[i].fuzzy = others(units[i].reading);
    }
    // A word may go over a typed space, not over anything else.
    for (std::size_t begin = 0; begin < units.size();) {
        std::size_t end = begin;
        while (end < units.size() && syllable(end)) ++end;
        if (end > begin) read_run(&units[begin], end - begin);
        begin = end + 1;
    }
}

void MixedFuzzy::read_run(MixedUnit* units, std::size_t count) const {
    struct Best {
        double score = -std::numeric_limits<double>::infinity();
        std::size_t from = 0;
        std::vector<const std::string*> word;
    };
    std::vector<Best> best(count + 1);
    best[0].score = 0.0;
    std::vector<const std::string*> word;
    const auto go_on = [&](auto&& self, std::size_t from, const Dict::WordRange& range, double cost) -> void {
        const std::size_t to = from + word.size();
        if (!word.empty()) {
            const double frequency = dict_.frequency_of(range);
            const double score = best[from].score + std::log((std::max)(frequency, 1.0)) - ln_total_ - cost;
            if (frequency > 0.0 && score > best[to].score) best[to] = {score, from, word};
        }
        if (to == count || word.size() == kLongestWord) return;
        const auto with = [&](const std::string& syllable, double more) {
            const Dict::WordRange longer = dict_.narrowed(range, dict_.syllable_to_id(syllable));
            if (longer.empty()) return;
            word.push_back(&syllable);
            self(self, from, longer, cost + more);
            word.pop_back();
        };
        with(units[to].reading, 0.0);
        for (const std::string& other : units[to].fuzzy) with(other, cost_);
    };
    for (std::size_t from = 0; from < count; ++from) {
        if (std::isfinite(best[from].score)) go_on(go_on, from, dict_.all_words(), 0.0);
    }
    if (!std::isfinite(best[count].score)) return;
    for (std::size_t end = count; end > 0; end = best[end].from) {
        for (std::size_t i = best[end].from; i < end; ++i) {
            const std::string& syllable = *best[end].word[i - best[end].from];
            if (syllable != units[i].reading) units[i].standard = syllable;
        }
    }
}

}  // namespace cxxime
