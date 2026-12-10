// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/candidate_glass.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <dwmapi.h>

namespace cxxime {
namespace {

constexpr wchar_t kPersonalizeKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

// The accent's own tint under the box's (GradientColor alpha). Not 0: some Windows 10 builds
// draw an accent with a fully transparent gradient as no accent at all.
constexpr BYTE kAccentTintAlpha = 0x10;

// DWM values newer than some SDKs (dwmapi.h of Windows 11 22H2).
constexpr DWORD kDwmUseImmersiveDarkMode = 20;  // DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD kDwmWindowCornerPreference = 33;
constexpr DWORD kDwmBorderColor = 34;
constexpr DWORD kDwmSystemBackdropType = 38;
constexpr int kCornerDoNotRound = 1;  // DWMWCP_DONOTROUND
constexpr int kCornerRound = 2;       // DWMWCP_ROUND (8 px)
constexpr int kBackdropNone = 1;      // DWMSBT_NONE
constexpr int kBackdropTransient = 3; // DWMSBT_TRANSIENTWINDOW (acrylic)
constexpr COLORREF kDwmColorDefault = 0xFFFFFFFF;

// SetWindowCompositionAttribute (user32, not in the SDK).
enum AccentState : int {
    kAccentDisabled = 0,
    kAccentBlurBehind = 3,         // plain blur (GradientColor unused)
    kAccentAcrylicBlurBehind = 4,  // blur + tint + noise + luminosity
};
struct AccentPolicy {
    int state;
    DWORD flags;
    DWORD gradient_color;  // 0xAABBGGRR
    DWORD animation_id;
};
struct CompositionAttributeData {
    DWORD attribute;  // 19 = WCA_ACCENT_POLICY
    PVOID data;
    SIZE_T size;
};
using SetWindowCompositionAttributeFn = BOOL(WINAPI*)(HWND, CompositionAttributeData*);

constexpr Color rgb(int r, int g, int b, int a = 255) {
    return {static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b),
            static_cast<uint8_t>(a)};
}

bool read_personalize_flag(const wchar_t* name, bool missing) {
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kPersonalizeKey, name, RRF_RT_REG_DWORD, nullptr, &value,
                     &size) != ERROR_SUCCESS) {
        return missing;
    }
    return value != 0;
}

