// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/plugin_rank.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

#include <cxxime/translation_result.h>

namespace cxxime {

std::optional<std::size_t> pick_plugin_candidate(const PluginRankAnswer& answer,
                                                 const std::vector<std::optional<double>>& builtin,
                                                 const std::vector<bool>& exact) {
    const std::size_t size = answer.scores.size();
    auto spells = [&](std::size_t i) { return i < exact.size() && exact[i]; };
    bool any_exact = false;
    for (std::size_t i = 0; i < size; ++i) any_exact = any_exact || spells(i);

    // "add": the log-softmax over what the plugin scored.
    double highest = 0.0;
    double sum = 0.0;
    bool all_builtin = builtin.size() >= size;
    if (answer.combine_add) {
        // The same score for every candidate says nothing: the built-in page stays as it is.
        bool same = size >= 2 && answer.scores.front().has_value();
        for (std::size_t i = 1; same && i < size; ++i) same = answer.scores[i] == answer.scores.front();
        if (same) return std::nullopt;
        bool first = true;
        for (std::size_t i = 0; i < size; ++i) {
            if (!answer.scores[i]) continue;
            highest = first ? *answer.scores[i] : (std::max)(highest, *answer.scores[i]);
            first = false;
        }
        for (const auto& score : answer.scores) {
            if (score) sum += std::exp(*score - highest);
        }
        for (std::size_t i = 0; i < size && all_builtin; ++i) all_builtin = builtin[i].has_value();
    }

    std::optional<std::size_t> best;
    double best_value = 0.0;
    for (std::size_t i = 0; i < size; ++i) {
        if (!answer.scores[i] || (any_exact && !spells(i))) continue;
        double value = *answer.scores[i];
        if (answer.combine_add) {
            const double base = all_builtin ? *builtin[i] : -std::log(static_cast<double>(i) + 1.0);
            value = base + (value - highest) - std::log(sum);
        }
        if (!best || value > best_value) {
            best = i;
            best_value = value;
        }
    }
    return best;
}

std::vector<std::size_t> plugin_rank_entries(const TranslationResult& result,
                                             const std::string& input, std::size_t limit) {
    std::vector<std::size_t> compared;
    for (std::size_t i = 0; i < result.entries.size() && i < limit; ++i) {
        const CandidateEntry& entry = result.entries[i];
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        if (action && action->consumed_input_bytes == input.size() && !entry.candidate.text.empty() &&
            !entry.candidate.pinned) {
            compared.push_back(i);
        }
    }
    return compared;
}

void put_plugin_pick_first(TranslationResult& result, const std::vector<std::size_t>& compared,
                           std::size_t from) {
    if (compared.empty() || from >= result.entries.size() || from < compared.front()) return;
    const std::size_t slot = compared.front();
    if (from != slot) {
        CandidateEntry pick = std::move(result.entries[from]);
        result.entries.erase(result.entries.begin() + static_cast<std::ptrdiff_t>(from));
        result.entries.insert(result.entries.begin() + static_cast<std::ptrdiff_t>(slot),
                              std::move(pick));
    }
    for (CandidateEntry& entry : result.entries) {
        entry.candidate.recommended = false;
        entry.candidate.plugin_ranked = false;
    }
    result.entries[slot].candidate.recommended = true;
    result.entries[slot].candidate.plugin_ranked = true;
}

}  // namespace cxxime
