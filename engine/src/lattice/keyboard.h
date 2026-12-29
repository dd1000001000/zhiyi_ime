// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Which keys lie next to which on a US keyboard: what a finger hits by mistake.
#pragma once

#include <string>

namespace cxxime::lattice {

// The keys left and right of `key`: "qe" for w.
std::string keys_beside(char key);
// The keys it touches in the rows above and below: "wezx" for s, digits and punctuation included.
std::string keys_above_and_below(char key);

}  // namespace cxxime::lattice
