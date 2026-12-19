// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/table_reverse.h>

#include <algorithm>

namespace cxxime {

namespace {

std::string_view text_of(const CandidateStoreView& store, uint32_t i) {
    const CandidateStoreEntry& e = store.entries[i];
    return std::string_view(store.strings + e.text_offset, e.text_len);
}

std::string_view code_of(const CandidateStoreView& store, uint32_t i) {
    const CandidateStoreEntry& e = store.entries[i];
    return std::string_view(store.strings + e.syllable_ids_offset, e.syllable_ids_len);
}

}  // namespace

bool TableReverse::built_from(const CandidateStoreView& store) const {
    return entries_ == store.entries && fingerprint_ == store.fingerprint;
}

void TableReverse::build(const CandidateStoreView& store) {
    if (built_from(store)) return;
    std::vector<uint32_t> ids;
    ids.reserve(store.entry_count);
    for (uint32_t i = 0; i < store.entry_count; ++i) {
        if (candidate_store_entry_valid(store, i)) ids.push_back(i);
    }
    // Per text: the shortest code first, then the most frequent; stable, so then the file's order.
    std::stable_sort(ids.begin(), ids.end(), [&](uint32_t a, uint32_t b) {
        const std::string_view ta = text_of(store, a), tb = text_of(store, b);
        if (ta != tb) return ta < tb;
        const std::size_t la = code_of(store, a).size(), lb = code_of(store, b).size();
        if (la != lb) return la < lb;
        return store.entries[a].frequency > store.entries[b].frequency;
    });
    // One entry per text (4 bytes each: a big imported table stays small in memory).
    ids_.clear();
    for (uint32_t id : ids) {
        if (ids_.empty() || text_of(store, ids_.back()) != text_of(store, id)) ids_.push_back(id);
    }
    ids_.shrink_to_fit();
    entries_ = store.entries;
    fingerprint_ = store.fingerprint;
}

std::string TableReverse::code(const CandidateStoreView& store, std::string_view text) const {
    if (!built_from(store)) return std::string();
    const auto it = std::lower_bound(ids_.begin(), ids_.end(), text,
                                     [&](uint32_t id, std::string_view key) { return text_of(store, id) < key; });
    return it != ids_.end() && text_of(store, *it) == text ? std::string(code_of(store, *it)) : std::string();
}

}  // namespace cxxime
