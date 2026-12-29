// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Whether a dictionary reading ("zhu:qi:lai") can be typed as the keys of an input, in any pinyin
// scheme: full pinyin and every shuangpin scheme (the keys are read through the scheme's spelling
// table, so xiaohe "vuqi" and full "zhuqi" both spell zhu:qi).
//
// The one place this rule is written. Its users:
//   - laya.exact_pinyin_first (issue #34, Engine::exact_spelling): a candidate whose reading the
//     keys spell exactly keeps first place;
//   - typo correction (pinyin_typo.cc map_typo_candidate): a correction's candidate must read the
//     corrected letters as whole syllables;
//   - the shuangpin reading gate (shuangpin_source.cc keep_spellable_readings): every candidate of
//     the scheme's list reads syllables the keys can spell;
//   - the user's own long word before it is typed to the end (issue #119, Engine::own_word_request).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <cxxime/syllabifier.h>

namespace cxxime {

class PinyinResourceSet;

struct TypedReadingOptions {
    // Fuzzy spellings (en_eng, z_zh, ...) count as typed in full, for the groups that are on.
    bool enable_fuzzy = false;
    uint16_t fuzzy_groups = 0;
    // The keys of a composition still being typed (issue #64): the last keys may be a syllable not
    // finished yet (its initial or its first letters) and the word may go on past them (住起来
    // zhu:qi:lai for "zhuqi"). Off: every syllable typed in full and nothing after the keys.
    bool still_typing = false;
    // Issue #119: any syllable may be typed by its initial alone (in shuangpin by the first key of its pair).
    bool initials = false;
};

// Built once per input (the syllable graph of the keys), then asked about any number of readings.
//
// A reading matches when its syllables, in order, are spelled by the keys from the first to the
// last, each by a whole spelling of the scheme:
//   - a normal spelling (xiaohe "vu" = zhu, full "zhu");
//   - a fuzzy spelling when TypedReadingOptions allows it (fen for "feng" with en_eng);
//   - the erhua 儿 typed by the scheme's r key after a syllable (花儿 hua:er for "huar");
//   - a letter unit by its own key (U盘 u:pan for "upan", letter_units.h);
//   - apostrophes typed between syllables are boundaries (xi'an spells xi:an, not xian).
// An initial alone ("x" for xian) is no whole spelling, except for the last keys while still typing, or
// anywhere with TypedReadingOptions::initials.
class TypedReadingMatcher {
public:
    TypedReadingMatcher(const PinyinResourceSet& pinyin, std::string keys, const TypedReadingOptions& options = {});

    // `syllables`: a candidate's reading, ':' between syllables. False when either is empty. `at_least`: the
    // keys type so many of its syllables or more, the last one perhaps unfinished.
    bool matches(std::string_view syllables, std::size_t at_least = 1) const;

    const std::string& keys() const { return keys_; }
    // The letters a matching reading begins with: most words of a long list end there.
    const std::string& first_letters() const { return first_letters_; }

private:
    std::string keys_;
    bool still_typing_ = false;
    bool initials_ = false;
    SyllableGraph graph_;
    std::string first_letters_;
};

}  // namespace cxxime
