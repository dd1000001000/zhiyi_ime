// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the WebView2 pages of the basic group (web_api_basic.cc: fuzzy, keys, advanced, privacy,
// update, about) need from Windows, the disk and the network, behind one interface, so the
// handlers are tested without a window, a hotkey, a download or UAC
// (test/settings/web_api_basic_test.cc installs a fake one).
//
// The real services are basic_services.cc; it is part of zhiyi-settings.exe only and installs
// itself when the program starts (a static object there). Without it (a test that does not install
// any) every call is the "nothing there" answer of NullBasicServices.

#ifndef CXXIME_SETTINGS_BASIC_SERVICES_H_
#define CXXIME_SETTINGS_BASIC_SERVICES_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <cxxime/keyboard_shortcut.h>
#include <cxxime/punct_types.h>
#include <cxxime/scheme_package.h>

#include "hotkey_check.h"

namespace cxxime {
namespace settings {

// update.h's results, without update.h's functions (the handlers do not link the update library).
enum class UpdateStatus { kOk, kNotFound, kNetwork, kInvalid, kDisk, kCancelled };

struct UpdateInfo {
    UpdateStatus status = UpdateStatus::kNetwork;
    bool newer = false;
    std::string version;
    std::string published;
    std::uint64_t size = 0;
    std::map<std::string, std::string> notes;  // UI language -> release notes
};

// update::State: what the last update did and which version the reminder skips.
struct UpdateRecord {
    std::string skipped_version;
    std::string pending_version;
};

class BasicServices {
public:
    virtual ~BasicServices() = default;

    // ---- Threads: runs `task` off the window thread (a detached thread); a test runs it at once.
    virtual void run_worker(std::function<void()> task) { task(); }

    // ---- Keys (hotkey_check.h): checked on this machine, each time the page asks.
    virtual bool hotkey_taken_by_other_program(const KeyboardShortcut&) { return false; }
    virtual SystemHotkey system_ime_hotkey(const KeyboardShortcut&) { return SystemHotkey::kNone; }
    // While a key box captures: a low-level keyboard hook takes the keys before other programs'
    // global hotkeys and input methods (as the old Win32 key box did). `on_key(vk, modifiers)`
    // gets every key but the modifiers, on the window thread; `on_tap(family vk)` a modifier
    // pressed and let go alone. False: no hook (the page reads the keys itself).
    virtual bool start_key_hook(void* window, std::function<void(std::uint32_t vk, std::uint32_t modifiers)> on_key,
                                std::function<void(std::uint32_t family)> on_tap) {
        (void)window;
        (void)on_key;
        (void)on_tap;
        return false;
    }
    virtual void stop_key_hook() {}

    // ---- Advanced
    // What a key types on the current keyboard layout (0: nothing / a dead key).
    virtual wchar_t typed_character(unsigned int vk) { (void)vk; return 0; }
    // data/punctuation.json (an empty table when it cannot be read).
    virtual PunctMapping punctuation_defaults() { return {}; }
    // Traditional Chinese's data is installed (hant_ready of the dictionary manifest): its own
    // punctuation table is shown (#62).
    virtual bool traditional_ready() { return false; }
    // The user's aux-code tables (aux_code_data.h read_user_tables of aux_code_directory()).
    struct AuxUserTables {
        bool present = false;
        std::size_t chars = 0;
        std::size_t skipped = 0;
        std::vector<SchemeIssue> problems;
    };
    virtual AuxUserTables aux_user_tables() { return {}; }

    // ---- Folders, links, clipboard (never called in test mode: they would show on the user's
    // screen or change the user's clipboard).
    enum class Folder { kLogs, kAuxCode };
    virtual bool open_folder(void* window, Folder folder) { (void)window; (void)folder; return false; }
    virtual bool copy_text(void* window, const std::string& text) { (void)window; (void)text; return false; }

    // ---- Playground: zhiyi-mcp.exe, and a "history" request to zhiyi-server (mcp_control.h; blocks: run it
    // with run_worker; the server is not started for it).
    virtual std::string mcp_program() { return {}; }
    virtual bool mcp_history(const std::string& request, std::string* answer) { (void)request; (void)answer; return false; }
    // A request about the notes of 记忆 to zhiyi-server (memory_control.h); as mcp_history.
    virtual bool memory_request(const std::string& request, std::string* answer) { (void)request; (void)answer; return false; }

    // ---- Privacy: every log of both tiers and the diagnostic log (ExperienceLog::delete_all_logs). False
    // when something stays.
    virtual bool delete_logs() { return true; }
    // The Profile page's counts (issue #78, profile_stats.h): zhiyi-server clears them; with no
    // server running the file is deleted here. False when it stays.
    virtual bool clear_profile_stats() { return true; }

    // ---- Updates (update.h). check and download block: run them with run_worker.
    virtual UpdateInfo check_update(const std::string& current_version) {
        (void)current_version;
        return {};
    }
    // The installer of the last check_update() that found a newer version.
    virtual UpdateStatus download_update(const std::function<void(std::uint64_t done, std::uint64_t total)>& progress,
                                         const std::atomic<bool>* cancel, std::wstring* path) {
        (void)progress;
        (void)cancel;
        (void)path;
        return UpdateStatus::kNetwork;
    }
    // update::launch_installer: checks the file again and starts it elevated (UAC, native).
    // ERROR_CANCELLED (1223) in *error when the user declined.
    virtual bool launch_installer(const std::wstring& path, void* window, unsigned long* error) {
        (void)path;
        (void)window;
        if (error) *error = 0;
        return false;
    }
    virtual UpdateRecord read_update_record() { return {}; }
    virtual void write_update_record(const UpdateRecord& record) { (void)record; }
    // update::clean_downloads (all = true) or clean_installed_downloads of `current_version`.
    virtual void clean_update_downloads(bool all, const std::string& current_version) {
        (void)all;
        (void)current_version;
    }
};

// The services in use: the ones installed last, else NullBasicServices (BasicServices' defaults).
std::shared_ptr<BasicServices> basic_services();
void set_basic_services(std::shared_ptr<BasicServices> services);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_BASIC_SERVICES_H_
