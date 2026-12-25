// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "next_words_scored.h"

#include <algorithm>
#include <chrono>
#include <optional>
#include <utility>

#include <cxxime/script_convert.h>
#include <cxxime/told_words.h>

namespace {

// The user may write the notes in the other script than the one typed now.
std::string in_typed_script(const std::string& word, const cxxime::Config& config) {
    const auto converter = cxxime::ScriptConverter::shared();
    if (config.script != cxxime::Language::kHant) return converter->convert(word, cxxime::ConvertDirection::kToSimplified);
    if (!converter->written_simplified(word)) return word;
    const std::string variant = cxxime::hant_variant_for(config.input_methods, config.method);
    return converter->traditional_text(word, cxxime::parse_variant(variant).value_or(cxxime::Variant::kGeneric));
}

// Words the source does not propose, a name in a note or the rest of one of the user's own words: without this they could
// never be on the page. The source has no opinion of them, so the 0.5B's counts alone (average_scores).
void join_words(const std::vector<std::string>& words, int count, const cxxime::Config& config,
                std::vector<cxxime::ProposedWord>* pool, cxxime::PluginRankQuery* query) {
    for (const std::string& written : words) {
        if (count == 0) return;
        const std::string word = in_typed_script(written, config);
        const bool there = std::any_of(pool->begin(), pool->end(),
                                       [&](const cxxime::ProposedWord& one) { return one.text == word; });
        if (word.empty() || there) continue;
        pool->push_back({word, std::nullopt, false});
        query->candidates.push_back({word, false});
        --count;
    }
}

}  // namespace

std::vector<std::string> scored_next_words(const std::vector<cxxime::NextWordsProvider*>& chain, cxxime::NextWordsAsk ask,
                                           UniScorer& scorer, const cxxime::PluginRankQuery* second,
                                           UniScorer::Clock::time_point until, long long* source_ms) {
    std::vector<cxxime::ProposedWord> pool;
    const bool loaded = second && scorer.ready();
    if (second) {
        ask.pool = &pool;
        // Not loaded: this page cannot have the scores, so the source does no more than today.
        ask.propose = loaded ? ask.config->uni.predict.pool : 0;
    }
    const auto started = UniScorer::Clock::now();
    std::vector<std::string> now = cxxime::next_words_from_chain(chain, ask).value_or(std::vector<std::string>());
    *source_ms = std::chrono::duration_cast<std::chrono::milliseconds>(UniScorer::Clock::now() - started).count();
    if (!second) return now;

    cxxime::PluginRankQuery query = *second;
    for (const cxxime::ProposedWord& word : pool) {
        if (!word.mark) query.candidates.push_back({word.text, false});
    }
    std::vector<std::string> rests;  // 智能 after 具身
    for (const std::string& word : second->user_words) rests.push_back(cxxime::rest_of_word(word, second->context));
    join_words(rests, static_cast<int>(rests.size()), *ask.config, &pool, &query);
    if (query.candidates.size() < 2) return now;
    if (!loaded) {
        scorer.ask_ahead(query);
        return now;
    }
    const UniScorer::Reading reading = scorer.read(*second);
    join_words(scorer.note_words(*second, reading), ask.config->uni.predict.note_words, *ask.config, &pool, &query);
    const std::optional<cxxime::PluginRankAnswer> answer = scorer.ask(query, until, &reading);
    if (!answer || answer->scores.size() != query.candidates.size()) return now;
    return cxxime::next_words_page(*ask.config, pool, answer->scores, ask.count);
}
