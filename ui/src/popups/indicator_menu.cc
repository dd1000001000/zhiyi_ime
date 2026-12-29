// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/popups/indicator_menu.h>

#include <algorithm>
#include <cmath>

#include <cxxime/window_position.h>

#include "popup_drawing.h"

namespace cxxime {

namespace {

using Microsoft::WRL::ComPtr;

// Sizes in DIPs.
constexpr float kShadow = 12.0f;     // room around the menu for its shadow
constexpr float kRadius = 8.0f;
constexpr float kPadding = 4.0f;     // between the menu's edge and its rows
constexpr float kRowHeight = 30.0f;
constexpr float kGroupGap = 9.0f;    // with the line between two groups
constexpr float kTextLeft = 32.0f;   // in a row: the tick stands before the text
constexpr float kTextRight = 24.0f;
constexpr float kTextSize = 14.0f;
constexpr float kLeastWidth = 160.0f;

struct Colors {
    D2D1_COLOR_F back, text, border, lit, lit_text;
};

Colors colors_of(bool dark, bool high_contrast) {
    if (high_contrast) {
        const D2D1_COLOR_F text = d2d_color(GetSysColor(COLOR_WINDOWTEXT));
        return {d2d_color(GetSysColor(COLOR_WINDOW)), text, text, d2d_color(GetSysColor(COLOR_HIGHLIGHT)),
                d2d_color(GetSysColor(COLOR_HIGHLIGHTTEXT))};
    }
    const D2D1_COLOR_F text = D2D1::ColorF(dark ? 0xFFFFFF : 0x1A1A1A);
    return {D2D1::ColorF(dark ? 0x2C2C2C : 0xF9F9F9), text, D2D1::ColorF(dark ? 0x484848 : 0xD6D6D6),
            D2D1::ColorF(dark ? 0x3E3E3E : 0xE8E8E8), text};
}

}  // namespace

bool IndicatorMenuContent::draw(PopupCanvas& canvas, const PopupPlace& place, PopupHit hover, bool /*pressed*/) {
    rows_.clear();
    IDWriteFactory* const dwrite = canvas.dwrite();
    if (!dwrite || view.rows.empty()) return false;
    PopupStyle style;
    style.table = view.chinese ? "zh-CN" : "en-US";
    const ComPtr<IDWriteTextFormat> format = popup_text_format(dwrite, style, kTextSize);
    if (!format) return false;
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    float width = kLeastWidth, height = 2 * kPadding;
    std::vector<ComPtr<IDWriteTextLayout>> labels;
    for (const ImeMenuRow& row : view.rows) {
        ComPtr<IDWriteTextLayout> label;
        DWRITE_TEXT_METRICS metrics = {};
        if (FAILED(dwrite->CreateTextLayout(row.label.c_str(), static_cast<UINT32>(row.label.size()), format.Get(), 1000.0f,
                                            kRowHeight, label.GetAddressOf())) ||
            FAILED(label->GetMetrics(&metrics))) {
            return false;
        }
        labels.push_back(label);
        width = (std::max)(width, std::ceil(2 * kPadding + kTextLeft + metrics.width + kTextRight));
        height += kRowHeight + (row.starts_group ? kGroupGap : 0);
    }
    // Smaller on a screen it does not fit on.
    scale_ = (std::min)(place.scale, (place.work.bottom - place.work.top) / height);

    const auto pixels = [&](float dips) { return static_cast<LONG>(std::ceil(dips * scale_)); };
    ID2D1DCRenderTarget* const target = canvas.begin({pixels(width + 2 * kShadow), pixels(height + 2 * kShadow)}, scale_);
    if (!target) return false;
    ComPtr<ID2D1SolidColorBrush> brush;
    target->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.035f), brush.GetAddressOf());
    if (brush) {
        const Colors colors = colors_of(view.dark, place.high_contrast);
        const float right = kShadow + width;
        const auto box = [&](float grow, float down) {
            return D2D1::RoundedRect(
                D2D1::RectF(kShadow - grow, kShadow - grow + down, right + grow, kShadow + height + grow + down),
                kRadius + grow, kRadius + grow);
        };
        if (!place.high_contrast) {
            for (int i = 6; i >= 1; --i) target->FillRoundedRectangle(box(i * 1.6f, 2.0f), brush.Get());
        }
        brush->SetColor(colors.back);
        target->FillRoundedRectangle(box(0, 0), brush.Get());
        brush->SetColor(colors.border);
        target->DrawRoundedRectangle(box(0, 0), brush.Get(), 1.0f);

        float top = kShadow + kPadding;
        for (std::size_t i = 0; i < view.rows.size(); ++i) {
            const ImeMenuRow& row = view.rows[i];
            if (row.starts_group) {
                const float line = top + kGroupGap / 2;
                brush->SetColor(colors.border);
                target->DrawLine({kShadow, line}, {right, line}, brush.Get(), 1.0f);
                top += kGroupGap;
            }
            const D2D1_RECT_F rect = {kShadow + kPadding, top, right - kPadding, top + kRowHeight};
            rows_.push_back({rect, row.command});
            const bool lit = hover == PopupHit{PopupTarget::kMenuItem, static_cast<std::uint32_t>(row.command)};
            if (lit) {
                brush->SetColor(colors.lit);
                target->FillRoundedRectangle({rect, 4.0f, 4.0f}, brush.Get());
            }
            brush->SetColor(lit ? colors.lit_text : colors.text);
            if (row.checked) {
                const float x = rect.left + 10.0f, y = top + kRowHeight / 2;
                target->DrawLine({x, y}, {x + 4.0f, y + 4.0f}, brush.Get(), 1.5f);
                target->DrawLine({x + 4.0f, y + 4.0f}, {x + 12.0f, y - 4.5f}, brush.Get(), 1.5f);
            }
            target->DrawTextLayout({rect.left + kTextLeft, top}, labels[i].Get(), brush.Get());
            top += kRowHeight;
        }
    }
    return canvas.end() && brush;
}

