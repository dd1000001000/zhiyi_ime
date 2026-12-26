// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/mixed_layout.h>

#include <algorithm>

#include <cxxime/config.h>
#include <cxxime/skin_painter.h>

namespace cxxime {
namespace {

using Span = MixedView::Span;

std::wstring wide(const char* text, std::size_t bytes) {
    const int size = static_cast<int>(bytes);
    const int length = size > 0 ? MultiByteToWideChar(CP_UTF8, 0, text, size, nullptr, 0) : 0;
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    if (length > 0) MultiByteToWideChar(CP_UTF8, 0, text, size, &result[0], length);
    return result;
}

// A text of the view with its marks, all counted in UTF-16 units.
struct Line {
    std::wstring text;
    std::size_t caret = std::wstring::npos;
    Span focus;
    std::vector<Span> unsure, fixed, changed;
    std::vector<std::size_t> groups;
};

// Where byte `byte` of `text` is in the UTF-16 text.
std::size_t wide_at(const std::string& text, std::size_t byte) {
    return wide(text.data(), (std::min)(byte, text.size())).size();
}

Span wide_span(const std::string& text, const Span& span) {
    return {wide_at(text, span.begin), wide_at(text, span.end)};
}

Line keys_line(const MixedView& view) {
    Line line;
    line.text = wide(view.keys.data(), view.keys.size());
    line.focus = wide_span(view.keys, view.focused_keys);
    if (view.keys_caret != std::string::npos) line.caret = wide_at(view.keys, view.keys_caret);
    return line;
}

Line main_line(const MixedView& view) {
    const auto spans = [&](const std::vector<Span>& from) {
        std::vector<Span> to;
        for (const Span& span : from) to.push_back(wide_span(view.text, span));
        return to;
    };
    Line line;
    line.text = wide(view.text.data(), view.text.size());
    line.focus = wide_span(view.text, view.focus);
    if (view.caret != std::string::npos) line.caret = wide_at(view.text, view.caret);
    line.unsure = spans(view.unsure);
    line.fixed = spans(view.fixed);
    line.changed = spans(view.changed);
    for (const std::size_t group : view.groups) line.groups.push_back(wide_at(view.text, group));
    return line;
}

bool contains(const std::vector<Span>& spans, std::size_t position) {
    return std::any_of(spans.begin(), spans.end(),
                       [&](const Span& span) { return span.begin <= position && position < span.end; });
}

// Chinese characters, bopomofo and full-width punctuation (surrogates: the rarer characters, emoji).
bool is_wide(wchar_t ch) {
    return (ch >= 0x2E80 && ch <= 0x9FFF) || (ch >= 0xD800 && ch <= 0xDFFF) || (ch >= 0xF900 && ch <= 0xFAFF) ||
           (ch >= 0xFF00 && ch <= 0xFFEF);
}

// Whether a line may end before `at`: after a space, or beside a Chinese character, but never with punctuation at the
// wrong end of a line.
bool may_break(const std::wstring& text, std::size_t at) {
    static const std::wstring kNotFirst = L"，。、；：？！）」』》】”’…—,.;:?!)";
    static const std::wstring kNotLast = L"（「『《【“‘(";
    const wchar_t before = text[at - 1], after = text[at];
    if (IS_LOW_SURROGATE(after) || after == L' ') return false;
    if (before == L' ') return true;
    if (kNotFirst.find(after) != std::wstring::npos || kNotLast.find(before) != std::wstring::npos) return false;
    return is_wide(before) || is_wide(after);
}

// The lines of `line`, each no wider than `width`; a line breaks between two groups where it can.
std::vector<Span> wrap(HDC hdc, const Line& line, int width) {
    const std::wstring& text = line.text;
    std::vector<Span> lines;
    std::size_t begin = 0;
    while (begin < text.size()) {
        int fit = 0;
        SIZE size = {};
        GetTextExtentExPointW(hdc, text.c_str() + begin, static_cast<int>(text.size() - begin), width, &fit, nullptr,
                              &size);
        std::size_t end = begin + static_cast<std::size_t>((std::max)(fit, 1));
        while (end < text.size() && text[end] == L' ') ++end;  // spaces hang over the edge
        if (end < text.size()) {
            std::size_t any = 0, group = 0;
            for (std::size_t at = end; at > begin && group == 0; --at) {
                if (!may_break(text, at)) continue;
                if (any == 0) any = at;
                if (line.groups.empty() || text[at - 1] == L' ' ||
                    std::find(line.groups.begin(), line.groups.end(), at) != line.groups.end()) {
                    group = at;
                }
            }
            // A very long group does not leave a line half empty.
            if (group > begin + (end - begin) / 2) end = group;
            else if (any != 0) end = any;
            else if (IS_LOW_SURROGATE(text[end])) end = end - begin > 1 ? end - 1 : end + 1;
        }
        lines.push_back({begin, end});
        begin = end;
    }
    return lines;
}

class Builder {
public:
    Builder(HDC hdc, const MixedLayoutRequest& request)
        : hdc_(hdc), request_(request), cfg_(*request.cfg), old_font_(GetCurrentObject(hdc, OBJ_FONT)),
          main_(make_font(request.font_size, &out_.font_px)),
          small_(make_font(request.small_font_size, &out_.small_font_px)),
          left_(cfg_.margin_x), y_(cfg_.margin_y) {
        limit_ = (std::max)(1, cfg_.max_width > 0 ? cfg_.max_width - cfg_.margin_x * 2 : 1 << 20);
        small_height_ = height_of(small_);
        main_height_ = height_of(main_);
    }
    ~Builder() {
        SelectObject(hdc_, old_font_);
        DeleteObject(main_);
        DeleteObject(small_);
    }

