// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/model_provider.h>

#include <algorithm>

#include <cxxime/config.h>
#include <cxxime/laya_rerank.h>
#include <cxxime/pinyin_composer.h>

namespace cxxime {

ModelProviderInfo builtin_provider_info(ModelScenario scenario) {
    ModelProviderInfo info;
    info.scenario = scenario;
    info.builtin = true;
    info.external = false;
    // Sentence composition by the built-in model is a lattice scorer fed by a background worker.
    info.deferred = scenario == ModelScenario::kCompose;
    return info;
}

ModelProviderInfo plugin_provider_info(ModelScenario scenario, const std::string& id) {
    ModelProviderInfo info;
    info.scenario = scenario;
    info.id = id;
    info.builtin = false;
    info.external = true;
    info.deferred = true;
    return info;
}

namespace {

const std::string& plugin_id(const Config& config, ModelScenario scenario) {
    if (scenario == ModelScenario::kRank) return config.plugins.rank;
    if (scenario == ModelScenario::kCompose) return config.plugins.compose;
    return config.plugins.next;
}

}  // namespace

bool valid_plugin_id_syntax(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    auto letter_or_digit = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    if (!letter_or_digit(id.front())) return false;
    return std::all_of(id.begin(), id.end(), [&](char c) {
        return letter_or_digit(c) || c == '.' || c == '_' || c == '-';
    });
}

bool plugin_chosen(const Config& config, ModelScenario scenario) {
    return config.plugins.enable && valid_plugin_id_syntax(plugin_id(config, scenario));
}

bool any_plugin_chosen(const Config& config) {
    return plugin_chosen(config, ModelScenario::kRank) || plugin_chosen(config, ModelScenario::kCompose) ||
           plugin_chosen(config, ModelScenario::kNext);
}

bool translate_plugin_chosen(const Config& config) {
    return config.plugins.enable && valid_plugin_id_syntax(config.plugins.translate);
}

bool voice_plugin_chosen(const Config& config) {
    return config.plugins.enable && valid_plugin_id_syntax(config.plugins.voice);
}

bool external_plugin_chosen(const Config& config) {
    return any_plugin_chosen(config) || translate_plugin_chosen(config) || voice_plugin_chosen(config);
}

ModelProviderInfo configured_provider(ModelScenario scenario, const Config& config) {
    if (!plugin_chosen(config, scenario)) return builtin_provider_info(scenario);
    return plugin_provider_info(scenario, plugin_id(config, scenario));
}

LayaNeeds laya_needs(const Config& config) {
    LayaNeeds needs;
    if (!config.laya.enable) return needs;
    // A chosen plugin replaces the model, but not for jyutping: the plugins read Mandarin pinyin
    // (MethodTraits::model_plugins), the model reads jyutping (issue #62 M).
    const bool plugins = config.method != "jyutping";
    needs.words = !(plugins && plugin_chosen(config, ModelScenario::kRank));
    needs.sentences = !(plugins && plugin_chosen(config, ModelScenario::kCompose));
    needs.next = config.laya.next_words && !plugin_chosen(config, ModelScenario::kNext);
    return needs;
}

const char* model_scenario_name(ModelScenario scenario) {
    switch (scenario) {
        case ModelScenario::kRank: return "rank";
        case ModelScenario::kCompose: return "compose";
        case ModelScenario::kNext: return "next";
    }
    return "rank";
}

}  // namespace cxxime
