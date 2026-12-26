// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "next_words_scored.h"

#include <algorithm>
#include <chrono>
#include <optional>
#include <utility>

#include <cxxime/script_convert.h>
#include <cxxime/told_words.h>

#include "plugin_util.h"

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

// The sentence the text ends with twice (我到了，我到了。); "": it does not. Three characters or more, and not one again and
// again (哈哈哈哈).
std::wstring said_twice(const std::string& context) {
    constexpr const wchar_t* kBetween = L" \t\r\n，,。.！!？?…、；;：:～~";
    std::wstring text = cxxime::plugin::wide(context);
    const auto trim = [&](std::wstring* one) { one->erase(one->find_last_not_of(kBetween) + 1); };
    const auto ends = [&](const std::wstring& one, const std::wstring& end) {
        return one.size() >= end.size() && one.compare(one.size() - end.size(), end.size(), end) == 0;
    };
    trim(&text);
    for (std::size_t size = text.size() / 2; size >= 3; --size) {
        const std::wstring sentence = text.substr(text.size() - size);
        if (sentence.find_first_of(kBetween) == 0 || sentence.find_first_not_of(sentence[0]) == std::wstring::npos) continue;
        std::wstring first = text.substr(0, text.size() - size);
        trim(&first);
        if (!ends(first, sentence)) continue;
        first.erase(first.size() - size);
        const bool whole = first.empty() || std::wstring_view(kBetween).find(first.back()) != std::wstring_view::npos;
        if (whole || ends(first, sentence)) return sentence;
    }
    return {};
}

// Leaves out the words that would begin the sentence the text ends with twice a third time.
class NoThirdTime {
public:
    explicit NoThirdTime(const std::string& context) : said_(cxxime::plugin::utf8(said_twice(context))) {}
    void clean(std::vector<std::string>* words) const {
        words->erase(std::remove_if(words->begin(), words->end(), [&](const std::string& word) { return again(word); }),
                     words->end());
    }
    void clean(std::vector<cxxime::ProposedWord>* pool) const {
        pool->erase(std::remove_if(pool->begin(), pool->end(),
                                   [&](const cxxime::ProposedWord& word) { return again(word.text); }),
                    pool->end());
    }

private:
    bool again(const std::string& word) const {
        return !said_.empty() && (said_.compare(0, word.size(), word) == 0 || word.compare(0, said_.size(), said_) == 0);
    }
    const std::string said_;
};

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
    const NoThirdTime third_time(ask.context);
    third_time.clean(&now);
    third_time.clean(&pool);

    cxxime::PluginRankQuery query = *second;
    for (const cxxime::ProposedWord& word : pool) {
        if (!word.mark) query.candidates.push_back({word.text, false});
    }
    std::vector<std::string> rests;  // 智能 after 具身
    for (const std::string& word : second->user_words) rests.push_back(cxxime::rest_of_word(word, second->context));
    third_time.clean(&rests);
    join_words(rests, static_cast<int>(rests.size()), *ask.config, &pool, &query);
    if (query.candidates.size() < 2) return now;
    if (!loaded) {
        scorer.ask_ahead(query);
        return now;
    }
    const UniScorer::Reading reading = scorer.read(*second);
    std::vector<std::string> noted = scorer.note_words(*second, reading);
    third_time.clean(&noted);
    join_words(noted, ask.config->uni.predict.note_words, *ask.config, &pool, &query);
    const std::optional<cxxime::PluginRankAnswer> answer = scorer.ask(query, until, &reading);
    if (!answer || answer->scores.size() != query.candidates.size()) return now;
    return cxxime::next_words_page(*ask.config, pool, answer->scores, ask.count);
}

NextWordsOfTwo::NextWordsOfTwo(std::shared_ptr<const cxxime::Config> config, cxxime::NextWordsAsk ask, Later later)
    : config_(std::move(config)), ask_(std::move(ask)), later_(std::move(later)) {}

void NextWordsOfTwo::start(cxxime::plugin::Host& host, const cxxime::plugin::NextRequest& own,
                           cxxime::NextWordsProvider* builtin, long long* source_ms) {
    using cxxime::plugin::Capability;
    ask_plugin(host, own, Capability::kAdvancedNext, &NextWordsOfTwo::own_);
    if (!builtin) {
        ask_plugin(host, cxxime::plugin::next_request(ask_.context, ask_.lang, ask_.count, config_->laya.next_min_probability),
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
    answered(&NextWordsOfTwo::source_, std::move(words), std::move(pool));
}

void NextWordsOfTwo::ask_plugin(cxxime::plugin::Host& host, cxxime::plugin::NextRequest request,
                                cxxime::plugin::Capability capability, Side NextWordsOfTwo::*side) {
    const auto done = [self = shared_from_this(), side](cxxime::plugin::NextResult result) {
        std::vector<cxxime::ProposedWord> pool = cxxime::plugin::proposed_words(result);
        self->answered(side, std::move(result.words), std::move(pool));
    };
    if (host.ready(capability) && host.next(std::move(request), done, capability)) return;
    host.start(capability);  // nothing when it cannot run
    answered(side, {}, {});
}

void NextWordsOfTwo::answered(Side NextWordsOfTwo::*side, std::vector<std::string> words,
                              std::vector<cxxime::ProposedWord> pool) {
    const NoThirdTime third_time(ask_.context);
    third_time.clean(&words);
    third_time.clean(&pool);
    bool late = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        late = waited_ && !words.empty();
        this->*side = Side{true, std::move(words), std::move(pool)};
    }
    changed_.notify_all();
    if (late && later_) later_(shared_from_this());
}

std::vector<std::string> NextWordsOfTwo::wait(UniScorer::Clock::time_point until) {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait_until(lock, until, [this] { return source_.answered && own_.answered; });
    waited_ = true;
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