    MixedLayout build() {
        const MixedView& view = *request_.view;
        if (!view.keys.empty()) {
            place(keys_line(view), true);
            divider(cfg_.spacing / 2);
        }
        place(main_line(view), false);
        if (view.hint != MixedView::Hint::kNone) {
            y_ += dips(6);
            hints(view);
        }
        if (request_.list_below) divider(cfg_.spacing / 3);  // as the line under the typed letters
        out_.width = (std::max)(right_ + cfg_.margin_x, request_.min_width);
        out_.height = y_ - cfg_.margin_y;
        return std::move(out_);
    }

private:
    HFONT make_font(int points, int* pixels) const {
        *pixels = MulDiv(points, static_cast<int>(request_.dpi), 72);
        return CreateFontW(-*pixels, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                           request_.font_name.c_str());
    }
    int height_of(HFONT font) {
        TEXTMETRICW metrics = {};
        SelectObject(hdc_, font);
        GetTextMetricsW(hdc_, &metrics);
        return metrics.tmHeight;
    }
    int width_of(const std::wstring& text) {
        SIZE size = {};
        GetTextExtentPoint32W(hdc_, text.c_str(), static_cast<int>(text.size()), &size);
        return size.cx;
    }
    int dips(int value) const {
        return (std::max)(1, MulDiv(value, static_cast<int>(request_.dpi), USER_DEFAULT_SCREEN_DPI));
    }

    // The lines of the keys (`small_font`) or of the sentence.
    void place(const Line& line, bool small_font) {
        SelectObject(hdc_, small_font ? small_ : main_);
        const int pad = dips(small_font ? 3 : 4);  // at both sides of the focused group
        const int height = small_font ? small_height_ : main_height_;
        // The room of the pill is always kept: moving it never moves words to another line.
        const std::vector<Span> rows = wrap(hdc_, line, (std::max)(1, limit_ - pad * 2));
        for (std::size_t row = 0; row < rows.size(); ++row) {
            place_row(line, rows[row], row + 1 == rows.size(), small_font, pad, height);
            y_ += height + (small_font ? 0 : dips(5));  // under the sentence: the lines of its words
        }
    }

