// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The Settings window's own light / dark look (config key ui.settings_theme), apart from the
// candidate box's (`theme`, set by the Skin page). Pure functions, so they can be tested without
// a window.
//
// Rules (docs/settings-guide.md):
//   * The file may hold "system", "light", "dark" or nothing.
//   * User 2026-12-09 (WebView2 settings design §13 item 2): three choices, follow the system /
//     light / dark, and following the system is the default. A stored "light" or "dark" is kept;
//     nothing (a new install, or a file written before the key existed) reads as "system". The
//     earlier rule that froze the look from the candidate box's theme is gone.
//   * Saving always writes one of the three values, never an empty one.

#ifndef CXXIME_SETTINGS_SETTINGS_THEME_H_
#define CXXIME_SETTINGS_SETTINGS_THEME_H_

#include <string>

namespace cxxime {
namespace settings {

inline constexpr char kSettingsThemeSystem[] = "system";
inline constexpr char kSettingsThemeLight[] = "light";
inline constexpr char kSettingsThemeDark[] = "dark";

inline bool is_settings_theme(const std::string& value) {
    return value == kSettingsThemeSystem || value == kSettingsThemeLight || value == kSettingsThemeDark;
}

// The value the window uses for what the file holds: one of the three, anything else "system".
inline std::string stored_settings_theme(const std::string& stored) {
    return is_settings_theme(stored) ? stored : std::string(kSettingsThemeSystem);
}

// Whether the window is dark: "dark", or "system" while Windows' apps use the dark mode
// (`system_dark`, read by the caller: system_prefers_dark() in the programs).
inline bool settings_theme_is_dark(const std::string& settings_theme, bool system_dark) {
    if (settings_theme == kSettingsThemeDark) return true;
    if (settings_theme == kSettingsThemeLight) return false;
    return system_dark;
}

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SETTINGS_THEME_H_
