// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Fuzzy pinyin (模糊音, engine.fuzzy_groups) for people who type with an accent (zen for zheng).
// A reading through a fuzzy spelling costs penalty units: one unit is the default cost of one
// fuzzy group (ln 10: the fuzzy reading taken as ten times less likely than the typed one). The
// user's own picks move the cost per group (FuzzyPicks): a group the user keeps picking costs
// less, one the user never picks costs more. The spelling table (pinyin.spellings.bin) says
// which fuzzy readings a typed syllable has and which groups each needs.
#ifndef CXXIME_FUZZY_PINYIN_H_
#define CXXIME_FUZZY_PINYIN_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace cxxime {

class PinyinResourceSet;

inline constexpr int kFuzzyGroupCount = 10;  // the FuzzyGroup bits (spellings_index.h)

// What one penalty unit takes off each score (ln P).
inline constexpr double kFuzzyComposerWeight = 2.3;  // the dictionary's sentences (pinyin_translator.cc)
inline constexpr double kFuzzyChoiceWeight = 2.0;    // the word choice (LayaRerank::apply)
inline constexpr double kFuzzySentenceWeight = 4.0;  // the decoder's sentences (promote_model_sentence)

// Per group: the units one fuzzy spelling by it costs.
using FuzzyGroupUnits = std::array<double, kFuzzyGroupCount>;

// The user's picks per fuzzy group, learned from commits (user data learning_fuzzy.txt): how often
// a syllable was committed through one of the group's fuzzy spellings ("fuzzy"), and how often a
// syllable the group could have changed was committed as typed ("typed"). Thread-safe. A commit only
// changes the counts in memory; the server's candidate preference saver writes them with the
// candidate preferences (Dict::save_candidate_preferences), as it does on shutdown and before a backup.
class FuzzyPicks {
public:
    // Reads `path` (lines "<group> <fuzzy> <typed>", e.g. "z_zh 20 3"; a missing file: no picks) and
    // saves there from then on.
    bool load(const std::string& path);
    // Writes the counts when they changed since the last load or save: a line per group with
    // picks; no picks, an empty file (a backup then leaves it out). True without a path (tools,
    // tests: nothing to save).
    bool save();
    // User data import and export: contents valid when every line is "<group> <fuzzy> <typed>"
    // with a known group and counts >= 0 (empty contents too).
    static bool validate_contents(const std::string& contents);
    // Takes the counts of `contents` (a learning_fuzzy.txt of a backup): per group and count the
    // larger of the two, as the pinyin learning merge does, so importing a backup twice changes
    // nothing; saves. `imported_count`: the lines with some count. False when the contents are not
    // valid.
    bool merge_contents_and_save(const std::string& contents, std::size_t* imported_count);
    // Clear learning data: no picks, so every group costs the default again.
    bool clear_and_save();
    // One committed syllable: +1 fuzzy pick for each group of `fuzzy_groups`, +1 typed pick for each
    // of `typed_groups`. In memory only, until the next save().
    void add(uint16_t fuzzy_groups, uint16_t typed_groups);
    // Per group: ln of how much less likely a fuzzy pick is, (f + 1) / (f + t + 10), in units of
    // ln 10 (1 with no picks), kept within [0.1, 2 ln 10] / ln 10.
    FuzzyGroupUnits units() const;
    // Changes with every change of the counts (load, add, merge, clear): part of the pinyin query
    // cache's key, as the other user data's versions.
    uint64_t version() const;

private:
    mutable std::mutex mu_;
    std::mutex save_mu_;  // one save at a time (the saver, a backup, clear, merge)
    std::string path_;
    std::array<int, kFuzzyGroupCount> fuzzy_{};
    std::array<int, kFuzzyGroupCount> typed_{};
    uint64_t version_ = 0;
    bool dirty_ = false;  // counts not yet written
};

// One reading of a typed syllable: the syllable read, the groups its spelling needs and its cost.
struct FuzzyReading {
    std::string syllable;
    uint16_t groups = 0;  // 0: the syllable as typed
    double units = 0.0;
};

// Fuzzy pinyin for one translation: full pinyin with at least one group on.
class FuzzyPinyin {
public:
    FuzzyPinyin(const PinyinResourceSet& pinyin, uint16_t groups, const FuzzyGroupUnits& units);

    // The units of reading `typed` (one syllable's letters) as `syllable`: 0 when it spells it as
    // typed, the groups' units by a fuzzy spelling, 1 otherwise.
    double syllable_units(const std::string& typed, const std::string& syllable) const;
    // The units of reading `typed` (separators ignored) as `syllables` ("zhong:guo"): 0 when it spells
    // them with no fuzzy spelling, else those of its cheapest fuzzy spellings (1 when the spelling
    // table cannot align them).
    double reading_units(const std::string& typed, const std::string& syllables) const;
    // `syllable` as typed first, then the syllables its fuzzy spellings read.
    std::vector<FuzzyReading> readings(const std::string& syllable) const;
    // The input's syllables as typed: the first segmentation of `letters` into two or more
    // syllables, each spelled in full; empty when there is none.
    std::vector<std::string> typed_syllables(const std::string& letters) const;
    // Learning: a commit of `syllables` typed as `typed` counted into `picks`. False when nothing
    // was counted (`typed` does not spell them in full).
    bool count_commit(FuzzyPicks& picks, const std::string& typed, const std::string& syllables) const;

private:
    // How `letters` spells `syllables`, the cheapest way: per syllable its reading (groups, units).
    // Empty when it does not spell them in full.
    std::vector<FuzzyReading> spell(const std::string& letters, const std::vector<std::string>& syllables) const;
    double spelling_units(int type, uint16_t groups) const;

    const PinyinResourceSet& pinyin_;
    uint16_t groups_;
    FuzzyGroupUnits units_;
};

}  // namespace cxxime

#endif  // CXXIME_FUZZY_PINYIN_H_
