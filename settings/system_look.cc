// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "system_look.h"

#include <dwmapi.h>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "advapi32.lib")

namespace cxxime {
namespace settings {
namespace {

constexpr wchar_t kPersonalizeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr DWORD kUseImmersiveDarkMode = 20;            // DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD kUseImmersiveDarkModeBefore20H1 = 19;  // Windows 10 1809 - 1909
constexpr DWORD kFirstBackdropBuild = 22621;           // Windows 11 22H2

bool read_personalize_dword(const wchar_t* name, DWORD* value) {
    DWORD size = sizeof(*value);
    return RegGetValueW(HKEY_CURRENT_USER, kPersonalizeKey, name, RRF_RT_REG_DWORD, nullptr, value, &size) ==
           ERROR_SUCCESS;
}

}  // namespace

bool system_prefers_dark() {
    DWORD light = 1;
    return read_personalize_dword(L"AppsUseLightTheme", &light) && light == 0;
}

bool system_transparency_enabled() {
    DWORD enabled = 1;
    if (!read_personalize_dword(L"EnableTransparency", &enabled)) return true;
    return enabled != 0;
}

bool system_high_contrast() {
    HIGHCONTRASTW contrast = {sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
           (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

bool system_remote_session() {
    return GetSystemMetrics(SM_REMOTESESSION) != 0;
}

bool system_battery_saver() {
    SYSTEM_POWER_STATUS power = {};
    return GetSystemPowerStatus(&power) && power.SystemStatusFlag == 1;
}

DWORD windows_build() {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return 0;
    const auto get_version = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
    if (!get_version) return 0;
    OSVERSIONINFOW info = {sizeof(info)};
    if (get_version(&info) != 0) return 0;
    return info.dwBuildNumber;
}

bool system_backdrop_supported() {
    return windows_build() >= kFirstBackdropBuild;
}

void set_title_bar_dark(HWND window, bool dark) {
    const BOOL use_dark = dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(window, kUseImmersiveDarkMode, &use_dark, sizeof(use_dark)))) {
        DwmSetWindowAttribute(window, kUseImmersiveDarkModeBefore20H1, &use_dark, sizeof(use_dark));
    }
}

}  // namespace settings
}  // namespace cxxime
