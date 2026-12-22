// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The real DataServices (data_services.h) of the settings program (backup, the data folder, the Learning
// page's packs and translation targets), and the one of test mode. Registered
// as the factory when this file is part of the program (it is not in the tests).

#include "data_services.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

#include <shellapi.h>
#include <shlobj.h>

#include <json.hpp>

#include <cxxime/data_path.h>
#include <cxxime/glossary.h>
#include <cxxime/lexicon_control.h>
#include <cxxime/server_launcher.h>
#include <cxxime/user_backup.h>
#include <cxxime/user_backup_control.h>
#include <cxxime/user_dict.h>
#include <cxxime/version.h>

#include "dictionary_page.h"
#include "learning_page.h"
#include "models_util.h"
#include "plugin_host.h"
#include "plugin_manifest.h"
#include "settings_service.h"
#include "web_api.h"

namespace cxxime {
namespace settings {
namespace {

namespace fs = std::filesystem;
using dictionary::utf8_of;
using dictionary::wide_of;

constexpr int kBackupTimeoutMs = 60000;  // a large user lexicon takes a while to merge
constexpr int kServerStopWaitMs = 30000;

std::wstring with_slash(std::wstring path) {
    if (!path.empty() && path.back() != L'\\') path += L'\\';
    return path;
}

bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool server_running() {
    HANDLE instance = OpenMutexW(SYNCHRONIZE, FALSE, kServerInstanceMutex);
    if (!instance) return false;
    CloseHandle(instance);
    return true;
}

// The translation plugin whose languages the Learning page offers: the chosen one, else the one kept while
// translation is switched off (plugins.translate_paused, 2026-12-10: switching it on again must not find the
// target language cleared). Its targets for `source`; false without one, or when its sources lack `source`.
bool plugin_translate_targets(const Config& config, const std::string& source, std::vector<std::string>* targets) {
    std::string id = models::shown_plugins(config.plugins).translate;
    if (id.empty()) id = config.plugins.translate_paused;
    if (id.empty()) return false;
    plugin::Manifest manifest;
    std::string error;
    if (!plugin::load_manifest(plugin::HostOptions::for_user().plugins_dir, id, &manifest, &error) ||
        !manifest.translate) {
        return false;
    }
    const std::vector<std::string>& sources = manifest.translate_options.sources;
    if (std::find(sources.begin(), sources.end(), source) == sources.end()) return false;
    if (targets) *targets = manifest.translate_options.targets;
    return true;
}

// Asks zhiyi-server to exit (it saves its data first) and waits until it has.
bool stop_server() {
    for (HWND window = nullptr; (window = FindWindowExW(nullptr, window, L"ZhiyiIMEServerClass", nullptr)) != nullptr;) {
        PostMessageW(window, WM_CLOSE, 0, 0);
    }
    for (int waited = 0; waited < kServerStopWaitMs; waited += 100) {
        if (!server_running()) return true;
        Sleep(100);
    }
    return false;
}

class RealDataServices : public DataServices {
public:
    bool available() const override { return true; }
    void run_async(std::function<void()> work) override { std::thread(std::move(work)).detach(); }

    bool ensure_server() override { return start_server_and_wait(); }
    bool clear_learning() override {
        LexiconControlClient client;
        LexiconControlResult result;
        return client.clear_preferences(UserDictKind::PINYIN, &result) &&
               client.clear_preferences(UserDictKind::WUBI, &result);
    }

