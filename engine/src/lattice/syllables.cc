// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/syllables.h"

#include <algorithm>
#include <utility>

namespace cxxime::lattice {

Syllables::Syllables(std::vector<std::string> names) : names_(std::move(names)) {
    std::sort(names_.begin(), names_.end());
    names_.erase(std::unique(names_.begin(), names_.end()), names_.end());
    if (names_.size() > kNoSyllable) names_.resize(kNoSyllable);  // a broken file: no language has so many
    for (std::size_t i = 0; i < names_.size(); ++i) ids_.emplace(names_[i], static_cast<SyllableId>(i));
}

SyllableId Syllables::id(std::string_view name) const {
    const auto found = ids_.find(name);
    return found == ids_.end() ? kNoSyllable : found->second;
}

bool Syllables::split(std::string_view syllables, std::vector<SyllableId>* ids) const {
    const std::size_t before = ids->size();
    for (;;) {
        const std::size_t colon = syllables.find(':');
        const SyllableId syllable = id(syllables.substr(0, colon));
        if (syllable == kNoSyllable) {
            ids->resize(before);
            return false;
        }
        ids->push_back(syllable);
        if (colon == std::string_view::npos) return true;
        syllables.remove_prefix(colon + 1);
    }
}

}  // namespace cxxime::lattice
