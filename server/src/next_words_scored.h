// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// One page of next words with 高级联想: the present source proposes words, the 0.5B scores them in the time the page may
// wait, and the two are averaged (cxxime/word_scores.h). The page is made once: late, it is the source's own.
#ifndef CXXIME_SERVER_NEXT_WORDS_SCORED_H_
#define CXXIME_SERVER_NEXT_WORDS_SCORED_H_

#include <string>
#include <vector>

#include "model_providers.h"
#include "uni_scorer.h"

// On the worker's thread; blocks. `second`: the question without its words; null: the source alone. *source_ms: the
// time of the source alone (the Profile page counts it, not the wait).
std::vector<std::string> scored_next_words(const std::vector<cxxime::NextWordsProvider*>& chain, cxxime::NextWordsAsk ask,
                                           UniScorer& scorer, const cxxime::PluginRankQuery* second,
                                           UniScorer::Clock::time_point until, long long* source_ms);

#endif  // CXXIME_SERVER_NEXT_WORDS_SCORED_H_
