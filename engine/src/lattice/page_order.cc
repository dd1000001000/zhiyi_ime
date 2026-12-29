// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/page_order.h"

#include <algorithm>
#include <functional>
#include <numeric>

namespace cxxime::lattice {

std::vector<std::size_t> in_order(const std::vector<Reading>& readings) {
    std::vector<std::size_t> order(readings.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    return order;
}

std::vector<std::size_t> page_order(const std::vector<Reading>& best_first, std::size_t places, std::size_t by_score) {
    std::vector<std::size_t> order = in_order(best_first);
    if (by_score >= places || places >= order.size()) return order;
    const auto rest = order.begin() + by_score;
    const auto page_end = order.begin() + places;
    const auto group = [&](std::size_t i) {
        const Reading& reading = best_first[i];
        if (reading.is_word_in_full()) return 0;
        return reading.words.size() == 1 && reading.corrected_keys.empty() ? 1 : 2;
    };
    std::stable_sort(rest, order.end(), [&](std::size_t a, std::size_t b) { return group(a) < group(b); });
    std::sort(page_end, order.end());
    return order;
}

std::vector<std::size_t> keep_initials(const std::vector<Reading>& readings, std::vector<std::size_t> order,
                                       std::size_t places, std::size_t count) {
    const auto in_full = std::count_if(readings.begin(), readings.end(), std::mem_fn(&Reading::is_word_in_full));
    if (static_cast<std::size_t>(in_full) >= places) count = (std::min)(count, std::size_t{1});
    std::vector<bool> on_page(readings.size());
    std::size_t kept = 0;
    for (const std::size_t i : order) {
        if (kept < (std::min)(count, places) && readings[i].is_word_by_initials()) on_page[i] = true, ++kept;
    }
    for (const std::size_t i : order) {
        if (kept < places && !on_page[i]) on_page[i] = true, ++kept;
    }
    std::stable_partition(order.begin(), order.end(), [&](std::size_t i) { return on_page[i]; });
    return order;
}

}  // namespace cxxime::lattice
