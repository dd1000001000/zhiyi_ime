// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Issue #64, step 1: built-in pinyin typo correction (no setting; maintainer 2026-12-11).
//
// A full-pinyin input that does not read as pinyin ("yinweo": no whole syllables reach its end,
// not even with the last one still being typed, and no jianpin reading) is also read with one key
// changed where it gets stuck: a key swapped for its neighbour on the same QWERTY row, or two
// neighbouring keys of one syllable swapped ("yinwei"). At most kTypoMaxReadings such readings;
// each is translated as typed and its candidates are added after the list as typed (never instead
// of it), mapped back onto the keys one for one (a change keeps the number of keys).
//   PinyinTranslator::typo_readings      the readings (pinyin_typo.cc)
//   PinyinTranslator::typo_translate     the list as typed + the readings' candidates
//   TextSelectionAction::corrected_keys  the keys a candidate reads as other letters; those of the
//                                        highlighted one are shown faded in the preedit, as
//                                        Qingjian does (CompositionPresentation::corrected_*)
//   LayaRerank::apply                    a corrected candidate loses kTypoChoiceWeight
//                                        (the decoder's own sentences are for the keys as typed)
// Not corrected: shuangpin, the initials style, the aux state, English words (and their
// beginnings), inputs shorter than kTypoMinLetters, the first key, the keys of a last syllable
// still being typed.

#ifndef CXXIME_PINYIN_TYPO_H_
#define CXXIME_PINYIN_TYPO_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include <cxxime/translation_result.h>

namespace cxxime {

inline constexpr std::size_t kTypoMinLetters = 4;
inline constexpr std::size_t kTypoMaxReadings = 2;
// The word choice (LayaRerank::apply): a corrected candidate's score loses this much (ln units).
// Chosen on typo_dev (2026-12-11): 0 to 15 choose the same first candidates; 30 loses some.
inline constexpr double kTypoChoiceWeight = 2.3;

// One reading of the keys with one change: the letters read, the keys changed (one, or the two
// swapped), ascending.
struct TypoReading {
    std::string letters;
    std::vector<std::size_t> changed;
};

// How many whole-input candidates as typed stay ahead of the corrected ones in the translator's
// list (chosen on typo_dev): the first, then the word choice compares the rest with its penalty.
inline constexpr std::size_t kTypoTypedWholesFirst = 1;

inline bool reads_corrected(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action && !action->corrected_keys.empty();
}

}  // namespace cxxime

#endif  // CXXIME_PINYIN_TYPO_H_
