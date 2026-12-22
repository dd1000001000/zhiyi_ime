// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "installed_models.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

#include <windows.h>

#include <cxxime/data_path.h>
#include <cxxime/machine_translation.h>
#include <cxxime/voice_files.h>

#include "plugin_manifest.h"

namespace cxxime {
namespace settings {
namespace models_page {
namespace {

std::filesystem::path test_state_path() { return std::filesystem::u8path(local_data_path("voice-gpu.json")); }

}  // namespace

PluginInfo read_plugin(const std::string& plugins_dir, const std::string& id) {
    PluginInfo info;
    info.id = id;
    plugin::Manifest manifest;
    info.valid = plugin::load_manifest(plugins_dir, id, &manifest, &info.error);
    if (!info.valid) return info;
    info.name = manifest.name;
    info.version = manifest.version;
    info.next = manifest.declares(plugin::Capability::kNext);
    info.rank = manifest.declares(plugin::Capability::kRank);
    info.compose = manifest.declares(plugin::Capability::kCompose);
    info.translate = manifest.declares(plugin::Capability::kTranslate);
    info.voice = manifest.declares(plugin::Capability::kVoice);
    info.voice_runs = plugin::voice_mode_supported(manifest.voice_options.mode);
    info.voice_stream = manifest.voice_options.mode == plugin::VoiceMode::kStream;
    info.voice_itn = manifest.voice_options.itn;
    info.voice_max_seconds = manifest.voice_options.max_seconds;
    info.translate_sources = manifest.translate_options.sources;
    info.translate_targets = manifest.translate_options.targets;
    return info;
}

std::vector<PluginInfo> installed_plugins(const std::string& plugins_dir) {
    std::vector<PluginInfo> plugins;
    for (const std::string& id : plugin::list_plugin_ids(plugins_dir)) plugins.push_back(read_plugin(plugins_dir, id));
    return plugins;
}

Installed installed_translator() {
    Installed result;
    mt::InstalledModel model;
    if (mt::find_installed(&model)) {
        result.present = true;
        result.version = model.version;
        result.name = model.name;
    }
    return result;
}

Installed installed_voice_model(bool qwen) {
    Installed result;
    voice::InstalledModel model;
    if (voice::find_installed(qwen ? voice::VoiceModel::kQwen : voice::VoiceModel::kSenseVoice, &model)) {
        result.present = true;
        result.version = model.version;
    }
    return result;
}

std::string voice_model_id() {
    voice::InstalledModel installed;
    return voice::find_installed(&installed) ? "sensevoice-v" + std::to_string(installed.version) : "";
}

nlohmann::json read_voice_tests() {
    std::ifstream file{test_state_path()};
    nlohmann::json state = nlohmann::json::parse(file, nullptr, false);
    if (!state.is_object() || !state.contains("tests") || !state["tests"].is_array()) {
        state = {{"tests", nlohmann::json::array()}};
    }
    return state;
}

const nlohmann::json* find_voice_test(const nlohmann::json& state, const GpuAdapter& adapter,
                                      const std::string& model) {
    if (!state.is_object() || !state.contains("tests") || !state["tests"].is_array()) return nullptr;
    for (const auto& test : state["tests"]) {
        if (test.is_object() && test.value("key", "") == adapter.key &&
            test.value("driver", std::uint64_t{0}) == adapter.driver_version && test.value("model", "") == model) {
            return &test;
        }
    }
    return nullptr;
}

void remember_voice_test(const GpuAdapter& adapter, const std::string& model, double gpu_ms, double cpu_ms) {
    nlohmann::json state = read_voice_tests();
    auto& tests = state["tests"];
    tests.erase(std::remove_if(tests.begin(), tests.end(),
                               [&](const nlohmann::json& test) {
                                   return test.is_object() && test.value("key", "") == adapter.key;
                               }),
                tests.end());
    tests.push_back({{"key", adapter.key},
                     {"name", adapter.name},
                     {"driver", adapter.driver_version},
                     {"model", model},
                     {"gpu_ms", gpu_ms},
                     {"cpu_ms", cpu_ms}});
    const std::filesystem::path path = test_state_path();
    CreateDirectoryW(path.parent_path().c_str(), nullptr);
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file << state.dump(2) << "\n";
}

}  // namespace models_page
}  // namespace settings
}  // namespace cxxime
