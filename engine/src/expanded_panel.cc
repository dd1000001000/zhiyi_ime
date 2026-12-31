// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #69: the rows and the highlight of the expanded candidate panel (expanded_panel.h).

#include <cxxime/expanded_panel.h>

#include <algorithm>
#include <utility>

#include <cxxime/expanded_cells.h>

namespace cxxime {
namespace {

void show_row(ExpandedPanelState& panel, int row, const ExpandedFill& fill) {
    // The whole panel scrolls, row 0 too (user 12-16): kExpandedVisibleRows rows from scroll_row,
    // one row at a time when the highlight goes past the top or the bottom one.
    if (row < panel.scroll_row) {
        panel.scroll_row = row;
    } else if (row >= panel.scroll_row + kExpandedVisibleRows) {
        panel.scroll_row = row - kExpandedVisibleRows + 1;
    }
    fill(panel.scroll_row);
}

// The highlight to global index `index`; `before`: the panel as it was, kept when there is no such
// candidate.
bool highlight(ExpandedPanelState& panel, int index, const ExpandedPanelState& before,
               const ExpandedFill& fill) {
    if (index < panel.row0_offset || index >= expanded_known_end(panel)) {
        panel = before;
        return false;
    }
    show_row(panel, expanded_row_of(panel, index), fill);
    panel.highlighted = index;
    if (panel.highlighted == before.highlighted && panel.scroll_row == before.scroll_row) {
        return false;
    }
    ++panel.revision;
    return true;
}

}  // namespace

void expanded_take_cells(ExpandedPanelState& panel, int start, std::vector<CandidateEntry> cells,
                         bool ended) {
    const int known_end = expanded_known_end(panel);
    if (start + static_cast<int>(cells.size()) >= known_end) {
        for (int i = known_end - start; i < static_cast<int>(cells.size()); ++i) {
            const CandidateEntry& entry = cells[static_cast<std::size_t>(i)];
            const int units = expanded_candidate_units(entry.candidate.text, entry.hint,
                                                       entry.candidate.recommended);
            panel.spans.push_back(expanded_span(units, panel.columns));
        }
        // Read to the end of the known ones: whether more come is known again (none new and
        // ended: the list ends there).
        panel.has_more = !ended;
        panel.row_first = pack_expanded_rows(panel.spans, panel.columns, panel.first_row_limit);
        for (int& first : panel.row_first) first += panel.row0_offset;
    }
    if (cells.size() > kExpandedCandidateCapacity) {
        cells.erase(cells.begin() + kExpandedCandidateCapacity, cells.end());
    }
    panel.cells_offset = start;
    panel.cells = std::move(cells);
}

bool expanded_open(ExpandedPanelState& panel, int columns, int row0_offset, int row0_count,
                   const ExpandedFill& fill) {
    const std::uint64_t revision = panel.revision;
    panel.open = true;
    panel.columns = (std::clamp)(columns, 1, static_cast<int>(kCandidateCapacity));
    panel.row0_offset = row0_offset;
    panel.row0_count = row0_count;
    panel.grid_offset = row0_offset + row0_count;
    panel.row_first = {row0_offset};
    fill(0);
    if (panel.row_first.size() < 2) {
        panel = {};
        panel.revision = revision;
        return false;
    }
    // Row 1's first candidate (a page candidate when row 0 could not take the whole page).
    panel.highlighted = panel.row_first[1];
    panel.revision = revision + 1;
    return true;
}

void expanded_close(ExpandedPanelState& panel) {
    if (!panel.open) return;
    const std::uint64_t revision = panel.revision + 1;
    panel = {};
    panel.revision = revision;
}

bool expanded_move_to_row(ExpandedPanelState& panel, int row, const ExpandedFill& fill) {
    if (!panel.open || row < 0) return false;
    const ExpandedPanelState before = panel;
    // A row not read yet (a read the deadline cut): read on from the last row first.
    if (row >= static_cast<int>(panel.row_first.size()) && panel.has_more) {
        fill(static_cast<int>(panel.row_first.size()) - 1);
    }
    if (row >= static_cast<int>(panel.row_first.size())) {
        panel = before;
        return false;
    }
    show_row(panel, row, fill);  // the row read whole before its cell under the goal column is picked
    return highlight(panel, expanded_index_covering(panel, row, panel.goal_column), before, fill);
}

bool expanded_step(ExpandedPanelState& panel, int step, const ExpandedFill& fill) {
    if (!panel.open) return false;
    const ExpandedPanelState before = panel;
    const int target = panel.highlighted + step;
    // A candidate not read yet (a read the deadline cut): read on from the last row first.
    if (target >= expanded_known_end(panel) && panel.has_more) {
        fill(static_cast<int>(panel.row_first.size()) - 1);
    }
    if (!highlight(panel, target, before, fill)) return false;
    panel.goal_column = expanded_column_of(panel, panel.highlighted);
    return true;
}

ExpandedCandidateView expanded_view(const ExpandedPanelState& panel) {
    ExpandedCandidateView view;
    view.revision = panel.revision;
    view.expandable = true;
    view.open = true;
    view.columns = panel.columns;
    view.row0_offset = panel.row0_offset;
    view.row0_count = panel.row0_count;
    view.grid_offset = panel.grid_offset;
    view.highlighted = panel.highlighted;
    view.first_index = panel.cells_offset;
    view.scroll_row = panel.scroll_row;
    view.known_rows = static_cast<int>(panel.row_first.size());
    view.has_more = panel.has_more;
    view.cells.reserve(panel.cells.size());
    view.places.reserve(panel.cells.size());
    for (std::size_t i = 0; i < panel.cells.size(); ++i) {
        const CandidateEntry& entry = panel.cells[i];
        Candidate candidate = entry.candidate;
        candidate.comment = entry.hint;
        view.cells.push_back(std::move(candidate));
        const int index = panel.cells_offset + static_cast<int>(i);
        ExpandedCellPlace place;
        place.row = expanded_row_of(panel, index);
        place.column = expanded_column_of(panel, index);
        place.span = expanded_span_of(panel, index);
        view.places.push_back(place);
    }
    return view;
}

}  // namespace cxxime
