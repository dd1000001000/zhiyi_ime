// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The WebView2 settings window (dev/settings_web/DESIGN.md §3, §4; user 2026-12-09): a resizable
// Win32 window with the system title bar and a blurred see-through backdrop on Windows 11 (opaque
// elsewhere), the page from <exe folder>\settings-web through a virtual host, and the bridge to
// web_api.h. It is the default since 2026-12-09 (all pages ported); the Win32 window
// stays reachable with zhiyi-settings.exe --legacy or ZHIYI_SETTINGS_WEB=0.

#ifndef CXXIME_SETTINGS_WEB_HOST_H_
#define CXXIME_SETTINGS_WEB_HOST_H_

#include <string>

#include <windows.h>

namespace cxxime {
namespace settings {

struct WebRunOptions {
    int initial_page = 0;       // settings_pages.h kWebPageIds (the WebView2 window's pages)
    std::wstring data_argument;  // --data <dir> as given, passed on to the Win32 window
    // --web-selftest <file>: a window that is never shown loads the page, runs its self-test and
    // writes the result to the file; no single-instance lock, no zhiyi-server, no saving.
    std::wstring selftest_output;
};

// Runs the window until it closes; the process's exit code. Without the WebView2 runtime it
// tells the user (a task dialog with Microsoft's download page) and returns 3.
int run_web_settings(HINSTANCE instance, const WebRunOptions& options);

// The window class / mutex the self-test uses instead of the real ones (it must never be found by
// the IME or block the user's settings window).
inline constexpr wchar_t kWebSelftestWindowClass[] = L"ZhiyiIMESettingsWebSelftest";

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_WEB_HOST_H_
