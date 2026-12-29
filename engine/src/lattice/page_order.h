// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Which readings of the whole input stand on the first page. By the score alone a rare word is easily pushed off it by
// texts put together of common characters, although the user typed exactly that word. So only the first places go by the
// score; the others on the page go first to words typed in full, then to words typed by initials or not to the end
// (大声疾呼 for "dsjh").
#pragma once

#include <cstddef>
#include <vector>

#include "lattice/readings.h"

namespace cxxime::lattice {

// The readings as they are: 0, 1, 2...
std::vector<std::size_t> in_order(const std::vector<Reading>& readings);

// The order to show `best_first` in, as places in it; `best_first` is sorted by the final scores, those of the models
// included. The first `places` of the result are the page: LatticeConfig::page_by_score by the score, then words typed
// in full, then other words without a slip, then the others. All later ones go by the score again.
std::vector<std::size_t> page_order(const std::vector<Reading>& best_first, std::size_t places, std::size_t by_score);

// Two keys of shuangpin may be a syllable or two initials (wuv: 物质, 卫生纸), and nothing tells them apart. `order` with
// the first `count` words typed by initials among its first `places`, at the end of these when they come later in it. Only one
// where words typed in full could take all the places: a rare one of them is looked for there too.
std::vector<std::size_t> keep_initials(const std::vector<Reading>& readings, std::vector<std::size_t> order,
                                       std::size_t places, std::size_t count);

}  // namespace cxxime::lattice
