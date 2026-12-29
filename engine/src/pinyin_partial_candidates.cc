// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "pinyin_partial_candidates.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/dict.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/query_budget.h>
#include <cxxime/query_trace.h>

#include "pinyin_path_filter.h"
#include "pinyin_query_key.h"
#include "slot_aux.h"

namespace cxxime {

namespace {

struct PartialCandidate {
    std::size_t consumed = 0;
    std::string lookup_key;
    CandidateEntry entry;
};

struct PartialBoundary {
    std::size_t consumed = 0;
    std::string canonical_key;
    std::vector<uint32_t> ids;
    int worst_spelling_type = kNormalSpelling;
    float credibility = 0.0f;
    SlotCodeList codes;  // the aux codes of its syllables (issue #96)

    bool coded() const { return !codes_key(codes, 0, codes.size()).empty(); }
};

constexpr std::size_t kMaxAbbreviationPaths = 16;
// The later pages list every character of a first syllable typed in full (yuhui: 俞); no syllable has as many.
constexpr std::uint32_t kAllCharacters = 1024;

bool is_natural_path(const std::string& input, const SegmentedPath& path) {
    return path_consumes_entire_input(input, path) &&
           std::all_of(path.spelling_types.begin(), path.spelling_types.end(),
                       [](uint8_t type) { return type <= kFuzzySpelling; });
}

bool same_boundary(const PartialBoundary& left, const PartialBoundary& right) {
    return left.consumed == right.consumed && left.canonical_key == right.canonical_key &&
           left.ids == right.ids && left.codes == right.codes;
}

void append_path_boundaries(Dict& dict, const SegmentedPath& path, const std::string& input,
                            const SlotAuxConstraint& slots, std::vector<PartialBoundary>& boundaries) {
    std::vector<uint32_t> ids;
    ids.reserve(path.syllables.size());
    for (const std::string& syllable : path.syllables) {
        const uint32_t id = dict.syllable_to_id(syllable);
        if (id == UINT32_MAX) {
            return;
        }
        ids.push_back(id);
    }

    std::size_t consumed = 0;
    int worst_spelling_type = kNormalSpelling;
    for (std::size_t end = 0; end + 1 < ids.size(); ++end) {
        consumed += path.input_lengths[end];
        worst_spelling_type =
            (std::max)(worst_spelling_type, static_cast<int>(path.spelling_types[end]));
        PartialBoundary boundary;
        boundary.consumed = consumed;
        if (slots.on()) {
            // A part takes an aux code in it at the end of a syllable (issue #96); so do the longer ones.
            const std::vector<uint16_t> lengths(path.input_lengths.begin(),
                                                path.input_lengths.begin() + static_cast<std::ptrdiff_t>(end + 1));
            const auto codes = path_slot_codes(slots, input, lengths);
            if (!codes) return;
            boundary.codes = *codes;
        }
        boundary.canonical_key = canonical_pinyin_key(path.syllables, end + 1);
        boundary.ids.assign(ids.begin(), ids.begin() + end + 1);
        boundary.worst_spelling_type = worst_spelling_type;
        boundary.credibility = path.credibility;

        const auto existing =
            std::find_if(boundaries.begin(), boundaries.end(), [&](const PartialBoundary& item) {
                return same_boundary(item, boundary);
            });
        if (existing == boundaries.end()) {
            boundaries.push_back(std::move(boundary));
        } else if (boundary.worst_spelling_type < existing->worst_spelling_type ||
                   (boundary.worst_spelling_type == existing->worst_spelling_type &&
                    boundary.credibility > existing->credibility)) {
            *existing = std::move(boundary);
        }
    }
}

std::vector<PartialBoundary> collect_partial_boundaries(Dict& dict, const SegmentResult& segmented,
                                                        const std::string& input,
                                                        const SlotAuxConstraint& slots) {
    const bool has_natural_path =
        std::any_of(segmented.paths.begin(), segmented.paths.end(),
                    [&](const SegmentedPath& path) { return is_natural_path(input, path); });

    std::vector<PartialBoundary> boundaries;
    std::size_t abbreviation_path_count = 0;
    for (const SegmentedPath& path : segmented.paths) {
        if (!path_consumes_entire_input(input, path) || path.syllables.size() < 2) {
            continue;
        }
        if (has_natural_path && !is_natural_path(input, path)) {
            continue;
        }
        if (!has_natural_path && abbreviation_path_count++ >= kMaxAbbreviationPaths) {
            break;
        }
        append_path_boundaries(dict, path, input, slots, boundaries);
    }

    std::sort(boundaries.begin(), boundaries.end(),
              [](const PartialBoundary& left, const PartialBoundary& right) {
                  if (left.worst_spelling_type != right.worst_spelling_type) {
                      return left.worst_spelling_type < right.worst_spelling_type;
                  }
                  if (left.credibility != right.credibility) {
                      return left.credibility > right.credibility;
                  }
                  if (left.consumed != right.consumed) {
                      return left.consumed > right.consumed;
                  }
                  return left.ids < right.ids;
              });
    return boundaries;
}

bool same_candidate_identity(const Candidate& left, const Candidate& right) {
    return left.text == right.text && left.code == right.code && left.syllables == right.syllables;
}

void merge_or_append_partial(std::vector<PartialCandidate>& partials,
                             Candidate candidate,
                             std::size_t consumed,
                             const std::string& lookup_key,
                             bool include_input_code,
                             std::size_t input_size) {
    if (consumed == 0 || consumed >= input_size || !candidate_text_fits(candidate.text)) {
        return;
    }
    candidate.source = CandidateSource::kPinyin;
    CandidateEntry entry = make_text_candidate_entry(
        std::move(candidate), consumed, include_input_code ? lookup_key : std::string{});
    const auto existing =
        std::find_if(partials.begin(), partials.end(), [&](const PartialCandidate& item) {
            return item.consumed == consumed && item.lookup_key == lookup_key &&
                   item.entry.candidate.text == entry.candidate.text;
        });
    if (existing == partials.end()) {
        partials.push_back({consumed, lookup_key, std::move(entry)});
        return;
    }
    if (entry.candidate.frequency > existing->entry.candidate.frequency) {
        auto& replacement_action = std::get<TextSelectionAction>(entry.selection);
        const auto& previous_action = std::get<TextSelectionAction>(existing->entry.selection);
        merge_candidate_variants(replacement_action, previous_action);
        existing->entry = std::move(entry);
    } else {
        auto& existing_action = std::get<TextSelectionAction>(existing->entry.selection);
        const auto& action = std::get<TextSelectionAction>(entry.selection);
        merge_candidate_variants(existing_action, action);
    }
}

void rank_partial_candidates(Dict& dict,
                             const std::string& input,
                             bool candidate_learning_enabled,
                             bool include_input_code,
                             bool check_separators,  // full pinyin: not around aux codes (keep_coded_parts does)
                             std::vector<PartialCandidate>& partials,
                             int limit) {
    std::vector<std::pair<std::size_t, std::string>> group_keys;
    group_keys.reserve(partials.size());
    for (const auto& partial : partials) {
        const auto key = std::make_pair(partial.consumed, partial.lookup_key);
        if (std::find(group_keys.begin(), group_keys.end(), key) == group_keys.end()) {
            group_keys.push_back(key);
        }
    }
    std::sort(group_keys.begin(), group_keys.end(), [](const auto& left, const auto& right) {
        if (left.first != right.first) {
            return left.first > right.first;
        }
        return left.second < right.second;
    });

    std::vector<std::vector<PartialCandidate>> groups;
    groups.reserve(group_keys.size());
    for (const auto& group_key : group_keys) {
        const std::size_t consumed = group_key.first;
        const std::string& lookup_key = group_key.second;
        std::vector<Candidate> candidates;
        for (const auto& partial : partials) {
            if (partial.consumed == consumed && partial.lookup_key == lookup_key) {
                candidates.push_back(partial.entry.candidate);
            }
        }

        dict.filter_disabled_system_candidates(candidates);
        // Only words the dictionary reads this way join a partial group: a learned entry with
        // a reading the dictionary lacks (可能 recorded as ken:eng, spelled by "ke" and "ken")
        // would otherwise replace the whole-input 可能 with a partial one.
        if (candidate_learning_enabled) {
            dict.apply_candidate_preferences(lookup_key, CandidateSource::kPinyin,
                                             candidates, limit, false);
        }
        dict.apply_manual_candidate_order(lookup_key, CandidateSource::kPinyin,
                                          candidates, limit);
        if (check_separators) {  // learned words under the letters alone
            keep_separator_matches(input.substr(0, consumed), candidates);
        }

        std::vector<PartialCandidate> group;
        group.reserve(candidates.size());
        for (auto& candidate : candidates) {
            CandidateEntry entry = make_text_candidate_entry(
                candidate, consumed, include_input_code ? lookup_key : std::string{});
            const auto original =
                std::find_if(partials.begin(), partials.end(),
                             [&](const PartialCandidate& item) {
                                 return item.consumed == consumed &&
                                        item.lookup_key == lookup_key &&
                                        same_candidate_identity(item.entry.candidate, candidate);
                             });
            if (original != partials.end()) {
                auto& action = std::get<TextSelectionAction>(entry.selection);
                const auto& original_action =
                    std::get<TextSelectionAction>(original->entry.selection);
                merge_candidate_variants(action, original_action);
            }
            group.push_back({consumed, lookup_key, std::move(entry)});
        }
        groups.push_back(std::move(group));
    }

    std::vector<PartialCandidate> ranked;
    ranked.reserve(partials.size());
    for (std::size_t rank = 0;; ++rank) {
        bool appended = false;
        for (auto& group : groups) {
            if (rank < group.size()) {
                ranked.push_back(std::move(group[rank]));
                appended = true;
            }
        }
        if (!appended) {
            break;
        }
    }
    partials = std::move(ranked);
}

// Issue #96: the parts whose characters have the aux codes in them; ranking adds learned and pinned words.
void keep_coded_parts(const PinyinResourceSet& resources, const PinyinQueryPolicy& policy,
                      const TranslationRequest& request, const SlotAuxConstraint& codes,
                      std::vector<PartialCandidate>& partials) {
    if (!codes.on()) return;
    std::map<std::size_t, SlotAuxFilter> filters;  // by consumed bytes
    const auto breaks = [&](PartialCandidate& partial) {
        auto filter = filters.find(partial.consumed);
        if (filter == filters.end()) {
            const std::string letters = request.input.substr(0, partial.consumed);
            filter = filters.emplace(partial.consumed,
                                     SlotAuxFilter(codes, letters, resources.syllable_graph(letters, policy)))
                         .first;
        }
        return !filter->second.align(partial.entry.candidate) && filter->second.on();
    };
    partials.erase(std::remove_if(partials.begin(), partials.end(), breaks), partials.end());
}

void merge_or_append_visible_candidate(std::vector<CandidateEntry>& entries,
                                       CandidateEntry candidate, std::size_t input_size) {
    const auto existing =
        std::find_if(entries.begin(), entries.end(), [&](const CandidateEntry& entry) {
            return entry.candidate.text == candidate.candidate.text;
        });
    if (existing == entries.end()) {
        entries.push_back(std::move(candidate));
        return;
    }
    if (same_selection_action(existing->selection, candidate.selection)) {
        auto* existing_action = std::get_if<TextSelectionAction>(&existing->selection);
        const auto* candidate_action = std::get_if<TextSelectionAction>(&candidate.selection);
        if (existing_action && candidate_action) {
            merge_candidate_variants(*existing_action, *candidate_action);
        }
        return;
    }
    const auto* existing_action = std::get_if<TextSelectionAction>(&existing->selection);
    const auto* candidate_action = std::get_if<TextSelectionAction>(&candidate.selection);
    // The same word with the same reading keeps its full-span place: "zhongwe" is 中文 being
    // typed (we -> wen), not 中文 for "zhongw" (w = wen) followed by a new "e". (The same text
    // with another reading still moves into the partial group.)
    if (existing_action && candidate_action &&
        existing_action->consumed_input_bytes == input_size &&
        candidate_action->consumed_input_bytes < input_size &&
        existing->candidate.syllables == candidate.candidate.syllables) {
        return;
    }
    if (should_prefer_visible_selection(candidate.selection, existing->selection, input_size)) {
        const bool moves_from_full_to_partial =
            existing_action && candidate_action &&
            existing_action->consumed_input_bytes == input_size &&
            candidate_action->consumed_input_bytes < input_size;
        if (moves_from_full_to_partial) {
            entries.erase(existing);
            entries.push_back(std::move(candidate));
            return;
        }
        *existing = std::move(candidate);
    }
}

} // namespace

void append_pinyin_partial_candidates(Dict& dict,
                                      const PinyinResourceSet& pinyin_resources,
                                      PinyinQueryPolicy pinyin_query_policy,
                                      const TranslationRequest& request,
                                      bool shuangpin,
                                      bool candidate_learning_enabled,
                                      std::vector<CandidateEntry>& entries,
                                      TranslationStatus& status) {
    if (!request.policy.allow_partial_selection || request.input.size() < 2) {
        return;
    }

    const SlotAuxConstraint codes = request.slots.without_kept();
    const QueryDeadline* deadline = request.budget ? &request.budget->deadline : nullptr;
    SyllabifierOptions options;
    options.enable_fuzzy = pinyin_query_policy.enable_fuzzy;
    options.fuzzy_groups = pinyin_query_policy.fuzzy_groups;
    options.abbreviations = pinyin_query_policy.abbreviations;
    options.enable_terminal_completion = shuangpin;
    options.collect_path_metadata = true;
    SegmentResult segmented = pinyin_resources.segment(request.input, deadline, options);
    if (pinyin_resources.letter_units()) keep_letter_word_readings(dict, segmented.paths);
    if (segmented.deadline_exceeded) {
        status = status == TranslationStatus::kFailed ? TranslationStatus::kFailed
                                                      : TranslationStatus::kStableDegraded;
        return;
    }
    if (segmented.truncated) {
        status = status == TranslationStatus::kFailed ? TranslationStatus::kFailed
                                                      : TranslationStatus::kStableDegraded;
    }

    std::vector<PartialBoundary> boundaries =
        collect_partial_boundaries(dict, segmented, request.input, codes);
    // Issue #57: the later pages' query looks the first syllable up apart (first_boundaries), first,
    // with a budget of its own; the other parts as always.
    std::vector<PartialBoundary> first_boundaries;
    if (request.first_syllable_chars) {
        const auto first = std::stable_partition(boundaries.begin(), boundaries.end(),
                                                 [](const PartialBoundary& boundary) {
                                                     return boundary.ids.size() == 1;
                                                 });
        first_boundaries.assign(std::make_move_iterator(boundaries.begin()), std::make_move_iterator(first));
        boundaries.erase(boundaries.begin(), first);
    }
    std::vector<PartialCandidate> partials;
    SpanLookupStats span_stats;
    const QueryDeadline no_deadline;
    const QueryDeadline& effective_deadline = deadline ? *deadline : no_deadline;
    const QueryBudget default_budget;
    const QueryBudget& effective_budget = request.budget ? *request.budget : default_budget;
    SpanLookupLimits limits;
    limits.max_candidates_per_range =
        static_cast<uint32_t>(kMaxSegmentedPartialCandidateCount);
    limits.max_results = static_cast<uint32_t>(kMaxSegmentedPartialCandidateCount);
    UserLookupStats user_stats;
    bool span_scan_budget_truncated = false;
    // Issue #57 §3.2b: the paging pool scans every reading in full (each stops at its own limit, the
    // dictionary lists a reading's words by frequency) and keeps every group (no cap over all). A first
    // syllable typed in full lists all its characters, others the per_range of `scan`.
    const bool paging = request.paging > 0;

    std::vector<std::pair<std::size_t, std::string>> queried_user_prefixes;
    // Looks `group`'s boundaries up into `out`, counting the scans in `stats` (the budget of one
    // lookup pass), at most `per_range` words a reading.
    const auto scan = [&](const std::vector<PartialBoundary>& group, std::vector<PartialCandidate>& out,
                          SpanLookupStats& stats, uint32_t per_range) {
    SpanLookupStats& span_stats = stats;
    std::vector<PartialCandidate>& partials = out;
    for (const PartialBoundary& boundary : group) {
        const bool whole_syllable = boundary.ids.size() == 1 && boundary.worst_spelling_type <= kFuzzySpelling;
        const uint32_t most = paging && whole_syllable ? kAllCharacters : per_range;
        const std::string lookup_key =
            shuangpin ? boundary.canonical_key
                      : without_separators(request.input.substr(0, boundary.consumed));
        const auto user_prefix = std::make_pair(boundary.consumed, lookup_key);
        if (!paging && span_stats.entry_scans >= effective_budget.max_exact_scan) {
            span_stats.truncated = true;
            span_scan_budget_truncated = true;
            break;
        }

        SpanLookupStats boundary_stats;
        limits.max_entry_scans = paging ? (std::numeric_limits<uint32_t>::max)()
                                        : effective_budget.max_exact_scan - span_stats.entry_scans;
        // Under aux codes more words are looked up: the codes drop most.
        const bool coded = boundary.coded();
        limits.max_candidates_per_range = coded ? (std::max)(most, kCodedWordLookup) : most;
        limits.max_results = limits.max_candidates_per_range;
        const auto keep_coded = [&](std::vector<Candidate>& words) {
            if (!coded) return;
            keep_words_with_codes(codes, boundary.codes, 0, words);
            if (words.size() > most) words.resize(most);
        };
        std::vector<Candidate> candidates;
        dict.lookup_exact_span(boundary.ids, 0, boundary.ids.size(), limits,
                               effective_deadline, candidates, boundary_stats);
        keep_coded(candidates);
        span_stats.range_queries += boundary_stats.range_queries;
        span_stats.entry_scans += boundary_stats.entry_scans;
        span_stats.result_count += boundary_stats.result_count;
        span_stats.truncated = span_stats.truncated || boundary_stats.truncated;
        span_stats.deadline_exceeded =
            span_stats.deadline_exceeded || boundary_stats.deadline_exceeded;
        if (boundary_stats.truncated && !boundary_stats.deadline_exceeded &&
            boundary_stats.entry_scans >= limits.max_entry_scans) {
            span_scan_budget_truncated = true;
        }
        for (auto& candidate : candidates) {
            if (!dict.is_system_entry_disabled(candidate.text)) {
                merge_or_append_partial(partials, std::move(candidate), boundary.consumed,
                                        lookup_key, shuangpin,
                                        request.input.size());
            }
        }

        if (std::find(queried_user_prefixes.begin(), queried_user_prefixes.end(), user_prefix) ==
            queried_user_prefixes.end()) {
            queried_user_prefixes.push_back(user_prefix);
            std::vector<Candidate> user_candidates = dict.lookup_user_exact(
                lookup_key, static_cast<int>(limits.max_candidates_per_range),
                effective_budget, nullptr, &user_stats);
            keep_coded(user_candidates);
            for (auto& candidate : user_candidates) {
                merge_or_append_partial(partials, std::move(candidate), boundary.consumed,
                                        lookup_key, shuangpin,
                                        request.input.size());
            }
        }

        if (span_stats.deadline_exceeded || user_stats.deadline_exceeded ||
            user_stats.truncated) {
            status = status == TranslationStatus::kFailed ? TranslationStatus::kFailed
                                                          : TranslationStatus::kStableDegraded;
            break;
        }
    }
    };

    std::vector<PartialCandidate> first_partials;
    SpanLookupStats first_stats;
    if (!first_boundaries.empty()) {
        scan(first_boundaries, first_partials, first_stats,
             static_cast<uint32_t>(kMaxFirstSyllableCharCount));
    }
    scan(boundaries, partials, span_stats, static_cast<uint32_t>(kMaxSegmentedPartialCandidateCount));
    if (first_stats.truncated) {
        status = status == TranslationStatus::kFailed ? TranslationStatus::kFailed
                                                      : TranslationStatus::kStableDegraded;
    }
    span_stats.range_queries += first_stats.range_queries;
    span_stats.entry_scans += first_stats.entry_scans;
    span_stats.result_count += first_stats.result_count;
    span_stats.deadline_exceeded = span_stats.deadline_exceeded || first_stats.deadline_exceeded;
    span_stats.truncated = span_stats.truncated || first_stats.truncated;

    if (span_stats.truncated || user_stats.truncated) {
        status = status == TranslationStatus::kFailed ? TranslationStatus::kFailed
                                                        : TranslationStatus::kStableDegraded;
    }

    rank_partial_candidates(dict, request.input, candidate_learning_enabled, shuangpin,
                            !shuangpin && !codes.on(), partials,
                            static_cast<int>(paging ? kAllCharacters : kMaxSegmentedPartialCandidateCount));
    keep_coded_parts(pinyin_resources, pinyin_query_policy, request, codes, partials);
    if (!paging && partials.size() > kMaxSegmentedPartialCandidateCount) {
        partials.resize(kMaxSegmentedPartialCandidateCount);
    }
    for (std::size_t i = 0; i < partials.size(); ++i) {
        // The paging pool (§3.2b, T4): past the parts an ordinary list holds, a text already listed
        // keeps its entry (洗 read xi stays, 洗 read xian from the rare reading does not replace it).
        if (i >= kMaxSegmentedPartialCandidateCount &&
            std::any_of(entries.begin(), entries.end(), [&](const CandidateEntry& entry) {
                return entry.candidate.text == partials[i].entry.candidate.text;
            })) {
            continue;
        }
        merge_or_append_visible_candidate(entries, std::move(partials[i].entry), request.input.size());
    }
    if (!first_partials.empty()) {
        // Issue #57: the first syllable's characters after the other parts, ranked the same way
        // (learning, manual order), their own limit.
        rank_partial_candidates(dict, request.input, candidate_learning_enabled, shuangpin,
                                !shuangpin && !codes.on(), first_partials,
                                static_cast<int>(paging ? kAllCharacters : kMaxFirstSyllableCharCount));
        keep_coded_parts(pinyin_resources, pinyin_query_policy, request, codes, first_partials);
        if (!paging && first_partials.size() > kMaxFirstSyllableCharCount) {
            first_partials.resize(kMaxFirstSyllableCharCount);
        }
        for (auto& partial : first_partials) {
            merge_or_append_visible_candidate(entries, std::move(partial.entry), request.input.size());
        }
    }
    if (request.trace) {
        request.trace->span_query_count += span_stats.range_queries;
        request.trace->span_entry_scan_count += span_stats.entry_scans;
        request.trace->user_scan_count += user_stats.scan_count;
        request.trace->truncated = request.trace->truncated || span_stats.truncated ||
                                   user_stats.truncated || segmented.truncated;
        request.trace->scan_budget_truncated =
            request.trace->scan_budget_truncated || span_scan_budget_truncated ||
            user_stats.scan_budget_truncated;
        request.trace->deadline_exceeded = request.trace->deadline_exceeded ||
                                           span_stats.deadline_exceeded ||
                                           user_stats.deadline_exceeded;
    }
}

} // namespace cxxime
