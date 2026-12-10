// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Where the WebView2 settings window was and how it looked (user 2026-12-09, DESIGN §3.1, §7.1.1):
// its size and position, maximized or not, and the sidebar collapsed or not, in
// local_data_dir()\settings-window.json (machine-specific, so not in default.json and not in
// backups). The parsing is pure for the tests; the window checks the rectangle is on a screen.

#ifndef CXXIME_SETTINGS_WINDOW_STATE_H_
#define CXXIME_SETTINGS_WINDOW_STATE_H_

#include <string>

namespace cxxime {
namespace settings {

struct WindowState {
    bool has_rect = false;  // a rectangle was saved
    // The restored (not maximized) rectangle in screen pixels, and the DPI it was saved at.
    int left = 0, top = 0, width = 0, height = 0;
    int dpi = 96;
    bool maximized = false;
    bool sidebar_collapsed = false;
};

inline constexpr int kDefaultWindowWidthDip = 960;
inline constexpr int kDefaultWindowHeightDip = 680;
inline constexpr int kMinWindowWidthDip = 720;
inline constexpr int kMinWindowHeightDip = 500;

// The file's text into a state; anything missing or wrong keeps the defaults (a rectangle smaller
// than the minimum at its DPI, or absurdly large, is dropped).
WindowState parse_window_state(const std::string& text);
std::string window_state_json(const WindowState& state);

std::string window_state_path();  // local_data_dir()\settings-window.json
WindowState load_window_state();
bool save_window_state(const WindowState& state);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_WINDOW_STATE_H_
