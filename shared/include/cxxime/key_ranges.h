// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#pragma once

// Issue #64: the typed keys the highlighted candidate reads as others, as ranges of the preedit. They are drawn faded.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace cxxime {

struct KeyRange {
    std::size_t begin = 0;
    std::size_t end = 0;  // the place after the last one
};
inline bool operator==(const KeyRange& a, const KeyRange& b) { return a.begin == b.begin && a.end == b.end; }

using KeyRanges = std::vector<KeyRange>;

// Those inside [begin, end). It is only a look: a range that is not goes, the others stay.
inline KeyRanges key_ranges_within(KeyRanges ranges, std::size_t begin, std::size_t end) {
    ranges.erase(std::remove_if(ranges.begin(), ranges.end(),
                                [&](const KeyRange& range) {
                                    return range.begin < begin || range.begin >= range.end || range.end > end;
                                }),
                 ranges.end());
    return ranges;
}

// In a message: the first one in the two fields that receivers before 1.9.5 know, the others in a field after those.
struct WireKeyRange {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;  // equal to begin: none
};
constexpr std::size_t kMoreCorrectedKeys = 7;

template <typename Message>
void put_corrected_keys(const KeyRanges& ranges, Message* message) {
    const auto wire = [&](std::size_t i) {
        if (i >= ranges.size()) return WireKeyRange{};
        return WireKeyRange{static_cast<std::uint32_t>(ranges[i].begin), static_cast<std::uint32_t>(ranges[i].end)};
    };
    message->corrected_preedit_start_bytes = wire(0).begin;
    message->corrected_preedit_end_bytes = wire(0).end;
    for (std::size_t i = 0; i < kMoreCorrectedKeys; ++i) message->more_corrected_keys[i] = wire(i + 1);
}

template <typename Message>
KeyRanges corrected_keys_of(const Message& message) {
    KeyRanges ranges = {{message.corrected_preedit_start_bytes, message.corrected_preedit_end_bytes}};
    for (const WireKeyRange& range : message.more_corrected_keys) ranges.push_back({range.begin, range.end});
    return key_ranges_within(std::move(ranges), 0, SIZE_MAX);
}

}  // namespace cxxime