    void place_row(const Line& line, const Span& row, bool last, bool small_font, int pad, int height) {
        // Cut at every mark: each piece has one look, and its place is measured.
        std::vector<std::size_t> cuts = {row.begin, row.end};
        const auto cut = [&](std::size_t at) {
            if (at > row.begin && at < row.end) cuts.push_back(at);
        };
        const auto cut_spans = [&](const std::vector<Span>& spans) {
            for (const Span& span : spans) { cut(span.begin); cut(span.end); }
        };
        if (line.caret != std::wstring::npos) cut(line.caret);
        cut_spans({line.focus});
        cut_spans(line.unsure);
        cut_spans(line.fixed);
        cut_spans(line.changed);
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

        int x = left_;
        const auto caret = [&](std::size_t at) {
            if (at != line.caret) return;
            // Between two letters; after the last one with a little room.
            const int offset = at == line.text.size() ? dips(1) : -request_.caret_width / 2;
            const int left = (std::min)(x + offset, left_ + limit_);
            out_.over.push_back({MixedPaint::kCaret, {left, y_, left + request_.caret_width, y_ + height}});
            right_ = (std::max)(right_, left + request_.caret_width);
        };
        int pill_left = 0;
        for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
            const std::size_t begin = cuts[i], end = cuts[i + 1];
            const bool focused = line.focus.begin <= begin && begin < line.focus.end;
            if (focused && (begin == row.begin || begin == line.focus.begin)) {
                pill_left = x;
                x += pad;
            }
            caret(begin);
            const std::wstring text = line.text.substr(begin, end - begin);
            const RECT rect = {x, y_, x + width_of(text), y_ + height};
            out_.texts.push_back({focused && !small_font ? MixedPaint::kPillText
                                                    : small_font ? MixedPaint::kKeys : MixedPaint::kText,
                                  rect, text, small_font});
            x = rect.right;
            if (focused) {
                if (end == row.end || end == line.focus.end) {
                    x += pad;
                    out_.behind.push_back({small_font ? MixedPaint::kKeysFocus : MixedPaint::kPill,
                                           {pill_left, y_, x, y_ + height}, cfg_.round_corner});
                }
                continue;
            }
            if (contains(line.changed, begin)) out_.behind.push_back({MixedPaint::kChanged, rect, cfg_.round_corner});
            if (contains(line.fixed, begin)) {
                out_.over.push_back({MixedPaint::kFixed, {rect.left, rect.bottom, rect.right, rect.bottom + dips(2)}});
            } else if (contains(line.unsure, begin)) {
                dots(rect);
            }
        }
        if (last) caret(row.end);
        right_ = (std::max)(right_, (std::min)(x, left_ + limit_));
    }

    // A dotted line of squares: a dash style looks different in the two renderers.
    void dots(const RECT& rect) {
        const int size = dips(2);
        for (int x = rect.left; x + size <= rect.right; x += size * 2) {
            out_.over.push_back({MixedPaint::kUnsure, {x, rect.bottom, x + size, rect.bottom + size}});
        }
    }

    // A line across the window, `above` below the last row (its right end: set_mixed_width).
    void divider(int above) {
        const int y = y_ + above;
        out_.over.push_back({MixedPaint::kDivider, {left_, y, left_, y + dips(1)}});
        y_ += cfg_.spacing;
    }

