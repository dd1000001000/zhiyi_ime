// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The glass candidate window (User 2026-12-09, design dev/candidate_glass/NOTES.md): the built-in
// light and dark themes drawn over a DWM backdrop, "follow system" for their light/dark choice,
// and the opaque fallback. User skins keep their old look (config_skin.h freezes the old built-in
// colours they are based on); one with "glass": true gets the backdrop only.
//
// Everything that decides is a pure function of facts read from the system, so the tests can
// give any facts; the readers of the real system are separate.
#ifndef CXXIME_CANDIDATE_GLASS_H_
#define CXXIME_CANDIDATE_GLASS_H_

#include <string>

#include <windows.h>

#include <cxxime/config.h>
#include <cxxime/render_context.h>

namespace cxxime {

// NOTES §1: the glass look's colours. `dark`: the dark theme.
GlassColors glass_colors(bool dark);
// The glass look's theme colours: the opaque fallback's (what the old fields carry).
Theme glass_theme(bool dark);
// The colours of the glass look in high contrast: the system's (COLOR_WINDOW / WINDOWTEXT /
// HIGHLIGHT / HIGHLIGHTTEXT), no gradients, no translucency.
GlassColors high_contrast_glass_colors(const Theme& system_theme);

// The colour scheme the candidate window shows: with "follow system" (and no skin, which is one
// look) moon_light or moon_dark as Windows' app mode says, else config.theme.
std::string resolve_candidate_scheme(const Config& config, bool system_uses_light_apps);
// Whether `scheme` is one of the built-in themes that are the glass look.
bool is_glass_scheme(const std::string& scheme);
// build_theme_from_config with the app mode given (tests); build_theme_from_config reads it.
Theme build_theme_from_config(const Config& config, bool system_uses_light_apps);

// HKCU\...\Themes\Personalize AppsUseLightTheme (missing or unreadable: light, as Windows).
bool system_apps_use_light_theme();
// HKCU\...\Themes\Personalize EnableTransparency (missing or unreadable: on, as Windows).
bool system_transparency_enabled();

// How the backdrop is made. kAuto picks by Windows version; the others force one (the
// style.candidate_backdrop switch, docs/candidate-window.md, for trying them on a real desktop).
// Desktop probe 2026-12-09 (Windows 11 26300, dev/candidate_glass/glass_probe.cc): both acrylic
// ways (kSystem, kAccent) come out as a light, practically opaque grey slab on Windows 11 light,
// because Windows adds its own heavy luminosity and tint layer; only the plain blur (kBlur) on a
// layered window looks like glass. So kAuto is kBlur; kSystem and kAccent stay for testing.
enum class BackdropMethod {
    kAuto,
    kBlur,    // WS_EX_LAYERED + UpdateLayeredWindow + SetWindowCompositionAttribute
              // ACCENT_ENABLE_BLURBEHIND (plain blur, no acrylic noise or luminosity; 10 1803+)
    kSystem,  // DWMWA_SYSTEMBACKDROP_TYPE = DWMSBT_TRANSIENTWINDOW (Windows 11 22H2+)
    kAccent,  // SetWindowCompositionAttribute ACCENT_ENABLE_ACRYLICBLURBEHIND (10 1803+, 11)
    kOpaque,  // no backdrop: the opaque fallback
};

struct BackdropRequest {
    BackdropMethod method = BackdropMethod::kAuto;
    int tint_percent = 0;  // the box's own tint over the backdrop, 1-100; 0: the default
};

// "auto", "blur", "system", "accent" or "opaque", optionally ":<tint percent>" ("blur:60");
// anything else is auto.
BackdropRequest parse_backdrop_request(const std::string& text);
// A tint percent 1-100 from text ("55"); 0 for anything else (ZHIYI_GLASS_TINT).
int parse_tint_percent(const std::string& text);
// The dev switch ZHIYI_GLASS_TINT=<percent> of this process (0: not set or not a percent). It
// replaces the configured tint (docs/candidate-window.md; read when the window is made).
int glass_tint_from_environment();

// The default tint of the built-in glass over the blur (NOTES §1): light 70 %, dark 75 %, the
// most transparent that keeps every text colour at WCAG AA over the worst backdrop.
inline constexpr float kLightTintAlpha = 179 / 255.0f;
inline constexpr float kDarkTintAlpha = 191 / 255.0f;

// The Windows builds the backdrops need.
inline constexpr DWORD kWindows11Build = 22000;             // DWMWA_WINDOW_CORNER_PREFERENCE
inline constexpr DWORD kSystemBackdropMinBuild = 22621;     // DWMWA_SYSTEMBACKDROP_TYPE
inline constexpr DWORD kAcrylicAccentMinBuild = 17134;      // Windows 10 1803

struct BackdropFacts {
    bool wants_backdrop = false;   // Theme::backdrop
    bool glass_style = false;      // Theme::glass_style (a skin's corners are its own)
    bool high_contrast = false;
    bool transparency_enabled = true;
    bool composition_enabled = true;  // DwmIsCompositionEnabled
    bool remote_session = false;      // SM_REMOTESESSION
    bool battery_saver = false;       // SYSTEM_POWER_STATUS::SystemStatusFlag
    bool direct2d = true;             // GDI cannot draw alpha
    bool offscreen = false;           // previews and tests: never on screen
    bool dark = false;                // the dark glass (its default tint)
    DWORD os_build = 0;               // 0: unknown
    BackdropRequest request;
};

struct BackdropPlan {
    BackdropMethod method = BackdropMethod::kOpaque;  // kBlur, kSystem, kAccent or kOpaque
    bool translucent = false;      // the backdrop shows through the box
    bool layered = false;          // kBlur: a WS_EX_LAYERED window presented with
                                   // UpdateLayeredWindow, shaped by a rounded window region
    bool dwm_corners = false;      // DWMWA_WINDOW_CORNER_PREFERENCE rounds the window (and
                                   // draws its border and shadow): no window region
    bool square = false;           // high contrast: no rounding at all
    bool draw_edge = false;        // DWM draws no border: the box draws its 1 px edge
    float tint_alpha = 0.0f;       // the box's tint over the backdrop (translucent only)
};

// What a window of `facts` gets. Translucent needs the backdrop wanted, no high contrast,
// transparency effects on, composition, no remote session or battery saver, Direct2D, and a
// Windows with the method (kAuto: kBlur from 1803; kSystem needs 22H2, kAccent 1803).
BackdropPlan plan_backdrop(const BackdropFacts& facts);

// The real facts (everything but wants_backdrop, glass_style, direct2d, offscreen, request).
BackdropFacts read_backdrop_facts();
DWORD read_windows_build();

// Puts `plan` on `hwnd`: corner preference, border colour, dark mode, frame extension and the
// system backdrop or accent; everything off for an opaque plan. A kBlur plan is for a layered
// window: the blur accent and DWMWCP_ROUND, no frame extension (the window region shapes it).
// `border`: DWM's border colour (opaque); `accent_tint`: the accent's own tint (kAccent).
void apply_backdrop(HWND hwnd, const BackdropPlan& plan, bool dark, const Color& border,
                    const Color& accent_tint);

}  // namespace cxxime

#endif  // CXXIME_CANDIDATE_GLASS_H_
