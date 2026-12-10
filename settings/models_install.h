// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The Models page's built-in models on disk, without a window: installing the offline translator and the
// voice models (a download or an offline package; update.h, translator_files.h, voice_files.h), ending the
// translator's model server before its files go, timing the translator, and the voice speed tests kept in
// local_data_dir()\voice-gpu.json. The Win32 page (editor_translator.cc, editor_voice_panel.cc) and the
// WebView2 page (models_backend.cc) both use it; it was in those two files before.

#ifndef CXXIME_SETTINGS_MODELS_INSTALL_H_
#define CXXIME_SETTINGS_MODELS_INSTALL_H_

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

#include <json.hpp>

#include <cxxime/gpu_adapters.h>
#include <cxxime/machine_translation.h>
#include <cxxime/update.h>
#include <cxxime/voice_files.h>

namespace cxxime {
namespace settings {
namespace model_install {

// What an install reports: megabytes done of the whole (both rounded down), at most every 200 ms; the
// end always shows. Called on the installing thread.
using ProgressMb = std::function<void(std::uint64_t done_mb, std::uint64_t total_mb)>;

// <local data>\translator, <local data>\voice (or the Qwen model's folder).
std::filesystem::path translator_root();
std::filesystem::path voice_root(voice::VoiceModel model);

// The translator's model server (llama-server.exe) of a version under `under` is ended, so its files can
// be deleted (zhiyi-server starts it).
void end_model_servers(const std::filesystem::path& under);

// Installs `manifest` as translator\v<N> and points translator.json at it: the files are downloaded, or
// copied from the offline package `package`; a model file the installed version has (same SHA-256) is
// kept. Older versions and the downloads go afterwards.
update::Status install_translator(const update::TranslatorManifest& manifest, const std::atomic<bool>* cancel,
                                  const ProgressMb& progress, const update::OfflinePackage* package = nullptr);

// The same for a voice model (voice\v<N>, voice.json).
update::Status install_voice(const update::VoiceManifest& manifest, const std::atomic<bool>* cancel,
                             const ProgressMb& progress, voice::VoiceModel model,
                             const update::OfflinePackage* package = nullptr);

// The median time of three pages of common words on a started translator server, in ms; 0 when a page
// fails.
int time_translator_pages(mt::LlamaServer& server);

// ---- voice-gpu.json: the speed tests of SenseVoice per card, driver and model version

// What the tests are kept for: the installed SenseVoice's version ("" without one).
std::string voice_model_id();
nlohmann::json read_voice_tests();  // {"tests": [...]}, never anything else
// The recorded test of this card with this driver and model, or nullptr.
const nlohmann::json* find_voice_test(const nlohmann::json& state, const GpuAdapter& adapter,
                                      const std::string& model);
// Replaces the card's record (one per card).
void remember_voice_test(const GpuAdapter& adapter, const std::string& model, double gpu_ms, double cpu_ms);

}  // namespace model_install
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_MODELS_INSTALL_H_
