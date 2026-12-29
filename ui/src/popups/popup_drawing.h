// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the pictures of several popups need.
#ifndef CXXIME_UI_SRC_POPUP_DRAWING_H_
#define CXXIME_UI_SRC_POPUP_DRAWING_H_

#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cxxime/popup_views.h>

namespace cxxime {

inline D2D1_COLOR_F d2d_color(COLORREF color, float alpha = 1.0f) {
    return D2D1::ColorF(GetRValue(color) / 255.0f, GetGValue(color) / 255.0f, GetBValue(color) / 255.0f, alpha);
}

// In the style's font, else the language's own (Traditional text in a Traditional font, so the glyphs are not the
// mainland shapes). Null: it cannot be made.
inline Microsoft::WRL::ComPtr<IDWriteTextFormat> popup_text_format(IDWriteFactory* dwrite, const PopupStyle& style, float size) {
    const bool traditional = style.table == "zh-TW";
    const wchar_t* font = !style.font.empty() ? style.font.c_str()
                          : traditional       ? L"Microsoft JhengHei UI"
                                              : L"Microsoft YaHei UI";
    const wchar_t* locale = style.table == "en-US" ? L"en-us" : traditional ? L"zh-tw" : L"zh-cn";
    Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
    dwrite->CreateTextFormat(font, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                             locale, format.GetAddressOf());
    return format;
}

}  // namespace cxxime

#endif  // CXXIME_UI_SRC_POPUP_DRAWING_H_
