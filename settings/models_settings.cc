// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "models_settings.h"

#include <algorithm>
#include <iterator>

#include <windows.h>

#include <cxxime/machine_translation.h>
#include <cxxime/model_provider.h>

#include "input_view_model.h"

namespace cxxime {
namespace settings {
namespace models_page {

using general::SetError;

// The word rows' config paths (plugins.rank ...: not text keys, so not written as one quoted string).
#define kPluginsPrefix "plugins."
const RowDef kRows[models::kAllRows] = {
    {"rank", kPluginsPrefix "rank", "models.rank", "models.rank_hint", "models.fallback_rank", &Config::PluginsConfig::rank,
     &PluginInfo::rank},
    {"compose", kPluginsPrefix "compose", "models.compose", "models.compose_hint", "models.fallback_compose",
     &Config::PluginsConfig::compose, &PluginInfo::compose},
    {"next", kPluginsPrefix "next", "models.next", "models.next_hint", "models.fallback_next", &Config::PluginsConfig::next,
     &PluginInfo::next},
    {"translate", "models.translate", "models.translate", "models.translate_choice_hint", "models.fallback_translate",
     &Config::PluginsConfig::translate, &PluginInfo::translate},
    {"voice", "models.voice", "models.voice", "models.voice_choice_hint", "models.fallback_voice",
     &Config::PluginsConfig::voice, &PluginInfo::voice},
    {"convert", kPluginsPrefix "convert", "playground.uni.mixed", nullptr, nullptr, &Config::PluginsConfig::convert,
     &PluginInfo::convert},
    {"correct", kPluginsPrefix "correct", "playground.uni.correct", nullptr, nullptr, &Config::PluginsConfig::correct,
     &PluginInfo::correct},
    {"remember", kPluginsPrefix "remember", "playground.uni.memory_auto", nullptr, nullptr,
     &Config::PluginsConfig::remember, &PluginInfo::remember},
    {"advanced_rank", kPluginsPrefix "advanced_rank", "playground.uni.choice", nullptr, nullptr,
     &Config::PluginsConfig::advanced_rank, &PluginInfo::rank},
    {"advanced_next", kPluginsPrefix "advanced_next", "playground.uni.predict", nullptr, nullptr,
     &Config::PluginsConfig::advanced_next, &PluginInfo::next},
};
#undef kPluginsPrefix

const ContextDef kContexts[7] = {
    {"context.rank", [](Config& c) -> int& { return c.context.rank; }, 0},
    {"context.compose", [](Config& c) -> int& { return c.context.compose; }, 1},
    {"context.next", [](Config& c) -> int& { return c.context.next; }, 2},
    {"context.translate", [](Config& c) -> int& { return c.context.translate; }, models::kTranslateRow},
    {"playground.uni.own_model.convert_chars", [](Config& c) -> int& { return c.uni.own_model.convert_chars; }, models::kConvertRow},
    {"playground.uni.own_model.rank_chars", [](Config& c) -> int& { return c.uni.own_model.rank_chars; }, models::kAdvancedRankRow},
    {"playground.uni.own_model.next_chars", [](Config& c) -> int& { return c.uni.own_model.next_chars; }, models::kAdvancedNextRow},
};

namespace {

const char* const kLanguages[] = {"auto", "zh", "en", "yue"};

bool listed(const std::vector<std::string>& devices, const std::string& device) {
    return std::find(devices.begin(), devices.end(), device) != devices.end();
}

}  // namespace

int row_of(const std::string& path) {
    for (int row = 0; row < models::kAllRows; ++row) {
        if (path == kRows[row].path) return row;
    }
    return -1;
}

std::string row_value(const Config& config, int row) {
    if (two_part(row)) return models::choice_value(config, feature_of(row));
    return models::shown_plugins(config.plugins).*(kRows[row].member);
}

std::string row_plugin(const Config& config, int row) {
    const std::string value = row_value(config, row);
    return two_part(row) ? models::row_plugin(value) : value;
}

bool advanced_row_on(const Config& config, int row) {
    if (!config.uni.enable) return false;
    switch (row) {
        case models::kConvertRow: return input::mixed_ticked(config);
        case models::kCorrectRow: return config.uni.correct.enable;
        case models::kRememberRow: return config.uni.memory.enable && config.uni.memory.model_may_add();
        case models::kAdvancedRankRow: return config.laya.rank && config.uni.choice.enable;
        case models::kAdvancedNextRow: return config.laya.next_words && config.uni.predict.enable;
    }
    return false;
}

bool same_as_models_page(const Config& config, int row) {
    return (row == models::kAdvancedRankRow && asked_already(config.plugins, AdvancedFunction::kRank)) ||
           (row == models::kAdvancedNextRow && asked_already(config.plugins, AdvancedFunction::kNext));
}

const PluginInfo* find_plugin(const ModelFacts& facts, const std::string& id) {
    for (const PluginInfo& plugin : facts.plugins) {
        if (plugin.id == id) return &plugin;
    }
    return nullptr;
}

bool plugin_offers(const ModelFacts& facts, int row, const std::string& id) {
    const PluginInfo* plugin = find_plugin(facts, id);
    return plugin && plugin->valid && plugin->*(kRows[row].capability) && (row != models::kVoiceRow || plugin->voice_runs);
}

bool builtin_installed(const ModelFacts& facts, const std::string& value) {
    if (value == models::kRowTranslator) return facts.translator.present;
    if (value == models::kRowSenseVoice) return facts.voice[0].present;
    if (value == models::kRowQwen) return facts.voice[1].present;
    return false;
}

bool value_usable(const ModelFacts& facts, int row, const std::string& value) {
    if (!two_part(row)) return value.empty() || plugin_offers(facts, row, value);
    if (models::is_builtin_row_value(value)) return builtin_installed(facts, value);
    return plugin_offers(facts, row, value);
}

bool choice_usable(const ModelFacts& facts, const Config& config, int row) {
    return value_usable(facts, row, row_value(config, row));
}

bool write_row(const ModelFacts& facts, Config& config, int row, const std::string& value) {
    if (two_part(row)) {
        const bool test = models::write_choice(&config, feature_of(row), value, translator_devices(facts).front());
        if (test) ensure_translator_device(facts, config);
        return test;
    }
    config.plugins = models::shown_plugins(config.plugins);
    config.plugins.*(kRows[row].member) = value;
    config.plugins.enable = models::derived_enable(config.plugins);
    return false;
}

std::string translation_plugin(const Config& config) {
    const std::string chosen = models::shown_plugins(config.plugins).translate;
    return chosen.empty() ? config.plugins.translate_paused : chosen;
}

bool translation_targets(const PluginInfo* plugin, const std::string& source, std::vector<std::string>* targets) {
    if (!plugin || !plugin->valid || !plugin->translate) return false;
    if (!listed(plugin->translate_sources, source)) return false;
    if (targets) *targets = plugin->translate_targets;
    return true;
}

bool voice_qwen(const Config& config) {
    const std::string row = row_value(config, models::kVoiceRow);
    if (row == models::kRowQwen) return true;
    if (row == models::kRowSenseVoice) return false;
    return voice::parse_voice_model(config.voice_model) == voice::VoiceModel::kQwen;
}

std::vector<std::string> translator_devices(const ModelFacts& facts) {
    std::vector<std::string> devices;
    if (facts.translator.present) {
        for (const GpuAdapter& adapter : facts.translator_gpus) devices.push_back(adapter.key);
    }
    devices.push_back(mt::kCpuDevice);
    if (facts.translator.present) {
        for (const GpuAdapter& adapter : facts.translator_other_gpus) devices.push_back(adapter.key);
    }
    return devices;
}

std::vector<GpuAdapter> voice_cards(const ModelFacts& facts) {
    std::vector<GpuAdapter> cards;
    for (const GpuAdapter& adapter : facts.voice_gpus) {
        const nlohmann::json* test = find_card_test(facts.voice_tests, adapter, facts.voice_model_id);
        if (!test || test->value("gpu_ms", -1.0) > 0) cards.push_back(adapter);
    }
    return cards;
}

std::vector<std::string> voice_devices(const ModelFacts& facts) {
    std::vector<std::string> devices = {""};
    for (const GpuAdapter& adapter : voice_cards(facts)) devices.push_back(adapter.key);
    return devices;
}

void ensure_translator_device(const ModelFacts& facts, Config& config) {
    const std::vector<std::string> devices = translator_devices(facts);
    if (!listed(devices, config.mt_device)) config.mt_device = devices.front();
}

const std::vector<std::string>& option_paths() {
    static const std::vector<std::string> list = {"learning.translator_device", "voice.device", "voice.language", "voice.itn"};
    return list;
}

nlohmann::json option_value(const ModelFacts& facts, const Config& config, const std::string& path) {
    if (path == "learning.translator_device") {
        const std::vector<std::string> devices = translator_devices(facts);
        return listed(devices, config.mt_device) ? config.mt_device : devices.front();
    }
    if (path == "voice.device") {
        return listed(voice_devices(facts), config.voice_device) ? config.voice_device : std::string();
    }
    if (path == "voice.language") return config.voice_language;
    if (path == "voice.itn") return config.voice_itn;
    return nullptr;
}

bool option_enabled(const ModelFacts& facts, const Config& config, const std::string& path) {
    if (path == "learning.translator_device") {
        return facts.translator.present && row_value(config, models::kTranslateRow) == models::kRowTranslator;
    }
    const std::string plugin = row_plugin(config, models::kVoiceRow);
    const bool qwen = voice_qwen(config);
    if (path == "voice.device") return plugin.empty() && !qwen && facts.voice[0].present;
    if (path == "voice.itn") {
        if (!plugin.empty()) {
            const PluginInfo* info = find_plugin(facts, plugin);
            return info && info->valid && info->voice && info->voice_itn;
        }
        return !qwen;  // Qwen3-ASR writes numbers as it does
    }
    return true;
}

SetError set_option(const ModelFacts& facts, Config& config, const std::string& path, const nlohmann::json& value) {
    if (!option_enabled(facts, config, path)) return SetError::kDisabled;
    if (path == "voice.itn") {
        if (!value.is_boolean()) return SetError::kWrongType;
        config.voice_itn = value.get<bool>();
        return SetError::kNone;
    }
    if (!value.is_string()) return SetError::kWrongType;
    const std::string text = value.get<std::string>();
    if (path == "voice.language") {
        if (std::find(std::begin(kLanguages), std::end(kLanguages), text) == std::end(kLanguages)) return SetError::kBadValue;
        config.voice_language = text;
    } else if (path == "learning.translator_device") {
        if (!listed(translator_devices(facts), text)) return SetError::kBadValue;
        config.mt_device = text;
    } else if (path == "voice.device") {
        if (!listed(voice_devices(facts), text)) return SetError::kBadValue;
        config.voice_device = text;
    } else {
        return SetError::kUnknownPath;
    }
    return SetError::kNone;
}

const std::vector<std::string>& switch_paths() {
    static const std::vector<std::string> list = {"learning.translator", "voice.enable"};
    return list;
}

int row_of_switch(const std::string& path) {
    return path == "learning.translator" ? models::kTranslateRow : models::kVoiceRow;
}

bool switch_enabled(const ModelFacts& facts, const Config& config, const std::string& path) {
    const int row = row_of_switch(path);
    return models::feature_on(config, feature_of(row)) || choice_usable(facts, config, row);
}

SetError set_switch(const ModelFacts& facts, Config& config, const std::string& path, const nlohmann::json& value) {
    if (!value.is_boolean()) return SetError::kWrongType;
    const bool on = value.get<bool>();
    if (on && !switch_enabled(facts, config, path)) return SetError::kDisabled;
    // R4: the built-in translator gets a device written to the config.
    if (models::set_feature_enabled(&config, feature_of(row_of_switch(path)), on, translator_devices(facts).front())) {
        ensure_translator_device(facts, config);
    }
    return SetError::kNone;
}

const ContextDef* find_context(const std::string& path) {
    for (const ContextDef& context : kContexts) {
        if (path == context.path) return &context;
    }
    return nullptr;
}

int context_value(const Config& config, const ContextDef& context) { return context.number(const_cast<Config&>(config)); }

bool context_enabled(const Config& config, const std::string& path) {
    const ContextDef* context = find_context(path);
    // An advanced row that asks the Models page's plugin gets what that one gets.
    return context && !row_plugin(config, context->row).empty() && !same_as_models_page(config, context->row);
}

SetError set_context(Config& config, const std::string& path, const nlohmann::json& value) {
    const ContextDef* context = find_context(path);
    if (!context) return SetError::kUnknownPath;
    if (!context_enabled(config, path)) return SetError::kDisabled;
    if (!value.is_number_integer()) return SetError::kWrongType;
    const auto number = value.get<std::int64_t>();
    if (std::find(std::begin(kContextSteps), std::end(kContextSteps), number) == std::end(kContextSteps)) return SetError::kBadValue;
    context->number(config) = static_cast<int>(number);
    return SetError::kNone;
}

}  // namespace models_page
}  // namespace settings
}  // namespace cxxime
