// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TEXT_SERVICE_PROFILE_H_
#define CXXIME_TEXT_SERVICE_PROFILE_H_

#include <windows.h>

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

} // namespace cxxime

#endif // CXXIME_TEXT_SERVICE_PROFILE_H_
