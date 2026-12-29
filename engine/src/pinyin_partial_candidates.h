// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_ENGINE_PINYIN_PARTIAL_CANDIDATES_H_
#define CXXIME_ENGINE_PINYIN_PARTIAL_CANDIDATES_H_

#include <cstddef>
#include <vector>

#include <cxxime/translation_result.h>

namespace cxxime {

class Dict;
class PinyinResourceSet;
struct PinyinQueryPolicy;

// Issue #57: the first syllable's single characters a later pages' query lists
// (TranslationRequest::first_syllable_chars), past the kMaxSegmentedPartialCandidateCount other parts.
// The paging pool has no such limit for a syllable typed in full.
inline constexpr std::size_t kMaxFirstSyllableCharCount = 64;

void append_pinyin_partial_candidates(Dict& dict,
                                      const PinyinResourceSet& pinyin_resources,
                                      PinyinQueryPolicy pinyin_query_policy,
                                      const TranslationRequest& request,
                                      bool shuangpin,
                                      bool candidate_learning_enabled,
                                      std::vector<CandidateEntry>& entries,
                                      TranslationStatus& status);

} // namespace cxxime

#endif // CXXIME_ENGINE_PINYIN_PARTIAL_CANDIDATES_H_
