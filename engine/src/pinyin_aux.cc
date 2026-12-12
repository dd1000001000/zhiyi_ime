// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// PinyinTranslator: the lists an aux code (辅助码) is matched against, for full pinyin and
// shuangpin alike. A code keeps the ordinary list's order and moves the candidates it matches to
// the front (aux_partition); the pool is that list, built once per input (aux_pool) and reused
// for every code typed after it.

#include <cxxime/translator.h>

#include <algorithm>
#include <limits>
#include <string>
#include <unordered_set>
#include <vector>

#include <cxxime/aux_code.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/query_budget.h>
#include <cxxime/query_trace.h>

#include "candidate_tiers.h"
#include "pinyin_path_filter.h"
#include "pinyin_query_key.h"
#include "pinyin_translator_internal.h"

namespace cxxime {

using namespace pinyin_internal;

// The scan budget of the pool's head (translate_page for `head` candidates): a page's of that size,
// however the caller scaled its own, so a page and the next one's query share the pool; the caller's
// deadline. The whole list's calls take aux_full_scan_budget.
static QueryBudget aux_head_budget(const std::string& input, int head, const QueryBudget& caller) {
    QueryBudget budget = make_budget(static_cast<int>(input.size()), head);
    budget.max_results_before_merge =
        (std::max)(budget.max_results_before_merge, static_cast<uint32_t>(head + 1));
    budget.deadline = caller.deadline;
    return budget;
}

// The scan budget of an aux call for the whole list (the full-scan pool, the constrained list): the
// full scan's (translate_aux_full_scan: no budget, so no scan limit and no cap), only the caller's
// deadline. An input-length budget would cut a reading's words (1 letter: 128 + 512 entries) that
// the full scan lists. The initials mode reads no prefix entry for the paths no longer word can
// spell the input by (translate_page, exact_only: "y", "jx"); the others ("zh": zhi:hui spells z h)
// keep the input length's prefix limit, and a scan cut there leaves the list incomplete (scan_cut:
// not cached, kStableDegraded) rather than reading every zhi:* word.
static QueryBudget aux_full_scan_budget(const std::string& input, const QueryBudget& caller,
                                        bool initials_only) {
    constexpr uint32_t kNoLimit = (std::numeric_limits<uint32_t>::max)();
    QueryBudget budget;
    budget.max_exact_scan = kNoLimit;
    budget.max_prefix_scan =
        initials_only ? make_budget(static_cast<int>(input.size()), 1).max_prefix_scan : kNoLimit;
    budget.max_results_before_merge = 0;  // no cap: the page's own limit
    budget.topk = 0;
    budget.max_user_scan = kNoLimit;
    budget.deadline = caller.deadline;
    return budget;
}

TranslationResult PinyinTranslator::translate_aux(const TranslationRequest& request) {
    const AuxConstraint& aux = request.aux;
    QueryTrace local_trace;
    QueryTrace* trace = request.trace ? request.trace : &local_trace;
    trace->deadline_exceeded = false;
    trace->scan_budget_truncated = false;
    trace->topk_truncated = false;
    trace->composition_truncated = false;
    bool from_cache = false;
    const AuxPool* pool = aux_pool(request.input, request.budget, trace, &from_cache);
    bool complete = pool->complete;
    // Letters typed and an input that composes (only a pool that is the whole list: a pool of
    // homophones reads the input as one syllable, which composes no sentence): the whole list
    // again, with the composer's sentences constrained to the code beside the plain ones
    // (translate_page with the code for as many candidates as the full scan; the plain sentences
    // from the pool), kept by the code when composed without the model. Otherwise the pool alone.
    const std::vector<Candidate>* head = &pool->head;
    std::vector<Candidate> constrained;
    if (!aux.aux.empty() && pool->whole && pool->plain.ran) {
        const std::uint64_t table_version = aux.table_version();
        AuxCacheEntry* cached = nullptr;
        if (!request.span_scorer) {
            for (auto& entry : aux_cache_) {
                if (entry.input == request.input && entry.aux == aux.aux && entry.scheme == aux.scheme &&
                    entry.mode == aux.mode && entry.table_version == table_version &&
                    entry.versions == pool->versions) {
                    cached = &entry;
                    break;
                }
            }
        }
        if (cached) {
            cached->sequence = ++aux_cache_sequence_;
            head = &cached->head;
        } else {
            from_cache = false;
            QueryBudget budget;
            if (request.budget) {
                budget = aux_full_scan_budget(request.input, *request.budget,
                                              pinyin_query_policy_.initials_only);
            }
            trace->scan_budget_truncated = false;
            PageOptions options;
            options.span_scorer = request.span_scorer;
            options.aux = &aux;
            options.aux_plain_in = &pool->plain;
            constrained = translate_page(request.input, 0, kAuxFullScanPool, trace,
                                         request.budget ? &budget : nullptr, request.scratch, 0, true, options)
                              .candidates;
            // A scan cut short (the initials mode's prefix limit, aux_full_scan_budget) leaves the
            // list incomplete, as a deadline does: not cached, kStableDegraded.
            complete = complete && !trace->deadline_exceeded && !trace->scan_budget_truncated;
            head = &constrained;
            if (!request.span_scorer && complete) {
                if (aux_cache_.size() >= kMaxAuxCacheEntries) {
                    auto oldest = std::min_element(aux_cache_.begin(), aux_cache_.end(),
                                                   [](const AuxCacheEntry& a, const AuxCacheEntry& b) {
                                                       return a.sequence < b.sequence;
                                                   });
                    aux_cache_.erase(oldest);
                }
                AuxCacheEntry entry;
                entry.input = request.input;
                entry.aux = aux.aux;
                entry.scheme = aux.scheme;
                entry.mode = aux.mode;
                entry.table_version = table_version;
                entry.versions = pool->versions;
                entry.sequence = ++aux_cache_sequence_;
                entry.head = constrained;
                aux_cache_.push_back(std::move(entry));
            }
        }
    }
    // The constrained list is the whole list (its pool has no rest).
    std::vector<const Candidate*> list;
    list.reserve(head->size() + pool->rest.size());
    for (const Candidate& candidate : *head) list.push_back(&candidate);
    if (head == &pool->head) {
        for (const Candidate& candidate : pool->rest) list.push_back(&candidate);
    }
    TranslationResult result = aux_page(request, list, complete);
    // The pool's bounds are by design (its head's scan budget and size): only a deadline leaves
    // the list incomplete.
    trace->truncated = !complete;
    trace->scan_budget_truncated = false;
    trace->topk_truncated = false;
    trace->page_truncated = false;
    trace->cache_hit = from_cache;
    return result;
}

TranslationResult PinyinTranslator::translate_aux_full_scan(const TranslationRequest& request) {
    if (!dict_ || !dict_->is_open() || request.input.empty() || request.page_size <= 0 ||
        !request.aux.active || !request.aux.table) {
        return {};
    }
    PageOptions options;
    options.span_scorer = request.span_scorer;
    options.aux = &request.aux;
    QueryTrace trace;
    CandidatePage page = translate_page(request.input, 0, kAuxFullScanPool, &trace, nullptr, nullptr, 0, true, options);
    std::vector<const Candidate*> list;
    list.reserve(page.candidates.size());
    for (const Candidate& candidate : page.candidates) list.push_back(&candidate);
    return aux_page(request, list, !trace.deadline_exceeded);
}

TranslationResult PinyinTranslator::aux_page(const TranslationRequest& request,
                                             std::vector<const Candidate*>& list,
                                             bool complete) const {
    const AuxConstraint& aux = request.aux;
    TranslationResult result;
    result.page_index = request.page_index;
    result.page_offset = request.page_offset;
    result.page_size = request.page_size;
    const std::size_t block = aux_partition(
        list, aux.table.get(), aux.aux, aux.scheme, aux.mode,
        [](const Candidate* candidate) -> const std::string& { return candidate->text; },
        AuxPartitionOrder::kByTier);
    const int available = static_cast<int>(list.size());
    const int begin = (std::min)(request.page_offset, available);
    const int end = (std::min)(begin + request.page_size, available);
    result.aux_block_size = (std::max)(0, (std::min)(static_cast<int>(block) - begin, end - begin));
    for (int index = begin; index < end; ++index) {
        result.entries.push_back(
            make_text_candidate_entry(*list[static_cast<std::size_t>(index)], request.input.size()));
    }
    annotate_fuzzy_matches(request.input, result.entries, 0, static_cast<int>(result.entries.size()));
    result.extent = make_candidate_extent(available, end, !complete);
    if (!complete) {
        result.status = result.entries.empty() ? TranslationStatus::kFailed
                                               : TranslationStatus::kStableDegraded;
    }
    if (!result.entries.empty()) {
        result.highlighted = 0;
    }
    return result;
}

const PinyinTranslator::AuxPool* PinyinTranslator::aux_pool(const std::string& input,
                                                            const QueryBudget* budget,
                                                            QueryTrace* trace, bool* from_cache) {
    const QueryCacheVersions versions = query_cache_versions();
    for (auto& pool : aux_pool_cache_) {
        if (pool.input == input && pool.versions == versions) {
            pool.sequence = ++aux_pool_sequence_;
            *from_cache = true;
            return &pool;
        }
    }
    *from_cache = false;
    ++aux_work_.pool_builds;
    QueryTrace local_trace;
    if (!trace) trace = &local_trace;
    AuxPool pool;
    pool.input = input;
    pool.versions = versions;
    // The ordinary list's first `size` candidates: no code, no model, the runtime paths (as the
    // full scan: neither the Top-N index nor the query cache); its plain sentences kept for the codes.
    // The head under a page's scan budget; the full-scan pool (kAuxFullScanPool) under the full
    // scan's. `scan_cut`: a dictionary scan stopped at its budget.
    bool scan_cut = false;
    const auto plain_page = [&](int size) {
        // No code, no model: the plain list.
        pool.plain = AuxPlainComposition{};
        PageOptions options;
        options.aux_plain_out = &pool.plain;
        QueryBudget page_budget;
        if (budget) {
            page_budget = size >= kAuxFullScanPool
                              ? aux_full_scan_budget(input, *budget, pinyin_query_policy_.initials_only)
                              : aux_head_budget(input, size, *budget);
        }
        const bool truncated_before = trace->scan_budget_truncated;
        trace->scan_budget_truncated = false;
        std::vector<Candidate> candidates =
            translate_page(input, 0, size, trace, budget ? &page_budget : nullptr, nullptr, 0, true, options)
                .candidates;
        scan_cut = trace->scan_budget_truncated;
        trace->scan_budget_truncated = truncated_before || scan_cut;
        return candidates;
    };
    pool.head = plain_page(kAuxPoolHead);
    // A head whose scan stopped at its budget left words out, however few it found: not the list.
    if (scan_cut) pool.plain.cut = true;
    // Nothing left out (a long input's few words and sentences): the head is the list. Else the
    // homophones of the one-syllable readings, or the full scan when they cannot stand for it.
    bool complete = !trace->deadline_exceeded;
    bool full_scan = false;
    if (complete && !pool.plain.cut) {
        pool.whole = true;
    } else if (complete) {
        const QueryDeadline no_deadline;
        switch (add_aux_homophones(input, budget ? budget->deadline : no_deadline, pool)) {
        case AuxRest::kCovered:
            break;
        case AuxRest::kUncovered:
            full_scan = true;
            break;
        case AuxRest::kDeadline:
            complete = false;
            break;
        }
    }
    if (full_scan) {
        ++aux_work_.full_scan_pools;
        pool.rest.clear();
        pool.head = plain_page(kAuxFullScanPool);
        pool.whole = true;
        // A scan cut short (the initials mode's prefix limit, aux_full_scan_budget): incomplete, as
        // after a deadline (not cached, kStableDegraded).
        complete = !trace->deadline_exceeded && !scan_cut;
    }
    pool.complete = complete;
    if (!pool.complete) {
        aux_pool_uncached_ = std::move(pool);
        return &aux_pool_uncached_;
    }
    if (aux_pool_cache_.size() >= kMaxAuxPoolEntries) {
        aux_pool_cache_.erase(std::min_element(aux_pool_cache_.begin(), aux_pool_cache_.end(),
                                               [](const AuxPool& a, const AuxPool& b) {
                                                   return a.sequence < b.sequence;
                                               }));
    }
    pool.sequence = ++aux_pool_sequence_;
    aux_pool_cache_.push_back(std::move(pool));
    return &aux_pool_cache_.back();
}

PinyinTranslator::AuxRest PinyinTranslator::add_aux_homophones(const std::string& input,
                                                               const QueryDeadline& deadline,
                                                               AuxPool& pool) {
    // Not for the homophones to stand for: the initials mode (keep_initials_matches drops words),
    // sentences (composed, or over the typed letters).
    if (!dict_ || !pinyin_resources_ || pinyin_query_policy_.initials_only || pool.plain.typed_spans ||
        !pool.plain.sentences.empty()) {
        return AuxRest::kUncovered;
    }
    static constexpr std::size_t kMaxReadings = 32;     // "x" and its completions
    static constexpr std::size_t kMaxPaths = 128;       // translate_page's
    static constexpr uint32_t kMaxHomophones = 2048;  // a reading's words ("yi": 822)
    const bool shuangpin = pinyin_scheme() == PinyinSchemeKind::kShuangpin;
    // The readings as translate_page reads the input: the paths it segments the input into, the
    // segmentor's best (full pinyin), then the paths that complete the last syllable.
    SyllabifierOptions options;
    options.enable_fuzzy = pinyin_query_policy_.enable_fuzzy;
    options.fuzzy_groups = pinyin_query_policy_.fuzzy_groups;
    options.enable_terminal_completion = shuangpin;
    options.collect_path_metadata = true;
    const QueryDeadline* segment_deadline = deadline.enabled ? &deadline : nullptr;
    SegmentResult typed = pinyin_resources_->segment(input, segment_deadline, options);
    keep_letter_word_readings(*dict_, typed.paths);
    options.enable_terminal_completion = true;
    SegmentResult completed = pinyin_resources_->segment(input, segment_deadline, options);
    keep_letter_word_readings(*dict_, completed.paths);
    if (typed.deadline_exceeded || completed.deadline_exceeded) return AuxRest::kDeadline;
    if (typed.paths.size() > kMaxPaths || completed.paths.size() > kMaxPaths) return AuxRest::kUncovered;
    const bool input_is_syllables = reads_as_syllables(input, typed.paths);
    std::vector<Candidate> words;
    std::vector<std::vector<uint32_t>> readings;
    // A reading's words, ranked as translate_page ranks the words of its path. kCovered: go on.
    const auto add_reading = [&](const std::vector<std::string>& syllables, PathMatchTier tier,
                                 float credibility, bool abbreviated, bool fuzzy, uint32_t erhua) {
        std::vector<uint32_t> ids;
        for (const std::string& syllable : syllables) ids.push_back(dict_->syllable_to_id(syllable));
        if (ids.empty() || std::find(ids.begin(), ids.end(), UINT32_MAX) != ids.end()) {
            return AuxRest::kCovered;  // no reading (translate_page's add_path drops it too)
        }
        // Two syllables or more: their longer words and sentences are the full scan's.
        if (ids.size() != 1) return AuxRest::kUncovered;
        if (contains_ids(readings, ids)) return AuxRest::kCovered;  // its first path's rank, as there
        if (readings.size() >= kMaxReadings) return AuxRest::kUncovered;
        readings.push_back(ids);
        SpanLookupLimits limits;
        limits.max_range_queries = 1;
        limits.max_entry_scans = kMaxHomophones;
        limits.max_results = kMaxHomophones;
        limits.max_candidates_per_range = kMaxHomophones;
        SpanLookupStats stats;
        std::vector<Candidate> found;
        dict_->lookup_exact_span(ids, 0, ids.size(), limits, deadline, found, stats);
        if (stats.deadline_exceeded) return AuxRest::kDeadline;
        if (found.size() >= kMaxHomophones || stats.truncated) return AuxRest::kUncovered;
        if (erhua != 0) keep_erhua_characters(found, erhua);
        const std::string key = shuangpin ? canonical_pinyin_key(syllables) : std::string();
        for (Candidate& word : found) {
            if (!rank_fallback_candidate(word, tier, ids.size(), credibility, input_is_syllables, abbreviated,
                                         fuzzy)) {
                continue;
            }
            word.source = CandidateSource::kPinyin;
            if (!key.empty()) word.input_code = key;
            words.push_back(std::move(word));
        }
        return AuxRest::kCovered;
    };
    const auto add_path = [&](const SegmentedPath& path) {
        if (!path_consumes_entire_input(input, path)) {
            // Shuangpin: translate_page reads no such path; full pinyin looks its words up too.
            return shuangpin ? AuxRest::kCovered : AuxRest::kUncovered;
        }
        return add_reading(path.syllables, classify_path(path), path.credibility, path_uses_initial(path),
                           path_uses_fuzzy(path), erhua_mask(path));
    };
    for (const SegmentedPath& path : typed.paths) {
        const AuxRest added = add_path(path);
        if (added != AuxRest::kCovered) return added;
    }
    if (!shuangpin) {
        const AuxRest added =
            add_reading(segmentor_.segment_best(input), PathMatchTier::kNormal, 0.0f, false, false, 0);
        if (added != AuxRest::kCovered) return added;
    }
    for (const SegmentedPath& path : completed.paths) {
        if (path.spelling_types.empty() || path.spelling_types.back() != kCompletionSpelling) {
            continue;  // read above without completion
        }
        const AuxRest added = add_path(path);
        if (added != AuxRest::kCovered) return added;
    }
    remove_oversized_candidates(words);
    dict_->filter_disabled_system_candidates(words);
    if (!shuangpin) keep_separator_matches(input, words);
    std::stable_sort(words.begin(), words.end(),
                     [](const Candidate& a, const Candidate& b) { return a.frequency > b.frequency; });
    std::unordered_set<std::string> seen;
    for (const Candidate& candidate : pool.head) seen.insert(candidate.text);
    for (Candidate& word : words) {
        if (seen.insert(word.text).second) pool.rest.push_back(std::move(word));
    }
    // The rare characters last, as the full list has them (defer_extension_candidates): a common character of a
    // low frequency (俩 read lia, 99: candidate_tiers.h is_common_character) comes before every rare one; the
    // head's rare ones (its end, the higher scores) before the rest's.
    if (!pool.rest.empty()) {
        std::vector<Candidate> rare;
        const auto take_rare = [&rare](std::vector<Candidate>& from) {
            const auto common_end = std::stable_partition(
                from.begin(), from.end(), [](const Candidate& c) { return !is_rare_character(c); });
            for (auto it = common_end; it != from.end(); ++it) rare.push_back(std::move(*it));
            from.erase(common_end, from.end());
        };
        take_rare(pool.head);
        take_rare(pool.rest);
        for (Candidate& candidate : rare) pool.rest.push_back(std::move(candidate));
    }
    return AuxRest::kCovered;
}

}  // namespace cxxime
