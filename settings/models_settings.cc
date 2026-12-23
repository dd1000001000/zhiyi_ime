// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "models_settings.h"

#include <algorithm>
#include <iterator>

#include <windows.h>

#include <cxxime/machine_translation.h>

namespace cxxime {
namespace settings {
namespace models_page {

using general::SetError;

// The word rows' config paths (plugins.rank ...: not text keys, so not written as one quoted string).
#define kPluginsPrefix "plugins."
const RowDef kRows[models::kScenarioRows] = {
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
};
#undef kPluginsPrefix

const ContextDef kContexts[4] = {
    {"context.rank", &Config::ContextConfig::rank, ContextRole::kRank},
    {"context.compose", &Config::ContextConfig::compose, ContextRole::kCompose},
    {"context.next", &Config::ContextConfig::next, ContextRole::kNext},
    {"context.translate", &Config::ContextConfig::translate, ContextRole::kTranslate},
};

namespace {

const char* const kLanguages[] = {"auto", "zh", "en", "yue"};

bool listed(const std::vector<std::string>& devices, const std::string& device) {
    return std::find(devices.begin(), devices.end(), device) != devices.end();
}

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

}  // namespace

int row_of(const std::string& path) {
    for (int row = 0; row < models::kScenarioRows; ++row) {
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
    const Config::PluginsConfig shown = models::shown_plugins(config.plugins);
    for (const RowDef& def : kRows) config.plugins.*(def.member) = shown.*(def.member);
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

SetError set_context(Config& config, const std::string& path, const nlohmann::json& value) {
    const ContextDef* found = find_context(path);
    if (!found) return SetError::kUnknownPath;
    int& number = config.context.*(found->member);
    int next = number;
    if (value.is_number_integer()) {
        const long long n = value.get<long long>();
        if (n < 0 || n > models::kMaxContext) return SetError::kBadValue;
        next = static_cast<int>(n);
    } else if (value.is_string()) {
        const std::wstring text = widen(value.get<std::string>());
        if (!models::context_text_blank(text)) {
            const int parsed = models::parse_context_edit(text, -1);
            if (parsed < 0) return SetError::kBadValue;
            next = parsed;
        }
    } else {
        return SetError::kWrongType;
    }
    number = next;
    normalize_context(config);  // the built-in models' derived members follow
    return SetError::kNone;
}

}  // namespace models_page
}  // namespace settings
}  // namespace cxxime
