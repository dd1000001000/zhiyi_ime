// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the Dictionary and Learning pages of the WebView2 window (web_api_data.cc) need from the computer:
// zhiyi-server's pipes (clear learning, backup export / inspect / import), the data folder (registry,
// copying, stopping and starting the server), the language packs (installed ones, the signed manifest,
// downloads, offline packages) and worker threads. Kept behind this interface so the pages' flows are
// tested without a server, a network or a registry (test/settings/data_pages_test.cc).
//
// The base class is the "nothing available" one (every operation fails); data_services.cc has the real
// one, plus the one for the test mode of dev/settings_web/cdp.py (WebApiHost::test_mode()): the user's real
// zhiyi-server, registry value and server windows are never touched there — the server's answers are
// simulated, the data folder choice is kept in memory, files are copied inside the sandbox only. Downloads
// are real (into the sandbox's user folder).

#ifndef CXXIME_SETTINGS_DATA_SERVICES_H_
#define CXXIME_SETTINGS_DATA_SERVICES_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/update.h>
#include <cxxime/user_backup_control.h>

#include "data_move.h"
#include "glossary_packs.h"

namespace cxxime {
namespace settings {

class WebApiHost;

class DataServices {
public:
    virtual ~DataServices() = default;
    virtual bool available() const { return false; }  // false: the base class (tests without services)

    // ---- Threads: `work` off the window thread (it blocks: pipes, network, copying).
    virtual void run_async(std::function<void()> work) { work(); }

    // ---- zhiyi-server (blocking; call from run_async)
    virtual bool ensure_server() { return false; }  // started when not listening, waits up to 15 s
    virtual bool clear_learning() { return false; }  // pinyin and wubi preferences

    // ---- Backup (editor_backup.cc)
    virtual std::wstring last_backup_folder() { return {}; }  // backup-state.json, else Documents
    virtual void remember_backup_folder(const std::wstring& folder) { (void)folder; }
    virtual std::wstring new_backup_path(const std::wstring& folder, const std::wstring& prefix) {
        (void)folder;
        (void)prefix;
        return {};
    }
    struct ExportResult {
        bool succeeded = false;
        std::uint32_t error_code = 0;
        UserBackupProblems problems;  // what is not in the backup, by reason
    };
    // Everything that moves to another computer; the model plugins only `with_plugins`.
    virtual ExportResult export_backup(const std::wstring& path, bool with_plugins) {
        (void)path;
        (void)with_plugins;
        return {};
    }
    // The bytes of the model plugins the user installed (asked about before a large export).
    virtual std::uint64_t plugins_size() { return 0; }
    struct BackupSummary {
        bool ok = false;
        std::string app_version;
        std::string created_at_utc;
        std::uint64_t total_size = 0;
    };
    virtual BackupSummary inspect_backup(const std::wstring& path) {
        (void)path;
        return {};
    }
    struct ImportResult {
        bool sent = false;
        bool succeeded = false;
        std::uint32_t error_code = 0;
        std::uint64_t skipped = 0;  // items this computer already had (kept)
        bool plugins = false;       // the backup brought model plugins (to be allowed here again)
        UserBackupProblems problems;  // what did not come in, by reason
    };
    virtual ImportResult import_backup(const std::wstring& path) {
        (void)path;
        return {};
    }
    virtual bool reveal_file(const std::wstring& path) {  // explorer /select
        (void)path;
        return false;
    }