POINT IndicatorMenuContent::position(SIZE size, const PopupPlace& place) const {
    const LONG shadow = std::lround(kShadow * scale_);
    const int width = size.cx - 2 * shadow, height = size.cy - 2 * shadow;
    LONG top = view.button.top - height;
    if (top < place.work.top) top = view.button.bottom;
    const POINT at = clamp_window_position_to_work_area(view.x, top, width, height, place.work);
    return {at.x - shadow, at.y - shadow};
}

PopupHit IndicatorMenuContent::hit(POINT pixel) const {
    const float x = pixel.x / scale_, y = pixel.y / scale_;
    for (const auto& [rect, command] : rows_) {
        if (x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom) {
            return {PopupTarget::kMenuItem, static_cast<std::uint32_t>(command)};
        }
    }
    return {};
}

void IndicatorMenuContent::clear() {
    view = {};
    rows_.clear();
}

IndicatorMenu::IndicatorMenu(std::function<void(ImeMenuCommand)> chosen, std::function<bool()> left,
                             std::function<bool(POINT*)> pressed)
    : chosen_(std::move(chosen)),
      window_({L"Zhiyi IME Menu", false, std::move(pressed), std::move(left)}, content_,
              [this](PopupHit hit) { on_hit(hit); }) {}

bool IndicatorMenu::show(HWND owner, IndicatorMenuView view) {
    content_.view = std::move(view);
    return window_.show(owner, nullptr, true);
}

void IndicatorMenu::on_hit(PopupHit hit) {
    if (hit.target != PopupTarget::kMenuItem) return;
    const auto chosen = chosen_;
    window_.hide();
    chosen(static_cast<ImeMenuCommand>(hit.item));
}

}  // namespace cxxime
