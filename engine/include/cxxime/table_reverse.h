// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #76: a table's codes looked up by text (反查), for temporary pinyin's hints (each pinyin
// candidate shows its code in the table in use; dev/design/issue62/phase1/impl_shape.md §2.2, §2.5).
// Built in memory the first time it is needed, from the table's dict.bin (no extra file): one
// sorted array of entry numbers, one per text, the entry of its shortest code (of equal lengths
// the higher frequency, then the first in the file). It keeps no strings: the codes are read from
// the store, so `code` takes the store it was built from.

#ifndef CXXIME_TABLE_REVERSE_H_
#define CXXIME_TABLE_REVERSE_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/candidate_store.h>

namespace cxxime {

class TableReverse {
public:
    // Reads every entry of `store` (a no-op when it is the store already read).
    void build(const CandidateStoreView& store);
    // The shortest code of `text`, "" when the table has none (or `store` is not the one built from).
    std::string code(const CandidateStoreView& store, std::string_view text) const;
    // The store read last (its entries and fingerprint), to tell when to build again.
    bool built_from(const CandidateStoreView& store) const;
    std::size_t size() const { return ids_.size(); }

private:
    std::vector<uint32_t> ids_;  // store entries, by text
    const CandidateStoreEntry* entries_ = nullptr;
    uint64_t fingerprint_ = 0;
};

}  // namespace cxxime

#endif  // CXXIME_TABLE_REVERSE_H_
