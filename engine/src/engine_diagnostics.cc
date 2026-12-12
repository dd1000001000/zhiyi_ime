// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/engine_diagnostics.h>

#include <algorithm>
#include <unordered_set>

#include <cxxime/engine.h>
#include <cxxime/engine_runtime.h>
#include <cxxime/query_budget.h>
#include <cxxime/translator.h>

#include "later_pages.h"

namespace cxxime {

std::string EngineDiagnostics::candidate_kinds(const Engine& engine) {
    std::string kinds;
    const std::size_t whole = engine.context_.composition().active().input.size();
    const int count = engine.context_.selectable_candidate_count();
    for (int i = 0; i < count; ++i) {
        const CandidateEntry* entry = engine.context_.candidate_entry(i);
        if (!entry) break;
        const CandidateSource source = entry->candidate.source;
        if (source == CandidateSource::kSymbol) {
            kinds += 'e';
        } else if (source != CandidateSource::kPinyin) {
            kinds += 'o';
        } else if (is_rare_entry(*entry)) {
            kinds += 'R';
        } else if (reads_part(*entry, whole)) {
            kinds += 'P';
        } else {
            kinds += is_extension_word(*entry, whole) ? 'X' : 'W';
        }
    }
    return kinds;
}

int EngineDiagnostics::paging_late_begin(const Engine& engine) {
    const PagingState& state = engine.context_.paging_state();
    if (!state.built || !state.key.arranged) return -1;
    return state.seq_base + static_cast<int>(state.late_begin);
}

int EngineDiagnostics::unshown_paging_entries(Engine& engine, std::vector<CandidateEntry>* entries) {
    const CompositionScheme scheme = engine.context_.composition_scheme();
    if (!engine.runtime_ || (scheme != CompositionScheme::kPinyin && scheme != CompositionScheme::kWubi)) return 0;
    const int visible = engine.context_.selectable_candidate_count();
    const std::string& input = engine.context_.composition().active().input;
    const QueryDeadline none;
    // The pool as translate_later_page builds it: pinyin's at once, Wubi's grown until complete.
    const bool grows = scheme == CompositionScheme::kWubi;
    PagingPoolStep step{grows ? kPagingPool0 : kPagingPoolAll, 0};
    TranslationResult pool;
    for (;;) {
        pool = engine.translate_composition(engine.context_.composition(), 0, 0, none, step.size, step.effort,
                                            engine.paging_later_segments());
        if (!pool.usable()) return 0;
        const bool more = pool.extent.state == CandidateExtentState::kHasMore && step.size < kPagingPoolMost;
        const bool harder = !pool.extent.complete && step.effort < kPagingMostEffort;
        if (!grows || (!more && !harder)) break;
        step = next_paging_pool(step.size, step.effort, !pool.extent.complete);
    }
    PagingState scratch;
    PagingAdmission shown(scratch, input.size());
    for (const CandidateEntry& entry : engine.context_.published_candidates(visible)) shown.see(entry);
    int unshown = 0;
    if (entries) entries->clear();
    for (const CandidateEntry& entry : pool.entries) {
        if (!shown.admit(entry)) continue;
        ++unshown;
        if (entries) entries->push_back(entry);
    }
    if (scheme == CompositionScheme::kPinyin && engine.paging_later_segments() && !engine.paging_aux_state()) {
        // Long pinyin (C): what its later pages add that the pool lacks (the first sentence without its last
        // word, a part a model or plugin wrote), arranged as translate_later_page does.
        std::unordered_set<std::string> in_pool;
        for (const CandidateEntry& entry : pool.entries) in_pool.insert(paging_identity(entry));
        const TranslationResult& first_page = engine.context_.first_page_translation();
        const std::size_t first_shown = static_cast<std::size_t>(
            (std::clamp)(engine.context_.first_page_shown(visible), 0, static_cast<int>(first_page.entries.size())));
        PagingState arranged_state;
        PagingAdmission arranged(arranged_state, input.size());
        for (const CandidateEntry& entry : engine.context_.published_candidates(visible)) arranged.see(entry);
        const std::vector<CandidateEntry> seq = engine.arrange_long_pinyin_pages(
            std::move(pool.entries), input, engine.context_.composition().active().cursor, first_page, first_shown,
            arranged);
        for (const CandidateEntry& entry : seq) {
            if (in_pool.count(paging_identity(entry)) != 0 || !shown.admit(entry)) continue;
            ++unshown;
            if (entries) entries->push_back(entry);
        }
    }
    return unshown;
}

std::vector<std::string> EngineDiagnostics::listed_extension_words(Engine& engine) {
    std::vector<std::string> words;
    const CompositionScheme scheme = engine.context_.composition_scheme();
    if (!engine.runtime_ || !engine.translator_ || !engine.context_.is_composing() ||
        (scheme != CompositionScheme::kPinyin && scheme != CompositionScheme::kWubi)) {
        return words;
    }
    const std::string& input = engine.context_.composition().active().input;
    std::unordered_set<std::string> seen;
    // The limits the pages before issue #57 asked for (a page of 7 and one more, page after page), then longer.
    std::vector<int> limits;
    for (int limit = 8; limit <= 421; limit += 7) limits.push_back(limit);
    for (int limit = 800; limit <= kPagingPoolMost; limit *= 2) limits.push_back(limit);
    for (const int limit : limits) {
        for (uint32_t effort = 0; effort <= kPagingMostEffort; ++effort) {
            QueryBudget budget = scale_query_budget(make_budget(static_cast<int>(input.size()), limit), effort);
            TranslationRequest request;
            request.scheme = scheme;
            request.input = input;
            request.page_size = limit;
            request.policy = engine.translation_policy_;
            request.budget = &budget;
            const TranslationResult list = engine.translator_->translate(request);
            for (const CandidateEntry& entry : list.entries) {
                if (is_extension_word(entry, input.size()) && seen.insert(entry.candidate.text).second) {
                    words.push_back(entry.candidate.text);
                }
            }
        }
    }
    return words;
}

void EngineDiagnostics::set_paging_test_hooks(Engine& engine, int cut_builds, bool deadline_passed) {
    engine.paging_cut_builds_ = cut_builds;
    engine.paging_deadline_passed_ = deadline_passed;
}

PinyinTranslator* EngineDiagnostics::pinyin_translator(Engine& engine) {
    return dynamic_cast<PinyinTranslator*>(engine.translator_.get());
}

}  // namespace cxxime
