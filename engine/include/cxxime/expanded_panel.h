// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_EXPANDED_PANEL_H_
#define CXXIME_EXPANDED_PANEL_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include <cxxime/candidate.h>
#include <cxxime/input_limits.h>
#include <cxxime/translation_result.h>

namespace cxxime {

// Issue #69 (dev/design/issue69/contract.md): the expanded candidate panel of the horizontal
// layout, opened by Down. Candidates are numbered by their global index, the page offset of the
// pages' order (issue #57): the page shown is row0_offset .. grid_offset - 1 (Context::
// translation()), the candidates after it are read as PageDown reads them. The rows flow (user
// 12-17): from row0_offset on, each row takes the candidates that fit in `columns` cells, a long
// one taking several cells (expanded_cells.h); row 0 starts at the page's first candidate. Opening,
// moving and closing never change the pages (Context's page history, PagingState's seen sets); a
// commit, an input change or a caret move closes the panel.
//
// The words of a group in 混输 (mixed_input.h) open in the same panel: the state and the functions
// below are shared, only where the candidates come from differs (ExpandedFill).

struct ExpandedPanelState {
    bool open = false;
    std::uint64_t revision = 0;  // counts every change (the server redraws when it moves)
    int columns = 0;             // page_size, at most kCandidateCapacity
    int row0_offset = 0;         // Context::page_offset() when opened
    int row0_count = 0;          // the window's visible count when opened
    int first_row_limit = 0;     // #145: a short first row ends before the original input (0: normal packing)
    int grid_offset = 0;         // row0_offset + row0_count: the first candidate after the page
    int highlighted = -1;        // global index of the highlight
    // The column Down / Up aim at: the highlight's start column when Left / Right / Tab / the
    // wheel last moved it (0 when opened).
    int goal_column = 0;
    // The first row on screen (0: row 0 shows); kExpandedVisibleRows rows from it. The whole
    // panel scrolls (user 12-16): past the fifth row row 0 goes out of view.
    int scroll_row = 0;
    // The cells each candidate known so far takes (spans[i] for global row0_offset + i), and
    // each row's first candidate (global indices; row_first[0] == row0_offset).
    std::vector<int> spans;
    std::vector<int> row_first;
    // Candidates read with Engine::peek_candidates, global indices from cells_offset on (a row's
    // first; up to kExpandedCandidateCapacity from the first row on screen).
    int cells_offset = 0;
    std::vector<CandidateEntry> cells;
    bool has_more = false;       // the pool may hold more after the known candidates
    // What the panel was opened for: the composition (its revision and caret) and the first page
    // (the paging key's lead). Another one makes the panel stale: it reads as closed.
    std::uint64_t composition_revision = 0;
    std::size_t caret = 0;
    std::uint64_t lead = 0;
};

// One past the last candidate known (whose span is known).
inline int expanded_known_end(const ExpandedPanelState& panel) {
    return panel.row0_offset + static_cast<int>(panel.spans.size());
}

// The row of global index `index` (0 before any row).
inline int expanded_row_of(const ExpandedPanelState& panel, int index) {
    const auto after = std::upper_bound(panel.row_first.begin(), panel.row_first.end(), index);
    return (std::max)(0, static_cast<int>(after - panel.row_first.begin()) - 1);
}

// The candidates known in row `row`.
inline int expanded_row_size(const ExpandedPanelState& panel, int row) {
    if (row < 0 || row >= static_cast<int>(panel.row_first.size())) return 0;
    const std::size_t r = static_cast<std::size_t>(row);
    const int end = r + 1 < panel.row_first.size() ? panel.row_first[r + 1]
                                                   : expanded_known_end(panel);
    return end - panel.row_first[r];
}

// The span of global index `index` (1 when not known).
inline int expanded_span_of(const ExpandedPanelState& panel, int index) {
    const int at = index - panel.row0_offset;
    if (at < 0 || at >= static_cast<int>(panel.spans.size())) return 1;
    return panel.spans[static_cast<std::size_t>(at)];
}

// The start column of global index `index` in its row: the spans before it.
inline int expanded_column_of(const ExpandedPanelState& panel, int index) {
    const int row = expanded_row_of(panel, index);
    if (row >= static_cast<int>(panel.row_first.size())) return 0;
    int column = 0;
    for (int i = panel.row_first[static_cast<std::size_t>(row)]; i < index; ++i) {
        column += expanded_span_of(panel, i);
    }
    return column;
}

// The candidate of row `row` whose cells cover `column`; the row's last when it ends before.
// -1: no such row.
inline int expanded_index_covering(const ExpandedPanelState& panel, int row, int column) {
    const int size = expanded_row_size(panel, row);
    if (size <= 0) return -1;
    const int first = panel.row_first[static_cast<std::size_t>(row)];
    int start = 0;
    for (int i = first; i < first + size; ++i) {
        start += expanded_span_of(panel, i);
        if (column < start) return i;
    }
    return first + size - 1;
}

// Has the panel hold the candidates from row `row`'s first one on (expanded_take_cells).
using ExpandedFill = std::function<void(int row)>;

// The panel's cells are now `cells`, the candidates from global index `start` on (hints as the bar
// shows them); `ended`: no more come after them. New ones get their spans and rows, the earlier
// rows do not move. Cells past kExpandedCandidateCapacity are dropped again.
void expanded_take_cells(ExpandedPanelState& panel, int start, std::vector<CandidateEntry> cells,
                         bool ended);
// Opens the closed panel over the page of `row0_count` candidates from `row0_offset` on, the
// highlight on row 1's first candidate. False, and still closed, when there is no row 1.
bool expanded_open(ExpandedPanelState& panel, int columns, int row0_offset, int row0_count,
                   const ExpandedFill& fill);
void expanded_close(ExpandedPanelState& panel);
// The highlight to row `row`: its candidate under the goal column (the row's last when it ends
// before). As expanded_step, it scrolls as little as shows it, and is false when nothing moved.
bool expanded_move_to_row(ExpandedPanelState& panel, int row, const ExpandedFill& fill);
// The highlight one candidate on (`step` 1) or back (-1), across rows; the goal column follows.
bool expanded_step(ExpandedPanelState& panel, int step, const ExpandedFill& fill);
// The open panel as the window draws it.
ExpandedCandidateView expanded_view(const ExpandedPanelState& panel);

} // namespace cxxime

#endif // CXXIME_EXPANDED_PANEL_H_
