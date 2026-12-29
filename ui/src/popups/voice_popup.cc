// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/popups/voice_popup.h>

#include <algorithm>
#include <cmath>

#include "popup_drawing.h"

namespace cxxime {

namespace {

using Microsoft::WRL::ComPtr;
using Mode = VoiceView::Mode;

// Sizes in DIPs.
constexpr float kShadow = 10.0f;      // room around the bar for its shadow
constexpr float kHeight = 52.0f;
constexpr float kWidth = 236.0f;
constexpr float kWideWidth = 560.0f;  // with the text so far; the longest message
constexpr float kMessageWidth = 200.0f;  // the shortest
constexpr float kButton = 34.0f;      // the microphone and stop circles
constexpr float kSideGap = 9.0f;      // from the bar's end to a circle
constexpr float kBottomGap = 72.0f;   // above the bottom of the work area
constexpr float kTextSize = 13.0f;
constexpr float kMiddle = kShadow + kHeight / 2;
constexpr int kFewBars = 8;           // of the waveform beside a text or the seconds
constexpr float kFewBarsStep = 7.0f;

constexpr std::size_t kMostNewLevels = 4;  // more are played at once: the waveform does not fall behind
constexpr float kFall = 0.82f;             // what is left of a bar after a frame

struct Colors {
    COLORREF back, text, hint, border, accent, on_accent;
};

Colors colors_of(const PopupStyle& style, bool high_contrast) {
    if (!high_contrast) return {style.background, style.text, style.hint, style.border, style.accent, style.on_accent};
    const COLORREF text = GetSysColor(COLOR_WINDOWTEXT);
    return {GetSysColor(COLOR_WINDOW), text, text, text, GetSysColor(COLOR_HIGHLIGHT), GetSysColor(COLOR_HIGHLIGHTTEXT)};
}

COLORREF mix(COLORREF a, COLORREF b, float amount) {
    const auto channel = [&](BYTE x, BYTE y) { return static_cast<BYTE>(std::lround(x * (1.0f - amount) + y * amount)); };
    return RGB(channel(GetRValue(a), GetRValue(b)), channel(GetGValue(a), GetGValue(b)), channel(GetBValue(a), GetBValue(b)));
}

struct Pen {
    ID2D1RenderTarget* target;
    IDWriteTextFormat* format;
    ComPtr<ID2D1SolidColorBrush> brush;

    void color(COLORREF color, float alpha = 1.0f) { brush->SetColor(d2d_color(color, alpha)); }
    void circle(D2D1_POINT_2F center, float radius) { target->FillEllipse(D2D1::Ellipse(center, radius, radius), brush.Get()); }
    void box(float left, float top, float right, float bottom, float radius) {
        target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(left, top, right, bottom), radius, radius), brush.Get());
    }
    void line(float x1, float y1, float x2, float y2) {
        target->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush.Get(), 1.6f);
    }
    void text(const std::wstring& text, float left, float right) {
        target->DrawText(text.c_str(), static_cast<UINT32>(text.size()), format, D2D1::RectF(left, kShadow, right, kShadow + kHeight),
                         brush.Get());
    }
    // In a filled circle: a capsule, its holder and a stand.
    void microphone(D2D1_POINT_2F c, COLORREF back, float back_alpha, COLORREF fore) {
        color(back, back_alpha);
        circle(c, kButton / 2);
        color(fore);
        box(c.x - 3.2f, c.y - 9.0f, c.x + 3.2f, c.y + 2.5f, 3.2f);
        ComPtr<ID2D1Factory> factory;
        target->GetFactory(factory.GetAddressOf());
        ComPtr<ID2D1PathGeometry> path;
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(path.GetAddressOf())) && SUCCEEDED(path->Open(sink.GetAddressOf()))) {
            sink->BeginFigure(D2D1::Point2F(c.x - 6.5f, c.y - 2.0f), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(c.x + 6.5f, c.y - 2.0f), D2D1::SizeF(6.5f, 6.5f), 0.0f,
                                          D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            target->DrawGeometry(path.Get(), brush.Get(), 1.6f);
        }
        line(c.x, c.y + 4.5f, c.x, c.y + 8.0f);
        line(c.x - 3.5f, c.y + 8.0f, c.x + 3.5f, c.y + 8.0f);
    }
};

}  // namespace