bool high_contrast_on() {
    HIGHCONTRASTW high_contrast = {sizeof(high_contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(high_contrast), &high_contrast, 0) &&
           (high_contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

void set_accent(HWND hwnd, int state, DWORD gradient) {
    static const auto set_attribute = reinterpret_cast<SetWindowCompositionAttributeFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
    if (!set_attribute) return;
    // The plain blur takes no flags: with AccentFlags 2 Windows 11 26300 (dark mode, real desktop
    // 2026-12-09) put a ~95% black layer under the blur, so the box looked opaque grey.
    const DWORD flags = state == kAccentAcrylicBlurBehind ? 2u : 0u;
    AccentPolicy policy = {state, flags, gradient, 0};
    CompositionAttributeData data = {19, &policy, sizeof(policy)};
    set_attribute(hwnd, &data);
}

}  // namespace

GlassColors glass_colors(bool dark) {
    GlassColors g;
    if (!dark) return g;  // the defaults are the light glass
    g.tint = rgb(20, 22, 28, 191);
    g.opaque = rgb(37, 40, 47);
    g.edge = rgb(0, 0, 0, 140);
    g.edge_opaque = rgb(0, 0, 0, 153);
    g.rim = rgb(255, 255, 255, 36);
    g.annotation = rgb(209, 214, 223);
    g.on_highlight_secondary = rgb(11, 26, 51, 194);
    g.recommend_from = rgb(161, 196, 247);
    g.recommend_to = rgb(198, 179, 250);
    g.star_from = rgb(152, 189, 246);  // 10% lighter: >= 3:1 over the 5% glow on the worst backdrop
    g.star_to = rgb(195, 171, 251);
    g.star_selected_from = rgb(36, 89, 201);
    g.star_selected_to = rgb(106, 63, 214);
    g.glow = rgb(198, 179, 250, 13);  // ~5% (user 2026-12-09: keep a faint glow)
    g.glow_selected = rgb(255, 255, 255, 115);
    g.wash_opacity = 0.10f;
    g.hover = rgb(161, 196, 247, 20);
    g.divider = rgb(255, 255, 255, 23);
    g.nav = rgb(204, 210, 220);
    g.nav_disabled = rgb(255, 255, 255, 61);
    g.preedit_active_back = rgb(161, 196, 247, 33);
    g.preedit_active_border = rgb(161, 196, 247, 92);
    g.gloss = rgb(209, 215, 224);
    g.aux_error = rgb(255, 200, 206);
    g.greyed = rgb(166, 173, 185);
    return g;
}

// The opaque colours are the glass colours mixed onto the opaque box (data/themes.json carries
// the same numbers for what reads the schemes: GDI, the voice bar, the runtime configuration).
Theme glass_theme(bool dark) {
    const GlassColors g = glass_colors(dark);
    const auto over = [&](const Color& top) {
        const auto channel = [&](uint8_t a, uint8_t b) {
            return static_cast<uint8_t>(std::lround((a * top.a + b * (255 - top.a)) / 255.0));
        };
        return Color{channel(top.r, g.opaque.r), channel(top.g, g.opaque.g),
                     channel(top.b, g.opaque.b), 255};
    };
    Theme t;
    t.glass_style = true;
    t.backdrop = true;
    t.dark = dark;
    t.glass = g;
    t.background = g.opaque;
    t.border = over(g.edge_opaque);
    t.text = dark ? rgb(242, 244, 248) : rgb(21, 25, 34);
    t.comment_text = g.annotation;
    t.label_text = dark ? rgb(209, 214, 223) : rgb(54, 60, 72);
    t.preedit_text = dark ? rgb(230, 233, 239) : rgb(42, 47, 58);
    t.preedit_separator = dark ? rgb(156, 164, 177) : rgb(87, 93, 104);
    t.preedit_active_back = over(g.preedit_active_back);
    t.preedit_active_border = over(g.preedit_active_border);
    t.preedit_cursor = dark ? rgb(161, 196, 247) : rgb(19, 99, 216);
    t.hilited_text = dark ? rgb(11, 26, 51) : rgb(255, 255, 255);
    t.hilited_back = t.preedit_cursor;  // the accent
    t.prev_page = g.nav;
    t.next_page = g.nav;
    return t;
}

GlassColors high_contrast_glass_colors(const Theme& system) {
    GlassColors g;
    const Color none{0, 0, 0, 0};
    const Color gray = [] {
        const COLORREF c = GetSysColor(COLOR_GRAYTEXT);
        return rgb(GetRValue(c), GetGValue(c), GetBValue(c));
    }();
    g.tint = g.opaque = system.background;
    g.edge = g.edge_opaque = system.border;
    g.rim = none;
    g.annotation = system.comment_text;
    g.on_highlight_secondary = system.hilited_text;
    g.recommend_from = g.recommend_to = system.hilited_back;
    g.star_from = g.star_to = system.text;
    g.star_selected_from = g.star_selected_to = system.hilited_text;
    g.glow = g.glow_selected = none;
    g.wash_opacity = 0.0f;
    g.hover = {system.hilited_back.r, system.hilited_back.g, system.hilited_back.b, 64};
    g.divider = system.border;
    g.nav = system.text;
    g.nav_disabled = gray;
    g.preedit_active_back = system.preedit_active_back;
    g.preedit_active_border = system.preedit_active_border;
    g.gloss = system.text;
    g.aux_error = system.text;
    g.greyed = gray;
    return g;
}

bool is_glass_scheme(const std::string& scheme) {
    return scheme == "moon_light" || scheme == "moon_dark";
}

std::string resolve_candidate_scheme(const Config& config, bool system_uses_light_apps) {
    if (config.theme_follow_system && !config.skin_applied) {
        return system_uses_light_apps ? "moon_light" : "moon_dark";
    }
    return config.theme;
}

bool system_apps_use_light_theme() { return read_personalize_flag(L"AppsUseLightTheme", true); }

bool system_transparency_enabled() {
    return read_personalize_flag(L"EnableTransparency", true);
}

BackdropRequest parse_backdrop_request(const std::string& text) {
    BackdropRequest request;
    const std::size_t colon = text.find(':');
    const std::string method = text.substr(0, colon);
    if (method == "blur") {
        request.method = BackdropMethod::kBlur;
    } else if (method == "system") {
        request.method = BackdropMethod::kSystem;
    } else if (method == "accent") {
        request.method = BackdropMethod::kAccent;
    } else if (method == "opaque") {
        request.method = BackdropMethod::kOpaque;
    }
    if (colon != std::string::npos) {
        request.tint_percent = parse_tint_percent(text.substr(colon + 1));
    }
    return request;
}

int parse_tint_percent(const std::string& text) {
    if (text.empty() || text[0] < '0' || text[0] > '9') return 0;
    char* end = nullptr;
    const long percent = std::strtol(text.c_str(), &end, 10);
    if (!end || *end != '\0' || percent < 1 || percent > 100) return 0;
    return static_cast<int>(percent);
}

int glass_tint_from_environment() {
    wchar_t value[16] = {};
    const DWORD length = GetEnvironmentVariableW(L"ZHIYI_GLASS_TINT", value, 16);
    if (length == 0 || length >= 16) return 0;
    std::string text;
    for (DWORD i = 0; i < length; ++i) {
        if (value[i] > 0x7F) return 0;  // a percent is ASCII digits
        text += static_cast<char>(value[i]);
    }
    return parse_tint_percent(text);
}

BackdropPlan plan_backdrop(const BackdropFacts& facts) {
    BackdropPlan plan;
    const bool on_screen = !facts.offscreen && facts.composition_enabled;
    // High contrast: system colours, square (NOTES §1). A skin on the backdrop has no region
    // (DWM would not blur under one), so Windows 11 rounds it too.
    plan.square = facts.glass_style && facts.high_contrast;
    plan.dwm_corners = (facts.glass_style || facts.wants_backdrop) && !plan.square &&
                       on_screen && facts.os_build >= kWindows11Build;

    BackdropMethod method = facts.request.method;
    if (method == BackdropMethod::kAuto) {
        method = facts.os_build >= kAcrylicAccentMinBuild ? BackdropMethod::kBlur
                                                          : BackdropMethod::kOpaque;
    }
    if ((method == BackdropMethod::kSystem && facts.os_build < kSystemBackdropMinBuild) ||
        ((method == BackdropMethod::kAccent || method == BackdropMethod::kBlur) &&
         facts.os_build < kAcrylicAccentMinBuild)) {
        method = BackdropMethod::kOpaque;
    }
    const bool translucent = method != BackdropMethod::kOpaque && facts.wants_backdrop &&
                             on_screen && !facts.high_contrast && facts.transparency_enabled &&
                             !facts.remote_session && !facts.battery_saver && facts.direct2d;
    plan.method = translucent ? method : BackdropMethod::kOpaque;
    plan.translucent = translucent;
    // The blur is on a layered window: DWM neither rounds it nor draws its border and shadow
    // (its window region would stop that anyway), so the box draws its corners and edge.
    plan.layered = translucent && method == BackdropMethod::kBlur;
    if (plan.layered) plan.dwm_corners = false;
    plan.tint_alpha = translucent ? (facts.request.tint_percent > 0
                                         ? facts.request.tint_percent / 100.0f
                                     : facts.dark ? kDarkTintAlpha
                                                  : kLightTintAlpha)
                                  : 0.0f;
    plan.draw_edge = facts.glass_style && !plan.dwm_corners;
    return plan;
}

DWORD read_windows_build() {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    static const DWORD build = [] {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto get_version =
            ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))
                  : nullptr;
        OSVERSIONINFOW info = {sizeof(info)};
        if (!get_version || get_version(&info) != 0) return DWORD{0};
        return info.dwBuildNumber;
    }();
    return build;
}