    // ---- The data folder (editor_data_folder.cc, data_path.h)
    virtual std::wstring chosen_folder() { return {}; }
    virtual bool chosen_folder_unavailable() { return false; }
    virtual bool set_chosen_folder(const std::wstring& folder) {
        (void)folder;
        return false;
    }
    virtual std::wstring user_dir() { return {}; }          // where the data is now (ends in '\')
    virtual std::wstring default_user_dir() { return {}; }  // the default place, whatever is chosen
    virtual DataPlaces current_places() { return {}; }
    virtual DataPlaces places_for(const std::wstring& folder) {  // "" = the default places
        (void)folder;
        return {};
    }
    virtual std::wstring full_path(const std::wstring& path) { return path; }
    virtual std::wstring install_base() { return {}; }
    virtual std::wstring windows_dir() { return {}; }
    virtual bool probe_writable(const std::wstring& user_dir) {  // creates it; false: cannot write there
        (void)user_dir;
        return false;
    }
    virtual bool has_zhiyi_data(const std::wstring& user_dir) {
        (void)user_dir;
        return false;
    }
    virtual std::uint64_t data_bytes(const DataPlaces& from) {  // of what a move takes along
        (void)from;
        return 0;
    }
    virtual bool free_bytes(const std::wstring& dir, std::uint64_t* free) {
        (void)dir;
        (void)free;
        return false;
    }
    struct MoveOutcome {
        bool ok = false;
        bool server_busy = false;  // the server did not stop within 30 s: nothing moved
        std::uint64_t left = 0;    // old files that could not be deleted
        std::vector<std::wstring> other;  // the old folders that hold something not Zhiyi's
    };
    // Stops the server (holding kDataMoveMutex), copies, records `folder`, deletes the old copies and starts
    // the server again (blocking). `progress(copied bytes)`.
    virtual MoveOutcome move_data(const DataPlaces& from, const DataPlaces& to, const std::wstring& folder,
                                  bool use_existing, const std::function<void(std::uint64_t)>& progress) {
        (void)from;
        (void)to;
        (void)folder;
        (void)use_existing;
        (void)progress;
        return {};
    }

    // ---- Language packs (glossary_packs.h, update.h)
    virtual void seed_builtin_packs() {}
    virtual InstalledPack installed_pack(const std::string& source, const std::string& target) {
        (void)source;
        (void)target;
        return {};
    }
    virtual std::uint32_t builtin_pack_version(const std::string& source, const std::string& target) {
        (void)source;
        (void)target;
        return 0;
    }
    virtual bool restore_builtin_pack(const std::string& source, const std::string& target) {
        (void)source;
        (void)target;
        return false;
    }
    virtual bool remove_pack(const std::string& source, const std::string& target) {
        (void)source;
        (void)target;
        return false;
    }
    virtual update::GlossaryCheckResult check_packs() { return {}; }  // blocking (network)
    virtual update::Status download_pack(const update::GlossaryPack& pack, const std::wstring& path,
                                         const update::Progress& progress, const std::atomic<bool>* cancel) {
        (void)pack;
        (void)path;
        (void)progress;
        (void)cancel;
        return update::Status::kNetwork;
    }
    virtual std::wstring pack_download_path(const std::string& id) {
        (void)id;
        return {};
    }
    virtual bool install_pack(const std::wstring& downloaded, const std::string& source, const std::string& target) {
        (void)downloaded;
        (void)source;
        (void)target;
        return false;
    }
    virtual update::Status open_offline_package(const std::wstring& path, update::OfflinePackage* package) {
        (void)path;
        (void)package;
        return update::Status::kInvalid;
    }
    virtual update::Status extract_offline_file(const update::OfflinePackage& package, const update::GlossaryPack& pack,
                                                const std::wstring& path) {
        (void)package;
        (void)pack;
        (void)path;
        return update::Status::kInvalid;
    }
    // The chosen translation plugin's targets for `source` (data_services.cc plugin_translate_targets).
    virtual bool translate_targets(const Config& config, const std::string& source, std::vector<std::string>* targets) {
        (void)config;
        (void)source;
        (void)targets;
        return false;
    }
    // The translations of the preview's samples (learning_page.h preview_samples) in the pack; "" each without.
    virtual std::vector<std::string> preview_glosses(const std::string& source, const std::string& target) {
        (void)source;
        (void)target;
        return {};
    }
    virtual std::string app_version() { return "0.0.0"; }
};

// The services the window uses: the factory's (data_services.cc registers the real one; tests their fake),
// else the base class.
using DataServicesFactory = std::function<std::shared_ptr<DataServices>(WebApiHost& host)>;
void set_data_services_factory(DataServicesFactory factory);
std::shared_ptr<DataServices> make_data_services(WebApiHost& host);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_DATA_SERVICES_H_
