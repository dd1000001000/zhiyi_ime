// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
// The continuation head's own sentences (laya.model_sentences, laya_rerank.cc): the head writes
// every slot at once, so besides scoring the composer's dictionary words it can offer whole
// rows of its own, not split into dictionary words (long_test end to end, the last syllable
// typed in part: the first candidate 35.9% right before, 47.3% with them).
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace laya {

struct ScoredSentence {
  std::string text;   // one character per slot
  double ln_p = 0.0;  // the head's, summed over the slots
};

// The ln P the head gives a character it does not write, or one the slot's unit cannot spell
// (as SpanScorer::score in laya_rerank.cc).
constexpr double kUnwrittenLnP = -20.0;

// The best `count` rows of `slots` (ln P per slot and character, -1e4 where the unit cannot spell
// it): each slot's `per_slot` most likely characters, rows by their summed ln P, best first.
// Empty when a slot has no character it may write.
std::vector<ScoredSentence> best_sentences(const std::vector<std::vector<float>>& slots,
                                           const std::vector<std::string>& chars, size_t per_slot,
                                           size_t count);

// The character index of a Latin letter in a letter word (U盘, B站): the head writes no Latin
// letters, so such a slot counts as its best character (latin_letter_ln_p), neither a gain nor a
// loss: the rest of the word decides.
constexpr int kLatinLetterId = -2;

// What a Latin letter scores in a slot: the slot's best character, or 0 in a slot that writes none
// (a letter unit's slot, 'l').
double latin_letter_ln_p(const std::vector<float>& slot);

// The ln P of character index k in a slot (kLatinLetterId: latin_letter_ln_p; -1, or one the slot's
// unit cannot spell: kUnwrittenLnP).
double slot_ln_p(const std::vector<float>& slot, int k);

// ln P of a row given as character indices (slot_ln_p), one per slot; false when the lengths differ.
bool sentence_ln_p(const std::vector<std::vector<float>>& slots, const std::vector<int>& ids, double& ln_p);

}  // namespace laya
