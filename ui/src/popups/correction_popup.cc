// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/popups/correction_popup.h>

#include <algorithm>
#include <cmath>
#include <string>

#include <cxxime/popups/correction_layout.h>

#include "popup_drawing.h"

namespace cxxime {

namespace {

using Microsoft::WRL::ComPtr;

// Sizes in DIPs.
constexpr float kShadow = 12.0f;      // room around the window for its shadow
constexpr float kPadding = 16.0f, kPaddingY = 12.0f;
constexpr float kRadius = 10.0f;
constexpr float kMaxWidth = 560.0f;
constexpr float kRowSize = 13.0f;     // the text of the bottom row
constexpr float kRowHeight = 26.0f;
constexpr float kRowGap = 8.0f;       // above the bottom row
constexpr float kKeyPadding = 6.0f;   // inside a key's frame
constexpr float kLabelGap = 5.0f;     // between a key and its word
constexpr float kButtonGap = 14.0f;
constexpr float kTextGap = 6.0f;      // between the text on the screen and the window
constexpr float kScrollStep = 48.0f;
constexpr float kBoxOut = 2.0f;       // the frame of the present change stands out this much on each side

struct Colors {
    D2D1_COLOR_F back, text, grey, border, removed, added, hover;
};

Colors colors_of(const PopupStyle& style, bool high_contrast) {
    if (high_contrast) {  // the lines alone tell the changes
        const D2D1_COLOR_F text = d2d_color(GetSysColor(COLOR_WINDOWTEXT));
        return {d2d_color(GetSysColor(COLOR_WINDOW)), text, text, text, text, text, d2d_color(GetSysColor(COLOR_HOTLIGHT))};
    }
    const COLORREF back = style.background;
    const bool dark = GetRValue(back) * 299 + GetGValue(back) * 587 + GetBValue(back) * 114 < 128000;
    Colors colors = {d2d_color(back), d2d_color(style.text), d2d_color(style.hint), d2d_color(style.border)};
    colors.removed = dark ? D2D1::ColorF(0xFF8A80) : D2D1::ColorF(0xB3261E);
    colors.added = dark ? D2D1::ColorF(0x7DD69A) : D2D1::ColorF(0x0B6B3A);
    colors.hover = d2d_color(style.text);
    return colors;
}

struct Part {  // of the bottom row
    std::wstring key, label;
    PopupTarget target = PopupTarget::kNone;
    ComPtr<IDWriteTextLayout> key_layout, label_layout;
    float key_width = 0, label_width = 0;
    float width() const { return (key_layout ? key_width + 2 * kKeyPadding + kLabelGap : 0) + label_width; }
};

DWRITE_TEXT_METRICS metrics_of(const ComPtr<IDWriteTextLayout>& layout) {
    DWRITE_TEXT_METRICS metrics = {};
    if (layout) layout->GetMetrics(&metrics);
    return metrics;
}

// Where `change` stands in the text, a box for each line it is on.
std::vector<D2D1_RECT_F> change_boxes(IDWriteTextLayout* layout, const CorrectionText& shown, int change) {
    std::vector<D2D1_RECT_F> boxes;
    for (const CorrectionRun& run : shown.runs) {
        if (change < 0 || run.change != change) continue;
        const UINT32 start = static_cast<UINT32>(run.start), length = static_cast<UINT32>(run.length);
        UINT32 count = 0;
        layout->HitTestTextRange(start, length, 0, 0, nullptr, 0, &count);
        std::vector<DWRITE_HIT_TEST_METRICS> parts(count);
        if (FAILED(layout->HitTestTextRange(start, length, 0, 0, parts.data(), count, &count))) continue;
        for (const DWRITE_HIT_TEST_METRICS& part : parts) {
            const float right = part.left + part.width, bottom = part.top + part.height;
            if (boxes.empty() || part.top >= boxes.back().bottom - 1.0f) {
                boxes.push_back({part.left, part.top, right, bottom});
            } else {
                boxes.back().left = (std::min)(boxes.back().left, part.left);
                boxes.back().right = (std::max)(boxes.back().right, right);
            }
        }
    }
    return boxes;
}

}  // namespace

bool CorrectionPopup::set(const CorrectionView& view, const PopupStyle& style) {
    if (view.number != view_.number) scroll_ = 0.0f;
    view_ = view;
    style_ = style;
    reveal_ = reveal_ || view.reveal;
    return true;
}

void CorrectionPopup::clear() { *this = {}; }

bool CorrectionPopup::scroll(float notches) {
    scroll_ -= notches * kScrollStep;
    return true;
}

POINT CorrectionPopup::position(SIZE size, const PopupPlace& place) const {
    const LONG shadow = std::lround(kShadow * place.scale);
    const POINT at = place_correction(view_.text_on_screen, {size.cx - 2 * shadow, size.cy - 2 * shadow}, place.work,
                                      static_cast<int>(std::lround(kTextGap * place.scale)));
    return {at.x - shadow, at.y - shadow};
}

bool CorrectionPopup::draw(PopupCanvas& canvas, const PopupPlace& place, PopupHit hover, bool /*pressed*/) {
    IDWriteFactory* const dwrite = canvas.dwrite();
    if (!dwrite) return false;
    text_.Reset();
    run_ends_.clear();
    buttons_.clear();
    scale_ = place.scale;

    const float text_size = std::clamp(style_.font_size * 96.0f / 72.0f, 12.0f, 40.0f);  // as the candidates
    const auto make_layout = [&](const std::wstring& text, const ComPtr<IDWriteTextFormat>& format, float width) {
        ComPtr<IDWriteTextLayout> layout;
        dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), width, 100000.0f, layout.GetAddressOf());
        return layout;
    };
    const ComPtr<IDWriteTextFormat> text_format = popup_text_format(dwrite, style_, text_size);
    const ComPtr<IDWriteTextFormat> row_format = popup_text_format(dwrite, style_, kRowSize);
    if (!text_format || !row_format) return false;

    // The bottom row: the message, then the keys. A message alone is the whole window.
    const CorrectionWords& words = view_.words;
    std::vector<Part> row;
    if (!view_.message.empty()) row.push_back({L"", view_.message});
    if (!view_.text.empty()) {
        if (view_.can_apply) row.push_back({L"Enter", words.apply, PopupTarget::kApply});
        if (view_.can_copy) row.push_back({words.copy, L"", PopupTarget::kCopy});  // no key for it
        if (!view_.waiting && !view_.can_copy && !view_.changes.empty()) {
            const std::size_t count = view_.changes.size();
            const std::size_t present = view_.current >= 0 ? static_cast<std::size_t>(view_.current) : 0;
            const std::wstring& this_one = view_.changes[present].on ? words.skip_this : words.restore_this;
            if (count == 1) {
                row.push_back({L"1", this_one});
            } else if (count <= 9) {
                row.push_back({L"1\u2013" + std::to_wstring(count), words.skip_one});
            } else {
                row.push_back({L"\u2190 \u2192", words.select});
                row.push_back({words.space, view_.current >= 0 ? this_one : words.skip_this});
            }
        }
        row.push_back({L"Esc", words.cancel, PopupTarget::kCancel});
    }
    float row_width = 0;
    for (Part& part : row) {
        if (!part.key.empty()) part.key_layout = make_layout(part.key, row_format, 1000.0f);
        if (!part.label.empty()) part.label_layout = make_layout(part.label, row_format, 1000.0f);
        part.key_width = metrics_of(part.key_layout).widthIncludingTrailingWhitespace;
        part.label_width = metrics_of(part.label_layout).widthIncludingTrailingWhitespace;
        row_width += part.width() + (row_width > 0 ? kButtonGap : 0);
    }

    // The text.
    const float most_width = (std::min)(kMaxWidth, (place.work.right - place.work.left) / scale_);
    const float most_height = (place.work.bottom - place.work.top) * 0.6f / scale_;
    const CorrectionText shown = correction_text(view_);
    float text_width = 0, text_height = 0;
    if (!shown.text.empty()) {
        text_ = make_layout(shown.text, text_format, most_width - 2 * kPadding);
        const DWRITE_TEXT_METRICS metrics = metrics_of(text_);
        text_width = metrics.width;
        text_height = metrics.height;
    }
    const float width = (std::min)(most_width, std::ceil((std::max)(text_width, row_width) + 2 * kPadding));
    const float around = 2 * kPaddingY + kRowHeight + (text_ ? kRowGap : 0);
    const float seen = (std::min)(text_height, (std::max)(most_height - around, text_size * 2));
    const float height = std::ceil(around + seen);
    const std::vector<D2D1_RECT_F> boxes = text_ ? change_boxes(text_.Get(), shown, view_.current) : std::vector<D2D1_RECT_F>();
    if (reveal_ && !boxes.empty()) scroll_ = (std::min)((std::max)(scroll_, boxes.back().bottom - seen), boxes.front().top);
    reveal_ = false;
    scroll_ = std::clamp(scroll_, 0.0f, text_height - seen);
    text_rect_ = D2D1::RectF(kShadow + kPadding, kShadow + kPaddingY, kShadow + width - kPadding, kShadow + kPaddingY + seen);

    const auto pixels = [&](float dips) { return static_cast<LONG>(std::ceil(dips * scale_)); };
    ID2D1DCRenderTarget* const target = canvas.begin({pixels(width + 2 * kShadow), pixels(height + 2 * kShadow)}, scale_);
    if (!target) return false;
    ComPtr<ID2D1SolidColorBrush> brush;
    target->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.035f), brush.GetAddressOf());
    if (brush) {
        const Colors colors = colors_of(style_, place.high_contrast);
        const auto box = [&](float grow, float down) {
            return D2D1::RoundedRect(D2D1::RectF(kShadow - grow, kShadow - grow + down, kShadow + width + grow, kShadow + height + grow + down),
                                     kRadius + grow, kRadius + grow);
        };
        if (!place.high_contrast) {
            for (int i = 6; i >= 1; --i) target->FillRoundedRectangle(box(i * 1.6f, 2.0f), brush.Get());
        }
        brush->SetColor(colors.back);
        target->FillRoundedRectangle(box(0, 0), brush.Get());
        brush->SetColor(colors.border);
        target->DrawRoundedRectangle(box(0, 0), brush.Get(), 1.0f);

        if (text_) {
            ComPtr<ID2D1SolidColorBrush> grey, removed, added;
            target->CreateSolidColorBrush(colors.grey, grey.GetAddressOf());
            target->CreateSolidColorBrush(colors.removed, removed.GetAddressOf());
            target->CreateSolidColorBrush(colors.added, added.GetAddressOf());
            for (const CorrectionRun& run : shown.runs) {
                using Kind = CorrectionRun::Kind;
                const DWRITE_TEXT_RANGE range = {static_cast<UINT32>(run.start), static_cast<UINT32>(run.length)};
                run_ends_.push_back({run.start + run.length, run.change});
                if (run.kind == Kind::kRemoved) {
                    text_->SetDrawingEffect(removed.Get(), range);
                    text_->SetStrikethrough(TRUE, range);
                } else if (run.kind == Kind::kAdded) {
                    text_->SetDrawingEffect(added.Get(), range);
                    text_->SetUnderline(TRUE, range);
                } else if (run.kind != Kind::kPlain && run.kind != Kind::kNumber) {
                    text_->SetDrawingEffect(grey.Get(), range);
                }
            }
            const D2D1_RECT_F clip = {text_rect_.left - kPadding / 2, text_rect_.top, text_rect_.right + kPadding / 2, text_rect_.bottom};
            target->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            brush->SetColor(colors.text);
            for (const D2D1_RECT_F& box : boxes) {  // the present change: a frame, so not by colour alone
                const float x = text_rect_.left, y = text_rect_.top - scroll_;
                const D2D1_ROUNDED_RECT frame = {{x + box.left - kBoxOut, y + box.top + 1.0f, x + box.right + kBoxOut, y + box.bottom - 1.0f}, 4.0f, 4.0f};
                brush->SetOpacity(0.10f);
                target->FillRoundedRectangle(frame, brush.Get());
                brush->SetOpacity(1.0f);
                target->DrawRoundedRectangle(frame, brush.Get(), 1.5f);
            }
            target->DrawTextLayout(D2D1::Point2F(text_rect_.left, text_rect_.top - scroll_), text_.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            target->PopAxisAlignedClip();
            if (text_height > seen) {  // how much of the text is seen
                const float right = kShadow + width - 5.0f, bar = (std::max)(16.0f, seen * seen / text_height);
                const float top = text_rect_.top + (seen - bar) * (scroll_ / (text_height - seen));
                brush->SetColor(colors.border);
                target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(right - 3.0f, top, right, top + bar), 1.5f, 1.5f), brush.Get());
            }
        }

        float x = kShadow + kPadding;
        const float top = kShadow + height - kPaddingY - kRowHeight;
        const auto word = [&](const ComPtr<IDWriteTextLayout>& layout, float at) {
            target->DrawTextLayout(D2D1::Point2F(at, top + (kRowHeight - metrics_of(layout).height) / 2), layout.Get(), brush.Get());
        };
        for (const Part& part : row) {
            const float end = x + part.width();
            const bool lit = part.target != PopupTarget::kNone && hover.target == part.target;
            if (part.target != PopupTarget::kNone) buttons_.push_back({D2D1::RectF(x, top, end, top + kRowHeight), part.target});
            // A notice that is the whole window reads as text, the row's words as hints.
            const D2D1_COLOR_F words_color = lit ? colors.hover : !text_ ? colors.text : colors.grey;
            if (part.key_layout) {
                const float key_end = x + part.key_width + 2 * kKeyPadding;
                brush->SetColor(lit ? colors.hover : colors.grey);
                target->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 0.5f, top + 2.5f, key_end - 0.5f, top + kRowHeight - 2.5f), 4.0f, 4.0f), brush.Get(), 1.0f);
                brush->SetColor(colors.text);
                word(part.key_layout, x + kKeyPadding);
                x = key_end + kLabelGap;
            }
            brush->SetColor(words_color);
            if (part.label_layout) word(part.label_layout, x);
            x = end + kButtonGap;
        }
    }
    return canvas.end() && brush;
}

PopupHit CorrectionPopup::hit(POINT pixel) const {
    const float x = pixel.x / scale_, y = pixel.y / scale_;
    const auto inside = [&](const D2D1_RECT_F& rect) { return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom; };
    for (const Button& button : buttons_) {
        if (inside(button.rect)) return {button.target};
    }
    if (!text_ || !inside(text_rect_)) return {};
    BOOL trailing = FALSE, in_text = FALSE;
    DWRITE_HIT_TEST_METRICS metrics = {};
    if (FAILED(text_->HitTestPoint(x - text_rect_.left, y - text_rect_.top + scroll_, &trailing, &in_text, &metrics)) || !in_text) return {};
    for (const auto& [end, change] : run_ends_) {
        if (metrics.textPosition < end) return change < 0 ? PopupHit{} : PopupHit{PopupTarget::kChange, static_cast<std::uint32_t>(change)};
    }
    return {};
}

}  // namespace cxxime