    // [Enter] 上屏  [←→↓] 改词组  [↑] 改字母  [Esc] 变回字母. The last is there when it makes the window no wider, and not
    // beside a notice.
    void hints(const MixedView& view) {
        SelectObject(hdc_, small_);
        const MixedTexts& texts = *request_.texts;
        const int pad = dips(5), gap = dips(4), between = dips(12);
        const int height = small_height_ + dips(2) * 2;
        int x = left_;
        const int above = (std::max)(right_, request_.min_width - cfg_.margin_x);
        const auto add = [&](const wchar_t* key, const std::wstring& label, bool if_room = false) {
            const std::wstring name = key;
            const int box = name.empty() ? 0 : width_of(name) + pad * 2;
            const int label_left = x + (box > 0 ? box + gap : 0);
            const int right = label_left + width_of(label);
            if (x > left_ && right > left_ + limit_) return;  // no room (a very narrow screen)
            if (if_room && right > above) return;
            if (box > 0) {
                out_.over.push_back({MixedPaint::kKeyBox, {x, y_, x + box, y_ + height}, dips(4)});
                out_.texts.push_back({MixedPaint::kHint, {x + pad, y_, x + box - pad, y_ + height}, name, true});
            }
            out_.texts.push_back({MixedPaint::kHint, {label_left, y_, right, y_ + height}, label, true});
            right_ = (std::max)(right_, right);
            x = right + between;
        };
        const bool notice = view.notice != MixedView::Notice::kNone || !view.trouble.empty();
        if (view.notice == MixedView::Notice::kLoading) {
            add(L"", texts.loading);
        } else if (view.notice == MixedView::Notice::kStarting) {
            add(L"", texts.starting);
        } else if (notice) {
            add(L"", view.trouble.empty() ? texts.not_used : wide(view.trouble.data(), view.trouble.size()));
        }
        if (view.hint == MixedView::Hint::kConvert) {
            add(L"Tab", texts.convert);
        } else if (view.hint == MixedView::Hint::kCorrecting) {
            add(L"Tab", texts.done);
            add(L"Esc", texts.cancel);
        } else {
            add(L"Enter", texts.commit);
            add(L"← → ↓", texts.change);
            add(L"↑", texts.correct, notice);
            if (!notice) add(L"Esc", texts.letters, true);
        }
        y_ += height;
    }

    MixedLayout out_;  // before the fonts, which set their sizes in it
    HDC hdc_;
    const MixedLayoutRequest& request_;
    const LayoutConfig& cfg_;
    HGDIOBJ old_font_;
    HFONT main_, small_;
    int left_, y_, limit_ = 0, right_ = 0;
    int main_height_ = 0, small_height_ = 0;
};

}  // namespace

MixedLayout calculate_mixed_layout(HDC hdc, const MixedLayoutRequest& request) {
    MixedLayout layout = Builder(hdc, request).build();
    set_mixed_width(&layout, layout.width, request.cfg->margin_x);
    return layout;
}

void set_mixed_width(MixedLayout* layout, int width, int margin) {
    layout->width = width;
    for (MixedShape& shape : layout->over) {
        if (shape.paint == MixedPaint::kDivider) shape.rect.right = width - margin;
    }
}

Color mixed_color(const RenderContext& ctx, MixedPaint paint) {
    const Theme& theme = *ctx.theme;
    const bool plain = ctx.high_contrast;
    switch (paint) {
    case MixedPaint::kText: return theme.text;
    case MixedPaint::kKeys: return theme.preedit_text;
    case MixedPaint::kHint:
    case MixedPaint::kKeyBox: return theme.comment_text;
    case MixedPaint::kPillText: return theme.hilited_text;
    case MixedPaint::kPill: return theme.hilited_back;
    case MixedPaint::kKeysFocus:
    case MixedPaint::kChanged:
        if (!plain && ctx.skin && ctx.skin->hover_background) return *ctx.skin->hover_background;
        return Color{theme.hilited_back.r, theme.hilited_back.g, theme.hilited_back.b, 56};
    case MixedPaint::kCaret:
    case MixedPaint::kFixed: return theme.preedit_cursor;
    case MixedPaint::kUnsure: return theme.unsure;
    case MixedPaint::kDivider:
        if (plain) return theme.border;
        if (theme.glass_style) return theme.glass.divider;
        if (ctx.skin && ctx.skin->divider) return *ctx.skin->divider;
        return Color{theme.text.r, theme.text.g, theme.text.b, 64};
    }
    return theme.text;
}

}  // namespace cxxime