    // %USERPROFILE%\zhiyi\backup-state.json: the folder the last export went to.
    std::wstring last_backup_folder() override {
        std::ifstream file(fs::path(wide_of(user_data_path("backup-state.json"))));
        const nlohmann::json state = nlohmann::json::parse(file, nullptr, false);
        if (state.is_object() && state.contains("folder") && state["folder"].is_string()) {
            const std::wstring folder = wide_of(state["folder"].get<std::string>());
            const DWORD attributes = GetFileAttributesW(folder.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) return folder;
        }
        PWSTR documents = nullptr;
        std::wstring folder;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) folder = documents;
        CoTaskMemFree(documents);
        return folder;
    }
    void remember_backup_folder(const std::wstring& folder) override {
        const nlohmann::json state = {{"folder", utf8_of(folder)}};
        std::ofstream file(fs::path(wide_of(user_data_path("backup-state.json"))), std::ios::binary | std::ios::trunc);
        file << state.dump(2) << "\n";
    }
    std::wstring new_backup_path(const std::wstring& folder, const std::wstring& prefix) override {
        SYSTEMTIME now = {};
        GetLocalTime(&now);
        return dictionary::backup_file_path(folder, prefix, now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
                                            [](const std::wstring& path) { return exists(path); });
    }
    ExportResult export_backup(const std::wstring& path, bool with_plugins) override {
        const std::uint32_t components =
            with_plugins ? kPortableUserBackupComponents
                         : kPortableUserBackupComponents &
                               ~user_backup_component_flag(UserBackupComponent::kPlugins);
        UserBackupControlResult result;
        ExportResult out;
        out.succeeded =
            UserBackupControlClient(kBackupTimeoutMs).export_backup(utf8_of(path), components, &result) &&
            result.succeeded;
        out.error_code = result.error_code;
        out.problems = std::move(result.problems);
        return out;
    }
    std::uint64_t plugins_size() override {
        std::uint64_t size = 0;
        std::error_code error;
        fs::recursive_directory_iterator it(fs::path(wide_of(user_data_path("plugins"))), error), end;
        for (; !error && it != end; it.increment(error)) {
            if (it->is_regular_file(error)) size += it->file_size(error);
        }
        return size;
    }
    BackupSummary inspect_backup(const std::wstring& path) override {
        UserBackupControlResult result;
        BackupSummary summary;
        summary.ok = UserBackupControlClient(kBackupTimeoutMs).inspect(utf8_of(path), &result) && result.succeeded;
        summary.app_version = result.summary.app_version;
        summary.created_at_utc = result.summary.created_at_utc;
        summary.total_size = result.summary.total_size;
        return summary;
    }
    ImportResult import_backup(const std::wstring& path) override {
        UserBackupControlResult result;
        ImportResult out;
        out.sent = UserBackupControlClient(kBackupTimeoutMs)
                       .import_backup(utf8_of(path), kPortableUserBackupComponents, &result);
        out.succeeded = result.succeeded;
        out.error_code = result.error_code;
        out.skipped = result.skipped_count;
        out.problems = std::move(result.problems);
        out.plugins = (result.summary.components & user_backup_component_flag(UserBackupComponent::kPlugins)) != 0;
        return out;
    }
    bool reveal_file(const std::wstring& path) override {
        if (!exists(path)) return false;  // never a path Explorer would complain about on the user's screen
        const std::wstring arguments = L"/select,\"" + path + L"\"";
        return reinterpret_cast<INT_PTR>(
                   ShellExecuteW(nullptr, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL)) > 32;
    }

