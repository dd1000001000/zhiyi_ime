// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/spelling_table.h"

#include <algorithm>

namespace cxxime::lattice {

void SpellingTable::add(std::string_view keys, const Spelling& spelling, bool last) {
    if (keys.empty() || spelling.syllable == kNoSyllable) return;
    most_keys_ = (std::max)(most_keys_, keys.size());
    std::vector<Spelling>& rows = (last ? last_ : anywhere_)[std::string(keys)];
    for (Spelling& row : rows) {
        if (row.syllable != spelling.syllable || row.mark != spelling.mark) continue;
        if (spelling.price < row.price) row = spelling;
        return;
    }
    rows.push_back(spelling);
    ++size_;
}

const std::string& SpellingTable::keys_of(SyllableId syllable) const {
    static const std::string kNone;
    const auto found = keys_of_.find(syllable);
    return found == keys_of_.end() ? kNone : found->second;
}

Run<Spelling> SpellingTable::find(const Rows& rows, std::string_view keys) {
    const auto found = rows.find(std::string(keys));
    if (found == rows.end()) return {};
    return {found->second.data(), found->second.data() + found->second.size()};
}

}  // namespace cxxime::lattice
