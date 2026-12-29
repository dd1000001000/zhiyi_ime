// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The Models page's services for zhiyi-settings.exe (models_services.h): the same work the Win32 page
// (editor_models_panel.cc, editor_translator.cc, editor_voice_panel.cc) does on files, the server and the
// network. Installs itself when the program starts.
//
// Test mode (dev_hooks.h: driven by dev/settings_web/cdp.py in a sandbox): zhiyi-server is never asked,
// no dialog or Explorer window opens, no graphics card is listed or used (a training owns it), and a
// deleted plugin is removed for good instead of going to the Recycle Bin (the sandbox is the test's own).

#include "models_services.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

#include <cxxime/control_client.h>
#include <cxxime/machine_translation.h>
#include <cxxime/own_voice.h>
#include <cxxime/plugin_package_digest.h>
#include <cxxime/problem_log.h>
#include <cxxime/safe_zip.h>
#include <cxxime/uni_model.h>
#include <cxxime/update.h>
#include <cxxime/version.h>
#include <cxxime/voice_files.h>
#include <cxxime/voice_recognizer.h>

#include "dev_hooks.h"
#include "key_text.h"
#include "models_install.h"
#include "plugin_host.h"
#include "plugin_manifest.h"
#include "settings_service.h"
#include "switch_keys.h"
#include "voice_recorder.h"

namespace cxxime {
namespace settings {
namespace models_page {
namespace {

namespace fs = std::filesystem;

constexpr int kPatchTimeoutMs = 10000;  // the server applies the settings before it answers
constexpr int kWaitStopTenths = 50;     // a plugin that was in use gets this long (x 100 ms) to stop

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

bool test_mode() { return dev_hooks().test_mode; }
// Test mode downloads nothing unless ZHIYI_SETTINGS_TEST_NET=1 (dev_hooks.h): ends as cancelled.
bool no_downloads() { return dev_hooks().test_mode && !dev_hooks().test_network; }

Status status_of(update::Status status) {
    switch (status) {
    case update::Status::kOk: return Status::kOk;
    case update::Status::kNotFound: return Status::kNotFound;
    case update::Status::kNetwork: return Status::kNetwork;
    case update::Status::kInvalid: return Status::kInvalid;
    case update::Status::kDisk: return Status::kDisk;
    case update::Status::kCancelled: return Status::kCancelled;
    }
    return Status::kNetwork;
}

std::string install_dir() {
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    std::wstring text(path, length);
    return narrow(text.substr(0, text.find_last_of(L'\\')));
}

nlohmann::json read_status(const std::string& path) {
    std::ifstream file{fs::path(widen(path)), std::ios::binary};
    if (!file) return nlohmann::json::object();
    std::stringstream text;
    text << file.rdbuf();
    nlohmann::json status = nlohmann::json::parse(text.str(), nullptr, false);
    return status.is_object() ? status : nlohmann::json::object();
}

// Renames a plugin folder, trying again for about five seconds while it is held (a plugin shutting down).
bool move_folder_retrying(const std::wstring& from, const std::wstring& to, DWORD* error) {
    constexpr int kTries = 10;
    for (int attempt = 0; attempt < kTries; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), 0)) return true;
        *error = GetLastError();
        if (!models::is_busy_error(*error) || attempt + 1 == kTries) break;
        Sleep(500);
    }
    return false;
}

// The Recycle Bin, or (test mode) deleted for good.
bool recycle(void* window, const std::wstring& path) {
    if (test_mode()) {
        std::error_code error;
        fs::remove_all(fs::path(path), error);
        return !error;
    }
    return move_to_recycle_bin(static_cast<HWND>(window), path);
}

// What a manifest says it receives (models::consent_parts).
models::ConsentDeclares declares_of(const plugin::Manifest& manifest) {
    models::ConsentDeclares declares;
    declares.next = manifest.declares(plugin::Capability::kNext);
    declares.rank = manifest.declares(plugin::Capability::kRank);
    declares.compose = manifest.declares(plugin::Capability::kCompose);
    declares.translate = manifest.declares(plugin::Capability::kTranslate);
    declares.voice = manifest.declares(plugin::Capability::kVoice);
    declares.convert = manifest.declares(plugin::Capability::kConvert);
    declares.correct = manifest.declares(plugin::Capability::kCorrect);
    declares.remember = manifest.declares(plugin::Capability::kRemember);
    declares.voice_stream = manifest.voice_options.mode == plugin::VoiceMode::kStream;
    declares.voice_cloud = manifest.voice_options.cloud;
    declares.translate_cloud = manifest.translate_options.cloud;
    declares.cloud = manifest.cloud;
    return declares;
}

class RealServices : public ModelsServices {
public:
    RealServices() { set_services(this); }

