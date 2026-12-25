// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "correction_painter.h"

#include <algorithm>
#include <cmath>

#include "correction_layout.h"
#include "correction_panel_text.h"

namespace {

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
constexpr float kBoxOut = 2.0f;       // the frame of the present change stands out this much on each side

template <typename T>
void release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

struct Colors {
    D2D1_COLOR_F back, text, grey, border, removed, added, hover;
};

D2D1_COLOR_F color(const cxxime::Color& c) { return D2D1::ColorF(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f); }
D2D1_COLOR_F system_color(int index) {
    const COLORREF c = GetSysColor(index);
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f);
}

Colors colors_of(const CorrectionStyle& style) {
    if (style.high_contrast) {  // the lines alone tell the changes
        const D2D1_COLOR_F text = system_color(COLOR_WINDOWTEXT);
        return {system_color(COLOR_WINDOW), text, text, text, text, text, system_color(COLOR_HOTLIGHT)};
    }
    const cxxime::Theme& theme = style.theme;
    const bool dark = theme.background.r * 299 + theme.background.g * 587 + theme.background.b * 114 < 128000;
    Colors colors = {color(theme.background), color(theme.text), color(theme.comment_text), color(theme.border)};
    colors.removed = dark ? D2D1::ColorF(0xFF8A80) : D2D1::ColorF(0xB3261E);
    colors.added = dark ? D2D1::ColorF(0x7DD69A) : D2D1::ColorF(0x0B6B3A);
    colors.hover = color(theme.text);
    return colors;
}

struct Part {  // of the bottom row
    std::wstring key, label;
    CorrectionPainter::Target target = CorrectionPainter::Target::kNone;
    IDWriteTextLayout* key_layout = nullptr;
    IDWriteTextLayout* label_layout = nullptr;
    float key_width = 0, label_width = 0;
    float width() const { return (key_layout ? key_width + 2 * kKeyPadding + kLabelGap : 0) + label_width; }
};

DWRITE_TEXT_METRICS metrics_of(IDWriteTextLayout* layout) {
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

CorrectionPainter::CorrectionPainter() {
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &factory_);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&dwrite_));
}

CorrectionPainter::~CorrectionPainter() {
    free_bitmap();
    release(text_);
    release(target_);
    release(dwrite_);
    release(factory_);
}

int CorrectionPainter::shadow() const { return static_cast<int>(std::lround(kShadow * scale_)); }

void CorrectionPainter::free_bitmap() {
    if (dc_) {
        if (old_bitmap_) SelectObject(dc_, old_bitmap_);
        DeleteDC(dc_);
    }
    if (bitmap_) DeleteObject(bitmap_);
    dc_ = nullptr;
    bitmap_ = nullptr;
    old_bitmap_ = nullptr;
    pixels_ = nullptr;
    size_ = {};
}

bool CorrectionPainter::make_bitmap(SIZE size) {
    if (dc_ && size_.cx == size.cx && size_.cy == size.cy) return true;
    free_bitmap();
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size.cx;
    info.bmiHeader.biHeight = -size.cy;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    dc_ = CreateCompatibleDC(nullptr);
    bitmap_ = dc_ ? CreateDIBSection(dc_, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels_), nullptr, 0) : nullptr;
    if (!bitmap_) {
        free_bitmap();
        return false;
    }
    old_bitmap_ = SelectObject(dc_, bitmap_);
    size_ = size;
    return true;
}

IDWriteTextLayout* CorrectionPainter::make_layout(const std::wstring& text, IDWriteTextFormat* format, float width) const {
    IDWriteTextLayout* layout = nullptr;
    dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, width, 100000.0f, &layout);
    return layout;
}