    std::wstring chosen_folder() override { return wide_of(chosen_data_folder()); }
    bool chosen_folder_unavailable() override { return chosen_data_folder_unavailable(); }
    bool set_chosen_folder(const std::wstring& folder) override { return set_chosen_data_folder(utf8_of(folder)); }
    std::wstring user_dir() override { return with_slash(wide_of(user_data_dir())); }
    std::wstring default_user_dir() override { return with_slash(wide_of(default_user_data_dir())); }
    DataPlaces current_places() override {
        return {with_slash(wide_of(user_data_dir())), with_slash(wide_of(local_data_dir()))};
    }
    DataPlaces places_for(const std::wstring& folder) override {
        if (folder.empty()) {
            return {with_slash(wide_of(default_user_data_dir())), with_slash(wide_of(default_local_data_dir()))};
        }
        const std::wstring user = with_slash(folder) + L"zhiyi\\";
        return {user, user + L"local\\"};
    }
    std::wstring full_path(const std::wstring& path) override {
        wchar_t buffer[MAX_PATH * 2] = {};
        const DWORD n = GetFullPathNameW(path.c_str(), static_cast<DWORD>(std::size(buffer)), buffer, nullptr);
        return n > 0 && n < std::size(buffer) ? std::wstring(buffer, n) : path;
    }
    // The installed program (C:\Program Files\ZhiyiIME\<version>\ -> its base folder).
    std::wstring install_base() override {
        wchar_t buffer[MAX_PATH * 2] = {};
        const DWORD n = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
        return with_slash(fs::path(std::wstring(buffer, n)).parent_path().parent_path().wstring());
    }
    std::wstring windows_dir() override {
        wchar_t buffer[MAX_PATH] = {};
        GetWindowsDirectoryW(buffer, MAX_PATH);
        return with_slash(buffer);
    }
    bool probe_writable(const std::wstring& user) override {
        std::error_code error;
        fs::create_directories(user, error);
        const std::wstring probe = user + L".zhiyi-write-test";
        HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            RemoveDirectoryW(user.c_str());
            return false;
        }
        CloseHandle(file);
        return true;
    }
    bool has_zhiyi_data(const std::wstring& user) override {
        for (const wchar_t* name : {L"default.json", L"learning_pinyin.tsv", L"user_pinyin.tsv", L"learning_english.json"}) {
            if (exists(user + name)) return true;
        }
        return false;
    }
    std::uint64_t data_bytes(const DataPlaces& from) override {
        return dictionary::data_bytes_without_browser(from);  // the open window's browser profile stays
    }
    bool free_bytes(const std::wstring& dir, std::uint64_t* free) override {
        ULARGE_INTEGER value = {};
        if (!GetDiskFreeSpaceExW(dir.c_str(), &value, nullptr, nullptr)) return false;
        *free = value.QuadPart;
        return true;
    }
    MoveOutcome move_data(const DataPlaces& from, const DataPlaces& to, const std::wstring& folder, bool use_existing,
                          const std::function<void(std::uint64_t)>& progress) override {
        MoveOutcome outcome;
        // Held until the server may load again (it waits for it at start).
        HANDLE moving = CreateMutexW(nullptr, TRUE, kDataMoveMutex);
        if (!stop_server()) {
            outcome.server_busy = true;
        } else {
            const DataMoveResult result = dictionary::move_data_without_browser(
                from, to, use_existing, [&] { return set_chosen_data_folder(utf8_of(folder)); }, progress);
            outcome.ok = result.ok;
            outcome.left = result.left;
        }
        if (moving) {
            ReleaseMutex(moving);
            CloseHandle(moving);
        }
        start_server_on_demand();
        return outcome;
    }