    void run_worker(std::function<void()> task) override {
        std::thread([task = std::move(task)] {
            try {
                task();
            } catch (...) {
                log_problem("settings", "a Models page worker stopped on an exception");
            }
        }).detach();
    }

    // ---------------------------------------------------------------- plugins
    std::vector<PluginInfo> plugins() override { return installed_plugins(plugin::HostOptions::for_user().plugins_dir); }

    nlohmann::json plugin_status() override { return read_status(plugin::HostOptions::for_user().status_path); }

    ConsentOnRecord consent_on_record(const std::string& id) override {
        const plugin::HostOptions paths = plugin::HostOptions::for_user();
        plugin::Manifest manifest;
        std::string error;
        if (!plugin::load_manifest(paths.plugins_dir, id, &manifest, &error)) return {};
        std::string program;
        const bool covers = plugin::consent_granted(paths.consent_path, manifest, &program);
        return {covers, covers && plugin::read_consents(paths.consent_path)[id].after};
    }

    ConsentCheck check_consent(const std::string& id, bool after) override {
        const plugin::HostOptions paths = plugin::HostOptions::for_user();
        ConsentCheck check;
        const std::string folder = plugin::plugin_folder(paths.plugins_dir, id);  // empty for a bad id
        // The package first, then plugin.json: the plugin.json the dialog shows is part of the package the
        // consent is saved for (editor_models_panel.cc confirm_plugin).
        const PackageDigest digest = plugin_package_digest(fs::path(widen(folder)));
        plugin::Manifest manifest;
        if (!plugin::load_manifest(paths.plugins_dir, id, &manifest, &check.error)) return check;
        if (!digest.ok) {
            check.unreadable = true;
            check.error = digest.error;
            return check;
        }
        std::string program;
        const bool covers = plugin::consent_granted(paths.consent_path, manifest, digest.hex, &program);
        check.on_record = {covers, covers && plugin::read_consents(paths.consent_path)[id].after};
        if (covers && (!after || check.on_record.after)) {
            check.step = ConsentCheck::Step::kOnRecord;
            check.record = plugin::consent_hash(digest.hex, program);
            return check;
        }
        if (!plugin::resolve_command(manifest, install_dir(), &program, &check.error)) return check;
        check.command = plugin::command_line(program, manifest.command);
        // Shown whole (nothing the user consents to is cut off), so not too long to show.
        std::size_t shown = widen(check.command).size();
        for (const auto& entry : manifest.env) shown += 5 + widen(entry.first).size() + 1 + widen(entry.second).size();
        if (shown > plugin::kMostShownUnits) {
            check.too_long = true;
            return check;
        }
        check.step = ConsentCheck::Step::kAsk;
        check.digest = digest.hex;
        check.program = program;
        check.env = manifest.env;
        check.folder = manifest.folder;
        check.files = digest.files;
        check.bytes = digest.bytes;
        check.declares = declares_of(manifest);
        return check;
    }

    ConsentSave save_consent(const std::string& id, const ConsentCheck& shown) override {
        const plugin::HostOptions paths = plugin::HostOptions::for_user();
        ConsentSave saved;
        const PackageDigest now = plugin_package_digest(fs::path(widen(plugin::plugin_folder(paths.plugins_dir, id))));
        PackageDigest before;
        before.ok = !shown.digest.empty();
        before.hex = shown.digest;
        if (!models::same_package(before, now)) {
            saved.step = ConsentSave::Step::kChanged;
            return saved;
        }
        plugin::Manifest manifest;
        std::string error;
        if (!plugin::load_manifest(paths.plugins_dir, id, &manifest, &error) ||
            !plugin::grant_consent(paths.consent_path, manifest, shown.program, shown.digest)) {
            return saved;
        }
        saved.step = ConsentSave::Step::kSaved;
        saved.record = plugin::consent_hash(shown.digest, shown.program);
        return saved;
    }

    std::string voice_acked(const std::string& id) override {
        const auto consents = plugin::read_consents(plugin::HostOptions::for_user().consent_path);
        const auto found = consents.find(id);
        return found != consents.end() ? found->second.voice_ack : std::string();
    }

    bool grant_voice_ack(const std::string& id, const std::string& record) override {
        return plugin::grant_voice_ack(plugin::HostOptions::for_user().consent_path, id, record);
    }

    bool revoke_consent(const std::string& id) override {
        return plugin::revoke_consent(plugin::HostOptions::for_user().consent_path, id);
    }

