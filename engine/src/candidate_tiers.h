// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_ENGINE_CANDIDATE_TIERS_H_
#define CXXIME_ENGINE_CANDIDATE_TIERS_H_

#include <string_view>

#include <cxxime/candidate.h>

namespace cxxime {

// The pinyin translator's score tiers (pinyin_translator.cc rank_fallback_candidate) that the pages
// look at too.
namespace candidate_tiers {
// Extension words (the word is longer than the input: 半导体产业 for "bandaoti") score from
// kExtensionBase up to kCompletionBase.
inline constexpr int kExtensionBase = 30000000;
inline constexpr int kCompletionBase = 45000000;
// A character the dictionary has hardly seen used (frequency up to 100: 㝵, 給, 瘧, 钕), unless it is a
// common character (is_common_character).
inline constexpr int kRareCharacterFrequency = 100;
// User, 2026-12-08 (issue #57 follow-up): the first three extension words of an input keep their
// places; the others come after every common reading (a reading shorter than they are: 半岛, 半 for
// "bandaoti"; and the input's other words and sentences), none is dropped; the rare characters come
// after them, last of all.
inline constexpr int kLeadingExtensionWords = 3;
}  // namespace candidate_tiers

// Scored as an extension word, not put in place by the user's manual order (pinned).
inline bool scores_as_extension(const Candidate& candidate) {
    return !candidate.pinned && candidate.frequency >= candidate_tiers::kExtensionBase &&
           candidate.frequency < candidate_tiers::kCompletionBase;
}

// A common character: level 1 (3500 characters) of the 通用规范汉字表 (2013), from the Unihan field kTGH
// (common_characters.inc, data/tools/generate_common_characters.py). `traditional` (issue #62, a word of
// the Traditional dictionary): Big5 level 1 (5401 常用字) with their Taiwan / Hong Kong forms instead
// (common_characters_hant.inc). `text`: one character in UTF-8.
bool is_common_character(std::string_view text, bool traditional = false);
// Every character of `text` is one.
bool all_common_characters(std::string_view text, bool traditional = false);

// A rare single character of the dictionary (the system dictionary or its Top-N index): not learned, not
// in the user's order, and not a common character whatever the frequency of this reading (user,
// 2026-12-08: 俩 read lia, 99, and 数 read shuo, 1, keep their places; 钕, 恧 stay rare).
inline bool is_rare_character(const Candidate& candidate) {
    if (candidate.pinned || candidate.learned ||
        (candidate.origin != CandidateOrigin::kSystem && candidate.origin != CandidateOrigin::kCache) ||
        candidate.source_frequency > candidate_tiers::kRareCharacterFrequency || candidate.text.empty()) {
        return false;
    }
    std::size_t code_points = 0;
    for (const char c : candidate.text) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++code_points;
    }
    return code_points == 1 && !is_common_character(candidate.text, candidate.traditional);
}

}  // namespace cxxime

#endif  // CXXIME_ENGINE_CANDIDATE_TIERS_H_
