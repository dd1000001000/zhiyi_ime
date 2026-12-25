// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/dict.h>

#include <algorithm>
#include <climits>

#include <cxxime/extension_lexicon.h>
#include <cxxime/hant_forms.h>
#include <cxxime/query_budget.h>

namespace cxxime {

namespace {

bool candidate_better(const Candidate& left, const Candidate& right) {
    if (left.frequency != right.frequency) {
        return left.frequency > right.frequency;
    }
    return left.text < right.text;
}

void offer_bounded(std::vector<Candidate>& candidates, Candidate candidate, size_t capacity) {
    for (auto& existing : candidates) {
        if (existing.text == candidate.text) {
            if (candidate_better(candidate, existing)) {
                existing = std::move(candidate);
            }
            return;
        }
    }

    if (capacity == 0) {
        return;
    }
    if (candidates.size() < capacity) {
        candidates.push_back(std::move(candidate));
        return;
    }

    size_t worst = 0;
    for (size_t i = 1; i < candidates.size(); ++i) {
        if (candidate_better(candidates[worst], candidates[i])) {
            worst = i;
        }
    }
    if (candidate_better(candidate, candidates[worst])) {
        candidates[worst] = std::move(candidate);
    }
}

} // namespace

bool Dict::lookup_exact_span(const std::vector<uint32_t>& ids, size_t start, size_t end,
                             const SpanLookupLimits& limits, const QueryDeadline& deadline,
                             std::vector<Candidate>& output, SpanLookupStats& stats) const {
    output.clear();
    const auto extension = std::atomic_load(&extension_);
    if (start >= end || end > ids.size() || (id_index_.empty() && !extension)) {
        return false;
    }
    if (stats.range_queries >= limits.max_range_queries ||
        stats.entry_scans >= limits.max_entry_scans || stats.result_count >= limits.max_results) {
        stats.truncated = true;
        return false;
    }
    if (deadline.enabled && deadline.expired()) {
        stats.deadline_exceeded = true;
        stats.truncated = true;
        return false;
    }

    ++stats.range_queries;
    const uint32_t* query = ids.data() + start;
    const size_t query_size = end - start;
    auto entry_less = [&](const IdEntry& entry) {
        const size_t common = (std::min)(static_cast<size_t>(entry.count), query_size);
        for (size_t i = 0; i < common; ++i) {
            if (entry.ids[i] < query[i]) {
                return true;
            }
            if (entry.ids[i] > query[i]) {
                return false;
            }
        }
        return static_cast<size_t>(entry.count) < query_size;
    };

    size_t low = 0;
    size_t high = id_index_.size();
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (entry_less(id_index_[middle])) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }

    auto prefix_matches = [&](const IdEntry& entry) {
        if (static_cast<size_t>(entry.count) < query_size) {
            return false;
        }
        return std::equal(query, query + query_size, entry.ids);
    };
    const bool system_prefix = low < id_index_.size() && prefix_matches(id_index_[low]);
    const bool extension_prefix = extension && extension->has_prefix(query, query_size);
    if (!system_prefix && !extension_prefix) {
        return false;
    }

    auto exact_matches = [&](const IdEntry& entry) {
        return static_cast<size_t>(entry.count) == query_size &&
               std::equal(query, query + query_size, entry.ids);
    };

