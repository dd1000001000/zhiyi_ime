// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The thirteen settings pages by name, shared by the Win32 window (enum Panel in editor_app.h, the
// same order) and the WebView2 one (settings/web/ui.js PAGES, the same ids), and where the IME's
// "open settings at ..." requests (SettingsPanel, settings_route.h) land.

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
    case SettingsPanel::kVoice:  // voice input is the Models page's voice row (2026-12-08)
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

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SETTINGS_PAGES_H_
