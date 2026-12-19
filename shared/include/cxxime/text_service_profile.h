// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TEXT_SERVICE_PROFILE_H_
#define CXXIME_TEXT_SERVICE_PROFILE_H_

#include <windows.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

inline constexpr CLSID kTextServiceClsid = {
    0x4eac2df0,
    0xf298,
    0x453e,
    {0xbd, 0x4a, 0xb4, 0xb3, 0xd3, 0x57, 0x97, 0x18},
};

inline constexpr GUID kTextServiceProfileGuid = {
    0x3ef70cbb,
    0xaa69,
    0x4cbc,
    {0xb4, 0x2f, 0xda, 0x5b, 0x90, 0xfc, 0x96, 0xf5},
};

// The main profile, and the fallback language for text when the active one is unknown.
inline constexpr LANGID kTextServiceLanguageId =
    MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);

// Issue #62: one text service (same CLSID and profile GUID) under every Chinese language of
// Windows, so users in Taiwan, Hong Kong, Macau and Singapore find it without adding
// Chinese (Simplified) first. Registration and removal both walk this list; the settings
// stay one global set whichever profile is active.
inline constexpr LANGID kTextServiceLanguageIds[] = {
    MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED),  // 0x0804 zh-CN
    MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL), // 0x0404 zh-TW
    MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_HONGKONG),    // 0x0C04 zh-HK
    MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_MACAU),       // 0x1404 zh-MO
    MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SINGAPORE),   // 0x1004 zh-SG
};

inline constexpr bool is_text_service_language(LANGID langid) {
    for (LANGID id : kTextServiceLanguageIds) {
        if (id == langid) return true;
    }
    return false;
}

// Profiles under Traditional Chinese languages (TW, HK, MO) carry the Traditional name.
inline constexpr bool is_traditional_chinese_language(LANGID langid) {
    return PRIMARYLANGID(langid) == LANG_CHINESE &&
           (SUBLANGID(langid) == SUBLANG_CHINESE_TRADITIONAL ||
            SUBLANGID(langid) == SUBLANG_CHINESE_HONGKONG ||
            SUBLANGID(langid) == SUBLANG_CHINESE_MACAU);
}

// The Chinese language of Windows a BCP-47 tag from the user's language list names, as one of
// kTextServiceLanguageIds; 0 for anything else. Takes both tag styles ("zh-Hant-TW", "zh-TW").
// The region decides; without one the script does (Hant -> zh-TW, otherwise zh-CN).
inline LANGID text_service_langid_for_tag(std::wstring_view tag) {
    auto lower = [](std::wstring_view part) {
        std::wstring text(part);
        for (wchar_t& c : text) {
            if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
        }
        return text;
    };
    std::vector<std::wstring> parts;
    for (size_t start = 0; start <= tag.size();) {
        size_t end = tag.find_first_of(L"-_", start);
        if (end == std::wstring_view::npos) end = tag.size();
        parts.push_back(lower(tag.substr(start, end - start)));
        start = end + 1;
    }
    if (parts.empty() || parts[0] != L"zh") return 0;

    bool traditional = false;
    for (size_t i = 1; i < parts.size(); ++i) {
        const std::wstring& part = parts[i];
        if (part == L"hant") traditional = true;
        if (part == L"cn") return MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
        if (part == L"sg") return MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SINGAPORE);
        if (part == L"tw") return MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL);
        if (part == L"hk") return MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_HONGKONG);
        if (part == L"mo") return MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_MACAU);
    }
    return traditional ? MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL)
                       : MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
}

// Which profiles are switched on at install: the main one (zh-CN) always, the other Chinese
// languages only when a user of the machine has that language. The rest stay registered (they
// can be added in Windows Settings) but do not show up in the switcher.
inline bool text_service_language_enabled(LANGID langid, const std::vector<LANGID>& user_langids) {
    return langid == kTextServiceLanguageId ||
           std::find(user_langids.begin(), user_langids.end(), langid) != user_langids.end();
}

} // namespace cxxime

#endif // CXXIME_TEXT_SERVICE_PROFILE_H_
