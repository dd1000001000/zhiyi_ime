// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/plugin_rank.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <utility>
#include <variant>

#include <cxxime/translation_result.h>

namespace cxxime {

namespace {

constexpr std::size_t kMaxSentenceUnits = 256;  // UTF-16 units of a sentence sent to a plugin

// Whether the entry covers the whole input as a candidate the user's order does not hold.
bool covers_input(const CandidateEntry& entry, const std::string& input) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action && action->consumed_input_bytes == input.size() && !entry.candidate.text.empty() &&
           !entry.candidate.pinned;
}

// A score a plugin has an opinion with: present and a number. NaN is "no opinion", like null: it must
// neither win nor sit in a sort (comparisons with NaN are all false, so it breaks the strict weak order).
bool has_opinion(const std::optional<double>& score) { return score && !std::isnan(*score); }

// UTF-16 length of UTF-8 text (4-byte sequences count twice).
std::size_t utf16_units(const std::string& text) {
    std::size_t units = 0;
    for (const char c : text) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if ((byte & 0xC0) == 0x80) continue;  // a continuation byte
        units += byte >= 0xF0 ? 2 : 1;
    }
    return units;
}

}  // namespace

std::optional<std::size_t> pick_plugin_candidate(const PluginRankAnswer& answer,
                                                 const std::vector<bool>& exact) {
    const std::size_t size = answer.scores.size();
    auto spells = [&](std::size_t i) { return i < exact.size() && exact[i]; };
    bool any_exact = false;
    for (std::size_t i = 0; i < size; ++i) any_exact = any_exact || spells(i);

    std::optional<std::size_t> best;
    double best_value = 0.0;
    for (std::size_t i = 0; i < size; ++i) {
        if (!has_opinion(answer.scores[i]) || (any_exact && !spells(i))) continue;
        if (!best || *answer.scores[i] > best_value) {
            best = i;
            best_value = *answer.scores[i];
        }
    }
    return best;
}

namespace {

// Indices 0..size best first by `values` (empty = unscored), exact ones (when any) ahead of the rest,
// scored before unscored within a tier; stable, so ties keep the index order. Empty when none scored.
std::vector<std::size_t> order_by_values(const std::vector<std::optional<double>>& values,
                                         const std::vector<bool>& exact) {
    const std::size_t size = values.size();
    auto spells = [&](std::size_t i) { return i < exact.size() && exact[i]; };
    bool any_exact = false;
    for (std::size_t i = 0; i < size; ++i) any_exact = any_exact || spells(i);
    // Exact ones (when any is) come ahead of every other one, scored ones first.
    std::vector<std::size_t> exact_scored;
    std::vector<std::size_t> exact_unscored;
    std::vector<std::size_t> other_scored;
    std::vector<std::size_t> other_unscored;
    for (std::size_t i = 0; i < size; ++i) {
        const bool first_tier = !any_exact || spells(i);
        if (has_opinion(values[i])) {
            (first_tier ? exact_scored : other_scored).push_back(i);
        } else {
            (first_tier ? exact_unscored : other_unscored).push_back(i);
        }
    }
    if (exact_scored.empty() && other_scored.empty()) return {};  // nothing scored: no opinion
    auto better = [&](std::size_t a, std::size_t b) { return *values[a] > *values[b]; };
    std::stable_sort(exact_scored.begin(), exact_scored.end(), better);
    std::stable_sort(other_scored.begin(), other_scored.end(), better);
    std::vector<std::size_t> order = std::move(exact_scored);
    order.insert(order.end(), exact_unscored.begin(), exact_unscored.end());
    order.insert(order.end(), other_scored.begin(), other_scored.end());
    order.insert(order.end(), other_unscored.begin(), other_unscored.end());
    return order;
}

}  // namespace

std::vector<std::size_t> order_plugin_candidates(const PluginRankAnswer& answer,
                                                 const std::vector<bool>& exact) {
    return order_by_values(answer.scores, exact);
}

