// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The settings pages by name: the Win32 window's thirteen (enum Panel in editor_app.h, the same order), the
// WebView2 window's fourteen (settings/web/ui.js PAGES: the same ids and the Voice page), and where the IME's
// "open settings at ..." requests (SettingsPanel, settings_route.h) land in each.

#ifndef CXXIME_SETTINGS_SETTINGS_PAGES_H_
#define CXXIME_SETTINGS_SETTINGS_PAGES_H_

#include <cstring>
#include <string>

#include <cxxime/settings_route.h>

namespace cxxime {
namespace settings {

inline constexpr int kPageCount = 13;
// In the order of enum Panel (editor_app.h) and of the list on the left.
inline constexpr const char* kPageIds[kPageCount] = {
    "general",  "skin",   "fuzzy",    "keys",    "dictionary", "wordlists", "phrases",
    "learning", "models", "advanced", "privacy", "update",     "about"};

// The page of `id`; -1 for a name that is no page.
inline int page_index(const std::string& id) {
    for (int i = 0; i < kPageCount; ++i) {
        if (id == kPageIds[i]) return i;
    }
    return -1;
}

inline const char* page_id(int index) {
    return index >= 0 && index < kPageCount ? kPageIds[index] : kPageIds[0];
}

// The page a request from the IME opens.
inline int page_for_route(SettingsPanel panel) {
    switch (panel) {
    case SettingsPanel::kCandidate:
    case SettingsPanel::kLayout:  // font size, layout, page size: on the Skin page now
        return 1;                 // skin
    case SettingsPanel::kShortcuts:
        return 3;  // keys
    case SettingsPanel::kDictionary:
        return 4;
    case SettingsPanel::kWordLists:
        return 5;
    case SettingsPanel::kVoice:  // the Win32 window has no Voice page: its Models page has the voice row
        return 8;
    case SettingsPanel::kDiagnostics:
        return 10;  // privacy
    case SettingsPanel::kUpdate:
        return 11;
    case SettingsPanel::kAbout:
        return 12;
    default:
        return 0;
    }
}

// ---- The WebView2 window's pages (2026-12-10, dev/settings_models_pages/DESIGN.md 5.2): the Win32 window's
// thirteen and the Voice page between Phrases and Learning (settings/web/ui.js PAGES, the same order). The
// Win32 table above stays as it is (enum Panel, the --page of the old window).
inline constexpr int kWebPageCount = 14;
inline constexpr const char* kWebPageIds[kWebPageCount] = {
    "general", "skin",   "fuzzy",    "keys",    "dictionary", "wordlists", "phrases",
    "voice",   "learning", "models", "advanced", "privacy",   "update",    "about"};

inline int web_page_index(const std::string& id) {
    for (int i = 0; i < kWebPageCount; ++i) {
        if (id == kWebPageIds[i]) return i;
    }
    return -1;
}

inline const char* web_page_id(int index) {
    return index >= 0 && index < kWebPageCount ? kWebPageIds[index] : kWebPageIds[0];
}

// The WebView2 page a request from the IME opens: the Win32 window's, voice input on the Voice page.
inline int web_page_for_route(SettingsPanel panel) {
    if (panel == SettingsPanel::kVoice) return web_page_index("voice");
    return web_page_index(page_id(page_for_route(panel)));
}

// The Win32 page "open in the old settings" opens for WebView2 page `id`: the same page, the Voice page's
// settings on the Models page; "" for a name that is no page.
inline std::string legacy_page_for(const std::string& id) {
    if (id == "voice") return "models";
    return page_index(id) >= 0 ? id : std::string();
}

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SETTINGS_PAGES_H_