    void seed_builtin_packs() override { settings::seed_builtin_packs(); }
    InstalledPack installed_pack(const std::string& source, const std::string& target) override {
        return settings::installed_pack(source, target);
    }
    std::uint32_t builtin_pack_version(const std::string& source, const std::string& target) override {
        return settings::builtin_pack_version(source, target);
    }
    bool restore_builtin_pack(const std::string& source, const std::string& target) override {
        return settings::restore_builtin_pack(source, target);
    }
    bool remove_pack(const std::string& source, const std::string& target) override {
        return settings::remove_pack(source, target);
    }
    update::GlossaryCheckResult check_packs() override { return update::check_glossaries(); }
    update::Status download_pack(const update::GlossaryPack& pack, const std::wstring& path,
                                 const update::Progress& progress, const std::atomic<bool>* cancel) override {
        return update::download_glossary(pack, path, progress, cancel);
    }
    std::wstring pack_download_path(const std::string& id) override {
        return wide_of(glossary_directory() + "\\" + id + ".gloss.download");
    }
    bool install_pack(const std::wstring& downloaded, const std::string& source, const std::string& target) override {
        return settings::install_pack(downloaded, source, target);
    }
    update::Status open_offline_package(const std::wstring& path, update::OfflinePackage* package) override {
        return update::open_offline_package(path, package);
    }
    update::Status extract_offline_file(const update::OfflinePackage& package, const update::GlossaryPack& pack,
                                        const std::wstring& path) override {
        return update::extract_offline_file(package, pack.file, pack.size, pack.sha256, path, {}, nullptr);
    }
    bool translate_targets(const Config& config, const std::string& source, std::vector<std::string>* targets) override {
        return plugin_translate_targets(config, source, targets);
    }
    // Opened for the lines and closed again: an open pack could not be replaced or removed.
    std::vector<std::string> preview_glosses(const std::string& source, const std::string& target) override {
        std::vector<std::string> out;
        Glossary glossary;
        if (!glossary.open(glossary_pack_path(source, target))) return out;
        for (const learning::PreviewSample& sample : learning::preview_samples(source)) {
            out.push_back(learning::sense_line(glossary.lookup(sample.key, sample.syllables)));
        }
        glossary.close();
        return out;
    }
    std::string app_version() override { return CXXIME_VERSION_STRING; }
};

// Test mode (dev/settings_web/cdp.py): never the user's zhiyi-server, registry value or server windows.
// The server's answers are made up, the data folder choice lives in memory, files move inside the sandbox.
class TestDataServices final : public RealDataServices {
public:
    bool ensure_server() override { return true; }
    bool clear_learning() override { return true; }
    ExportResult export_backup(const std::wstring& path, bool) override {
        std::ofstream file(fs::path(path), std::ios::binary | std::ios::trunc);
        file << "zhiyi settings test-mode backup\n";
        ExportResult result;
        result.succeeded = static_cast<bool>(file);
        return result;
    }
    BackupSummary inspect_backup(const std::wstring& path) override {
        BackupSummary summary;
        WIN32_FILE_ATTRIBUTE_DATA data = {};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return summary;
        summary.total_size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        summary.ok = summary.total_size > 0;
        summary.app_version = CXXIME_VERSION_STRING;
        summary.created_at_utc = "2026-12-09T15:30:00Z";
        return summary;
    }
    ImportResult import_backup(const std::wstring&) override {
        ImportResult result;
        result.sent = result.succeeded = true;
        return result;
    }
    bool reveal_file(const std::wstring& path) override { return exists(path); }  // no Explorer window

    std::wstring chosen_folder() override {
        std::lock_guard<std::mutex> lock(mutex_);
        return chosen_;
    }
    bool chosen_folder_unavailable() override { return false; }
    bool set_chosen_folder(const std::wstring& folder) override {
        std::lock_guard<std::mutex> lock(mutex_);
        chosen_ = folder;
        return true;
    }
    std::wstring user_dir() override { return current_places().user; }
    std::wstring default_user_dir() override { return start_places().user; }
    DataPlaces current_places() override {
        const std::wstring chosen = chosen_folder();
        return chosen.empty() ? start_places() : places_for(chosen);
    }
    DataPlaces places_for(const std::wstring& folder) override {
        return folder.empty() ? start_places() : RealDataServices::places_for(folder);
    }
    MoveOutcome move_data(const DataPlaces& from, const DataPlaces& to, const std::wstring& folder, bool use_existing,
                          const std::function<void(std::uint64_t)>& progress) override {
        const DataMoveResult result = dictionary::move_data_without_browser(
            from, to, use_existing,
            [&] { return set_chosen_folder(folder); },
            progress);
        MoveOutcome outcome;
        outcome.ok = result.ok;
        outcome.left = result.left;
        return outcome;
    }

private:
    // The sandbox's user folder (the window sets it before the page asks: web_host.cc set_user_data_dir).
    DataPlaces start_places() {
        if (start_.user.empty()) start_ = {with_slash(wide_of(user_data_dir())), with_slash(wide_of(local_data_dir()))};
        return start_;
    }
    std::mutex mutex_;
    std::wstring chosen_;
    DataPlaces start_;  // set on the window thread before any move
};

const bool registered = [] {
    set_data_services_factory([](WebApiHost& host) -> std::shared_ptr<DataServices> {
        if (host.test_mode()) return std::make_shared<TestDataServices>();
        return std::make_shared<RealDataServices>();
    });
    return true;
}();

}  // namespace
}  // namespace settings
}  // namespace cxxime