    bool ask_native(void* window, const std::string& text, const std::string& title) override {
        if (test_mode()) {
            wchar_t answer[8] = {};
            const DWORD length = GetEnvironmentVariableW(L"ZHIYI_SETTINGS_TEST_CONSENT", answer, 8);
            return length > 0 && length < 8 && _wcsicmp(answer, L"yes") == 0;
        }
        return MessageBoxW(static_cast<HWND>(window), widen(text).c_str(), widen(title).c_str(),
                           MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
    }

    bool patch_server(const std::string& patch) override {
        if (test_mode()) return true;  // never the user's real server
        if (!server_listening() && !start_server_and_wait()) {
            log_problem("settings", "a plugin config patch: zhiyi-server did not start");
            return false;
        }
        unsigned long error_code = ERROR_SUCCESS;
        const bool saved = patch_user_config(patch, nullptr, &error_code, 1500, L"", kPatchTimeoutMs);
        if (!saved) log_problem("settings", "a plugin config patch failed: " + windows_error_text(error_code));
        return saved;
    }

    void wait_until_stopped(const std::string& id) override {
        const std::string path = plugin::HostOptions::for_user().status_path;
        for (int i = 0; i < kWaitStopTenths; ++i) {
            const nlohmann::json status = read_status(path);
            const auto entry = status.find(id);
            if (entry == status.end() || !entry->is_object()) return;
            const std::string name = entry->value("state", std::string());
            if (name.empty() || name == "idle" || name == "disabled") return;
            Sleep(100);
        }
    }

    PluginDelete delete_plugin(const std::string& id, void* window) override {
        const plugin::HostOptions paths = plugin::HostOptions::for_user();
        const models::PluginDeleteResult deleted = models::recycle_plugin_and_data(
            widen(paths.plugins_dir), widen(paths.data_dir), widen(id),
            [](const std::wstring& path) {
                std::error_code error;
                return fs::exists(fs::path(path), error);
            },
            [](const std::wstring& from, const std::wstring& to) {
                DWORD error = ERROR_SUCCESS;
                return move_folder_retrying(from, to, &error);
            },
            [window](const std::wstring& path) { return recycle(window, path); });
        PluginDelete result;
        result.folder = deleted.folder.outcome;
        result.folder_left_at = narrow(deleted.folder.left_at);
        result.data = deleted.data.outcome;
        result.data_left_at = narrow(deleted.data.left_at);
        return result;
    }

    std::string data_folder(const std::string& id) override {
        return narrow(models::plugin_data_folder(widen(plugin::HostOptions::for_user().data_dir), widen(id)));
    }

    bool data_folder_exists(const std::string& id) override {
        const std::string folder = data_folder(id);
        std::error_code error;
        return !folder.empty() && fs::exists(fs::path(widen(folder)), error);
    }

    bool open_plugins_folder() override {
        const fs::path folder(widen(plugin::HostOptions::for_user().plugins_dir));
        std::error_code error;
        fs::create_directories(folder, error);
        if (test_mode()) return fs::exists(folder, error);
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr,
                                                       SW_SHOWNORMAL)) > 32;
    }

