// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The syllables of one dictionary by number. The numbers follow the alphabet, so a dictionary file sorted by its
// syllable strings is sorted by numbers too.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cxxime::lattice {

using SyllableId = std::uint16_t;
inline constexpr SyllableId kNoSyllable = 0xFFFF;

class Syllables {
public:
    explicit Syllables(std::vector<std::string> names);  // in any order, repeats allowed
    Syllables(const Syllables&) = delete;
    Syllables& operator=(const Syllables&) = delete;

    std::size_t size() const { return names_.size(); }
    const std::string& name(SyllableId id) const { return names_[id]; }
    SyllableId id(std::string_view name) const;  // kNoSyllable: none
    // "ni:hao" as numbers, added to `ids`; false (nothing added) when one is not known.
    bool split(std::string_view syllables, std::vector<SyllableId>* ids) const;

private:
    std::vector<std::string> names_;
    std::unordered_map<std::string_view, SyllableId> ids_;  // views of names_
};

}  // namespace cxxime::lattice
