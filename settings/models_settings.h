// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The settings of the Models page, and the switches and devices of the Learning and Voice pages, without
// a window: what each row has chosen, what it can choose, and how a choice is written (models_util.h).
// What the rules need to know about this computer comes in as ModelFacts. The Settings window
// (web_api_models.cc) and zhiyi-server use them.

#ifndef CXXIME_SETTINGS_MODELS_SETTINGS_H_
#define CXXIME_SETTINGS_MODELS_SETTINGS_H_

#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/context_budget.h>
#include <cxxime/gpu_adapters.h>

#include "installed_models.h"
#include "models_util.h"
#include "settings_view_model.h"

namespace cxxime {
namespace settings {
namespace models_page {

struct ModelFacts {
    std::vector<PluginInfo> plugins;
    Installed translator;
    Installed voice[2];  // SenseVoice, Qwen3-ASR
    std::vector<GpuAdapter> translator_gpus;
    // For zhiyi-server: cards the translator ran on, not in use. Listed last, so none is taken by itself.
    std::vector<GpuAdapter> translator_other_gpus;
    std::vector<GpuAdapter> voice_gpus;
    nlohmann::json voice_tests = {{"tests", nlohmann::json::array()}};  // read_card_tests
    nlohmann::json translator_tests = {{"tests", nlohmann::json::array()}};
    std::string voice_model_id;
    std::string translator_model_id;
};

struct RowDef {
    const char* name;      // the page's name of the row
    const char* path;      // its config.set path
    const char* label;     // ui key
    const char* hint;      // nullptr: an advanced row (models::advanced_row)
    const char* fallback;  // what the scenario shows when its plugin cannot answer; nullptr: an advanced row
    std::string Config::PluginsConfig::*member;
    bool (PluginInfo::*capability);
};
extern const RowDef kRows[models::kAllRows];

struct ContextDef {
    const char* path;
    int& (*number)(Config& config);
    int row;  // of kRows: used, and shown, while a plugin is chosen there
};
extern const ContextDef kContexts[7];  // the Models page's four, 高级模型's three
constexpr int kModelsPageContexts = 4;

inline bool two_part(int row) { return row == models::kTranslateRow || row == models::kVoiceRow; }
inline models::Feature feature_of(int row) {
    return row == models::kTranslateRow ? models::Feature::kTranslate : models::Feature::kVoice;
}

// ------------------------------------------------------------ rows

int row_of(const std::string& path);  // of kRows; -1: none
// The choice (the translation and voice rows: the plugin or the built-in model, the switch aside; an advanced row:
// "" is the downloaded model).
std::string row_value(const Config& config, int row);
std::string row_plugin(const Config& config, int row);
// An advanced row: the function works in `config`: its switch, 高级模型 and what it builds on are on.
bool advanced_row_on(const Config& config, int row);
// An advanced row: the Models page uses the same plugin for the same, so this one is not asked.
bool same_as_models_page(const Config& config, int row);

const PluginInfo* find_plugin(const ModelFacts& facts, const std::string& id);
// A plugin the row can use: valid, offering the row's capability, a voice mode this host runs.
bool plugin_offers(const ModelFacts& facts, int row, const std::string& id);
bool builtin_installed(const ModelFacts& facts, const std::string& value);
// 3.1: a usable choice: a downloaded built-in model, or a plugin the row can use.
bool value_usable(const ModelFacts& facts, int row, const std::string& value);
bool choice_usable(const ModelFacts& facts, const Config& config, int row);
// Writes row `row`'s choice into `config` (what Apply saves). The rows that show "built-in" while
// plugins.enable is off (an old file that kept the ids) are written as shown, so a choice never wakes
// up a plugin the page did not show. The translation and voice rows change only the choice (R7); true when
// the built-in translator now runs (translation on): the caller times it on its device.
bool write_row(const ModelFacts& facts, Config& config, int row, const std::string& value);

// The chosen translation plugin, else the one kept while translation is switched off
// (plugins.translate_paused, 2026-12-10: switching it on again must not find the target language cleared);
// "" without one.
std::string translation_plugin(const Config& config);
// Its target languages for `source`; false when it is none that translates from `source`.
bool translation_targets(const PluginInfo* plugin, const std::string& source, std::vector<std::string>* targets);

// ------------------------------------------------------------ devices and options

// The voice panel's built-in model: the row's, else the one chosen last.
bool voice_qwen(const Config& config);
// The devices offered, by their config value; the first is the one taken when none is set.
std::vector<std::string> translator_devices(const ModelFacts& facts);
std::vector<std::string> voice_devices(const ModelFacts& facts);  // "" is the CPU
// The cards voice input is offered on: those not recorded as failing with this driver and model.
std::vector<GpuAdapter> voice_cards(const ModelFacts& facts);
// R4: the built-in translator runs on a listed device; an empty or vanished one becomes the first offered
// (written to the config, not only used for the test).
void ensure_translator_device(const ModelFacts& facts, Config& config);

// learning.translator_device, voice.device, voice.language, voice.itn.
const std::vector<std::string>& option_paths();
nlohmann::json option_value(const ModelFacts& facts, const Config& config, const std::string& path);
// 2026-12-10 (2.3): the device, language and numbers follow the choice, not the switch (set them before
// switching on): the device is the built-in model's (grayed for a plugin, and for Qwen3-ASR: CPU only); the
// language is for plugins too; the numbers for SenseVoice and for plugins that read "itn".
bool option_enabled(const ModelFacts& facts, const Config& config, const std::string& path);
general::SetError set_option(const ModelFacts& facts, Config& config, const std::string& path,
                             const nlohmann::json& value);

// ------------------------------------------------------------ the two switches, the numbers of characters before the caret

// 2026-12-10: learning.translator (Learning page) and voice.enable (Voice page). On = what the engine does
// (feature_on); a switch that is off and has no usable choice is grayed (R3: "download a model first");
// switching never changes the choice (R7) and keeps a plugin while off (plugins.*_paused).
const std::vector<std::string>& switch_paths();
int row_of_switch(const std::string& path);
bool switch_enabled(const ModelFacts& facts, const Config& config, const std::string& path);
general::SetError set_switch(const ModelFacts& facts, Config& config, const std::string& path,
                             const nlohmann::json& value);

const ContextDef* find_context(const std::string& path);
int context_value(const Config& config, const ContextDef& context);
bool context_enabled(const Config& config, const std::string& path);
// One of kContextSteps (context_budget.h).
general::SetError set_context(Config& config, const std::string& path, const nlohmann::json& value);

}  // namespace models_page
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_MODELS_SETTINGS_H_
