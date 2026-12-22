// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The settings pages by name (settings/web/ui.js PAGES, the same order) and where the IME's "open
// settings at ..." requests (SettingsPanel, settings_route.h) land.

#ifndef CXXIME_SETTINGS_SETTINGS_PAGES_H_
#define CXXIME_SETTINGS_SETTINGS_PAGES_H_

#include <string>

#include <cxxime/settings_route.h>

namespace cxxime {
namespace settings {

// 2026-12-10 (dev/settings_models_pages/DESIGN.md 5.2): the Voice page between Phrases and Learning. Issue
// #62: Languages & input ("input") is the first page and holds what the Fuzzy page had. Issue #78: Profile
// before Privacy. Playground (experiments) after Advanced.
inline constexpr int kWebPageCount = 16;
inline constexpr const char* kWebPageIds[kWebPageCount] = {
    "input",    "general", "skin",     "keys",       "dictionary", "wordlists", "phrases", "voice",
    "learning", "models",  "advanced", "playground", "profile",    "privacy",   "update",  "about"};

// The page of `id`; the old "fuzzy" is the input page (its settings are there now). -1 for no page.
inline int web_page_index(const std::string& id) {
    const std::string name = id == "fuzzy" ? std::string("input") : id;
    for (int i = 0; i < kWebPageCount; ++i) {
        if (name == kWebPageIds[i]) return i;
    }
    return -1;
}

inline const char* web_page_id(int index) {
    return index >= 0 && index < kWebPageCount ? kWebPageIds[index] : kWebPageIds[0];
}

// The page a request from the IME opens.
inline int web_page_for_route(SettingsPanel panel) {
    switch (panel) {
    case SettingsPanel::kInput:
        return web_page_index("input");
    case SettingsPanel::kCandidate:
    case SettingsPanel::kLayout:  // font size, layout, page size: on the Skin page now
        return web_page_index("skin");
    case SettingsPanel::kShortcuts:
        return web_page_index("keys");
    case SettingsPanel::kDictionary:
        return web_page_index("dictionary");
    case SettingsPanel::kWordLists:
        return web_page_index("wordlists");
    case SettingsPanel::kVoice:
        return web_page_index("voice");
    case SettingsPanel::kDiagnostics:
        return web_page_index("privacy");
    case SettingsPanel::kUpdate:
        return web_page_index("update");
    case SettingsPanel::kAbout:
        return web_page_index("about");
    default:
        return web_page_index("general");
    }
}

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SETTINGS_PAGES_H_