    std::vector<Candidate> candidates;
    candidates.reserve(limits.max_candidates_per_range);
    // The words of the user's word lists with these syllables (the most frequent first).
    if (extension_prefix) {
        for (const ExtensionLexicon::Word* word :
             extension->match_ids(query, query_size, true, limits.max_candidates_per_range)) {
            ++stats.entry_scans;
            Candidate candidate;
            candidate.text = word->text;
            candidate.syllables = word->code;
            candidate.code = word->compact;
            candidate.frequency = word->frequency;
            candidate.source_frequency = word->frequency;
            offer_bounded(candidates, std::move(candidate), limits.max_candidates_per_range);
        }
    }
    // Entries with the same syllables are stored by frequency, highest first (dict.bin is built
    // ORDER BY syllable_ids, frequency DESC and the index keeps that order). Once the bounded list
    // is full, the rest cannot enter it: stop instead of scanning every homophone (several hundred
    // for "yi" or "shi"), which spent the scan budget of a long sentence before its last syllable.
    // A region's weights (Traditional 台灣 / 香港, hant_forms.h) can raise a later homophone: read them all.
    const auto region_forms = std::atomic_load(&hant_forms_);
    bool descending = true;
    int previous_frequency = INT_MAX;
    for (size_t position = low; system_prefix && position < id_index_.size() &&
                                exact_matches(id_index_[position]);
         ++position) {
        if (stats.entry_scans >= limits.max_entry_scans) {
            stats.truncated = true;
            break;
        }
        if (deadline.enabled && deadline.check_interval > 0 && stats.entry_scans > 0 &&
            stats.entry_scans % deadline.check_interval == 0 && deadline.expired()) {
            stats.deadline_exceeded = true;
            stats.truncated = true;
            break;
        }

        ++stats.entry_scans;
        Candidate candidate;
        fill_system_candidate(id_index_[position].index, candidate, 0);
        candidate.source_frequency = candidate.frequency;
        const int frequency = candidate.frequency;
        descending = descending && frequency <= previous_frequency &&
                     !(region_forms && region_forms->weights_syllables(candidate.syllables));
        previous_frequency = frequency;
        offer_bounded(candidates, std::move(candidate), limits.max_candidates_per_range);
        // The rest are no more frequent than this entry: none enters once the list is full
        // and this entry is at its bottom.
        if (descending && candidates.size() >= limits.max_candidates_per_range &&
            std::none_of(candidates.begin(), candidates.end(),
                         [&](const Candidate& c) { return c.frequency < frequency; })) {
            break;
        }
    }

    std::sort(candidates.begin(), candidates.end(), candidate_better);
    const uint32_t remaining = limits.max_results - stats.result_count;
    if (candidates.size() > remaining) {
        candidates.resize(remaining);
        stats.truncated = true;
    }
    stats.result_count += static_cast<uint32_t>(candidates.size());
    output = std::move(candidates);
    return true;
}

Dict::WordRange Dict::narrowed(const WordRange& range, std::uint32_t syllable) const {
    // Within the range the entries are sorted by the next syllable, those without one first.
    const std::uint32_t at = range.syllables;
    const auto begin = id_index_.begin() + static_cast<std::ptrdiff_t>(range.first);
    const auto end = id_index_.begin() + static_cast<std::ptrdiff_t>(range.last);
    const auto first = std::partition_point(
        begin, end, [&](const IdEntry& entry) { return entry.count <= at || entry.ids[at] < syllable; });
    const auto last = std::partition_point(first, end, [&](const IdEntry& entry) { return entry.ids[at] == syllable; });
    return {static_cast<std::size_t>(first - id_index_.begin()), static_cast<std::size_t>(last - id_index_.begin()), at + 1};
}

double Dict::frequency_of(const WordRange& range) const {
    double sum = 0.0;
    for (std::size_t i = range.first; i < range.last && id_index_[i].count == range.syllables; ++i) {
        sum += (std::max)(0, dict_entries_[id_index_[i].index].frequency);
    }
    return sum;
}

std::unordered_set<std::string_view> Dict::texts_used(int least) const {
    std::unordered_set<std::string_view> texts;
    for (std::uint32_t i = 0; i < dict_entry_count_; ++i) {
        const auto& entry = dict_entries_[i];
        if (entry.frequency >= least) texts.emplace(dict_strings_ + entry.text_offset, entry.text_len);
    }
    return texts;
}

std::vector<Candidate> Dict::words_of(const WordRange& range) const {
    std::vector<Candidate> words;
    for (std::size_t i = range.first; i < range.last && id_index_[i].count == range.syllables; ++i) {
        fill_system_candidate(id_index_[i].index, words.emplace_back(), 0);
    }
    filter_disabled_system_candidates(words);
    std::stable_sort(words.begin(), words.end(),
                     [](const Candidate& a, const Candidate& b) { return a.frequency > b.frequency; });
    return words;
}

} // namespace cxxime
