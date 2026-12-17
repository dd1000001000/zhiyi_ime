// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_EXPANDED_PANEL_H_
#define CXXIME_EXPANDED_PANEL_H_

#include <cstddef>
#include <cstdint>
#include <vector>

#include <cxxime/input_limits.h>
#include <cxxime/translation_result.h>

namespace cxxime {

// Issue #69 (dev/design/issue69/contract.md): the expanded candidate panel of the horizontal
// layout, opened by Down. Candidates are numbered by their global index, the page offset of the
// pages' order (issue #57): row 0 is the page shown (Context::translation(), row0_offset + i),
// grid row r >= 1 holds `columns` candidates from grid_offset + (r - 1) * columns, one page a row.
// Opening, moving and closing never change the pages (Context's page history, PagingState's seen
// sets); a commit, an input change or a caret move closes the panel.

struct ExpandedPanelState {
    bool open = false;
    std::uint64_t revision = 0;  // counts every change (the server redraws when it moves)
    int columns = 0;             // page_size, at most kCandidateCapacity
    int row0_offset = 0;         // Context::page_offset() when opened
    int row0_count = 0;          // the window's visible count when opened
    int grid_offset = 0;         // row0_offset + row0_count
    int highlighted = -1;        // global index of the highlight
    // The first row on screen, row 0 counted (0: the bar shows); kExpandedVisibleRows rows from
    // it. The whole panel scrolls (user 12-16): past the fifth row the bar goes out of view.
    int scroll_row = 0;
    // Candidates read with Engine::peek_candidates, global indices from cells_offset on (a grid
    // row's start; up to kExpandedCandidateCapacity from the first grid row on screen).
    int cells_offset = 0;
    std::vector<CandidateEntry> cells;
    int known_count = 0;         // grid candidates known to exist so far
    bool has_more = false;       // the pool may hold more after known_count
    // What the panel was opened for: the composition (its revision and caret) and the first page
    // (the paging key's lead). Another one makes the panel stale: it reads as closed.
    std::uint64_t composition_revision = 0;
    std::size_t caret = 0;
    std::uint64_t lead = 0;
};

// The row of global index `index`: 0 for row 0 (before grid_offset), else its grid row.
inline int expanded_row_of(const ExpandedPanelState& panel, int index) {
    if (index < panel.grid_offset || panel.columns <= 0) return 0;
    return 1 + (index - panel.grid_offset) / panel.columns;
}

// The column of global index `index` within its row.
inline int expanded_column_of(const ExpandedPanelState& panel, int index) {
    if (index < panel.grid_offset || panel.columns <= 0) return index - panel.row0_offset;
    return (index - panel.grid_offset) % panel.columns;
}

// The global index of grid row `row` (>= 1), column `column`.
inline int expanded_index_at(const ExpandedPanelState& panel, int row, int column) {
    if (row <= 0) return panel.row0_offset + column;
    return panel.grid_offset + (row - 1) * panel.columns + column;
}

} // namespace cxxime

#endif // CXXIME_EXPANDED_PANEL_H_
