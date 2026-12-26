// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_ENGINE_CHINESE_CANDIDATE_H_
#define CXXIME_ENGINE_CHINESE_CANDIDATE_H_

#include <cstddef>
#include <string>
#include <variant>

#include <cxxime/translation_result.h>
#include <cxxime/word_gap.h>

namespace cxxime {

// The characters of a text that is all Chinese; 0 for any other.
inline std::size_t han_characters(const std::string& text) {
    std::size_t count = 0;
    for (std::size_t at = 0; at < text.size(); ++count) {
        if (!is_han(utf8_code_point_at(text, &at))) return 0;
    }
    return count;
}

// Pinyin's Chinese candidates: no phrases, emoji or English.
inline const TextSelectionAction* chinese(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    const bool pinyin = action != nullptr && entry.candidate.source == CandidateSource::kPinyin;
    return pinyin && han_characters(action->text) > 0 ? action : nullptr;
}

}  // namespace cxxime

#endif  // CXXIME_ENGINE_CHINESE_CANDIDATE_H_
