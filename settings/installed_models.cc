// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "installed_models.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

#include <windows.h>

#include <cxxime/data_path.h>
#include <cxxime/machine_translation.h>
#include <cxxime/skin_package.h>
#include <cxxime/voice_files.h>

#include "plugin_manifest.h"

namespace cxxime {
namespace settings {
namespace models_page {
namespace {

const nlohmann::json* find_card(const nlohmann::json& state, const char* list, const GpuAdapter& adapter,
                                const std::string& model) {
    if (!state.is_object() || !state.contains(list) || !state[list].is_array()) return nullptr;
    for (const auto& card : state[list]) {
        if (card.is_object() && card.value("key", "") == adapter.key &&
            card.value("driver", std::uint64_t{0}) == adapter.driver_version && card.value("model", "") == model) {
            return &card;
        }
    }
    return nullptr;
}

bool test_went_well(const nlohmann::json& test) { return test.value("gpu_ms", -1.0) > 0; }

// Written whole: Settings and zhiyi-server both read it.
void replace_card(const std::string& file, const char* list, const nlohmann::json& record) {
    nlohmann::json state = read_card_tests(file);
    auto& cards = state[list];
    cards.erase(std::remove_if(cards.begin(), cards.end(),
                               [&](const nlohmann::json& card) {
                                   return card.is_object() && card.value("key", "") == record["key"];
                               }),
                cards.end());
    cards.push_back(record);
    const std::string path = local_data_path(file.c_str());
    CreateDirectoryW(std::filesystem::u8path(path).parent_path().c_str(), nullptr);
    write_file_atomically(path, state.dump(2) + "\n");
}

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
    info.convert = manifest.declares(plugin::Capability::kConvert);
    info.correct = manifest.declares(plugin::Capability::kCorrect);
    info.remember = manifest.declares(plugin::Capability::kRemember);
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

std::string translator_model_id() {
    const Installed installed = installed_translator();
    return installed.present ? "translator-v" + std::to_string(installed.version) : "";
}

nlohmann::json read_card_tests(const std::string& file) {
    std::ifstream stream{std::filesystem::u8path(local_data_path(file.c_str()))};
    nlohmann::json state = nlohmann::json::parse(stream, nullptr, false);
    if (!state.is_object()) state = nlohmann::json::object();
    for (const char* list : {"tests", "used"}) {
        if (!state.contains(list) || !state[list].is_array()) state[list] = nlohmann::json::array();
    }
    return state;
}

const nlohmann::json* find_card_test(const nlohmann::json& state, const GpuAdapter& adapter,
                                     const std::string& model) {
    return find_card(state, "tests", adapter, model);
}

bool card_runs(const nlohmann::json& state, const GpuAdapter& adapter, const std::string& model) {
    const nlohmann::json* test = find_card(state, "tests", adapter, model);
    return test ? test_went_well(*test) : find_card(state, "used", adapter, model) != nullptr;
}

bool another_card_ran(const nlohmann::json& state, const std::string& in_use) {
    const auto another = [&](const nlohmann::json& card) { return card.is_object() && card.value("key", "") != in_use; };
    const nlohmann::json none = nlohmann::json::array();
    const nlohmann::json tests = state.value("tests", none), used = state.value("used", none);
    return std::any_of(used.begin(), used.end(), another) ||
           std::any_of(tests.begin(), tests.end(),
                       [&](const nlohmann::json& test) { return another(test) && test_went_well(test); });
}

void remember_card_test(const std::string& file, const GpuAdapter& adapter, const std::string& model, double gpu_ms,
                        double cpu_ms) {
    replace_card(file, "tests", {{"key", adapter.key},
                                 {"name", adapter.name},
                                 {"driver", adapter.driver_version},
                                 {"model", model},
                                 {"gpu_ms", gpu_ms},
                                 {"cpu_ms", cpu_ms}});
}

void remember_used_card(const std::string& file, const GpuAdapter& adapter, const std::string& model) {
    replace_card(file, "used", {{"key", adapter.key},
                                {"name", adapter.name},
                                {"driver", adapter.driver_version},
                                {"model", model}});
}

}  // namespace models_page
}  // namespace settings
}  // namespace cxxime
