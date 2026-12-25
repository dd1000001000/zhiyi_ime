// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The real BasicServices (basic_services.h) of zhiyi-settings.exe: hotkey probes, the key boxes'
// keyboard hook, the keyboard layout, data/punctuation.json, the aux-code tables, Explorer, the
// clipboard, the experience logs and the updates (update.h). Installed when the program starts.

#include "basic_services.h"

#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include <windows.h>
#include <shellapi.h>

#include <cxxime/aux_code.h>
#include <cxxime/control_client.h>
#include <cxxime/data_path.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/diagnostic_log_path.h>
#include <cxxime/experience_log.h>
#include <cxxime/input_methods.h>
#include <cxxime/key_event.h>
#include <cxxime/lexicon_control.h>
#include <cxxime/mcp_control.h>
#include <cxxime/memory_control.h>
#include <cxxime/punctuation.h>
#include <cxxime/server_launcher.h>
#include <cxxime/update.h>
#include <cxxime/utf8_path.h>

#include "aux_code_data.h"
#include "dev_hooks.h"

namespace cxxime {
namespace settings {
namespace {

std::wstring wide(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

UpdateStatus status_of(update::Status status) {
    switch (status) {
    case update::Status::kOk: return UpdateStatus::kOk;
    case update::Status::kNotFound: return UpdateStatus::kNotFound;
    case update::Status::kInvalid: return UpdateStatus::kInvalid;
    case update::Status::kDisk: return UpdateStatus::kDisk;
    case update::Status::kCancelled: return UpdateStatus::kCancelled;
    case update::Status::kNetwork:
    default: return UpdateStatus::kNetwork;
    }
}

// ---- the key boxes' hook (as the old Win32 key box's capture_hook_proc): while a box captures and the
// settings window is in front, every key but the modifiers goes to the box first, before other
// programs' global hotkeys and input methods. Modifiers pass (the page shows them); a modifier let
// go with no other key since the first modifier went down is a tap. Keys that leave the window
// (Win, Alt+Tab, Alt+Esc, Ctrl+Esc) pass too.
struct Hook {
    HHOOK handle = nullptr;
    HWND window = nullptr;
    DWORD key_down = 0;           // a taken key, until its key-up
    std::uint32_t modifiers_seen = 0;
    bool other_key_seen = false;
    std::function<void(std::uint32_t, std::uint32_t)> on_key;
    std::function<void(std::uint32_t)> on_tap;
};
Hook g_hook;  // the window thread's (one box captures at a time)

constexpr UINT_PTR kHookTimer = 0x5A48;

bool async_down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

std::uint32_t modifier_bit(DWORD vk) {
    switch (vk) {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return kKeyModifierShift;
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return kKeyModifierControl;
    case VK_MENU: case VK_LMENU: case VK_RMENU: return kKeyModifierAlt;
    default: return 0;
    }
}

std::uint32_t generic_of(std::uint32_t bit) {
    return bit == kKeyModifierShift ? VK_SHIFT : bit == kKeyModifierControl ? VK_CONTROL : VK_MENU;
}

// The hook procedure must return at once: the results run from a timer of the window thread
// (a thread message would be lost in a modal loop; the window is the WebView2 host's).
struct Pending {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> keys;  // vk, modifiers
    std::vector<std::uint32_t> taps;
};
Pending g_pending;

void CALLBACK deliver(HWND window, UINT, UINT_PTR id, DWORD) {
    KillTimer(window, id);
    Pending pending;
    std::swap(pending, g_pending);
    // Copies: a result may stop the capture, which drops the hook's callbacks.
    const auto on_key = g_hook.on_key;
    const auto on_tap = g_hook.on_tap;
    for (const auto& key : pending.keys) {
        if (on_key && g_hook.window) on_key(key.first, key.second);
    }
    for (const std::uint32_t family : pending.taps) {
        if (on_tap && g_hook.window) on_tap(family);
    }
}

LRESULT CALLBACK hook_proc(int code, WPARAM wparam, LPARAM lparam) {
    if (code != HC_ACTION || !g_hook.window) return CallNextHookEx(nullptr, code, wparam, lparam);
    const auto* key = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lparam);
    const bool down = wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN;
    const DWORD vk = key->vkCode;
    const bool front = GetForegroundWindow() == g_hook.window;
    if (!down && vk == g_hook.key_down) {
        g_hook.key_down = 0;
        return 1;
    }
    if (const std::uint32_t bit = modifier_bit(vk)) {
        if (front) {
            if (down) {
                g_hook.modifiers_seen |= bit;
            } else {
                if (!g_hook.other_key_seen && g_hook.modifiers_seen == bit) {
                    g_pending.taps.push_back(generic_of(bit));
                    SetTimer(g_hook.window, kHookTimer, 0, deliver);
                }
                // Still held: the other modifiers (this one is going up).
                const bool any = (bit != kKeyModifierShift && async_down(VK_SHIFT)) ||
                                 (bit != kKeyModifierControl && async_down(VK_CONTROL)) ||
                                 (bit != kKeyModifierAlt && async_down(VK_MENU));
                if (!any) {
                    g_hook.modifiers_seen = 0;
                    g_hook.other_key_seen = false;
                }
            }
        }
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }
    const bool alt = async_down(VK_MENU);
    const bool leaves_window = vk == VK_LWIN || vk == VK_RWIN || async_down(VK_LWIN) || async_down(VK_RWIN) ||
                               (alt && (vk == VK_TAB || vk == VK_ESCAPE)) ||
                               (async_down(VK_CONTROL) && vk == VK_ESCAPE && !alt);
    if (!down || leaves_window || !front) return CallNextHookEx(nullptr, code, wparam, lparam);
    g_hook.other_key_seen = true;
    if (vk != g_hook.key_down) {  // not an auto-repeat
        std::uint32_t modifiers = 0;
        if (async_down(VK_SHIFT)) modifiers |= kKeyModifierShift;
        if (async_down(VK_CONTROL)) modifiers |= kKeyModifierControl;
        if (alt) modifiers |= kKeyModifierAlt;
        g_hook.key_down = vk;
        g_pending.keys.emplace_back(vk, modifiers);
        SetTimer(g_hook.window, kHookTimer, 0, deliver);
    }
    return 1;
}

class RealBasicServices final : public BasicServices {
public:
    void run_worker(std::function<void()> task) override { std::thread(std::move(task)).detach(); }

