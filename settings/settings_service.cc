// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "settings_service.h"

#include <windows.h>

#include <cxxime/control_client.h>
#include <cxxime/data_path.h>
#include <cxxime/keyboard_shortcut.h>
#include <cxxime/pipe_names.h>
#include <cxxime/problem_log.h>
#include <cxxime/server_launcher.h>

namespace cxxime {
namespace settings {
namespace {

// The server rebuilds the engine and registers the shortcuts before it answers a save: slow when
// it is busy (a dictionary reload, a lexicon import), so the save waits longer than a request.
constexpr int kSaveTimeoutMs = 10000;

std::wstring wide(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

}  // namespace

bool read_config_files(Config& config, std::string* failed_path) {
    config = {};
    // Defaults from the program directory, then %USERPROFILE%\zhiyi\default.json.
    const std::string default_path = data_path("default.json");
    const std::string user_path = user_data_path("default.json");
    const std::string themes_path = data_path("themes.json");
    const auto fail = [&](const std::string& path) {
        if (failed_path) *failed_path = path;
        return false;
    };
    if (!config.load(default_path)) return fail(default_path);
    const DWORD user_attributes = GetFileAttributesW(wide(user_path).c_str());
    if (user_attributes != INVALID_FILE_ATTRIBUTES) {
        if ((user_attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 || !config.load_user(user_path)) {
            return fail(user_path);
        }
    } else {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return fail(user_path);
    }
    if (!config.load_themes(themes_path)) return fail(themes_path);
    return true;
}

const char* save_error_key(unsigned long error_code) {
    switch (error_code) {
    case ERROR_HOTKEY_ALREADY_REGISTERED:
        return "error.hotkey_taken";
    case ERROR_TIMEOUT:
    case ERROR_SEM_TIMEOUT:
    case ERROR_PIPE_BUSY:
        return "error.save_timeout";
    case ERROR_INVALID_DATA:
    case ERROR_INVALID_PARAMETER:
    case ERROR_BUFFER_OVERFLOW:
        return "error.save_rejected";
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_WRITE_PROTECT:
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_USER_MAPPED_FILE:
    case ERROR_VIRUS_INFECTED:
    case ERROR_VIRUS_DELETED:
    case ERROR_FILE_READ_ONLY:
        return "error.save_file";
    default:
        return "error.save";
    }
}

std::string switch_keys_error_key(const Config& keys) {
    if (switch_keys_valid(keys)) return {};
    const char* message = "keys.same";
    for (const KeyboardShortcut& shortcut : {keys.ascii_toggle_shortcut, keys.english_style_shortcut,
                                             keys.punct_toggle_shortcut, keys.shape_toggle_shortcut,
                                             keys.voice_input_shortcut}) {
        if (!shortcut.enabled()) continue;
        if (!is_valid_input_mode_shortcut(shortcut)) message = "keys.invalid";
        else if (shortcut == keys.activate_ime_shortcut) message = "keys.conflict";
    }
    return message;
}

bool server_listening() {
    const std::wstring pipe = make_user_pipe_name(CONTROL_PIPE_BASE_NAME);
    return WaitNamedPipeW(pipe.c_str(), 1) || GetLastError() == ERROR_SEM_TIMEOUT;
}

bool start_server_and_wait(int wait_ms) {
    if (server_listening()) return true;
    start_server_on_demand();
    for (int waited = 0; waited < wait_ms; waited += 200) {
        Sleep(200);
        if (server_listening()) return true;
    }
    return false;
}

SaveResult save_user_config(const std::string& user_json) {
    SaveResult result;
    if (!start_server_and_wait()) {
        result.error_key = "error.server_unavailable";
        return result;
    }
    unsigned long error_code = ERROR_SUCCESS;
    if (replace_user_config(user_json, nullptr, &error_code, 1500, L"", kSaveTimeoutMs)) {
        result.ok = true;
        return result;
    }
    log_problem("settings", "saving the settings failed: " + windows_error_text(error_code));
    result.error_code = error_code;
    result.error_key = save_error_key(error_code);
    if (result.error_key == "error.save_file") result.error_arg = user_data_path("default.json");
    if (error_code != ERROR_HOTKEY_ALREADY_REGISTERED) result.details = windows_error_text(error_code);
    return result;
}

}  // namespace settings
}  // namespace cxxime