bool VoicePopup::set(const VoiceView& view, const PopupStyle& style) {
    const bool goes_on = view.mode == view_.mode && view.level_count >= view_.level_count;
    if (!goes_on) {  // another recording, or none
        new_levels_.clear();
        levels_ = bars_ = {};
    }
    const std::size_t added = view.level_count - (goes_on ? view_.level_count : 0);
    new_levels_.insert(new_levels_.end(), view.levels.end() - (std::min)(added, view.levels.size()), view.levels.end());
    if (view.partial != view_.partial || style.font != style_.font || style.table != style_.table) fitted_room_ = 0.0f;
    const bool now = view.mode == Mode::kMessage || view.mode != view_.mode;
    view_ = view;
    style_ = style;
    find_monitor();
    return now;
}

void VoicePopup::clear() { *this = {}; }

// No window in front for a moment: it stays where it is.
void VoicePopup::find_monitor() {
    if (const HWND front = GetForegroundWindow()) monitor_ = MonitorFromWindow(front, MONITOR_DEFAULTTOPRIMARY);
}

RECT VoicePopup::anchor() const {
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor_ ? monitor_ : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &info);
    return info.rcMonitor;
}

void VoicePopup::frame() {
    seconds_ += style_.frame_ms / 1000.0f;
    find_monitor();
    while (!new_levels_.empty()) {
        std::copy(levels_.begin() + 1, levels_.end(), levels_.begin());
        levels_.back() = new_levels_.front() / 255.0f;
        new_levels_.pop_front();
        if (new_levels_.size() <= kMostNewLevels) break;
    }
    for (std::size_t i = 0; i < bars_.size(); ++i) bars_[i] = (std::max)(levels_[i], bars_[i] * kFall);
}

POINT VoicePopup::position(SIZE size, const PopupPlace& place) const {
    return {place.work.left + (place.work.right - place.work.left - size.cx) / 2,
            place.work.bottom - size.cy - std::lround((kBottomGap - kShadow) * place.scale)};
}

PopupHit VoicePopup::hit(POINT pixel) const {
    const float x = pixel.x / scale_ - stop_.x, y = pixel.y / scale_ - stop_.y;
    constexpr float kReach = kButton / 2 + 2;
    return view_.mode == Mode::kListening && x * x + y * y <= kReach * kReach ? PopupHit{PopupTarget::kStop} : PopupHit{};
}

// The fewest characters are cut off its start, found by halving; once, not every frame.
const std::wstring& VoicePopup::fit_partial(float room, const std::function<float(const std::wstring&)>& width_of) {
    if (room == fitted_room_ && scale_ == fitted_scale_) return fitted_;
    const std::wstring& text = view_.partial;
    fitted_ = text;
    if (width_of(text) > room) {
        const auto end_from = [&](std::size_t cut) {
            if (cut < text.size() && IS_LOW_SURROGATE(text[cut])) ++cut;  // not inside a pair
            return L"\u2026" + text.substr(cut);
        };
        std::size_t low = 1, high = text.size();
        while (low < high) {
            const std::size_t cut = (low + high) / 2;
            if (width_of(end_from(cut)) > room) {
                low = cut + 1;
            } else {
                high = cut;
            }
        }
        fitted_ = end_from(low);
    }
    fitted_room_ = room;
    fitted_scale_ = scale_;
    return fitted_;
}