    bool hotkey_taken_by_other_program(const KeyboardShortcut& shortcut) override {
        return taken_by_other_program(shortcut);
    }
    SystemHotkey system_ime_hotkey(const KeyboardShortcut& shortcut) override {
        return settings::system_ime_hotkey(shortcut);
    }

    bool start_key_hook(void* window, std::function<void(std::uint32_t, std::uint32_t)> on_key,
                        std::function<void(std::uint32_t)> on_tap) override {
        stop_key_hook();
        if (!window) return false;
        g_hook.window = static_cast<HWND>(window);
        g_hook.on_key = std::move(on_key);
        g_hook.on_tap = std::move(on_tap);
        g_hook.handle = SetWindowsHookExW(WH_KEYBOARD_LL, hook_proc, GetModuleHandleW(nullptr), 0);
        if (!g_hook.handle) {
            g_hook = Hook{};
            return false;
        }
        return true;
    }
    void stop_key_hook() override {
        if (g_hook.handle) UnhookWindowsHookEx(g_hook.handle);
        if (g_hook.window) KillTimer(g_hook.window, kHookTimer);
        g_pending = Pending{};
        g_hook = Hook{};  // deliver() calls copies of the callbacks
    }

    wchar_t typed_character(unsigned int vk) override {
        const UINT mapped = MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, GetKeyboardLayout(0));
        if (mapped & 0x80000000u) return 0;  // a dead key
        return static_cast<wchar_t>(mapped & 0xFFFF);
    }

    PunctMapping punctuation_defaults() override {
        const std::shared_ptr<PunctMapping> table = load_punctuation_file(data_path("punctuation.json"));
        return table ? *table : PunctMapping{};
    }

    bool traditional_ready() override {
        DictionaryManifest manifest;
        return load_dictionary_manifest(dictionary_manifest_default_path(), manifest) && hant_ready(manifest);
    }

    AuxUserTables aux_user_tables() override {
        const aux_data::UserTables tables = aux_data::read_user_tables(aux_code_directory());
        AuxUserTables out;
        out.present = tables.present;
        out.chars = tables.chars;
        out.skipped = tables.skipped;
        out.problems = tables.problems;
        return out;
    }

