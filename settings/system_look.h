// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What Windows says about its own look, for the Settings window (both the Win32 pages and the
// WebView2 ones, dev/settings_web/DESIGN.md §3.3, §7.2): light or dark apps, the transparency
// effects switch, high contrast, and whether the window backdrop materials exist.

#ifndef CXXIME_SETTINGS_SYSTEM_LOOK_H_
#define CXXIME_SETTINGS_SYSTEM_LOOK_H_

#include <windows.h>

namespace cxxime {
namespace settings {

// Settings > Personalization > Colors > "Choose your app mode" is Dark
// (HKCU\...\Themes\Personalize, AppsUseLightTheme = 0).
bool system_prefers_dark();
// "Transparency effects" is on (EnableTransparency, on when the value is missing).
bool system_transparency_enabled();
bool system_high_contrast();
// A Remote Desktop session (SM_REMOTESESSION): the glass is opaque there (the candidate window's
// rule too, ui/src/candidate_glass.cc).
bool system_remote_session();
// Battery saver / energy saver is on (SYSTEM_POWER_STATUS::SystemStatusFlag): opaque as well.
bool system_battery_saver();
// The Windows build number (RtlGetVersion: not affected by the manifest); 0 when unknown.
DWORD windows_build();
// Windows 11 22H2 and later: DWMWA_SYSTEMBACKDROP_TYPE (Mica / Acrylic) exists.
bool system_backdrop_supported();
// The window's title bar dark or light (DWMWA_USE_IMMERSIVE_DARK_MODE, the 1809-1909 number too).
void set_title_bar_dark(HWND window, bool dark);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SYSTEM_LOOK_H_
