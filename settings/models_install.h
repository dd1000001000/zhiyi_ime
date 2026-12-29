// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The built-in models on disk, without a window: installing the offline translator, the voice models and
// 高级模型 (a download or an offline package; update.h, translator_files.h, voice_files.h, uni_files.h), ending
// the translator's model server before its files go, and timing the translator. The Win32 page
// (editor_translator.cc, editor_voice_panel.cc) and the WebView2 page (models_backend.cc) both use it; it was
// in those two files before.

#ifndef CXXIME_SETTINGS_MODELS_INSTALL_H_
#define CXXIME_SETTINGS_MODELS_INSTALL_H_

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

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

// <local data>\translator, <local data>\voice (or the Qwen model's or the speaker model's folder).
std::filesystem::path translator_root();
std::filesystem::path voice_root(update::VoicePart part);

// The model servers (llama-server.exe) of a version under `under` are ended, so its files can be deleted
// (zhiyi-server starts them). Their exit code is 0, so that zhiyi-server does not take it for a crash.
void end_model_servers(const std::filesystem::path& under);

// Installs `manifest` as translator\v<N> and points translator.json at it: the files are downloaded, or
// copied from the offline package `package`; a model file the installed version has (same SHA-256) is
// kept. Older versions and the downloads go afterwards.
update::Status install_translator(const update::TranslatorManifest& manifest, const std::atomic<bool>* cancel,
                                  const ProgressMb& progress, const update::OfflinePackage* package = nullptr);

// The same for a voice model (voice\v<N>, voice.json).
update::Status install_voice(const update::VoiceManifest& manifest, const std::atomic<bool>* cancel,
                             const ProgressMb& progress, update::VoicePart part,
                             const update::OfflinePackage* package = nullptr);

// 高级模型 (uni_files.h): <local data>\uni, the 1.7B's uni-1.7b.
std::filesystem::path uni_root(bool large);
// `loras`: ids wanted besides those already installed. Same version: only what is missing is fetched.
update::Status install_uni(const update::UniManifest& manifest, const std::vector<std::string>& loras,
                           const std::atomic<bool>* cancel, const ProgressMb& progress,
                           const update::OfflinePackage* package = nullptr);
bool remove_uni(bool large);                              // everything; false when some files stay
bool remove_uni_lora(bool large, const std::string& id);  // one function's

// The median time of three pages of common words on a started translator server, in ms; 0 when a page
// fails.
int time_translator_pages(mt::LlamaServer& server);

}  // namespace model_install
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_MODELS_INSTALL_H_
