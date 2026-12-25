// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #56: which set of taskbar 中/英/A icons fits the taskbar (light, dark, or showing the
// accent colour). Design: dev/skin_model_plugin_design/v4/F6_issue56_indicator_theme.md §2.1-2.2.
// The icon follows the taskbar (SystemUsesLightTheme), not the apps (AppsUseLightTheme): Windows
// 10's default is a dark taskbar with light apps. Everything that reads the system is injectable.

#ifndef CXXIME_TSF_INDICATOR_THEME_H_
#define CXXIME_TSF_INDICATOR_THEME_H_

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>

#include <windows.h>

#include "cxxime_resource_ids.h"

namespace cxxime_tsf {

enum class IndicatorTheme {
    kLight,     // light taskbar: brand blue #1363D8
    kDark,      // dark taskbar: light brand blue #A1C4F7
    kOnAccent,  // dark taskbar showing the accent colour: white
};

// A registry value read: the value, not there (value or key missing), or the read failed.
enum class RegRead { kValue, kMissing, kError };

struct DwordResult {
    RegRead state = RegRead::kMissing;
    DWORD value = 0;
};

struct HighContrastState {
    bool on = false;
    COLORREF background = RGB(0, 0, 0);
};

struct TaskbarThemeFacts {
    DwordResult system_uses_light_theme;
    DwordResult color_prevalence;
    bool high_contrast = false;
    COLORREF high_contrast_background = RGB(0, 0, 0);
    // Whether this Windows draws the accent on a light taskbar (ColorPrevalence 1 in light
    // mode). Where it does not, the switch is greyed in light mode and the value may be stale.
    bool light_taskbar_accent_supported = false;
    // The accent colour; read only for a light taskbar showing it.
    std::optional<COLORREF> accent_colour;
};

// HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize: SystemUsesLightTheme (the
// taskbar), ColorPrevalence (the accent colour on Start and the taskbar).
inline constexpr wchar_t kPersonalizeKeyPath[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
// Where the high-contrast switch is kept (watched for changes only; the state itself comes from
// SystemParametersInfo).
inline constexpr wchar_t kHighContrastKeyPath[] = L"Control Panel\\Accessibility\\HighContrast";
// The system colours, the high-contrast ones included (GetSysColor); watched for changes only.
inline constexpr wchar_t kSystemColorsKeyPath[] = L"Control Panel\\Colors";
// DWM AccentColor (0xAABBGGRR).
inline constexpr wchar_t kDwmKeyPath[] = L"Software\\Microsoft\\Windows\\DWM";
// AccentPalette: eight RGBA entries, light to dark; entry 3 is the accent itself.
inline constexpr wchar_t kAccentKeyPath[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent";

// The first Windows build known to draw the accent on a light taskbar. None is confirmed yet
// (F6 §5 item 3), and a stale ColorPrevalence 1 in light mode must not give white icons on a
// light taskbar. Lower it once a real machine shows the switch working in light mode.
inline constexpr DWORD kLightTaskbarAccentMinBuild = MAXDWORD;

using DwordReader = std::function<DwordResult(const wchar_t* value_name)>;
using HighContrastReader = std::function<HighContrastState()>;
using AccentReader = std::function<std::optional<COLORREF>()>;

// The foreground colour of each icon set (resource/make_icons.py has the same palette).
COLORREF indicator_foreground(IndicatorTheme theme);
// WCAG 2 contrast ratio, 1..21.
double contrast_ratio(COLORREF a, COLORREF b);
// The set whose colour stands out most from `background` (no luminance threshold).
IndicatorTheme best_contrast_theme(COLORREF background);

// In order: high contrast picks best_contrast_theme of its background; a failed read of
// SystemUsesLightTheme keeps `previous` (kLight the first time, as before #56); 1 is light,
// except that a light taskbar showing the accent (ColorPrevalence 1 where supported) picks
// best_contrast_theme of the accent (kOnAccent when the accent is unknown, as on a dark accent
// taskbar); 0 or missing (Windows before 1903 had only a dark taskbar) is kOnAccent when
// ColorPrevalence is 1, kDark otherwise (a failed ColorPrevalence read counts as 0).
IndicatorTheme choose_indicator_theme(const TaskbarThemeFacts& facts,
                                      std::optional<IndicatorTheme> previous);

// The icon of a theme and state; Caps Lock (A) comes before 中/英/繁/混. `traditional` (issue #62):
// Chinese is Traditional, 繁 instead of 中. `mixed`: 混输 is typed, 混 for 简体, 繁 over a line for 繁體 and,
// with `mixed_english`, 英 over a line.
UINT indicator_icon_id(IndicatorTheme theme, bool chinese_mode, bool caps_lock,
                       bool traditional = false, bool mixed = false, bool mixed_english = false);
// The light-taskbar icon of the same state (when a dark or white icon cannot be loaded).
UINT light_indicator_icon_id(UINT icon_id);

// A RegGetValueW status as a read: ERROR_FILE_NOT_FOUND / ERROR_PATH_NOT_FOUND are missing.
DwordResult dword_result_from_status(LSTATUS status, DWORD value);

// Asks `reader` for SystemUsesLightTheme and ColorPrevalence only; asks `accent` only when both
// are 1 and `light_taskbar_accent_supported`.
TaskbarThemeFacts read_taskbar_theme_facts(const DwordReader& reader,
                                           const HighContrastReader& high_contrast,
                                           const AccentReader& accent,
                                           bool light_taskbar_accent_supported);

// os_build >= kLightTaskbarAccentMinBuild.
bool light_taskbar_accent_supported(DWORD os_build);
// DWM AccentColor (0xAABBGGRR) as a colour; nothing unless it was read.
std::optional<COLORREF> accent_colour_from_dword(DwordResult accent_color);
// Entry 3 of an AccentPalette; nothing when shorter than 16 bytes.
std::optional<COLORREF> accent_colour_from_palette(const BYTE* data, std::size_t size);

// The real readers: HKCU Personalize values, SPI_GETHIGHCONTRAST + COLOR_WINDOW, the accent
// (DWM AccentColor, else AccentPalette), the Windows build (RtlGetVersion, 0 when unknown).
DwordResult read_personalize_dword(const wchar_t* value_name);
HighContrastState read_high_contrast_state();
std::optional<COLORREF> read_accent_colour();
DWORD read_os_build();
// choose_indicator_theme over the real readers.
IndicatorTheme read_indicator_theme(std::optional<IndicatorTheme> previous);

const wchar_t* indicator_theme_name(IndicatorTheme theme);

// What the taskbar button reads the system with; an empty function means the real one.
struct IndicatorIconHooks {
    std::function<IndicatorTheme(std::optional<IndicatorTheme> previous)> read_theme;
    std::function<HICON(UINT icon_id, int cx, int cy)> load_icon;
    std::function<std::chrono::steady_clock::time_point()> now;
};

} // namespace cxxime_tsf

#endif // CXXIME_TSF_INDICATOR_THEME_H_
