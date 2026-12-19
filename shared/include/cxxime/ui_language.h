// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Which UI string table (data/ui.<code>.json) a locale reads. Chinese has two tables:
// ui.zh-TW.json (Traditional; also Hong Kong and Macau until they get their own) and
// ui.zh-CN.json (Simplified; also Singapore). Settings, the voice bar and the IME menu agree
// through this header.
#ifndef CXXIME_UI_LANGUAGE_H_
#define CXXIME_UI_LANGUAGE_H_

#include <string>

#include <windows.h>

namespace cxxime {

// "zh-TW" for Traditional Chinese locales (zh-TW, zh-HK, zh-MO, zh-Hant, zh-Hant-*), "zh-CN"
// for any other Chinese locale (zh-CN, zh-SG, zh-Hans, zh), `locale` itself otherwise.
inline std::string ui_table_for_locale(const std::string& locale) {
    if (locale != "zh" && locale.rfind("zh-", 0) != 0) return locale;
    for (const char* traditional : {"zh-TW", "zh-HK", "zh-MO", "zh-Hant"}) {
        if (locale.rfind(traditional, 0) == 0) return "zh-TW";
    }
    return "zh-CN";
}

// The Windows display language as a locale name ("zh-HK", "en-US"); "en-US" when unknown.
inline std::string windows_ui_locale() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    if (LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name,
                         LOCALE_NAME_MAX_LENGTH, 0) <= 0) {
        return "en-US";
    }
    std::string out;
    for (const wchar_t* p = name; *p; ++p) out += static_cast<char>(*p < 0x80 ? *p : '?');
    return out;
}

// The table of Config::ui_language for the IME's own words (voice bar, menus): "zh-CN",
// "zh-TW" or "en-US". "auto" (or anything unknown) follows the Windows display language;
// languages without a table there read English.
inline std::string ime_ui_table(const std::string& ui_language) {
    std::string code = ui_language.rfind("zh", 0) == 0 || ui_language.rfind("en", 0) == 0
                           ? ui_language
                           : windows_ui_locale();
    code = ui_table_for_locale(code);
    return code == "zh-CN" || code == "zh-TW" ? code : "en-US";
}

}  // namespace cxxime

#endif  // CXXIME_UI_LANGUAGE_H_
