// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "next_words_scored.h"

#include <algorithm>
#include <chrono>
#include <optional>
#include <utility>

#include <cxxime/script_convert.h>
#include <cxxime/told_words.h>

#include "model_trace.h"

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
        trace_model_unused("next", "loading");
        return now;
    }
    const UniScorer::Reading reading = scorer.read(*second);
    const std::vector<std::string> noted = scorer.note_words(*second, reading);
    join_words(noted, ask.config->uni.predict.note_words, *ask.config, &pool, &query);
    const auto asked = UniScorer::Clock::now();
    const std::optional<cxxime::PluginRankAnswer> answer = scorer.ask(query, until, &reading);
    if (!answer || answer->scores.size() != query.candidates.size()) return now;
    std::vector<std::string> page = cxxime::next_words_page(*ask.config, pool, answer->scores, ask.count);
    if (page == now) trace_model_unused("next", "same", asked);
    return page;
}

NextWordsOfTwo::NextWordsOfTwo(std::shared_ptr<const cxxime::Config> config, cxxime::NextWordsAsk ask, Later later)
    : config_(std::move(config)), ask_(std::move(ask)), later_(std::move(later)) {}

void NextWordsOfTwo::start(cxxime::plugin::Host& host, const cxxime::plugin::NextRequest& own,
                           cxxime::NextWordsProvider* builtin, long long* source_ms) {
    using cxxime::plugin::Capability;
    ask_plugin(host, own, Capability::kAdvancedNext, &NextWordsOfTwo::own_);
    if (!builtin) {
        ask_plugin(host, cxxime::plugin::next_request(ask_.context, ask_.lang, ask_.count, config_->laya.next_min_probability,
                                                      ask_.profile),
                   Capability::kNext, &NextWordsOfTwo::source_);
        return;
    }
    std::vector<cxxime::ProposedWord> pool;
    cxxime::NextWordsAsk ask = ask_;
    ask.pool = &pool;
    ask.propose = config_->uni.predict.pool;
    const auto started = UniScorer::Clock::now();
    std::vector<std::string> words = builtin->words(ask).value_or(std::vector<std::string>());
    *source_ms = std::chrono::duration_cast<std::chrono::milliseconds>(UniScorer::Clock::now() - started).count();
    answered(&NextWordsOfTwo::source_, std::move(words), std::move(pool), nullptr);
}

void NextWordsOfTwo::ask_plugin(cxxime::plugin::Host& host, cxxime::plugin::NextRequest request,
                                cxxime::plugin::Capability capability, Side NextWordsOfTwo::*side) {
    const auto done = [self = shared_from_this(), side](cxxime::plugin::NextResult result) {
        std::vector<cxxime::ProposedWord> pool = cxxime::plugin::proposed_words(result);
        const char* unused = result.status != cxxime::plugin::Status::kOk ? unused_reason(result.status)
                             : result.words.empty()                     ? "empty"
                                                                          : nullptr;
        self->answered(side, std::move(result.words), std::move(pool), unused);
    };
    if (host.ready(capability) && host.next(std::move(request), done, capability)) return;
    host.start(capability);  // nothing when it cannot run
    answered(side, {}, {}, host.usable(capability) ? "loading" : "unavailable");
}

void NextWordsOfTwo::answered(Side NextWordsOfTwo::*side, std::vector<std::string> words,
                              std::vector<cxxime::ProposedWord> pool, const char* unused) {
    bool late = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        late = waited_ && !words.empty();
        this->*side = Side{true, std::move(words), std::move(pool), unused};
    }
    changed_.notify_all();
    if (late && later_) later_(shared_from_this());
}

std::vector<std::string> NextWordsOfTwo::wait(UniScorer::Clock::time_point until) {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait_until(lock, until, [this] { return source_.answered && own_.answered; });
    waited_ = true;
    if (const char* unused = own_.answered ? own_.unused : "timeout") trace_model_unused("next", unused, asked_);
    return page_locked();
}

std::vector<std::string> NextWordsOfTwo::page() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return page_locked();
}

std::vector<std::string> NextWordsOfTwo::page_locked() const {
    const auto words_in = [](const std::vector<cxxime::ProposedWord>& pool) {
        return std::count_if(pool.begin(), pool.end(), [](const cxxime::ProposedWord& word) { return !word.mark; });
    };
    const auto from_source = words_in(source_.pool), from_own = words_in(own_.pool);
    if (from_source < 2 || from_own < 2) {
        const bool own_first = from_own > from_source;
        std::vector<std::string> page = own_first ? cxxime::next_words_page(*config_, own_.pool, {}, ask_.count) : source_.words;
        const std::vector<cxxime::ProposedWord>& other = own_first ? source_.pool : own_.pool;
        for (const cxxime::ProposedWord& word : other) {
            if (word.mark || page.size() >= ask_.count || std::find(page.begin(), page.end(), word.text) != page.end()) continue;
            page.push_back(word.text);
        }
        return page;
    }
    std::vector<cxxime::ProposedWord> pool = source_.pool;
    const std::vector<cxxime::Score> second = cxxime::join_proposed(&pool, own_.pool);
    return cxxime::next_words_page(*config_, pool, second, ask_.count);
}