std::vector<std::size_t> order_plugin_english(const PluginRankAnswer& answer, std::size_t candidates) {
    if (candidates == 0 || answer.scores.size() != candidates) return {};
    return order_by_values(answer.scores, {});
}

std::vector<std::size_t> order_plugin_sentences(const std::vector<std::optional<double>>& hint_scores,
                                                std::size_t hints,
                                                const std::vector<double>& proposal_scores,
                                                const std::vector<bool>& exact) {
    std::vector<std::optional<double>> values(hints + proposal_scores.size());
    if (hint_scores.size() == hints) {
        for (std::size_t i = 0; i < hints; ++i) values[i] = hint_scores[i];
    }
    for (std::size_t i = 0; i < proposal_scores.size(); ++i) values[hints + i] = proposal_scores[i];
    return order_by_values(values, exact);
}

std::vector<std::size_t> plugin_rank_entries(const TranslationResult& result,
                                             const std::string& input, std::size_t limit) {
    std::vector<std::size_t> compared;
    for (std::size_t i = 0; i < result.entries.size() && i < limit; ++i) {
        const CandidateEntry& entry = result.entries[i];
        if (covers_input(entry, input) && entry.candidate.origin != CandidateOrigin::kComposed) {
            compared.push_back(i);
        }
    }
    return compared;
}

std::vector<std::size_t> plugin_compose_entries(const TranslationResult& result,
                                                const std::string& input) {
    std::vector<std::size_t> compared;
    std::set<std::string> seen;
    for (std::size_t i = 0; i < result.entries.size() && compared.size() < kPluginMaxSentences; ++i) {
        const CandidateEntry& entry = result.entries[i];
        if (!covers_input(entry, input) || entry.candidate.origin != CandidateOrigin::kComposed ||
            utf16_units(entry.candidate.text) > kMaxSentenceUnits) {
            continue;
        }
        if (seen.insert(entry.candidate.text).second) compared.push_back(i);
    }
    return compared;
}

std::size_t plugin_lead_entry(const TranslationResult& result, const std::string& input) {
    for (std::size_t i = 0; i < result.entries.size(); ++i) {
        if (covers_input(result.entries[i], input)) return i;
    }
    return result.entries.size();
}

std::vector<std::size_t> plugin_order_by_texts(const TranslationResult& result,
                                               const std::vector<std::size_t>& compared,
                                               const std::vector<std::string>& texts) {
    std::vector<std::size_t> order;
    std::vector<bool> taken(compared.size(), false);
    for (const std::string& text : texts) {
        for (std::size_t k = 0; k < compared.size(); ++k) {
            if (!taken[k] && compared[k] < result.entries.size() &&
                result.entries[compared[k]].candidate.text == text) {
                order.push_back(k);
                taken[k] = true;
                break;
            }
        }
    }
    for (std::size_t k = 0; k < compared.size(); ++k) {
        if (!taken[k]) order.push_back(k);
    }
    return order;
}

void put_plugin_order(TranslationResult& result, const std::vector<std::size_t>& compared,
                      const std::vector<std::size_t>& order) {
    const std::size_t size = compared.size();
    if (size == 0 || order.size() != size) return;
    std::vector<bool> used(size, false);
    for (const std::size_t k : order) {
        if (k >= size || used[k]) return;  // not a permutation
        used[k] = true;
    }
    for (const std::size_t slot : compared) {
        if (slot >= result.entries.size()) return;
    }
    std::vector<CandidateEntry> moved;
    moved.reserve(size);
    for (std::size_t k = 0; k < size; ++k) moved.push_back(std::move(result.entries[compared[order[k]]]));
    for (std::size_t k = 0; k < size; ++k) result.entries[compared[k]] = std::move(moved[k]);
    for (CandidateEntry& entry : result.entries) {
        entry.candidate.recommended = false;
        entry.candidate.plugin_ranked = false;
    }
    result.entries[compared.front()].candidate.recommended = true;
    result.entries[compared.front()].candidate.plugin_ranked = true;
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