bool CorrectionPainter::draw(const CorrectionView& view, const CorrectionStyle& style, const Hit& hover, float* scroll, bool reveal) {
    using Notice = CorrectionView::Notice;
    if (!factory_ || !dwrite_) return false;
    release(text_);
    run_ends_.clear();
    buttons_.clear();
    scale_ = style.scale;

    const bool traditional = style.table == "zh-TW";
    const wchar_t* font = !style.theme.font_name.empty() ? style.theme.font_name.c_str()
                          : traditional                  ? L"Microsoft JhengHei UI"
                                                         : L"Microsoft YaHei UI";
    const wchar_t* locale = style.table == "en-US" ? L"en-us" : traditional ? L"zh-tw" : L"zh-cn";
    const float text_size = std::clamp(style.theme.font_size * 96.0f / 72.0f, 12.0f, 40.0f);  // as the candidates
    IDWriteTextFormat* text_format = nullptr;
    IDWriteTextFormat* row_format = nullptr;
    const auto make_format = [&](float size, IDWriteTextFormat** format) {
        dwrite_->CreateTextFormat(font, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                                  locale, format);
    };
    make_format(text_size, &text_format);
    make_format(kRowSize, &row_format);
    if (!text_format || !row_format) {
        release(text_format);
        release(row_format);
        return false;
    }

    // The bottom row: the notice, then the keys. A notice alone is the whole window.
    const CorrectionPanelText& words = correction_panel_text(style.table);
    const bool working = view.notice == Notice::kWorking || view.notice == Notice::kLoading;
    std::vector<Part> row;
    if (view.notice != Notice::kNone) row.push_back({L"", correction_notice(words, view.notice, view.count)});
    if (!view.text.empty()) {
        if (view.can_apply) row.push_back({L"Enter", words.apply, Target::kApply});
        if (view.can_copy) row.push_back({words.copy, L"", Target::kCopy});  // no key for it
        if (!working && !view.can_copy && !view.changes.empty()) {
            const std::size_t count = view.changes.size();
            const std::size_t present = view.current >= 0 ? static_cast<std::size_t>(view.current) : 0;
            const std::wstring& this_one = view.changes[present].on ? words.skip_this : words.restore_this;
            if (count == 1) {
                row.push_back({L"1", this_one});
            } else if (count <= 9) {
                row.push_back({L"1\u2013" + std::to_wstring(count), words.skip_one});
            } else {
                row.push_back({L"\u2190 \u2192", words.select});
                row.push_back({words.space, view.current >= 0 ? this_one : words.skip_this});
            }
        }
        row.push_back({L"Esc", words.cancel, Target::kCancel});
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
    const float most_width = (std::min)(kMaxWidth, style.most.cx / scale_);
    const float most_height = style.most.cy / scale_;
    const CorrectionText shown = correction_text(view);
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
    const std::vector<D2D1_RECT_F> boxes = text_ ? change_boxes(text_, shown, view.current) : std::vector<D2D1_RECT_F>();
    if (reveal && !boxes.empty()) *scroll = (std::min)((std::max)(*scroll, boxes.back().bottom - seen), boxes.front().top);
    *scroll = std::clamp(*scroll, 0.0f, text_height - seen);
    scroll_ = *scroll;
    text_rect_ = D2D1::RectF(kShadow + kPadding, kShadow + kPaddingY, kShadow + width - kPadding, kShadow + kPaddingY + seen);

    const auto pixels = [&](float dips) { return static_cast<LONG>(std::ceil(dips * scale_)); };
    bool drawn = make_bitmap({pixels(width + 2 * kShadow), pixels(height + 2 * kShadow)});
    if (drawn && !target_) {
        const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        factory_->CreateDCRenderTarget(&properties, &target_);
    }
    ID2D1SolidColorBrush* brush = nullptr;
    if (drawn && target_) {
        const RECT bounds = {0, 0, size_.cx, size_.cy};
        target_->BindDC(dc_, &bounds);
        target_->SetDpi(96.0f * scale_, 96.0f * scale_);
        target_->BeginDraw();
        target_->Clear(D2D1::ColorF(0, 0, 0, 0));
        target_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.035f), &brush);
    }
    if (brush) {
        const Colors colors = colors_of(style);
        const auto box = [&](float grow, float down) {
            return D2D1::RoundedRect(D2D1::RectF(kShadow - grow, kShadow - grow + down, kShadow + width + grow, kShadow + height + grow + down),
                                     kRadius + grow, kRadius + grow);
        };
        if (!style.high_contrast) {
            for (int i = 6; i >= 1; --i) target_->FillRoundedRectangle(box(i * 1.6f, 2.0f), brush);
        }
        brush->SetColor(colors.back);
        target_->FillRoundedRectangle(box(0, 0), brush);
        brush->SetColor(colors.border);
        target_->DrawRoundedRectangle(box(0, 0), brush, 1.0f);

        if (text_) {
            ID2D1SolidColorBrush* brushes[3] = {};  // grey, removed, added
            target_->CreateSolidColorBrush(colors.grey, &brushes[0]);
            target_->CreateSolidColorBrush(colors.removed, &brushes[1]);
            target_->CreateSolidColorBrush(colors.added, &brushes[2]);
            for (const CorrectionRun& run : shown.runs) {
                using Kind = CorrectionRun::Kind;
                const DWRITE_TEXT_RANGE range = {static_cast<UINT32>(run.start), static_cast<UINT32>(run.length)};
                run_ends_.push_back({run.start + run.length, run.change});
                if (run.kind == Kind::kRemoved) {
                    text_->SetDrawingEffect(brushes[1], range);
                    text_->SetStrikethrough(TRUE, range);
                } else if (run.kind == Kind::kAdded) {
                    text_->SetDrawingEffect(brushes[2], range);
                    text_->SetUnderline(TRUE, range);
                } else if (run.kind != Kind::kPlain && run.kind != Kind::kNumber) {
                    text_->SetDrawingEffect(brushes[0], range);
                }
            }
            const D2D1_RECT_F clip = {text_rect_.left - kPadding / 2, text_rect_.top, text_rect_.right + kPadding / 2, text_rect_.bottom};
            target_->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            brush->SetColor(colors.text);
            for (const D2D1_RECT_F& box : boxes) {  // the present change: a frame, so not by colour alone
                const float x = text_rect_.left, y = text_rect_.top - scroll_;
                const D2D1_ROUNDED_RECT frame = {{x + box.left - kBoxOut, y + box.top + 1.0f, x + box.right + kBoxOut, y + box.bottom - 1.0f}, 4.0f, 4.0f};
                brush->SetOpacity(0.10f);
                target_->FillRoundedRectangle(frame, brush);
                brush->SetOpacity(1.0f);
                target_->DrawRoundedRectangle(frame, brush, 1.5f);
            }
            target_->DrawTextLayout(D2D1::Point2F(text_rect_.left, text_rect_.top - scroll_), text_, brush, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            target_->PopAxisAlignedClip();
            for (ID2D1SolidColorBrush* one : brushes) release(one);
            if (text_height > seen) {  // how much of the text is seen
                const float right = kShadow + width - 5.0f, bar = (std::max)(16.0f, seen * seen / text_height);
                const float top = text_rect_.top + (seen - bar) * (scroll_ / (text_height - seen));
                brush->SetColor(colors.border);
                target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(right - 3.0f, top, right, top + bar), 1.5f, 1.5f), brush);
            }
        }

        float x = kShadow + kPadding;
        const float top = kShadow + height - kPaddingY - kRowHeight;
        const auto word = [&](IDWriteTextLayout* layout, float at) {
            target_->DrawTextLayout(D2D1::Point2F(at, top + (kRowHeight - metrics_of(layout).height) / 2), layout, brush);
        };
        for (const Part& part : row) {
            const float end = x + part.width();
            const bool lit = part.target != Target::kNone && hover.target == part.target;
            if (part.target != Target::kNone) buttons_.push_back({D2D1::RectF(x, top, end, top + kRowHeight), part.target});
            // A notice that is the whole window reads as text, the row's words as hints.
            const D2D1_COLOR_F words_color = lit ? colors.hover : !text_ ? colors.text : colors.grey;
            if (part.key_layout) {
                const float key_end = x + part.key_width + 2 * kKeyPadding;
                brush->SetColor(lit ? colors.hover : colors.grey);
                target_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 0.5f, top + 2.5f, key_end - 0.5f, top + kRowHeight - 2.5f), 4.0f, 4.0f), brush, 1.0f);
                brush->SetColor(colors.text);
                word(part.key_layout, x + kKeyPadding);
                x = key_end + kLabelGap;
            }
            brush->SetColor(words_color);
            if (part.label_layout) word(part.label_layout, x);
            x = end + kButtonGap;
        }
        brush->Release();
    }
    const HRESULT ended = target_ && drawn ? target_->EndDraw() : E_FAIL;
    if (ended == D2DERR_RECREATE_TARGET) release(target_);
    for (Part& part : row) {
        release(part.key_layout);
        release(part.label_layout);
    }
    release(text_format);
    release(row_format);
    return SUCCEEDED(ended) && brush;
}

CorrectionPainter::Hit CorrectionPainter::hit(POINT pixel) const {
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
        if (metrics.textPosition < end) return change < 0 ? Hit{} : Hit{Target::kChange, static_cast<std::size_t>(change)};
    }
    return {};
}
