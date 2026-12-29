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
// non-model default: the translator's own order (dictionary / frequency order, as with laya.rank /
// laya.compose off) for rank and compose, an empty list for next. The built-in model only does the work of the
// scenarios that use it (laya_needs, laya_rerank.h), and is not even loaded when none does.
//
// Word choice also covers the completions of an English word being typed (English mode): with a rank
// plugin chosen they go to the plugin (a plugin that does not do English abstains), and the built-in
// English model is not used, as for pinyin.
//
// Rank and compose are served in the engine, in the steps a translated first page passes through
// (Engine::translate_composition, in this order: the built-in model, the built-in composition, the
// compose plugin, the rank plugin). Next words are served in the server (server/src/model_providers.h,
// NextWordsProvider); the engine never sees them.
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
#include <cxxime/config.h>
#include <cxxime/plugin_rank.h>

namespace cxxime {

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
// F3: a plugin is chosen for translation (plugins.translate) / voice input (plugins.voice): plugins.enable
// && a well-formed id. It replaces the built-in translator / voice model, never both. The ONE definition,
// used by the server and the clients alike.
bool translate_plugin_chosen(const Config& config);
bool voice_plugin_chosen(const Config& config);

// Whether the user's plugins, of every kind, may be used in a box: in an ordinary one (known, and not private), and
// with plugins.in_private_boxes in any. The ONE rule. What is typed in a private box is still not learned, counted or logged.
bool plugins_allowed(const Config& config, bool ordinary_box);

// The functions of 高级模型 (uni_model.h). Each is served by the downloaded model or by the user's own, a plugin
// (plugins.convert / correct / remember / advanced_rank / advanced_next), never both. 高级选词 and 高级联想 come on top
// of 选词 and 联想 above, whose providers they do not change.
enum class AdvancedFunction { kConvert, kCorrect, kRemember, kRank, kNext };
// The plugin that serves it, "" for the downloaded model: plugins.enable and a well-formed id, as plugin_chosen.
std::string own_model(const Config::PluginsConfig& plugins, AdvancedFunction function);
// 高级选词 / 高级联想: their plugin serves 选词 / 联想 too, and need not be asked the same twice.
bool asked_already(const Config::PluginsConfig& plugins, AdvancedFunction function);
// The provider the settings choose for `scenario`: the plugin of plugins.rank / compose / next when
// plugin_chosen, else the built-in model.
ModelProviderInfo configured_provider(ModelScenario scenario, const Config& config);
// "rank", "compose", "next".
const char* model_scenario_name(ModelScenario scenario);

}  // namespace cxxime

#endif  // CXXIME_MODEL_PROVIDER_H_