    bool open_data_folder(const std::string& id) override {
        const std::string folder = data_folder(id);
        if (folder.empty()) return false;
        std::error_code error;
        fs::create_directories(fs::path(widen(folder)), error);  // as the server would at the first start
        if (test_mode()) return fs::exists(fs::path(widen(folder)), error);
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", widen(folder).c_str(), nullptr, nullptr,
                                                       SW_SHOWNORMAL)) > 32;
    }

    ImportUnpacked unpack_plugin(const std::wstring& zip_path, const ProgressMb& progress) override {
        ImportUnpacked job;
        const fs::path plugins(widen(plugin::HostOptions::for_user().plugins_dir));
        std::error_code ec;
        fs::create_directories(plugins, ec);
        clean_old_staging(plugins);
        static std::atomic<unsigned> serial{0};
        const fs::path staging = plugins / (L".import-" + std::to_wstring(GetCurrentProcessId()) + L"-w" +
                                            std::to_wstring(++serial));
        fs::remove_all(staging, ec);
        fs::create_directory(staging, ec);
        if (ec) {
            job.failure = ImportFailure::kIo;
            job.detail = ec.message();
            return job;
        }
        job.staging = staging.wstring();
        SafeZip zip;
        ZipError error;
        if (!zip.open(zip_path, ZipLimits::plugin(), &error)) {
            job.failure = ImportFailure::kZip;
            job.detail = error.en;
            job.detail_zh = error.zh;
            return job;
        }
        // plugin.json at the top, else in the one folder that has it.
        std::string prefix;
        std::string name = narrow(fs::path(zip_path).stem().wstring());
        bool top = false;
        std::vector<std::string> folders;
        std::uint64_t total = 0;
        for (const ZipEntry& entry : zip.files()) {
            total += entry.size;
            if (entry.path == "plugin.json") {
                top = true;
                continue;
            }
            const std::size_t slash = entry.path.find('/');
            if (slash != std::string::npos && slash > 0 && entry.path.substr(slash + 1) == "plugin.json") {
                const std::string folder = entry.path.substr(0, slash);
                if (std::find(folders.begin(), folders.end(), folder) == folders.end()) folders.push_back(folder);
            }
        }
        if (!top) {
            if (folders.size() != 1) {
                job.failure = ImportFailure::kNoManifest;
                return job;
            }
            name = folders[0];
            prefix = folders[0] + "/";
        }
        job.id = models::derive_plugin_id(name);
        const fs::path destination = staging / widen(job.id);
        fs::create_directory(destination, ec);
        if (ec) {
            job.failure = ImportFailure::kIo;
            job.detail = ec.message();
            return job;
        }
        std::uint64_t done = 0;
        DWORD last = 0;
        for (const ZipEntry& entry : zip.files()) {
            if (!prefix.empty() && entry.path.compare(0, prefix.size(), prefix) != 0) continue;
            if (!zip.extract(entry, destination.wstring(), prefix, &error)) {
                job.failure = ImportFailure::kZip;
                job.detail = error.en;
                job.detail_zh = error.zh;
                return job;
            }
            done += entry.size;
            if (progress && GetTickCount() - last > 250) {
                last = GetTickCount();
                progress(done >> 20, total >> 20);
            }
        }
        job.staged = destination.wstring();
        // The manifest must load: nothing is installed that Settings could not list.
        plugin::Manifest manifest;
        std::string manifest_error;
        if (!plugin::load_manifest(narrow(staging.wstring()), job.id, &manifest, &manifest_error)) {
            job.failure = ImportFailure::kBadManifest;
            job.detail = manifest_error;
            return job;
        }
        job.version = manifest.version;
        return job;
    }

    bool plugin_exists(const std::string& id) override {
        std::error_code ec;
        return fs::exists(fs::path(widen(plugin::HostOptions::for_user().plugins_dir)) / widen(id), ec);
    }

    std::string installed_version(const std::string& id) override {
        plugin::Manifest manifest;
        std::string error;
        return plugin::load_manifest(plugin::HostOptions::for_user().plugins_dir, id, &manifest, &error)
                   ? manifest.version
                   : std::string();
    }

    std::string move_staged(const ImportUnpacked& unpacked, const std::string& id) override {
        const fs::path target = fs::path(widen(plugin::HostOptions::for_user().plugins_dir)) / widen(id);
        if (!MoveFileExW(unpacked.staged.c_str(), target.c_str(), 0)) return windows_error_text(GetLastError());
        return {};
    }

    void discard_staged(const ImportUnpacked& unpacked) override {
        std::error_code ec;
        const std::wstring staging = unpacked.staging;  // wide (models_services.h)
        if (!staging.empty()) fs::remove_all(fs::path(staging), ec);
    }

    FolderReplace replace_folder(const std::string& id, const std::wstring& staged, void* window) override {
        FolderReplace result;
        const fs::path plugins(widen(plugin::HostOptions::for_user().plugins_dir));
        const fs::path folder = plugins / widen(id);
        std::error_code ec;
        fs::path old = plugins / (L".old-" + widen(id));
        for (int n = 2; fs::exists(old, ec) && n < 100; ++n) old = plugins / (L".old-" + widen(id) + L"-" + std::to_wstring(n));
        DWORD error = ERROR_SUCCESS;
        if (!move_folder_retrying(folder.wstring(), old.wstring(), &error)) {
            result.why = windows_error_text(error);
            return result;
        }
        if (!MoveFileExW(staged.c_str(), folder.c_str(), 0)) {
            result.why = windows_error_text(GetLastError());
            MoveFileExW(old.c_str(), folder.c_str(), 0);  // the old plugin stays
            return result;
        }
        result.ok = true;
        result.recycled = recycle(window, old.wstring());
        if (!result.recycled) result.old_left_at = narrow(old.wstring());
        return result;
    }

    // ---------------------------------------------------------------- built-in models
    Installed translator() override { return installed_translator(); }
    Installed voice_model(bool qwen) override { return installed_voice_model(qwen); }

    RemoteCheck check_translator() override {
        const update::TranslatorCheckResult checked = update::check_translator();
        remember(checked.status, checked.manifest, &translator_checked_, &translator_shown_);
        RemoteCheck result;
        result.status = status_of(checked.status);
        result.version = checked.manifest.version;
        result.name = checked.manifest.name;
        return result;
    }

    RemoteCheck check_voice(bool qwen) override { return check_voice_part(voice_part(qwen)); }
    RemoteCheck check_own_voice() override { return check_voice_part(update::VoicePart::kOwnVoice); }

    RemoteCheck check_voice_part(update::VoicePart part) {
        const update::VoiceCheckResult checked = update::check_voice(part);
        const int index = static_cast<int>(part);
        remember(checked.status, checked.manifest, &voice_checked_[index], &voice_shown_[index]);
        RemoteCheck result;
        result.status = status_of(checked.status);
        result.version = checked.manifest.version;
        return result;
    }

    Status install_translator(const std::atomic<bool>* cancel, const ProgressMb& progress,
                              std::string* needs_app) override {
        if (no_downloads()) return Status::kCancelled;
        // The version the page showed, not a new check: another source may win that one
        // (update.h) and offer another (older) version.
        update::TranslatorCheckResult checked;
        if (!recall(translator_checked_, translator_shown_, &checked.manifest)) {
            checked = update::check_translator();
        } else {
            checked.status = update::Status::kOk;
        }
        if (checked.status != update::Status::kOk) return status_of(checked.status);
        if (!checked.manifest.min_app.empty() &&
            update::is_newer_release(checked.manifest.min_app, CXXIME_VERSION_STRING)) {
            if (needs_app) *needs_app = checked.manifest.min_app;
            return Status::kInvalid;
        }
        return status_of(model_install::install_translator(checked.manifest, cancel, progress));
    }

    Status install_voice(bool qwen, const std::atomic<bool>* cancel, const ProgressMb& progress,
                         std::string* needs_app) override {
        return install_voice_part(voice_part(qwen), cancel, progress, needs_app);
    }
    Status install_own_voice(const std::atomic<bool>* cancel, const ProgressMb& progress, std::string* needs_app) override {
        return install_voice_part(update::VoicePart::kOwnVoice, cancel, progress, needs_app);
    }

    Status install_voice_part(update::VoicePart part, const std::atomic<bool>* cancel, const ProgressMb& progress,
                              std::string* needs_app) {
        if (no_downloads()) return Status::kCancelled;
        const int index = static_cast<int>(part);
        update::VoiceCheckResult checked;  // the version shown, as install_translator
        if (!recall(voice_checked_[index], voice_shown_[index], &checked.manifest)) {
            checked = update::check_voice(part);
        } else {
            checked.status = update::Status::kOk;
        }
        if (checked.status != update::Status::kOk) return status_of(checked.status);
        if (!checked.manifest.min_app.empty() &&
            update::is_newer_release(checked.manifest.min_app, CXXIME_VERSION_STRING)) {
            if (needs_app) *needs_app = checked.manifest.min_app;
            return Status::kInvalid;
        }
        return status_of(model_install::install_voice(checked.manifest, cancel, progress, part));
    }

    OfflinePackageInfo open_offline(const std::wstring& path) override {
        update::OfflinePackage package;
        OfflinePackageInfo info;
        info.status = status_of(update::open_offline_package(path, &package));
        if (info.status != Status::kOk) return info;
        switch (package.kind) {
        case update::PackageKind::kTranslator:
            info.kind = OfflinePackageInfo::Kind::kTranslator;
            info.version = package.translator.version;
            info.name = package.translator.name;
            info.min_app = package.translator.min_app;
            info.total_mb = (package.translator.model.size + package.translator.runtime.size) >> 20;
            break;
        case update::PackageKind::kVoice:
        case update::PackageKind::kQwenVoice:
        case update::PackageKind::kOwnVoice:
            info.kind = package.kind == update::PackageKind::kOwnVoice    ? OfflinePackageInfo::Kind::kOwnVoice
                        : package.kind == update::PackageKind::kQwenVoice ? OfflinePackageInfo::Kind::kQwenVoice
                                                                          : OfflinePackageInfo::Kind::kVoice;
            info.version = package.voice.version;
            info.min_app = package.voice.min_app;
            info.total_mb = package.voice.total_size() >> 20;
            break;
        case update::PackageKind::kGlossary:
            info.kind = OfflinePackageInfo::Kind::kGlossary;
            break;
        case update::PackageKind::kUni:
            info.kind = OfflinePackageInfo::Kind::kUni;
            info.version = package.uni.version;
            info.min_app = package.uni.min_app;
            info.loras = lora_ids(package.uni);
            info.large = package.uni.large;
            info.total_mb = package.uni.runtime.size + package.uni.base.size;
            for (const update::UniLora& lora : package.uni.loras) info.total_mb += lora.file.size;
            info.total_mb >>= 20;
            break;
        case update::PackageKind::kNone:
            break;
        }
        info.needs_app = !info.min_app.empty() && update::is_newer_release(info.min_app, CXXIME_VERSION_STRING);
        return info;
    }

    Status install_offline(const std::wstring& path, const std::atomic<bool>* cancel,
                           const ProgressMb& progress) override {
        update::OfflinePackage package;
        const update::Status opened = update::open_offline_package(path, &package);
        if (opened != update::Status::kOk) return status_of(opened);
        switch (package.kind) {
        case update::PackageKind::kTranslator:
            return status_of(model_install::install_translator(package.translator, cancel, progress, &package));
        case update::PackageKind::kVoice:
        case update::PackageKind::kQwenVoice:
            return status_of(model_install::install_voice(
                package.voice, cancel, progress, voice_part(package.kind == update::PackageKind::kQwenVoice), &package));
        case update::PackageKind::kOwnVoice:
            return status_of(model_install::install_voice(package.voice, cancel, progress, update::VoicePart::kOwnVoice,
                                                          &package));
        case update::PackageKind::kUni:
            // Every function's: who installs from a file may have no network later.
            return uni_installed(model_install::install_uni(package.uni, lora_ids(package.uni), cancel, progress, &package));
        default:
            return Status::kInvalid;
        }
    }

    bool remove_translator() override {
        const fs::path root = model_install::translator_root();
        model_install::end_model_servers(root);
        std::error_code error;
        fs::remove_all(root, error);
        return !error;
    }

    bool remove_voice(bool qwen) override { return remove_voice_part(voice_part(qwen)); }
    bool remove_voice_part(update::VoicePart part) {
        std::error_code error;
        fs::remove_all(model_install::voice_root(part), error);
        return !error;
    }

    // ---------------------------------------------------------------- 只输入我的声音
    Installed own_voice_model() override {
        Installed result;
        voice::InstalledOwnVoice installed;
        result.present = voice::find_own_voice_model(&installed);
        result.version = installed.version;
        return result;
    }
    bool remove_own_voice() override { return remove_voice_part(update::VoicePart::kOwnVoice); }
    bool has_voice_sample() override {
        std::vector<float> sample;
        return voice::read_own_voice_sample(&sample);
    }
    bool delete_voice_sample() override { return voice::delete_own_voice_sample(); }

    SampleError start_sample(const Config& config, std::function<void(float level, int seconds)> heard,
                             std::function<void(SampleError)> ended) override {
        if (test_mode()) return SampleError::kNoMicrophone;
        std::lock_guard<std::mutex> lock(sample_mutex_);
        std::string error;
        if (!sample_detector_.load(voice::find_vad(voice::parse_voice_model(config.voice_model)), &error)) {
            return SampleError::kMicrophone;
        }
        sample_speech_ = 0;
        VoiceRecorder::Listener listener;
        listener.level = [this, heard = std::move(heard), windows = 0](float level, bool speaking) mutable {
            if (speaking) ++sample_speech_;
            if (++windows % 4 == 0) heard(level, windows * static_cast<int>(voice::kVadWindow) / voice::kSampleRate);
        };
        listener.limit = [ended] { ended(SampleError::kNone); };
        listener.error = [ended](VoiceRecorder::Error problem) {
            ended(problem == VoiceRecorder::Error::kNoDevice ? SampleError::kNoMicrophone
                  : problem == VoiceRecorder::Error::kDenied ? SampleError::kDenied
                                                             : SampleError::kMicrophone);
        };
        sample_recorder_.start(&sample_detector_, config.voice_own_voice_sample_max_seconds, std::move(listener));
        return SampleError::kNone;
    }

    SampleError finish_sample(const Config& config) override {
        std::lock_guard<std::mutex> lock(sample_mutex_);
        bool any = false;
        const std::vector<float> sample = sample_recorder_.stop(&any);
        const int speech_ms = sample_speech_ * static_cast<int>(voice::kVadWindow) * 1000 / voice::kSampleRate;
        if (speech_ms < config.voice_own_voice_sample_min_ms) return SampleError::kTooShort;
        return voice::write_own_voice_sample(sample) ? SampleError::kNone : SampleError::kNotSaved;
    }

    void cancel_sample() override {
        std::lock_guard<std::mutex> lock(sample_mutex_);
        bool any = false;
        sample_recorder_.stop(&any);
    }

    // ---------------------------------------------------------------- 高级模型
    UniInstalled uni(bool large) override {
        UniInstalled result;
        cxxime::uni::InstalledModel installed;
        if (!cxxime::uni::find_installed(large, &installed)) return result;
        result.present = true;
        result.version = installed.version;
        for (const cxxime::uni::InstalledLora& lora : installed.loras) {
            result.loras.push_back(cxxime::uni::lora_id(lora.lora));
        }
        std::uint64_t bytes = 0;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(installed.dir, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code file_error;
            if (it->is_regular_file(file_error)) bytes += it->file_size(file_error);
        }
        result.size_mb = bytes >> 20;
        return result;
    }

    RemoteCheck check_uni(bool large) override {
        const update::UniCheckResult checked = update::check_uni(large);
        remember(checked.status, checked.manifest, &uni_checked_[large], &uni_shown_[large]);
        RemoteCheck result;
        result.status = status_of(checked.status);
        result.version = checked.manifest.version;
        return result;
    }

    Status install_uni(bool large, const std::vector<std::string>& loras, const std::atomic<bool>* cancel,
                       const ProgressMb& progress, std::string* needs_app) override {
        if (no_downloads()) return Status::kCancelled;
        update::UniCheckResult checked;  // the version shown, as install_translator
        if (!recall(uni_checked_[large], uni_shown_[large], &checked.manifest)) {
            checked = update::check_uni(large);
        } else {
            checked.status = update::Status::kOk;
        }
        if (checked.status != update::Status::kOk) return status_of(checked.status);
        if (!checked.manifest.min_app.empty() &&
            update::is_newer_release(checked.manifest.min_app, CXXIME_VERSION_STRING)) {
            if (needs_app) *needs_app = checked.manifest.min_app;
            return Status::kInvalid;
        }
        return uni_installed(model_install::install_uni(checked.manifest, loras, cancel, progress));
    }

    bool remove_uni(bool large) override {
        const bool gone = model_install::remove_uni(large);
        uni_changed();
        return gone;
    }
    Status uni_installed(update::Status status) {
        if (status == update::Status::kOk) uni_changed();
        return status_of(status);
    }
    // zhiyi-server looks at the files again and gives 改错's key to the text services, or takes it from them; "{}" changes
    // no setting. One that is not running looks when it starts.
    void uni_changed() {
        if (server_listening()) patch_server("{}");
    }

    TranslatorTest test_uni(const std::string& device, const Config& config) override {
        const bool large = config.uni.large_model();
        TranslatorTest tested;
        cxxime::uni::InstalledModel installed;
        if (!cxxime::uni::find_installed(large, &installed)) return tested;
        if (test_mode() && device != mt::kCpuDevice) return tested;
        // zhiyi-server may run a model too: two copies need 3 GB and more, and a small card would seem not to work.
        for (const bool any : {false, true}) model_install::end_model_servers(model_install::uni_root(any) / L"");
        const bool timed = installed.has(cxxime::uni::Lora::kCompose);
        const auto time_on = [&](const std::string& where) {
            cxxime::uni::Model model;
            cxxime::uni::Model::Options options;
            options.device = where;
            options.threads = config.uni.cpu_threads;
            if (large) options.context_tokens = config.uni.large.context_tokens;
            std::string error;
            if (!model.start(installed, options, &error)) return 0;
            return timed ? model.time_conversion() : 1;
        };
        if (!timed) {
            tested.works = time_on(device) > 0;
            return tested;
        }
        if (device != mt::kCpuDevice) {
            tested.device_ms = time_on(device);
            tested.works = tested.device_ms > 0;
            if (!tested.works) return tested;
        }
        tested.cpu_ms = time_on(mt::kCpuDevice);
        if (device == mt::kCpuDevice) tested.works = tested.cpu_ms > 0;
        return tested;
    }

    // ---------------------------------------------------------------- devices
    std::vector<GpuAdapter> translator_gpus(std::uint64_t min_memory_mb) override {
        if (test_mode()) return {};  // never the graphics card under a script (a training owns it)
        return list_translator_gpus(min_memory_mb);
    }

    std::vector<GpuAdapter> voice_gpus(std::uint64_t min_memory_mb) override {
        if (test_mode()) return {};
        return list_gpu_adapters(min_memory_mb);
    }

    CpuInfo cpu() override { return cpu_info(); }

    TranslatorTest test_translator(const std::string& device) override {
        TranslatorTest tested;
        mt::InstalledModel installed;
        if (!mt::find_installed(&installed)) return tested;
        if (test_mode() && device != mt::kCpuDevice) return tested;
        {
            mt::LlamaServer server;
            std::string error;
            tested.works = server.start(installed, device, &error);
            if (tested.works) {
                const auto out = server.translate({{"en", "\xE4\xBD\xA0\xE5\xA5\xBD"}}, {});  // 你好
                tested.works = !out.empty() && !out[0].text.empty();
            }
            // An old card may run the model slower than the processor: time both.
            if (tested.works && device != mt::kCpuDevice) tested.device_ms = model_install::time_translator_pages(server);
        }
        if (tested.device_ms > 0) {
            mt::LlamaServer cpu_server;
            std::string error;
            if (cpu_server.start(installed, mt::kCpuDevice, &error)) {
                tested.cpu_ms = model_install::time_translator_pages(cpu_server);
            }
        }
        return tested;
    }

    double time_voice(int gpu_index) override {
#ifdef _WIN64
        voice::InstalledModel installed;
        if (!voice::find_installed(&installed)) return 0.0;
        if (test_mode() && gpu_index >= 0) return 0.0;
        std::string error;
        return voice::time_recognition(installed.model, installed.tokens, gpu_index, &error);
#else
        return 0.0;  // No 32-bit ONNX Runtime.
#endif
    }

    void remember_translator_test(const GpuAdapter& adapter, double gpu_ms, double cpu_ms) override {
        remember_card_test(kTranslatorCards, adapter, translator_model_id(), gpu_ms, cpu_ms);
    }

    std::string voice_model_id() override { return models_page::voice_model_id(); }
    nlohmann::json voice_tests() override { return read_card_tests(kVoiceCards); }
    void remember_voice_test(const GpuAdapter& adapter, const std::string& model, double gpu_ms,
                             double cpu_ms) override {
        remember_card_test(kVoiceCards, adapter, model, gpu_ms, cpu_ms);
    }

    std::string voice_key_text(const Config& config) override {
        const KeyChoice choice = switch_key_choice(config, 4);
        if (choice.kind == KeyChoice::Kind::kNone) return {};
        return narrow(key_choice_text(choice, L""));
    }

