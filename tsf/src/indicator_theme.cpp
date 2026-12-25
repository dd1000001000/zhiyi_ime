// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "indicator_theme.h"

#include <algorithm>
#include <cmath>

namespace cxxime_tsf {
namespace {

double channel_luminance(BYTE value) {
    const double c = value / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double relative_luminance(COLORREF colour) {
    return 0.2126 * channel_luminance(GetRValue(colour)) +
           0.7152 * channel_luminance(GetGValue(colour)) +
           0.0722 * channel_luminance(GetBValue(colour));
}

constexpr IndicatorTheme kAllThemes[] = {IndicatorTheme::kLight, IndicatorTheme::kDark,
                                         IndicatorTheme::kOnAccent};

} // namespace

COLORREF indicator_foreground(IndicatorTheme theme) {
    switch (theme) {
    case IndicatorTheme::kDark:
        return RGB(0xA1, 0xC4, 0xF7);
    case IndicatorTheme::kOnAccent:
        return RGB(0xFF, 0xFF, 0xFF);
    case IndicatorTheme::kLight:
    default:
        return RGB(0x13, 0x63, 0xD8);
    }
}

double contrast_ratio(COLORREF a, COLORREF b) {
    const double la = relative_luminance(a);
    const double lb = relative_luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

IndicatorTheme best_contrast_theme(COLORREF background) {
    // No luminance threshold: the set whose colour stands out most from the background.
    IndicatorTheme best = IndicatorTheme::kLight;
    double best_ratio = -1.0;
    for (IndicatorTheme theme : kAllThemes) {
        const double ratio = contrast_ratio(indicator_foreground(theme), background);
        if (ratio > best_ratio) {
            best = theme;
            best_ratio = ratio;
        }
    }
    return best;
}

IndicatorTheme choose_indicator_theme(const TaskbarThemeFacts& facts,
                                      std::optional<IndicatorTheme> previous) {
    if (facts.high_contrast) {
        return best_contrast_theme(facts.high_contrast_background);
    }
    const DwordResult& light = facts.system_uses_light_theme;
    if (light.state == RegRead::kError) {
        return previous.value_or(IndicatorTheme::kLight);
    }
    const DwordResult& prevalence = facts.color_prevalence;
    const bool on_accent = prevalence.state == RegRead::kValue && prevalence.value != 0;
    if (light.state == RegRead::kValue && light.value != 0) {
        if (on_accent && facts.light_taskbar_accent_supported) {
            // [guess, to be checked on a real machine] the taskbar is drawn in the accent itself.
            return facts.accent_colour ? best_contrast_theme(*facts.accent_colour)
                                       : IndicatorTheme::kOnAccent;
        }
        return IndicatorTheme::kLight;
    }
    return on_accent ? IndicatorTheme::kOnAccent : IndicatorTheme::kDark;
}

UINT indicator_icon_id(IndicatorTheme theme, bool chinese_mode, bool caps_lock,
                       bool traditional, bool mixed, bool mixed_english) {
    switch (theme) {
    case IndicatorTheme::kDark:
        if (caps_lock) return IDI_ICON_C_DARK;
        if (!chinese_mode) return IDI_ICON_EN_DARK;
        if (mixed_english) return IDI_ICON_MIXED_EN_DARK;
        if (mixed) return traditional ? IDI_ICON_MIXED_HANT_DARK : IDI_ICON_MIXED_DARK;
        return traditional ? IDI_ICON_HANT_DARK : IDI_ICON_ZH_DARK;
    case IndicatorTheme::kOnAccent:
        if (caps_lock) return IDI_ICON_C_ACCENT;
        if (!chinese_mode) return IDI_ICON_EN_ACCENT;
        if (mixed_english) return IDI_ICON_MIXED_EN_ACCENT;
        if (mixed) return traditional ? IDI_ICON_MIXED_HANT_ACCENT : IDI_ICON_MIXED_ACCENT;
        return traditional ? IDI_ICON_HANT_ACCENT : IDI_ICON_ZH_ACCENT;
    case IndicatorTheme::kLight:
    default:
        if (caps_lock) return IDI_ICON_C;
        if (!chinese_mode) return IDI_ICON_EN;
        if (mixed_english) return IDI_ICON_MIXED_EN;
        if (mixed) return traditional ? IDI_ICON_MIXED_HANT : IDI_ICON_MIXED;
        return traditional ? IDI_ICON_HANT : IDI_ICON_ZH;
    }
}

UINT light_indicator_icon_id(UINT icon_id) {
    switch (icon_id) {
    case IDI_ICON_ZH_DARK:
    case IDI_ICON_ZH_ACCENT:
        return IDI_ICON_ZH;
    case IDI_ICON_EN_DARK:
    case IDI_ICON_EN_ACCENT:
        return IDI_ICON_EN;
    case IDI_ICON_HANT_DARK:
    case IDI_ICON_HANT_ACCENT:
        return IDI_ICON_HANT;
    case IDI_ICON_MIXED_DARK:
    case IDI_ICON_MIXED_ACCENT:
        return IDI_ICON_MIXED;
    case IDI_ICON_MIXED_EN_DARK:
    case IDI_ICON_MIXED_EN_ACCENT:
        return IDI_ICON_MIXED_EN;
    case IDI_ICON_MIXED_HANT_DARK:
    case IDI_ICON_MIXED_HANT_ACCENT:
        return IDI_ICON_MIXED_HANT;
    case IDI_ICON_C_DARK:
    case IDI_ICON_C_ACCENT:
        return IDI_ICON_C;
    default:
        return icon_id;
    }
}

DwordResult dword_result_from_status(LSTATUS status, DWORD value) {
    if (status == ERROR_SUCCESS) {
        return {RegRead::kValue, value};
    }
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) {
        return {RegRead::kMissing, 0};
    }
    return {RegRead::kError, 0};
}

TaskbarThemeFacts read_taskbar_theme_facts(const DwordReader& reader,
                                           const HighContrastReader& high_contrast,
                                           const AccentReader& accent,
                                           bool light_taskbar_accent_supported) {
    TaskbarThemeFacts facts;
    facts.system_uses_light_theme = reader(L"SystemUsesLightTheme");
    facts.color_prevalence = reader(L"ColorPrevalence");
    const HighContrastState hc = high_contrast();
    facts.high_contrast = hc.on;
    facts.high_contrast_background = hc.background;
    facts.light_taskbar_accent_supported = light_taskbar_accent_supported;
    const auto is_one = [](const DwordResult& r) {
        return r.state == RegRead::kValue && r.value != 0;
    };
    if (light_taskbar_accent_supported && accent && is_one(facts.system_uses_light_theme) &&
        is_one(facts.color_prevalence)) {
        facts.accent_colour = accent();
    }
    return facts;
}

bool light_taskbar_accent_supported(DWORD os_build) {
    return os_build >= kLightTaskbarAccentMinBuild;
}

std::optional<COLORREF> accent_colour_from_dword(DwordResult accent_color) {
    if (accent_color.state != RegRead::kValue) {
        return std::nullopt;
    }
    // 0xAABBGGRR: the low three bytes are a COLORREF (0x00BBGGRR).
    return static_cast<COLORREF>(accent_color.value & 0x00FFFFFFu);
}

std::optional<COLORREF> accent_colour_from_palette(const BYTE* data, std::size_t size) {
    constexpr std::size_t kAccentEntry = 3;
    constexpr std::size_t kEntryBytes = 4;  // R, G, B, A
    if (!data || size < (kAccentEntry + 1) * kEntryBytes) {
        return std::nullopt;
    }
    const BYTE* entry = data + kAccentEntry * kEntryBytes;
    return RGB(entry[0], entry[1], entry[2]);
}

DwordResult read_personalize_dword(const wchar_t* value_name) {
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, kPersonalizeKeyPath, value_name,
                                        RRF_RT_REG_DWORD, nullptr, &value, &size);
    return dword_result_from_status(status, value);
}

HighContrastState read_high_contrast_state() {
    HighContrastState state;
    HIGHCONTRASTW hc = {};
    hc.cbSize = sizeof(hc);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
        (hc.dwFlags & HCF_HIGHCONTRASTON) != 0) {
        state.on = true;
        // [guess, to be checked on a real machine] the taskbar is drawn on the window colour.
        state.background = GetSysColor(COLOR_WINDOW);
    }
    return state;
}

