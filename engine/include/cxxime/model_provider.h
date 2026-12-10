// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// One interface per model scenario: word choice (选词, rank), sentence composition (组句, compose)
// and next words (联想, next). The three are fully independent: each scenario is served by EXACTLY ONE
// provider, the built-in model (in process, cannot be removed) or a user's model plugin
// (docs/model-plugins.md), chosen by the "plugins" settings alone: plugins.rank / compose / next
// empty = the built-in model, an id = that plugin (and plugins.enable). Any combination works.
//
// A plugin REPLACES the built-in model for its scenario: nothing falls back to the model. A chosen
// plugin that cannot answer (no consent, crashed, a private box, a timeout, no answer yet) leaves the
// non-model default: the translator's own order (dictionary / frequency order, as with laya.enable
// off) for rank and compose, an empty list for next. The built-in model only does the work of the
// scenarios that use it (laya_needs, laya_rerank.h), and is not even loaded when none does.
//
// Word choice also covers the completions of an English word being typed (English mode): with a rank
// plugin chosen they go to the plugin (a plugin that does not do English abstains), and the built-in
// English model is not used, as for pinyin.
//
// Rank and compose are served in the engine, as stages a translated first page passes through
// (PageStage, in the engine's fixed order: built-in rank, built-in compose, plugin compose, plugin
// rank). Next words are served in the server (server/src/model_providers.h, NextWordsProvider); the
// engine never sees them.
//
// No "builtin" id exists in the settings or the protocol: the built-in model is the empty id. A plugin
// folder called "builtin" is a plugin like any other.
#ifndef CXXIME_MODEL_PROVIDER_H_
#define CXXIME_MODEL_PROVIDER_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/candidate_selection.h>
#include <cxxime/plugin_rank.h>

namespace cxxime {

class CompositionState;
class Engine;
class SpanScorer;
struct Candidate;
struct Config;
struct LayaApplyOptions;
struct TranslationRequest;
struct TranslationResult;

// 选词, 组句, 联想. NOT the plugin host's Capability numbering (kNext = 0 there): map by a switch, never
// by a cast.
enum class ModelScenario { kRank = 0, kCompose = 1, kNext = 2 };

// Who serves a scenario. `id` is the plugin id from the settings (plugins.rank / .compose / .next);
// empty = the built-in model.
struct ModelProviderInfo {
    ModelScenario scenario = ModelScenario::kRank;
    std::string id;           // "" = the built-in model
    bool builtin = true;      // the built-in model (id.empty() for a provider chosen by the settings)
    bool external = false;    // the user's box text leaves the process (a plugin): privacy-gated everywhere
    bool deferred = false;    // its answer arrives later (the refresh path); the default page shows meanwhile
};

// The built-in model for `scenario`. Its sentence work (compose) is deferred: the lattice scores arrive
// from a background worker in the server; word choice and next words answer on the spot / in the worker.
ModelProviderInfo builtin_provider_info(ModelScenario scenario);
// The plugin `id` for `scenario`: external, deferred.
ModelProviderInfo plugin_provider_info(ModelScenario scenario, const std::string& id);
// A plugin id's syntax: [a-z0-9][a-z0-9._-]{0,63} (the plugin's folder name). The ONE definition,
// shared by the engine (plugin_chosen) and the server's plugin host (plugin::valid_plugin_id).
bool valid_plugin_id_syntax(const std::string& id);
// A plugin is chosen for `scenario`: plugins.enable && the scenario's id (plugins.rank / compose /
// next) is a well-formed plugin id (valid_plugin_id_syntax: the host ignores any other, so a
// hand-edited garbage id keeps the built-in model). The ONE definition, used by the engine,
// LayaRerank (laya_needs) and the server. It does not look at the host: consent, a crash, a private
// box, a well-formed id of a plugin that is not installed never change the choice, they only decide
// whether the chosen plugin can answer now (nothing falls back to the model).
bool plugin_chosen(const Config& config, ModelScenario scenario);
// plugin_chosen for at least one of the scenarios (rank, compose, next). The clients ask
// external_plugin_chosen, which also counts the translate and voice plugins.
bool any_plugin_chosen(const Config& config);
// F3: a plugin is chosen for translation (plugins.translate) / voice input (plugins.voice): plugins.enable
// && a well-formed id. It replaces the built-in translator / voice model, never both. The ONE definition,
// used by the server and the clients alike.
bool translate_plugin_chosen(const Config& config);
bool voice_plugin_chosen(const Config& config);
// Any plugin that may get something from the input box: any_plugin_chosen, a translate or a voice plugin.
// The clients (the TSF text service) ask it to know whether a plugin needs the text before the caret and
// the private-box flag (context_wanted; an IMM box is asked whether it is private).
bool external_plugin_chosen(const Config& config);
// The provider the settings choose for `scenario`: the plugin of plugins.rank / compose / next when
// plugin_chosen, else the built-in model.
ModelProviderInfo configured_provider(ModelScenario scenario, const Config& config);
// "rank", "compose", "next".
const char* model_scenario_name(ModelScenario scenario);

// What a stage may need on one translated page; built once per translate_composition.
struct PageStageCall {
    Engine& engine;
    const CompositionState& state;
    const TranslationRequest& request;  // scheme, input
    bool first_page;                    // the first page of pinyin / Wubi with no longer limit
    bool laya_page;                     // the first page of pinyin / Wubi, with or without a longer limit
    LayaApplyOptions* options;          // the built-in model's pass (exact, slots, lattice_scored, score_words / sentences)
    SpanScorer* span_scorer;            // the built-in lattice scorer of this translation: null unless builtin_compose
    const std::function<bool(const Candidate&)>& spells_exactly;  // may be empty
    bool builtin_rank;                  // the built-in model judges words (laya.enable && no rank plugin chosen)
    bool builtin_compose;               // ... sentences (laya.enable && no compose plugin chosen)
};

// One contribution to one scenario on a translated page. Stateless: what a stage keeps between keys
// (a plugin's pending question, the choice shown on the first page) lives in the Engine, which
// passes itself in. Key thread only, under the session's lock.
class PageStage {
public:
    virtual ~PageStage() = default;
    virtual ModelProviderInfo info(const Engine& engine) const = 0;
    // May act on pages now (built-in: laya.enable and no plugin chosen for the scenario; plugin: it is
    // chosen, the box is not private, the host says it is usable; compose: pinyin only). `scheme` is
    // the page's scheme.
    virtual bool active(const Engine& engine, CompositionScheme scheme) const = 0;
    // Before the translator: a scorer for the composer's lattice reading `context` (only the built-in
    // compose stage; the others: nullptr).
    virtual std::unique_ptr<SpanScorer> lattice_scorer(const Engine& engine, const std::string& context) const;
    // After the translator, in the engine's fixed order. May reorder / mark entries and note work for
    // the refresh path.
    virtual void apply(PageStageCall& call, TranslationResult& result) const = 0;
    // What the stage still needs from a slow answerer, once (plugin stages: the pending question and the
    // composition it is for); the built-in stages: nothing (their work is the continuation work).
    virtual std::shared_ptr<const PluginRankQuery> take_work(Engine& engine, std::string* key) const;
};

}  // namespace cxxime

#endif  // CXXIME_MODEL_PROVIDER_H_
