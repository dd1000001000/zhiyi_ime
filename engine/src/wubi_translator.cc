// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/wubi_translator.h>

#include <algorithm>
#include <limits>

#include <cxxime/query_budget.h>
#include <cxxime/query_trace.h>

namespace cxxime {

namespace {

// One character: one UTF-8 lead byte.
bool is_single_character(const std::string& text) {
    return !text.empty() && std::count_if(text.begin(), text.end(), [](char ch) {
        return (static_cast<unsigned char>(ch) & 0xC0) != 0x80;
    }) == 1;
}

} // namespace

std::vector<std::size_t> wubi_group_starts(const std::string& input) {
    std::vector<std::size_t> starts;
    const auto literal = [](char c) { return c >= 'A' && c <= 'Z'; };
    for (std::size_t i = 1, start = 0; i < input.size(); ++i) {
        if (literal(input[i]) != literal(input[start]) ||
            (!literal(input[i]) && i - start == kMaxWubiCodeLength)) {
            starts.push_back(i);
            start = i;
        }
    }
    return starts;
}

void WubiTranslator::set_dict(Dict* dict) {
    dict_ = dict;
    reset_query_snapshot();
}

void WubiTranslator::reset_query_snapshot() {
    exact_groups_.clear();
    snapshot_code_.clear();
    snapshot_candidates_.clear();
    snapshot_user_dict_version_ = 0;
    snapshot_candidate_preference_version_ = 0;
    snapshot_manual_candidate_order_version_ = 0;
    snapshot_disabled_system_entry_version_ = 0;
    snapshot_query_limit_ = 0;
    snapshot_exhausted_ = false;
}

void WubiTranslator::clear_query_cache() {
    reset_query_snapshot();
}

void WubiTranslator::set_candidate_learning_enabled(bool enabled) {
    if (candidate_learning_enabled_ == enabled) {
        return;
    }
    candidate_learning_enabled_ = enabled;
    reset_query_snapshot();
}

void WubiTranslator::set_single_characters_only(bool on) {
    if (single_characters_only_ == on) {
        return;
    }
    single_characters_only_ = on;
    reset_query_snapshot();
}

void WubiTranslator::set_sentence_input(bool on) {
    if (sentence_input_ == on) return;
    sentence_input_ = on;
    reset_query_snapshot();
}

bool WubiTranslator::has_code(const std::string& code) {
    return dict_ != nullptr && !dict_->lookup(code, 1).empty();
}

std::vector<Candidate> WubiTranslator::lookup_candidates(const std::string& code, int limit,
                                                        QueryTrace* trace,
                                                        const QueryBudget* budget,
                                                        std::size_t* found, bool exact_only) {
    std::vector<Candidate> results;

    auto dict_results = dict_->lookup(code, limit, budget ? *budget : QueryBudget{}, trace, exact_only);
    if (found) *found = dict_results.size();
    if (candidate_learning_enabled_) {
        dict_->apply_candidate_preferences(code, CandidateSource::kWubi, dict_results, limit, !exact_only);
    }
    dict_->apply_manual_candidate_order(code, CandidateSource::kWubi, dict_results, limit);
    if (exact_only && found) *found = (std::max)(*found, dict_results.size());
    for (auto& candidate : dict_results) {
        if ((int)results.size() >= limit) {
            break;
        }
        // A learned or pinned completion is legitimate on its own, but must not supply
        // letters the user never typed to a short final group.
        if ((exact_only && candidate.code != code) || !candidate_text_fits(candidate.text) ||
            (single_characters_only_ && !is_single_character(candidate.text))) {
            continue;
        }
        if (std::none_of(results.begin(), results.end(), [&](const Candidate& existing) {
            return existing.text == candidate.text;
        })) {
            results.push_back(std::move(candidate));
        }
    }

    for (auto& candidate : results) {
        candidate.source = CandidateSource::kWubi;
    }
    return results;
}

void WubiTranslator::sync_dictionary_versions() {
    uint64_t user_dict_version = dict_->user_dict_version();
    uint64_t preference_version = candidate_learning_enabled_
                                      ? dict_->candidate_preference_version()
                                      : 0;
    const uint64_t manual_order_version = dict_->manual_candidate_order_version();
    const uint64_t disabled_version = dict_->disabled_system_entry_version();
    if (snapshot_user_dict_version_ != user_dict_version ||
        snapshot_candidate_preference_version_ != preference_version ||
        snapshot_manual_candidate_order_version_ != manual_order_version ||
        snapshot_disabled_system_entry_version_ != disabled_version) {
        reset_query_snapshot();
        snapshot_user_dict_version_ = user_dict_version;
        snapshot_candidate_preference_version_ = preference_version;
        snapshot_manual_candidate_order_version_ = manual_order_version;
        snapshot_disabled_system_entry_version_ = disabled_version;
    }
}

CandidatePage WubiTranslator::translate_page(const std::string& code, int page_index,
                                             int page_size, QueryTrace* trace,
                                             const QueryBudget* budget,
                                             QueryScratch* scratch, int candidate_offset) {
    if (!dict_ || code.empty()) {
        return {};
    }

    int offset = candidate_offset >= 0 ? candidate_offset : page_index * page_size;
    int required_count = offset + page_size + 1;
    sync_dictionary_versions();
    if (snapshot_code_ != code) {
        snapshot_code_ = code;
        snapshot_candidates_.clear();
        snapshot_query_limit_ = 0;
        snapshot_exhausted_ = false;
    }

    while ((int)snapshot_candidates_.size() < required_count && !snapshot_exhausted_) {
        int doubled_limit = snapshot_query_limit_ <= std::numeric_limits<int>::max() / 2
                                ? snapshot_query_limit_ * 2
                                : std::numeric_limits<int>::max();
        int query_limit = (std::max)(required_count, doubled_limit);
        // With the "chars" filter, whether there is more is what the dictionary gave before it.
        std::size_t found = 0;
        auto results = lookup_candidates(code, query_limit, trace, budget, &found);
        const std::size_t counted = single_characters_only_ ? found : results.size();
        snapshot_query_limit_ = query_limit;
        const bool collector_capacity_incomplete = budget &&
            budget->max_results_before_merge > 0 &&
            budget->max_results_before_merge < static_cast<uint32_t>(query_limit) &&
            counted >= budget->max_results_before_merge &&
            (!trace || trace->topk_truncated);
        const bool query_incomplete = collector_capacity_incomplete ||
            (trace && (trace->deadline_exceeded || trace->scan_budget_truncated));
        snapshot_exhausted_ = !query_incomplete && (int)counted < query_limit;

        size_t previous_size = snapshot_candidates_.size();
        for (auto& candidate : results) {
            if (std::none_of(snapshot_candidates_.begin(), snapshot_candidates_.end(),
                             [&](const Candidate& existing) {
                                 return existing.text == candidate.text;
                             })) {
                snapshot_candidates_.push_back(std::move(candidate));
            }
        }
        if (query_incomplete) {
            break;
        }
        // Nothing new (the "chars" filter: only when the dictionary has no more either).
        if (snapshot_candidates_.size() == previous_size && !single_characters_only_) {
            snapshot_exhausted_ = true;
        }
    }

    // 分页
    CandidatePage page;
    page.page_index = page_index;
    page.page_offset = offset;
    page.page_size = page_size;
    const int known_count = static_cast<int>(snapshot_candidates_.size());
    const int returned_end = (std::min)(offset + page_size, known_count);
    const bool query_incomplete =
        trace && (trace->deadline_exceeded || trace->scan_budget_truncated);
    page.extent = make_candidate_extent(known_count, returned_end, query_incomplete);

    if (offset >= known_count) {
        return page;
    }

    int end = std::min(offset + page_size, known_count);
    page.candidates.assign(snapshot_candidates_.begin() + offset,
                           snapshot_candidates_.begin() + end);
    page.highlighted = 0;

    return page;
}

std::vector<Candidate> WubiTranslator::exact_candidates(const std::string& code, int limit,
                                                        QueryTrace* trace, const QueryBudget* budget) {
    if (!dict_ || !dict_->is_open() || limit <= 0 || code.empty() || code.size() > kMaxWubiCodeLength) return {};
    if (budget && budget->deadline.expired()) {
        if (trace) trace->deadline_exceeded = trace->truncated = true;
        return {};
    }
    sync_dictionary_versions();
    // Keep the codes of recently typed groups, not enumerations of complete sentences.
    // The bound also limits retention of missing codes, e.g. when typing a bad first group.
    if (exact_groups_.size() >= kMaxInputCodeLength && !exact_groups_.count(code)) exact_groups_.clear();
    ExactGroup& group = exact_groups_[code];
    const auto wanted = static_cast<std::size_t>(limit);
    if (!group.exhausted && group.words.size() < wanted) {
        QueryTrace local;
        if (!trace) trace = &local;
        // Fetch a small window first even for a large paging pool. Most full codes are unique.
        int fetch = kCandidateCapacity + 1;
        for (;;) {
            std::size_t found = 0;
            auto words = lookup_candidates(code, fetch, trace, budget, &found, true);
            if (budget && budget->deadline.expired()) trace->deadline_exceeded = trace->truncated = true;
            if (trace->deadline_exceeded || trace->scan_budget_truncated) return {};
            const bool exhausted = found < static_cast<std::size_t>(fetch);
            if (exhausted || words.size() >= wanted) {
                // A wider query must preserve the choices that have already appeared.
                if (group.words.empty()) {
                    group.words = std::move(words);
                } else {
                    for (auto& word : words) {
                        if (std::none_of(group.words.begin(), group.words.end(),
                                         [&](const Candidate& old) { return old.text == word.text; })) {
                            group.words.push_back(std::move(word));
                        }
                    }
                }
                group.exhausted = exhausted;
                break;
            }
            // Filtering to single characters or skipping a pinned completion can require a wider scan.
            if (fetch > (std::numeric_limits<int>::max)() / 2) {
                trace->scan_budget_truncated = trace->truncated = true;
                return {};
            }
            fetch *= 2;
        }
    }
    return {group.words.begin(), group.words.begin() + (std::min)(group.words.size(), wanted)};
}

TranslationResult WubiTranslator::translate_sentence(const TranslationRequest& request,
                                                     QueryTrace& trace, const QueryBudget* budget) {
    TranslationResult result;
    const bool paging = request.paging > 0;
    result.page_index = paging ? 0 : request.page_index;
    result.page_size = paging ? request.paging : request.page_size;
    result.page_offset = paging ? 0 : request.page_offset;
    const std::string& input = request.input;
    const bool partial = request.policy.allow_partial_selection;
    if (result.page_size <= 0 || result.page_offset < 0 ||
        result.page_offset >= (std::numeric_limits<int>::max)() - result.page_size ||
        input.size() > kMaxInputCodeLength) {
        result.status = TranslationStatus::kFailed;
        return result;
    }
    const int end = result.page_offset + result.page_size;
    std::vector<Candidate> first;
    std::vector<WubiWord> words;
    std::size_t text_size = 0;
    std::size_t covered = 0;
    std::size_t before_alternatives = 0;
    while (covered < input.size()) {
        const std::string code = input.substr(covered, kMaxWubiCodeLength);
        // Only the first group is paged. For later ones, the first exact word and the
        // existence of a second choice suffice, however long the input.
        auto choices = exact_candidates(code, covered == 0 && partial ? end + 1 : 2, &trace, budget);
        if (trace.deadline_exceeded || trace.scan_budget_truncated) {
            // A cut scan says nothing about group boundaries: do not promote a prefix on timeout.
            result.extent = make_candidate_extent(0, 0, true);
            result.status = TranslationStatus::kFailed;
            return result;
        }
        if (choices.empty() || text_size + choices.front().text.size() >= kCandidateTextCapacity) break;
        if (covered && !before_alternatives && choices.size() > 1) before_alternatives = words.size();
        words.push_back({choices.front()});
        text_size += words.back().word.text.size();
        if (!covered) first = std::move(choices);
        covered += code.size();
    }

    const auto add = [&](CandidateEntry entry, bool show_code) {
        if (show_code) entry.hint = entry.candidate.code;
        result.entries.push_back(std::move(entry));
    };
    const auto add_sentence = [&](std::size_t count, std::size_t consumed) {
        Candidate sentence;
        sentence.source = CandidateSource::kWubi;
        sentence.origin = CandidateOrigin::kComposed;
        sentence.code = input.substr(0, consumed);
        for (std::size_t i = 0; i < count; ++i) sentence.text += words[i].word.text;
        CandidateEntry entry = make_text_candidate_entry(std::move(sentence), consumed, input.substr(0, consumed));
        auto& action = std::get<TextSelectionAction>(entry.selection);
        action.variants.front().learning_target = LearningTarget::kNone;
        action.wubi_words.assign(words.begin(), words.begin() + count);
        add(std::move(entry), consumed < input.size());
    };
    const bool complete = covered == input.size();
    if (words.size() > 1 && (complete || partial)) add_sentence(words.size(), covered);
    if (partial) {
        const std::string first_code = input.substr(0, kMaxWubiCodeLength);
        for (std::size_t i = 0; i < first.size(); ++i) {
            auto entry = make_text_candidate_entry(std::move(first[i]), first_code.size(), first_code);
            const bool show_code = (!complete && words.size() == 1) ||
                (!result.entries.empty() && entry.candidate.text == result.entries.front().candidate.text);
            add(std::move(entry), show_code);
            // The third choice jumps straight to the first ambiguity after the first group.
            // Omit it when it would be the same action as picking the first word.
            if (!i && complete && words.size() >= 4 && before_alternatives > 1) {
                add_sentence(before_alternatives, before_alternatives * kMaxWubiCodeLength);
            }
        }
    }
    const int known = static_cast<int>(result.entries.size());
    result.extent = make_candidate_extent(known, (std::min)(known, end), false);
    if (known > end) result.entries.resize(end);
    if (result.page_offset) {
        result.entries.erase(result.entries.begin(), result.entries.begin() + (std::min)(known, result.page_offset));
    }
    if (!result.entries.empty()) result.highlighted = 0;
    return result;
}

TranslationResult WubiTranslator::translate(const TranslationRequest& request) {
    TranslationResult result;
    if (!dict_ || !dict_->is_open()) {
        result.status = TranslationStatus::kFailed;
        return result;
    }
    // A trace of its own when the caller gives none: without one a scan the deadline cut looks complete
    // (and the snapshot would say the code is exhausted).
    QueryTrace local_trace;
    QueryTrace* trace = request.trace ? request.trace : &local_trace;
    trace->deadline_exceeded = false;
    trace->scan_budget_truncated = false;
    trace->topk_truncated = false;
    // Issue #57 §3.2b: the paging pool is the snapshot's first request.paging candidates (the snapshot
    // only grows, so a larger pool starts with a smaller one); no collector cap, the scans by effort.
    const QueryBudget* budget = request.budget;
    QueryBudget paging_budget;
    if (request.paging > 0) {
        paging_budget = scale_query_budget(make_budget(static_cast<int>(request.input.size()), request.paging),
                                           request.paging_effort);
        paging_budget.max_exact_scan = (std::numeric_limits<uint32_t>::max)();
        paging_budget.max_results_before_merge = 0;
        paging_budget.topk = 0;
        paging_budget.deadline = request.budget ? request.budget->deadline : QueryDeadline{};
        budget = &paging_budget;
    }
    if (sentence_input_ && request.scheme == CompositionScheme::kWubi && request.input.size() > kMaxWubiCodeLength) {
        return translate_sentence(request, *trace, budget);
    }
    CandidatePage page = request.paging > 0
                             ? translate_page(request.input, 0, request.paging, trace, budget, request.scratch, 0)
                             : translate_page(request.input, request.page_index, request.page_size, trace,
                                              request.budget, request.scratch, request.page_offset);
    result = make_translation_result(std::move(page), request.input.size());
    const bool query_incomplete =
        !result.extent.complete || trace->deadline_exceeded || trace->scan_budget_truncated;
    if (query_incomplete) {
        result.status = result.entries.empty() ? TranslationStatus::kFailed
                                               : TranslationStatus::kStableDegraded;
    }
    return result;
}

} // namespace cxxime
