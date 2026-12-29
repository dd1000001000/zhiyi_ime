// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/keyboard.h"

#include <cmath>
#include <cstddef>
#include <string_view>

namespace cxxime::lattice {

namespace {

// The rows from the top, and how far each starts to the right, in key widths.
struct Row {
    std::string_view keys;
    double left;
};
constexpr Row kRows[] = {{"1234567890-=", 0.0}, {"qwertyuiop[]", 0.5}, {"asdfghjkl;'", 0.75}, {"zxcvbnm,./", 1.25}};
constexpr int kRowCount = 4;

}  // namespace

std::string keys_beside(char key) {
    std::string keys;
    for (const Row& row : kRows) {
        const std::size_t at = row.keys.find(key);
        if (at == std::string_view::npos) continue;
        if (at > 0) keys += row.keys[at - 1];
        if (at + 1 < row.keys.size()) keys += row.keys[at + 1];
    }
    return keys;
}

std::string keys_above_and_below(char key) {
    std::string keys;
    for (int r = 0; r < kRowCount; ++r) {
        const std::size_t at = kRows[r].keys.find(key);
        if (at == std::string_view::npos) continue;
        for (const int other : {r - 1, r + 1}) {
            if (other < 0 || other >= kRowCount) continue;
            for (std::size_t i = 0; i < kRows[other].keys.size(); ++i) {
                const double apart = (kRows[other].left + i) - (kRows[r].left + at);
                if (std::abs(apart) < 1.0) keys += kRows[other].keys[i];
            }
        }
    }
    return keys;
}

}  // namespace cxxime::lattice