private:
    // The last manifests a check found (shown on the page), for the install that follows.
    template <typename Manifest>
    void remember(update::Status status, const Manifest& manifest, bool* known, Manifest* shown) {
        if (status != update::Status::kOk) return;
        std::lock_guard<std::mutex> lock(checked_mutex_);
        *known = true;
        *shown = manifest;
    }
    template <typename Manifest>
    bool recall(const bool& known, const Manifest& shown, Manifest* manifest) {
        std::lock_guard<std::mutex> lock(checked_mutex_);
        if (known) *manifest = shown;
        return known;
    }

    static std::vector<std::string> lora_ids(const update::UniManifest& manifest) {
        std::vector<std::string> ids;
        for (const update::UniLora& lora : manifest.loras) ids.push_back(lora.id);
        return ids;
    }

    std::mutex checked_mutex_;
    bool translator_checked_ = false;
    update::TranslatorManifest translator_shown_;
    bool voice_checked_[3] = {};  // [VoicePart]
    update::VoiceManifest voice_shown_[3];
    static update::VoicePart voice_part(bool qwen) {
        return qwen ? update::VoicePart::kQwen : update::VoicePart::kSenseVoice;
    }
    // The voice sample's recording.
    std::mutex sample_mutex_;
    voice::SpeechDetector sample_detector_;
    std::atomic<int> sample_speech_{0};  // windows with speech
    VoiceRecorder sample_recorder_;      // after what its thread uses: it ends first
    bool uni_checked_[2] = {};  // [large]
    update::UniManifest uni_shown_[2];

    // Staging folders a crashed import left behind (our own, older than an hour).
    static void clean_old_staging(const fs::path& plugins) {
        std::error_code ec;
        for (fs::directory_iterator it(plugins, ec), end; !ec && it != end; it.increment(ec)) {
            const std::wstring name = it->path().filename().wstring();
            if (name.compare(0, 8, L".import-") != 0 || !it->is_directory(ec)) continue;
            const auto written = fs::last_write_time(it->path(), ec);
            if (!ec && fs::file_time_type::clock::now() - written > std::chrono::hours(1)) fs::remove_all(it->path(), ec);
        }
    }
};

RealServices g_services;

}  // namespace
}  // namespace models_page
}  // namespace settings
}  // namespace cxxime