std::optional<COLORREF> read_accent_colour() {
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, kDwmKeyPath, L"AccentColor",
                                        RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (std::optional<COLORREF> colour =
            accent_colour_from_dword(dword_result_from_status(status, value))) {
        return colour;
    }
    BYTE palette[64] = {};
    DWORD palette_size = sizeof(palette);
    if (RegGetValueW(HKEY_CURRENT_USER, kAccentKeyPath, L"AccentPalette", RRF_RT_REG_BINARY,
                     nullptr, palette, &palette_size) == ERROR_SUCCESS) {
        return accent_colour_from_palette(palette, palette_size);
    }
    return std::nullopt;
}

DWORD read_os_build() {
    // GetVersionEx answers by the host's manifest; RtlGetVersion gives the real build. Read once.
    static const DWORD build = [] {
        using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto rtl_get_version =
            ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))
                  : nullptr;
        OSVERSIONINFOW info = {};
        info.dwOSVersionInfoSize = sizeof(info);
        return rtl_get_version && rtl_get_version(&info) == 0 ? info.dwBuildNumber : DWORD{0};
    }();
    return build;
}

IndicatorTheme read_indicator_theme(std::optional<IndicatorTheme> previous) {
    return choose_indicator_theme(
        read_taskbar_theme_facts(read_personalize_dword, read_high_contrast_state,
                                 read_accent_colour,
                                 light_taskbar_accent_supported(read_os_build())),
        previous);
}

const wchar_t* indicator_theme_name(IndicatorTheme theme) {
    switch (theme) {
    case IndicatorTheme::kDark:
        return L"dark";
    case IndicatorTheme::kOnAccent:
        return L"accent";
    case IndicatorTheme::kLight:
    default:
        return L"light";
    }
}

} // namespace cxxime_tsf
