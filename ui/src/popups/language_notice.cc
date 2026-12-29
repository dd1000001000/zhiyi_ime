// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/popups/language_notice.h>

#include <cmath>

#include <cxxime/config.h>
#include <cxxime/render_context.h>
#include <cxxime/window_position.h>

#include "popup_drawing.h"

namespace cxxime {

namespace {

using Microsoft::WRL::ComPtr;

// Sizes in DIPs.
constexpr float kTextSize = 12.0f;
constexpr float kWidth = 20.0f;
constexpr float kHeight = 18.0f;
constexpr float kRadius = 4.0f;
constexpr float kTallestCaret = 256.0f;  // taller is a whole view, not a caret (as candidate_window.cc)

}  // namespace

LanguageNoticeLook language_notice_look(ImeMenuCommand language, bool dark, bool high_contrast) {
    LanguageNoticeLook look;
    COLORREF pale, deep, dark_text;  // light: deep on pale; dark: dark_text on deep
    switch (language) {
    case ImeMenuCommand::kEnglish:
        look.text = L"英";
        pale = RGB(0xEA, 0xF3, 0xDE), deep = RGB(0x27, 0x50, 0x0A), dark_text = RGB(0xC0, 0xDD, 0x97);
        break;
    case ImeMenuCommand::kTraditional:
        look.text = L"繁";
        pale = RGB(0xFA, 0xEE, 0xDA), deep = RGB(0x63, 0x38, 0x06), dark_text = RGB(0xFA, 0xC7, 0x75);
        break;
    case ImeMenuCommand::kMixedTyping:
        look.text = L"混";
        pale = RGB(0xEE, 0xED, 0xFE), deep = RGB(0x3C, 0x34, 0x89), dark_text = RGB(0xCE, 0xCB, 0xF6);
        break;
    default:
        look.text = L"中";
        pale = RGB(0xE6, 0xF1, 0xFB), deep = RGB(0x0C, 0x44, 0x7C), dark_text = RGB(0xB5, 0xD4, 0xF4);
        break;
    }
    look.background = dark ? deep : pale;
    look.color = dark ? dark_text : deep;
    if (high_contrast) {
        look.background = GetSysColor(COLOR_HIGHLIGHT);
        look.color = GetSysColor(COLOR_HIGHLIGHTTEXT);
    }
    return look;
}

bool draw_language_notice(PopupCanvas& canvas, const LanguageNoticeLook& look, float scale) {
    const SIZE size = {std::lround(kWidth * scale), std::lround(kHeight * scale)};
    ComPtr<IDWriteTextFormat> format;
    if (!canvas.dwrite() ||
        FAILED(canvas.dwrite()->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, kTextSize * scale,
                                                 L"zh-CN", format.GetAddressOf()))) {
        return false;
    }
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    // In pixels: DirectWrite smooths so small a character otherwise when it is scaled.
    ID2D1DCRenderTarget* const target = canvas.begin(size, 1.0f);
    if (!target) return false;
    const D2D1_RECT_F box = {0.0f, 0.0f, static_cast<float>(size.cx), static_cast<float>(size.cy)};
    ComPtr<ID2D1SolidColorBrush> brush;
    if (SUCCEEDED(target->CreateSolidColorBrush(d2d_color(look.background), brush.GetAddressOf()))) {
        target->FillRoundedRectangle({box, kRadius * scale, kRadius * scale}, brush.Get());
        brush->SetColor(d2d_color(look.color));
        target->DrawText(look.text, 1, format.Get(), box, brush.Get());
    }
    return canvas.end() && brush;
}

bool LanguageNotice::Content::draw(PopupCanvas& canvas, const PopupPlace& place, PopupHit, bool) {
    if (!MonitorFromRect(&caret, MONITOR_DEFAULTTONULL) || caret.bottom - caret.top > kTallestCaret * place.scale) return false;
    return draw_language_notice(canvas, language_notice_look(language, dark, place.high_contrast), place.scale);
}

POINT LanguageNotice::Content::position(SIZE size, const PopupPlace& place) const {
    return calculate_candidate_window_position(caret, size.cx, size.cy, kCandidateCaretGapPx, place.work,
                                               CandidatePlacementSide::Unset)
        .position;
}

void LanguageNotice::show(HWND owner, HWND view, RECT caret, ImeMenuCommand language, const Config& config, ULONGLONG since) {
    const ULONGLONG passed = GetTickCount64() - since, time = static_cast<ULONGLONG>(config.language_notice_ms);
    if (passed >= time || !transform_caret_to_physical(view, &caret)) return hide();
    content_.language = language;
    content_.caret = caret;
    try {
        content_.dark = is_dark(build_theme_from_config(config).background);
    } catch (...) {  // out of memory: it must not reach the program
        return hide();
    }
    content_.ms = static_cast<std::uint32_t>(time - passed);
    window_.show(owner, nullptr, true);
}

}  // namespace cxxime
