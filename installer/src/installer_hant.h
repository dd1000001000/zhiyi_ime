// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#pragma once

#include <filesystem>
#include <string>

namespace cxxime::installer {

// Settings invokes only these commands. The program and install base come from the
// installed helper itself and must agree with the registered active version.
int install_hant(const std::wstring& archive);
int uninstall_hant();

// Setup owns Global\ZhiyiIME.Installation and stages its own copy of the lock.
int prepare_hant(const std::wstring& root, const std::wstring& policy, const std::wstring& archive,
                 const std::wstring& user_config, const std::wstring& setup_folder = {});
int remove_hant(const std::wstring& root);
void collect_hant_garbage(const std::wstring& root);

namespace hant_internal {
bool publish(const std::filesystem::path& stage, const std::filesystem::path& target);
// Caller holds the installer mutex and has verified the registered, protected tree.
int uninstall_active(const std::filesystem::path& active);
enum class SetupPack { kSkip, kTry, kRequired };
SetupPack setup_pack(const std::filesystem::path& active, bool requested, const std::wstring& config);
void retire_packs(const std::filesystem::path& active);
}  // namespace hant_internal

}  // namespace cxxime::installer
