// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Issue #64: built-in pinyin typo correction (no setting in the settings program; maintainer
// 2026-12-11). Step 2's gate is the config file's engine.typo_composer_weight.
//
// A full-pinyin input is also read with one change (TypoEdit): two neighbouring keys swapped, a key
// changed for its neighbour on the same QWERTY row, a key put in between two typed ones (missed), or
// a key taken out (typed twice, or next to a row neighbour). Never the first key; the keys with the
// change read as whole syllables, a syllable still being typed only after the change. Two paths:
// - Step 1, the input does not read as pinyin ("yinweo": no whole syllables reach its end, not even
//   with the last one still being typed, and no jianpin reading): the changes at the stuck point or
//   after it, at most kTypoMaxReadings; each is translated and its candidates are added after the
//   list as typed (never instead of it). The word choice may put one first.
// - Step 2, the input reads as typed ("woziajia" 我自阿甲): a change only counts when the dictionary
//   composer reads the few syllables around it far better than the same keys as typed
//   (engine.typo_composer_weight, default kTypoComposerWeight in reading_penalty.h). The best one's
//   first whole-input candidate asks for the 2nd place on the first page (a SlotRequest that yields
//   to the ranked list, so the first choice never changes); a user phrase, English word or English
//   sentence there pushes it to the 3rd. The list as typed is the translator's own, unchanged.
//   PinyinTranslator::typo_edits         the changes, best first (pinyin_typo.cc)
//   PinyinTranslator::typo_translate     step 1: the list as typed + the changes' candidates
//   PinyinTranslator::add_typo_correction
//                                        step 2: the correction for the 2nd place (a SlotRequest)
//   TextSelectionAction::corrected_keys  the keys a candidate reads as other letters; those of the
//                                        highlighted one are shown faded in the preedit, as
//                                        Qingjian does (CompositionPresentation::corrected_*)
//   LayaRerank::apply                    a corrected candidate loses kTypoChoiceWeight
//                                        (the decoder's own sentences are for the keys as typed)
//   Dict::typo_suppressions              inputs committed as typed while a correction was shown:
//                                        not corrected again (learning_typo.txt)
// Not corrected: shuangpin, the initials style, the aux state, English words (and their
// beginnings), jianpin and mixed input, inputs shorter than kTypoMinLetters, the first key, the keys
// of a last syllable still being typed.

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
// Step 1: the changes translated.
inline constexpr std::size_t kTypoMaxReadings = 2;
// The window the composer reads around a change: the syllables the change touches and this many
// more on each side (not a syllable still being typed).
inline constexpr std::size_t kTypoContextSyllables = 1;
// The windows a translation may score that no earlier key scored (each one composer call), the
// changes nearest the end first: typing scores a few new windows per key (the rest were scored on
// the keys before), pasting a long input stops here. Measured on clean_dev prefixes (2026-12-11):
// one window ~17-20 us; new windows per key p50 11, p90 44, p99 70; 2% of keys reach 64, so 64
// keeps a key's window work near 1.3 ms.
inline constexpr std::size_t kTypoNewWindows = 64;
// Step 2: the place on the first page (Qingjian's).
inline constexpr int kTypoCorrectionSlot = 2;
// What a corrected candidate loses in the word choice, and the step 2 gate's default: reading_penalty.h.

// Which inputs a search is for: step 1 those that do not read as typed, step 2 those that do.
enum class TypoStep { kStep1, kStep2 };

// One reading of the keys typed with one change.
struct TypoEdit {
    std::string letters;      // the keys with the change
    std::size_t begin = 0;    // the change in `letters`: [begin, end); empty for a key taken out
    std::size_t end = 0;
    int delta = 0;            // keys typed minus `letters`: 1 a key taken out, -1 one put in
    std::vector<std::size_t> keys;  // the typed keys it reads as others (TextSelectionAction::corrected_keys)
};

// How many whole-input candidates as typed stay ahead of the corrected ones in step 1's list
// (chosen on typo_dev): the first, then the word choice compares the rest with its penalty.
inline constexpr std::size_t kTypoTypedWholesFirst = 1;

inline bool reads_corrected(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action && !action->corrected_keys.empty();
}

}  // namespace cxxime

#endif  // CXXIME_PINYIN_TYPO_H_