bool VoicePopup::draw(PopupCanvas& canvas, const PopupPlace& place, PopupHit hover, bool pressed) {
    IDWriteFactory* const dwrite = canvas.dwrite();
    if (!dwrite) return false;
    const ComPtr<IDWriteTextFormat> format = popup_text_format(dwrite, style_, kTextSize);
    if (!format) return false;
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    const auto width_of = [&](const std::wstring& text) {
        ComPtr<IDWriteTextLayout> layout;
        DWRITE_TEXT_METRICS metrics = {};
        dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), 2000.0f, 100.0f, layout.GetAddressOf());
        if (layout) layout->GetMetrics(&metrics);
        return metrics.widthIncludingTrailingWhitespace;
    };

    scale_ = place.scale;
    const bool listening = view_.mode == Mode::kListening, recognizing = view_.mode == Mode::kRecognizing;
    const float label_width = width_of(view_.label);
    float width = kWidth;
    if (!listening && !recognizing) {
        width = std::clamp(kSideGap + kButton + 12.0f + label_width + 22.0f, kMessageWidth, kWideWidth);
    } else if (!view_.partial.empty()) {
        width = kWideWidth;
    } else if (recognizing) {
        width = std::clamp(kSideGap + kButton + 14.0f + label_width + 50.0f, kWidth, kWideWidth);
    }
    const auto pixels = [&](float dips) { return static_cast<LONG>(std::ceil(dips * scale_)); };
    ID2D1DCRenderTarget* const target = canvas.begin({pixels(width + 2 * kShadow), pixels(kHeight + 2 * kShadow)}, scale_);
    if (!target) return false;
    Pen pen = {target, format.Get()};
    target->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.035f), pen.brush.GetAddressOf());
    if (!pen.brush) {
        canvas.end();
        return false;
    }

    const Colors colors = colors_of(style_, place.high_contrast);
    const float right = kShadow + width, bottom = kShadow + kHeight;
    if (!place.high_contrast) {
        for (int i = 6; i >= 1; --i) {  // the shadow: a few widening bars, faint
            const float grow = i * 1.4f;
            pen.box(kShadow - grow, kShadow - grow + 2.0f, right + grow, bottom + grow + 2.0f, kHeight / 2 + grow);
        }
    }
    pen.color(colors.back, place.high_contrast ? 1.0f : 0.98f);
    pen.box(kShadow, kShadow, right, bottom, kHeight / 2);
    pen.color(colors.border);
    target->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(kShadow, kShadow, right, bottom), kHeight / 2, kHeight / 2),
                                 pen.brush.Get(), 1.0f);

    const D2D1_POINT_2F microphone = D2D1::Point2F(kShadow + kSideGap + kButton / 2, kMiddle);
    const float from = microphone.x + kButton / 2 + 14.0f;  // what comes behind the microphone
    stop_ = D2D1::Point2F(right - kSideGap - kButton / 2, kMiddle);
    if (listening) {
        pen.microphone(microphone, colors.accent, 1.0f, colors.on_accent);
        // The seconds left before the stop button.
        float text_to = stop_.x - kButton / 2 - 12.0f;
        if (!view_.time.empty()) {
            const float time_from = text_to - width_of(view_.time_widest) - 2.0f;
            pen.color(colors.text);
            pen.text(view_.time, time_from, text_to);
            text_to = time_from - 12.0f;
        }
        // The waveform; with a text or the seconds only its last bars.
        const bool few = !view_.partial.empty() || !view_.time.empty();
        const std::size_t count = few ? kFewBars : bars_.size();
        const float step = few ? kFewBarsStep : (stop_.x - kButton / 2 - 14.0f - from) / count;
        pen.color(colors.accent, 0.9f);
        for (std::size_t i = 0; i < count; ++i) {
            const float x = from + step * (i + 0.5f);
            const float half = (3.0f + bars_[bars_.size() - count + i] * (kHeight - 22.0f)) / 2;
            pen.box(x - 1.5f, kMiddle - half, x + 1.5f, kMiddle + half, 1.5f);
        }
        if (!view_.partial.empty()) {
            const float text_from = from + step * count + 10.0f;
            pen.color(colors.text);
            pen.text(fit_partial(text_to - text_from, width_of), text_from, text_to);
        }
        // Stop: a square in a circle.
        const bool lit = hover.target == PopupTarget::kStop;
        pen.color(mix(colors.back, colors.text, pressed ? 0.24f : lit ? 0.16f : 0.08f));
        pen.circle(stop_, kButton / 2);
        pen.color(colors.text);
        pen.box(stop_.x - 5.5f, stop_.y - 5.5f, stop_.x + 5.5f, stop_.y + 5.5f, 2.0f);
    } else if (recognizing) {
        // The microphone breathes; behind the label three dots go up and down.
        pen.microphone(microphone, colors.accent, 0.65f + 0.35f * std::sin(seconds_ * 6.0f), colors.on_accent);
        pen.color(colors.text);
        pen.text(view_.label, from, from + label_width + 2.0f);
        pen.color(colors.hint);
        const float dots = from + label_width + 9.0f;
        for (int i = 0; i < 3; ++i) {
            const float lift = (std::max)(0.0f, 3.0f * std::sin(seconds_ * 7.0f - i * 0.9f));
            pen.circle(D2D1::Point2F(dots + i * 8.0f, kMiddle + 1.0f - lift), 2.2f);
        }
        const float text_from = dots + 3 * 8.0f + 8.0f, text_to = right - kSideGap;
        if (!view_.partial.empty() && text_to > text_from) {
            pen.text(fit_partial(text_to - text_from, width_of), text_from, text_to);
        }
    } else {
        pen.microphone(microphone, mix(colors.back, colors.text, 0.10f), 1.0f, colors.hint);
        pen.color(colors.text);
        pen.text(view_.label, from - 2.0f, right - 16.0f);
    }
    return canvas.end();
}

}  // namespace cxxime
