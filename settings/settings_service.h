// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Reading and saving the settings without a window (dev/settings_web/DESIGN.md §2, §11 step 0):
// the three files a Config is made of, starting zhiyi-server and waiting for it, the save through
// it (replace_user_config, the whole user file) and why a save failed, as ui.*.json keys. The
// Win32 window (editor_app.cc) shows the results in message boxes, the WebView2 one (web_api.cc)
// in the page.

#ifndef CXXIME_SETTINGS_SETTINGS_SERVICE_H_
#define CXXIME_SETTINGS_SETTINGS_SERVICE_H_

#include <string>

#include <cxxime/config.h>

namespace cxxime {
namespace settings {

// data/default.json, then %USERPROFILE%\zhiyi\default.json (when there is one), then
// data/themes.json. False with the path of the file that could not be read.
bool read_config_files(Config& config, std::string* failed_path);

// The ui.*.json key for why a save failed: error.hotkey_taken, error.save_timeout,
// error.save_rejected, error.save_file (its {0} is the user file's path) or error.save.
const char* save_error_key(unsigned long error_code);
// The switch keys of `config` cannot be saved: keys.same, keys.invalid or keys.conflict; "" when
// they can.
std::string switch_keys_error_key(const Config& config);

// The server's control pipe is there (it has loaded and listens).
bool server_listening();
// Starts zhiyi-server when it is not listening and waits up to `wait_ms` for it.
bool start_server_and_wait(int wait_ms = 15000);

struct SaveResult {
    bool ok = false;
    unsigned long error_code = 0;  // the Windows error of a failed save
    std::string error_key;         // save_error_key(), or error.server_unavailable
    std::string error_arg;         // {0} of the key (the file's path)
    std::string details;           // the Windows error's text ("" for a hotkey clash)
};
// The settings' user file through the server (it applies and writes them): starts it when
// needed, then replaces the whole user file, waiting up to 10 s. Blocks: call it off the window
// thread when the window must stay responsive.
SaveResult save_user_config(const std::string& user_json);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SETTINGS_SERVICE_H_
