// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "editor_app.h"
#include <shellscalingapi.h>
#include <shellapi.h>
#include <objbase.h>
#include <string>
#include <cxxime/data_path.h>
#include <cxxime/settings_route.h>

#include "dev_hooks.h"
#include "settings_pages.h"
#include "web_host.h"

#pragma comment(lib, "shcore.lib")

static float get_dpi_scale() {
    HDC dc = GetDC(nullptr);
    float s = GetDeviceCaps(dc, LOGPIXELSY) / 96.0f;
    ReleaseDC(nullptr, dc);
    return s;
}

static std::string utf8_of(const wchar_t* text) {
    std::string out;
    const int len = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (len > 1) {
        out.resize(len - 1);
        WideCharToMultiByte(CP_UTF8, 0, text, -1, &out[0], len, nullptr, nullptr);
    }
    return out;
}

// User 2026-12-09 (after the install test: the tray's Settings still opened the Win32 window):
// all pages are ported, so the WebView2 window is the default. The Win32 window stays reachable
// with --legacy or ZHIYI_SETTINGS_WEB=0 (and from the WebView2 window's "open in the old settings").
static bool web_wanted_by_environment() {
    wchar_t value[8] = {};
    const DWORD length = GetEnvironmentVariableW(L"ZHIYI_SETTINGS_WEB", value, 8);
    return !(length == 1 && value[0] == L'0');
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    cxxime::SettingsPanel initialPanel = cxxime::SettingsPanel::kInput;
    bool web = web_wanted_by_environment();
    bool legacy_from_web = false;  // started by the WebView2 window's "open in the old settings"
    int initial_page = -1;      // the Win32 window's page (settings_pages.h kPageIds)
    int initial_web_page = -1;  // the WebView2 window's (kWebPageIds: the Voice page too)
    cxxime::settings::WebRunOptions web_options;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (wcscmp(argv[i], cxxime::kSettingsPanelArgument) == 0 && i + 1 < argc) {
                if (wcscmp(argv[i + 1], cxxime::kSettingsDictionaryArgument) == 0) {
                    initialPanel = cxxime::SettingsPanel::kDictionary;
                }
                ++i;
            } else if (wcscmp(argv[i], L"--data") == 0 && i + 1 < argc) {
                web_options.data_argument = argv[i + 1];
                cxxime::set_data_dir(utf8_of(argv[i + 1]));
                ++i;
            } else if (wcscmp(argv[i], L"--web") == 0) {
                web = true;
            } else if (wcscmp(argv[i], L"--legacy") == 0) {
                web = false;
            } else if (wcscmp(argv[i], L"--legacy-from-web") == 0) {
                legacy_from_web = true;
            } else if (wcscmp(argv[i], L"--page") == 0 && i + 1 < argc) {
                const std::string name = utf8_of(argv[i + 1]);
                initial_page = cxxime::settings::page_index(cxxime::settings::legacy_page_for(name));
                initial_web_page = cxxime::settings::web_page_index(name);
                ++i;
            } else if (wcscmp(argv[i], L"--web-selftest") == 0 && i + 1 < argc) {
                web_options.selftest_output = argv[i + 1];
                web = true;
                ++i;
            }
        }
        LocalFree(argv);
    }
    if (legacy_from_web) web = false;
#if !defined(_WIN64)
    web = false;  // the WebView2 window is built for x64 only (settings/CMakeLists.txt)
#endif
    web_options.initial_page =
        initial_web_page >= 0 ? initial_web_page : cxxime::settings::web_page_for_route(initialPanel);

    // The WebView2 window follows each screen's scale (Per-Monitor V2); the Win32 window draws at
    // the scale it started with, as before.
    if (web) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    } else {
        SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);
    }
    float dpiScale = get_dpi_scale();

    const bool selftest = !web_options.selftest_output.empty();
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    // Test mode (dev_hooks.h, development builds: dev/settings_web/cdp.py on a hidden desktop) does not
    // meet the user's own settings window either.
    if (selftest || (web && cxxime::settings::dev_hooks().test_mode)) {
        // The self-test window is never shown and never found by the IME: no single-instance lock.
        const int result = cxxime::settings::run_web_settings(hInst, web_options);
        if (SUCCEEDED(com)) CoUninitialize();
        return result;
    }

    // One settings window: a second start (e.g. the installer's finish page after an update,
    // which also opens settings itself) brings the open one forward instead.
    HANDLE instance = CreateMutexW(nullptr, FALSE, L"Local\\ZhiyiIME.Settings.Instance");
    bool already = instance && GetLastError() == ERROR_ALREADY_EXISTS;
    // The WebView2 window that started us is closing: wait for its lock (up to ~5 s).
    for (int attempt = 0; already && legacy_from_web && attempt < 50; ++attempt) {
        CloseHandle(instance);
        Sleep(100);
        instance = CreateMutexW(nullptr, FALSE, L"Local\\ZhiyiIME.Settings.Instance");
        already = instance && GetLastError() == ERROR_ALREADY_EXISTS;
    }
    if (already) {
        for (int attempt = 0; attempt < 30; ++attempt) {
            HWND existing = FindWindowW(cxxime::kSettingsWindowClass, nullptr);
            if (existing) {
                DWORD process_id = 0;
                GetWindowThreadProcessId(existing, &process_id);
                if (process_id != 0) AllowSetForegroundWindow(process_id);
                if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
                SetForegroundWindow(existing);
                if (initialPanel != cxxime::SettingsPanel::kInput) {
                    PostMessageW(existing, RegisterWindowMessageW(cxxime::kSettingsNavigateMessage),
                                 static_cast<WPARAM>(initialPanel), 0);
                }
                break;
            }
            Sleep(100);  // still starting
        }
        CloseHandle(instance);
        if (SUCCEEDED(com)) CoUninitialize();
        return 0;
    }
    // The file dialogs of the backup (editor_backup.cc) are COM objects; WebView2 needs COM too.
    const int result = web ? cxxime::settings::run_web_settings(hInst, web_options)
                           : cxxime::settings::EditorApp::run(hInst, dpiScale, initialPanel, initial_page);
    if (SUCCEEDED(com)) CoUninitialize();
    if (instance) CloseHandle(instance);
    return result;
}