BackdropFacts read_backdrop_facts() {
    BackdropFacts facts;
    facts.high_contrast = high_contrast_on();
    facts.transparency_enabled = system_transparency_enabled();
    BOOL composition = FALSE;
    facts.composition_enabled = SUCCEEDED(DwmIsCompositionEnabled(&composition)) && composition;
    facts.remote_session = GetSystemMetrics(SM_REMOTESESSION) != 0;
    SYSTEM_POWER_STATUS power = {};
    facts.battery_saver = GetSystemPowerStatus(&power) && power.SystemStatusFlag == 1;
    facts.os_build = read_windows_build();
    return facts;
}

void apply_backdrop(HWND hwnd, const BackdropPlan& plan, bool dark, const Color& border,
                    const Color& accent_tint) {
    if (!hwnd) return;
    const DWORD build = read_windows_build();
    if (build >= kWindows11Build) {
        // No window region with these: DWM does not round or shadow a window that has one. The
        // layered blur window has a region; DWMWCP_ROUND is set there too, in case a Windows
        // version rounds the blur under the region.
        const int corner = plan.dwm_corners || plan.layered ? kCornerRound : kCornerDoNotRound;
        DwmSetWindowAttribute(hwnd, kDwmWindowCornerPreference, &corner, sizeof(corner));
        // DWM takes an opaque border colour (the edge mixed onto the box, NOTES §3).
        const COLORREF border_color =
            plan.dwm_corners ? RGB(border.r, border.g, border.b) : kDwmColorDefault;
        DwmSetWindowAttribute(hwnd, kDwmBorderColor, &border_color, sizeof(border_color));
    }
    if (build >= kAcrylicAccentMinBuild) {
        const BOOL dark_mode = dark ? TRUE : FALSE;  // the system tint follows
        DwmSetWindowAttribute(hwnd, kDwmUseImmersiveDarkMode, &dark_mode, sizeof(dark_mode));
    }
    // The client area's alpha shows the backdrop only on a frame extended over it (a layered
    // window's alpha is its own).
    const MARGINS margins = plan.translucent && !plan.layered ? MARGINS{-1, -1, -1, -1}
                                                              : MARGINS{0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    if (build >= kSystemBackdropMinBuild) {
        const int type =
            plan.translucent && plan.method == BackdropMethod::kSystem ? kBackdropTransient
                                                                       : kBackdropNone;
        DwmSetWindowAttribute(hwnd, kDwmSystemBackdropType, &type, sizeof(type));
    }
    if (build >= kAcrylicAccentMinBuild) {
        const bool acrylic = plan.translucent && plan.method == BackdropMethod::kAccent;
        const bool blur = plan.translucent && plan.method == BackdropMethod::kBlur;
        const DWORD gradient = acrylic ? (static_cast<DWORD>(kAccentTintAlpha) << 24) |
                                             (static_cast<DWORD>(accent_tint.b) << 16) |
                                             (static_cast<DWORD>(accent_tint.g) << 8) |
                                             accent_tint.r
                                       : 0;
        set_accent(hwnd,
                   acrylic ? kAccentAcrylicBlurBehind : blur ? kAccentBlurBehind : kAccentDisabled,
                   gradient);
    }
}

}  // namespace cxxime