    bool open_folder(void* window, Folder folder) override {
        std::wstring directory;
        if (folder == Folder::kLogs) {
            directory = diagnostic_log_directory();  // created when missing
        } else {
            directory = wide(aux_code_directory());
            if (!directory.empty()) CreateDirectoryW(directory.c_str(), nullptr);  // may not exist yet
        }
        if (directory.empty() || GetFileAttributesW(directory.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
        const HINSTANCE result =
            ShellExecuteW(static_cast<HWND>(window), L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return reinterpret_cast<INT_PTR>(result) > 32;
    }

    bool copy_text(void* window, const std::string& text) override {
        const std::wstring value = wide(text);
        const std::size_t bytes = (value.size() + 1) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!memory) return false;
        void* destination = GlobalLock(memory);
        if (!destination) {
            GlobalFree(memory);
            return false;
        }
        memcpy(destination, value.c_str(), bytes);
        GlobalUnlock(memory);
        if (!OpenClipboard(static_cast<HWND>(window))) {
            GlobalFree(memory);
            return false;
        }
        const bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
        CloseClipboard();
        if (!copied) GlobalFree(memory);
        return copied;
    }

    // The install folder holds one folder per version, this program in one of them; zhiyi-mcp.exe is in
    // the install folder itself, so its path stays the same after an update.
    std::string mcp_program() override {
        wchar_t path[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (length == 0 || length >= MAX_PATH) return {};
        const std::filesystem::path install_folder = std::filesystem::path(path).parent_path().parent_path();
        return wide_to_utf8_path((install_folder / L"zhiyi-mcp.exe").wstring());
    }

    bool mcp_history(const std::string& request, std::string* answer) override {
        return send_mcp_request(request, answer, CONTROL_TIMEOUT_MS) == McpAnswer::kAnswered;
    }
    bool memory_request(const std::string& request, std::string* answer) override { return send_memory_request(request, answer); }

    bool delete_logs() override { return ExperienceLog::delete_all_logs(); }

    bool clear_profile_stats() override {
        // zhiyi-server writes the file from its memory: it must forget the counts itself.
        if (HANDLE server = OpenMutexW(SYNCHRONIZE, FALSE, kServerInstanceMutex)) {
            CloseHandle(server);
            LexiconControlResult result;
            return LexiconControlClient().clear_profile_stats(&result);
        }
        const std::wstring path = utf8_to_wide_path(user_data_path("profile_stats.json"));
        return DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
    }

    UpdateInfo check_update(const std::string& current_version) override {
        const update::CheckResult result = update::check_latest(current_version);
        UpdateInfo info;
        info.status = status_of(result.status);
        info.newer = result.newer;
        info.version = result.manifest.version;
        info.published = result.manifest.published;
        info.size = result.manifest.size;
        info.notes = result.manifest.notes;
        if (result.status == update::Status::kOk && result.newer) {
            std::lock_guard<std::mutex> lock(mutex_);
            manifest_ = result.manifest;
        }
        return info;
    }

    UpdateStatus download_update(const std::function<void(std::uint64_t, std::uint64_t)>& progress,
                                 const std::atomic<bool>* cancel, std::wstring* path) override {
        update::Manifest manifest;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            manifest = manifest_;
        }
        if (manifest.version.empty()) return UpdateStatus::kInvalid;
        // Test mode: no installer download unless ZHIYI_SETTINGS_TEST_NET=1 (dev_hooks.h).
        if (dev_hooks().test_mode && !dev_hooks().test_network) return UpdateStatus::kCancelled;
        return status_of(update::download_installer(manifest, update::download_directory(), progress, cancel, path));
    }

    bool launch_installer(const std::wstring& path, void* window, unsigned long* error) override {
        std::string sha256;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            sha256 = manifest_.sha256;
        }
        DWORD code = ERROR_SUCCESS;
        const bool ok = update::launch_installer(path, sha256, static_cast<HWND>(window), &code);
        if (error) *error = code;
        return ok;
    }

    UpdateRecord read_update_record() override {
        const update::State state = update::read_state();
        return {state.skipped_version, state.pending_version};
    }
    void write_update_record(const UpdateRecord& record) override {
        update::State state;
        state.skipped_version = record.skipped_version;
        state.pending_version = record.pending_version;
        update::write_state(state);
    }
    void clean_update_downloads(bool all, const std::string& current_version) override {
        if (all) {
            update::clean_downloads(update::download_directory());
        } else {
            update::clean_installed_downloads(update::download_directory(), current_version);
        }
    }

private:
    std::mutex mutex_;
    update::Manifest manifest_;  // of the last check that found a newer version
};

// Installed before main(): zhiyi-settings.exe always has the real services.
const bool kInstalled = [] {
    set_basic_services(std::make_shared<RealBasicServices>());
    return true;
}();

}  // namespace
}  // namespace settings
}  // namespace cxxime
