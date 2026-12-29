// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/model_provider.h>

#include <algorithm>

#include <cxxime/config.h>
#include <cxxime/laya_rerank.h>
#include <cxxime/pinyin_composer.h>
#include <cxxime/translation_result.h>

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

bool translate_plugin_chosen(const Config& config) {
    return config.plugins.enable && valid_plugin_id_syntax(config.plugins.translate);
}

bool voice_plugin_chosen(const Config& config) {
    return config.plugins.enable && valid_plugin_id_syntax(config.plugins.voice);
}

bool plugins_allowed(const Config& config, bool ordinary_box) {
    return ordinary_box || config.plugins.in_private_boxes;
}

std::string own_model(const Config::PluginsConfig& plugins, AdvancedFunction function) {
    const std::string& id = [&]() -> const std::string& {
        switch (function) {
            case AdvancedFunction::kConvert: return plugins.convert;
            case AdvancedFunction::kCorrect: return plugins.correct;
            case AdvancedFunction::kRemember: return plugins.remember;
            case AdvancedFunction::kRank: return plugins.advanced_rank;
            case AdvancedFunction::kNext: break;
        }
        return plugins.advanced_next;
    }();
    return plugins.enable && valid_plugin_id_syntax(id) ? id : std::string();
}

bool asked_already(const Config::PluginsConfig& plugins, AdvancedFunction function) {
    if (function != AdvancedFunction::kRank && function != AdvancedFunction::kNext) return false;
    const std::string id = own_model(plugins, function);
    return !id.empty() && id == (function == AdvancedFunction::kRank ? plugins.rank : plugins.next);
}

ModelProviderInfo configured_provider(ModelScenario scenario, const Config& config) {
    if (!plugin_chosen(config, scenario)) return builtin_provider_info(scenario);
    return plugin_provider_info(scenario, plugin_id(config, scenario));
}

LayaNeeds laya_needs(const Config& config) {
    LayaNeeds needs;
    // Each scenario has its own switch (issue #95). A chosen plugin replaces the model, but not for
    // jyutping: the plugins read Mandarin pinyin (MethodTraits::model_plugins), the model reads jyutping
    // (issue #62 M).
    const bool plugins = config.method != "jyutping";
    needs.words = config.laya.rank && !(plugins && plugin_chosen(config, ModelScenario::kRank));
    needs.sentences = config.laya.compose && !(plugins && plugin_chosen(config, ModelScenario::kCompose));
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

std::size_t place_word_pick(const Config& config, std::vector<CandidateEntry>& entries, std::size_t slot,
                            std::size_t from, const std::function<bool(const Candidate&)>& spells_exactly) {
    if (from <= slot || from >= entries.size()) return from;
    const Candidate& first = entries[slot].candidate;
    const Candidate& pick = entries[from].candidate;
    const bool first_yields = spells_exactly && !spells_exactly(first) && spells_exactly(pick);
    const bool second = config.laya.promote_position == 2 && pick.origin != CandidateOrigin::kComposed &&
                        pick.text != first.text && !first_yields;
    const std::size_t to = second ? slot + 1 : slot;
    std::rotate(entries.begin() + static_cast<std::ptrdiff_t>(to), entries.begin() + static_cast<std::ptrdiff_t>(from),
                entries.begin() + static_cast<std::ptrdiff_t>(from) + 1);
    return to;
}

}  // namespace cxxime
