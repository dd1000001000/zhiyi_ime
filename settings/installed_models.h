// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What is on this computer for the models' settings (models_settings.h): the installed plugins, the
// downloaded built-in models and the voice model's speed tests. Reads files only.

#ifndef CXXIME_SETTINGS_INSTALLED_MODELS_H_
#define CXXIME_SETTINGS_INSTALLED_MODELS_H_

#include <cstdint>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/gpu_adapters.h>

namespace cxxime {
namespace settings {
namespace models_page {

// An installed plugin (a folder of the plugins folder with a plugin.json), valid or not.
struct PluginInfo {
    std::string id;
    bool valid = false;
    std::string error;  // English: what is wrong with plugin.json (not valid)
    std::string name;
    std::string version;
    bool next = false, rank = false, compose = false, translate = false, voice = false;
    bool voice_runs = true;     // voice: a mode this host runs (plugin::voice_mode_supported)
    bool voice_stream = false;  // voice_options.mode "stream"
    bool voice_itn = false;
    int voice_max_seconds = 300;
    std::vector<std::string> translate_sources, translate_targets;  // languages
    // What the user has confirmed, as far as zhiyi-server knows without reading the whole folder.
    bool confirmed = true, voice_confirmed = true;
};

// A built-in model on this computer.
struct Installed {
    bool present = false;
    std::uint32_t version = 0;
    std::string name;  // the translator's version as shown after "v" ("" = `version`)
};

PluginInfo read_plugin(const std::string& plugins_dir, const std::string& id);
std::vector<PluginInfo> installed_plugins(const std::string& plugins_dir);
Installed installed_translator();
Installed installed_voice_model(bool qwen);

// ---- voice-gpu.json: the speed tests of SenseVoice per card, driver and model version

// What the tests are kept for: the installed SenseVoice's version ("" without one).
std::string voice_model_id();
nlohmann::json read_voice_tests();  // {"tests": [...]}, never anything else
// The recorded test of this card with this driver and model, or nullptr.
const nlohmann::json* find_voice_test(const nlohmann::json& state, const GpuAdapter& adapter,
                                      const std::string& model);
// Replaces the card's record (one per card).
void remember_voice_test(const GpuAdapter& adapter, const std::string& model, double gpu_ms, double cpu_ms);

}  // namespace models_page
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_INSTALLED_MODELS_H_
