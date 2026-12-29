// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "table_choice.h"

#include <cstddef>

namespace cxxime {

TableChoice table_choice(const std::vector<CandidateEntry>& entries, const std::string& code) {
    bool code_has_word = false;
    std::size_t choices = 0;  // the words with the code that no pin holds
    bool longer_leads = false;
    for (const CandidateEntry& entry : entries) {
        const Candidate& word = entry.candidate;
        const bool has_code = word.code == code;
        code_has_word = code_has_word || has_code;
        if (word.pinned) continue;
        const bool added = has_code && word.origin == CandidateOrigin::kUser;
        if (word.learned || added) return TableChoice::kNone;
        if (has_code) {
            ++choices;
        } else if (choices == 0) {
            longer_leads = true;
        }
    }
    if (!code_has_word) return TableChoice::kAnyWord;
    return choices > 1 && !longer_leads ? TableChoice::kTypedCode : TableChoice::kNone;
}

}  // namespace cxxime
