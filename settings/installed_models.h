// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What is on this computer for the models' settings (models_settings.h): the installed plugins, the
// downloaded built-in models and the graphics cards that voice input and the translator ran on. Reads
// files only.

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
    bool convert = false, correct = false, remember = false;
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

// ---- The cards SenseVoice and the translator were tried on, per driver and model version. "tests":
// Settings' speed tests (gpu_ms 0: it does not run there). "used": cards that were in use when an AI app
// chose another device.
constexpr char kVoiceCards[] = "voice-gpu.json";  // in local_data_dir()
constexpr char kTranslatorCards[] = "translator-gpu.json";

// What the tests are kept for: the installed model's version ("" without one).
std::string voice_model_id();
std::string translator_model_id();
nlohmann::json read_card_tests(const std::string& file);  // {"tests": [...], "used": [...]}
// The recorded test of this card with this driver and model, or nullptr.
const nlohmann::json* find_card_test(const nlohmann::json& state, const GpuAdapter& adapter,
                                     const std::string& model);
// The model runs on this card: its test says so, or it was in use and has no test.
bool card_runs(const nlohmann::json& state, const GpuAdapter& adapter, const std::string& model);
// A card other than `in_use` is recorded as running it, with whatever driver and model.
bool another_card_ran(const nlohmann::json& state, const std::string& in_use);
// Each replaces the card's record (one per card).
void remember_card_test(const std::string& file, const GpuAdapter& adapter, const std::string& model, double gpu_ms,
                        double cpu_ms);
void remember_used_card(const std::string& file, const GpuAdapter& adapter, const std::string& model);

}  // namespace models_page
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_INSTALLED_MODELS_H_
