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

}  // namespace

std::vector<std::string> scored_next_words(const std::vector<cxxime::NextWordsProvider*>& chain, cxxime::NextWordsAsk ask,
                                           UniScorer& scorer, const cxxime::PluginRankQuery* second,
                                           UniScorer::Clock::time_point until, long long* source_ms) {
    std::vector<cxxime::ProposedWord> pool;
    const std::string said = second ? cxxime::plugin::utf8(said_twice(ask.context)) : std::string();
    const auto again = [&](const std::string& word) {  // it would begin that sentence a third time
        return !said.empty() && (said.compare(0, word.size(), word) == 0 || word.compare(0, said.size(), said) == 0);
    };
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
    const auto without_again = [&](std::vector<std::string> words) {
        words.erase(std::remove_if(words.begin(), words.end(), again), words.end());
        return words;
    };
    now = without_again(std::move(now));
    pool.erase(std::remove_if(pool.begin(), pool.end(), [&](const cxxime::ProposedWord& word) { return again(word.text); }),
               pool.end());

    cxxime::PluginRankQuery query = *second;
    for (const cxxime::ProposedWord& word : pool) {
        if (!word.mark) query.candidates.push_back({word.text, false});
    }
    std::vector<std::string> rests;  // 智能 after 具身
    for (const std::string& word : second->user_words) rests.push_back(cxxime::rest_of_word(word, second->context));
    rests = without_again(std::move(rests));
    join_words(rests, static_cast<int>(rests.size()), *ask.config, &pool, &query);
    if (query.candidates.size() < 2) return now;
    if (!loaded) {
        scorer.ask_ahead(query);
        return now;
    }
    const UniScorer::Reading reading = scorer.read(*second);
    join_words(without_again(scorer.note_words(*second, reading)), ask.config->uni.predict.note_words, *ask.config, &pool, &query);
    const std::optional<cxxime::PluginRankAnswer> answer = scorer.ask(query, until, &reading);
    if (!answer || answer->scores.size() != query.candidates.size()) return now;
    return cxxime::next_words_page(*ask.config, pool, answer->scores, ask.count);
}
