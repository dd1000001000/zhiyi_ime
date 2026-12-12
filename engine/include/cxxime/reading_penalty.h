// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What a candidate loses for not reading the keys as typed, all in one place (ln P). Two ways read
// other keys: fuzzy pinyin (fuzzy_pinyin.h: per penalty unit of the fuzzy spellings a reading takes)
// and issue #64's typo correction (pinyin_typo.h: a reading with a key changed, put in or taken out).
#ifndef CXXIME_READING_PENALTY_H_
#define CXXIME_READING_PENALTY_H_

namespace cxxime {

// Fuzzy pinyin, per penalty unit:
inline constexpr double kFuzzyComposerWeight = 2.3;  // the dictionary's sentences (pinyin_translator.cc)
inline constexpr double kFuzzyChoiceWeight = 2.0;    // the word choice (LayaRerank::apply)
inline constexpr double kFuzzySentenceWeight = 4.0;  // the decoder's sentences (promote_model_sentence)
// A dictionary word read through a fuzzy spelling (xian -> 想 through an=ang), on top of the spelling's
// ln(0.5): it counts about a tenth of its frequency and only passes a far less common exact one.
inline constexpr float kFuzzyExtraCredibility = -1.6094379f;  // ln(0.2)
// Typo correction (one key swapped, changed for its row neighbour, put in or taken out), per change:
// - the word choice: a corrected candidate. Chosen on typo_dev (2026-12-11): 0 to 15 choose the same
//   first candidates; 30 loses some.
inline constexpr double kTypoChoiceWeight = 2.3;
// - the dictionary's sentences (pinyin_typo.cc, step 2: input that reads as typed): the composer's
//   score of the changed keys' window must beat the typed window's by more than this (ln), as a fuzzy
//   reading pays kFuzzyComposerWeight. A conservative placeholder, TO BE SET BY THE MAINTAINER from
//   the sweep (laya_smoke LAYA_TYPO_COMPOSER_WEIGHT). clean_dev prefixes (2026-12-11), keys with a
//   change at 10 / 15 / 20: 10% / 3.6% / 0.2%; made-up typos that read as typed, put right: 15% /
//   13.5% / 7.5%.
inline constexpr double kTypoComposerWeight = 20.0;

// The word choice (LayaRerank::apply): `score` after the penalties of a reading through `fuzzy_units`
// fuzzy units, or with a key `corrected`.
inline double after_reading_penalty(double score, double fuzzy_units, bool corrected) {
    return score - kFuzzyChoiceWeight * fuzzy_units - (corrected ? kTypoChoiceWeight : 0.0);
}

}  // namespace cxxime

#endif  // CXXIME_READING_PENALTY_H_
