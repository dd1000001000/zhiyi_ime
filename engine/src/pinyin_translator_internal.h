// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// PinyinTranslator's ranking helpers, shared by its four files:
//   pinyin_translator.cc  the scheme's own list (translate_page and the paging pool);
//   pinyin_aux.cc         the aux code lists (the pool of words a code is matched against);
//   shuangpin_bridge.cc   shuangpin keys typed alone, read through the full-pinyin translator;
//   shuangpin_source.cc   shuangpin's lookups by its paths' keys and its reading gate.
// Defined in pinyin_translator.cc, shuangpin_key in shuangpin_source.cc. Not part of the engine's
// interface.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cxxime/candidate.h>
#include <cxxime/candidate_selection.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/segmentor.h>
#include <cxxime/translation_result.h>

namespace cxxime::pinyin_internal {

// How a segmentation path reads the input: every syllable in full, by a fuzzy spelling, by
// initials (alone or mixed with full syllables), or with its last syllable completed.
enum class PathMatchTier {
    kNormal,
    kFuzzy,
    kAbbreviation,
    kMixed,
    kCompletion,
};

PathMatchTier classify_path(const SegmentedPath& path);
bool path_uses_initial(const SegmentedPath& path);
bool path_uses_fuzzy(const SegmentedPath& path);

// Bit i set when syllable i is a 儿 typed as r; keep_erhua_characters drops the candidates with
// another character there.
uint32_t erhua_mask(const SegmentedPath& path);
void keep_erhua_characters(std::vector<Candidate>& candidates, uint32_t mask);

// Scores a dictionary word of a path as translate_page does (complete / completion / extension
// tiers, ln frequency plus the path's credibility). False when the word is dropped.
bool rank_fallback_candidate(Candidate& candidate, PathMatchTier tier, std::size_t query_syllable_count,
                             float credibility, bool input_reads_as_syllables, bool path_abbreviated,
                             bool path_fuzzy);

// Whether the input splits into whole syllables (normal or fuzzy spellings).
bool reads_as_syllables(const std::string& input, const std::vector<SegmentedPath>& paths);

void remove_oversized_candidates(std::vector<Candidate>& candidates);
// Adds `candidate` to `items`, or keeps the higher score of the two with its text.
void merge_candidate_by_score(std::vector<Candidate>& items, Candidate candidate);
// By score, then the shorter text, then the text.
void sort_candidates_by_score(std::vector<Candidate>& items);

// A shuangpin path's key (shuangpin_source.cc): its syllables with their bounds ("zhu:qi"), what its
// candidates must read; and the letters of its full pinyin ("zhuqi"), what the letter-keyed stores
// (the Top-N index, the user's words and word lists, learned words, manual pins) are asked by.
struct ShuangpinKey {
    std::string reading;
    std::string letters;
};
ShuangpinKey shuangpin_key(const std::vector<std::string>& syllables);
bool contains_ids(const std::vector<std::vector<uint32_t>>& items, const std::vector<uint32_t>& ids);

// Issue #89: full pinyin whose last syllable is not typed in full ("womenquchifanb": the b only
// begins one): how many letters at the end are not, after the last syllable typed in full (1 for
// "womenquchifanb", 2 for "...zaitl"; the fewest any reading leaves). 0 when a reading of the input
// ends with a whole syllable, or when no reading spells it, or for another scheme.
std::size_t unfinished_tail_letters(const PinyinResourceSet& resources, const std::string& input,
                                    const PinyinQueryPolicy& policy);

// The fewest syllables of a reading of all of `input` in whole syllables (fuzzy ones too; no
// initials, no syllable only begun); 0 when there is none.
std::size_t full_syllable_count(const PinyinResourceSet& resources, const std::string& input,
                                const PinyinQueryPolicy& policy);

// Issue #89: whether the first page keeps one whole-input sentence (two when close, engine.
// unfinished_sentence_gap): the last syllable only begun (unfinished_tail_letters), or the input
// typed in full with at least `long_input_syllables` syllables (engine.long_input_syllables; 0: off).
bool few_sentences(const PinyinResourceSet& resources, const std::string& input, const PinyinQueryPolicy& policy,
                   int long_input_syllables);

// Issue #89: the finished part of a whole-input sentence (我们去吃饭 of 我们去吃饭吧 for "womenquchifanb"):
// its characters for the syllables that spell `prefix`, the input without its last `tail` letters
// (unfinished_tail_letters), which begin one or more syllables. None when they do not line up.
std::optional<Candidate> finished_part(const PinyinResourceSet& resources, const PinyinQueryPolicy& policy,
                                       const Candidate& sentence, const std::string& prefix, std::size_t tail);

inline constexpr int kSentencesPerReading = 3;
bool groupable_sentence(const CandidateEntry& entry, std::size_t input_size);
// The first page's end: more entries when sentences past those the engine shows lead
// (move_extra_sentences_back); `few`: one or two sentences only (few_sentences, issue #89).
int pinyin_page_end(const TranslationRequest& request, const std::vector<CandidateEntry>& merged,
                    bool few = false);

// The first `leading` whole-input choices (PinyinTranslator::leading_wholes), then the parts, then
// the other wholes; extension words past the first few and rare characters last.
void group_parts_after_leading_wholes(std::size_t input_size, std::vector<CandidateEntry>& merged,
                                      std::size_t leading = kLeadingFullSpanCandidateCount);

}  // namespace cxxime::pinyin_internal
