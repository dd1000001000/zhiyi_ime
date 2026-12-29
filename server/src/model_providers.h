// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Next words (联想) as one interface with two implementations (engine/include/cxxime/model_provider.h
// explains the scenarios): the built-in model (LayaRerank::next_words, in process, cannot be removed)
// and the user's next-words plugin (plugin_ranking.h). Header only: the server and the tests that
// compile session_manager.cc share it.
//
// The scenario is served by exactly ONE provider, chosen by the settings alone (plugin_chosen:
// plugins.enable and an id in plugins.next): the plugin REPLACES the built-in model. The chain
// holds that one provider; a plugin that cannot answer (not running yet, failed, timed out, nothing
// to say) gives an empty list, never the built-in model's words, and the built-in decoder is not
// run at all. Rank and compose are served inside the engine (Engine::stage_info); only this
// scenario lives in the server.
#ifndef CXXIME_SERVER_MODEL_PROVIDERS_H_
#define CXXIME_SERVER_MODEL_PROVIDERS_H_

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/laya_rerank.h>
#include <cxxime/model_provider.h>
#include <cxxime/word_scores.h>

#include "plugin_host.h"
#include "plugin_ranking.h"

namespace cxxime {

// What a next-words provider is asked (on the worker thread).
struct NextWordsAsk {
    std::string context;
    std::string lang;  // "zh", "en"
    std::size_t count = 0;
    const Config* config = nullptr;  // the settings the request was made under
    // Chinese punctuation is on (OutputOptions::chinese_punct): the built-in model's punctuation marks are
    // full-width, else half-width (LayaRerank::next_words). Plugins are not asked for marks.
    bool chinese_punctuation = false;
    // 高级联想 (word_scores.h): the provider also puts here all it proposes; null: not asked. `propose`: how many
    // words the built-in model should look for then; a plugin is asked for `count` as always.
    std::vector<ProposedWord>* pool = nullptr;
    int propose = 0;
    bool profile = true;  // a plugin's time counts for the Profile page (not in a private box)
};

class NextWordsProvider {
public:
    virtual ~NextWordsProvider() = default;
    virtual ModelProviderInfo info(const Config& config) const = 0;
    // Key thread, cheap, never blocks: is this provider part of the chain for a session now?
    // `external_allowed`: the session may give its box text to a plugin (the one privacy rule,
    // SessionManager::external_provider_allowed); the built-in model ignores it. A chosen plugin that
    // is not allowed here leaves the scenario without a provider (never the built-in). Not "can it answer
    // yet": that is words().
    virtual bool available(bool external_allowed, const Config& config) const = 0;
    // Worker thread, may block. nullopt = no answer (an empty list for the caller).
    virtual std::optional<std::vector<std::string>> words(const NextWordsAsk& ask) = 0;
};

// The built-in model: no next-words plugin chosen (laya.next_words, the switch of both, is checked by the caller). It is not run for a scenario a
// plugin serves.
class BuiltinNextWords : public NextWordsProvider {
public:
    // Tests: where the words come from instead of the model (SessionManager::set_next_words_source).
    using Source = std::function<std::vector<std::string>(const NextWordsAsk& ask)>;

    ModelProviderInfo info(const Config&) const override { return builtin_provider_info(ModelScenario::kNext); }
    bool available(bool, const Config& config) const override {
        return !plugin_chosen(config, ModelScenario::kNext);
    }
    std::optional<std::vector<std::string>> words(const NextWordsAsk& ask) override {
        if (source_) return source_(ask);
        return LayaRerank::instance().next_words(*ask.config, ask.context, ask.lang, ask.count,
                                                 ask.chinese_punctuation, ask.pool, ask.propose);
    }
    void set_source(Source source) { source_ = std::move(source); }
    bool has_source() const { return static_cast<bool>(source_); }

private:
    Source source_;
};

// The user's next-words plugin (nullptr host = none). Available whenever the settings choose it (and
// the session may give it its text); asking a plugin that is not running yet starts it.
class PluginNextWords : public NextWordsProvider {
public:
    explicit PluginNextWords(plugin::Host* host) : host_(host) {}

    ModelProviderInfo info(const Config& config) const override {
        return plugin_provider_info(ModelScenario::kNext, config.plugins.next);
    }
    // The settings decide (plugin_chosen), not the host's state: asking starts a plugin that is chosen
    // but not running yet, and one that cannot answer gives no words.
    bool available(bool external_allowed, const Config& config) const override {
        return host_ && external_allowed && plugin_chosen(config, ModelScenario::kNext);
    }
    std::optional<std::vector<std::string>> words(const NextWordsAsk& ask) override {
        if (!host_) return std::nullopt;
        return plugin::next_words_from_plugin(*host_, ask.context, ask.lang, ask.count,
                                              ask.config->laya.next_min_probability, ask.pool, ask.profile);
    }

private:
    plugin::Host* host_ = nullptr;
};

// The chain of the providers to ask (at most one since v2): the first answer wins; nullopt when none
// answered.
inline std::optional<std::vector<std::string>> next_words_from_chain(
    const std::vector<NextWordsProvider*>& chain, const NextWordsAsk& ask) {
    for (NextWordsProvider* provider : chain) {
        if (!provider) continue;
        if (auto words = provider->words(ask)) return words;
    }
    return std::nullopt;
}

}  // namespace cxxime

#endif  // CXXIME_SERVER_MODEL_PROVIDERS_H_
