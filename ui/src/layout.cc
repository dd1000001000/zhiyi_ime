// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
// Layout calculation modeled after Weasel's HorizontalLayout / VerticalLayout.

#include <cxxime/layout.h>

#include <algorithm>
#include <utility>

#include <cxxime/config.h>

namespace cxxime {

PageNavigationMetrics candidate_page_navigation_metrics(UINT dpi, bool glass) {
    const UINT effective_dpi = dpi == 0 ? USER_DEFAULT_SCREEN_DPI : dpi;
    const auto px = [&](int dips) {
        return (std::max)(1, MulDiv(dips, effective_dpi, USER_DEFAULT_SCREEN_DPI));
    };
    if (glass) {
        // NOTES §2: 22 x 28 buttons 2 apart; the line 2 + 4 after the last pill, the first
        // button 5 after the line.
        return {px(22), px(2), px(11), px(28), px(6)};
    }
    return {px(16), px(2), px(4)};
}

int calculate_auto_candidate_window_max_width(int work_area_width, float dpi_scale) {
    if (work_area_width <= 0) {
        return 0;
    }

    constexpr int kComfortableWidthDip = 960;
    constexpr int kWorkAreaPercent = 80;
    const float scale = dpi_scale > 0.0f ? dpi_scale : 1.0f;
    const int comfortable_width = static_cast<int>(kComfortableWidthDip * scale + 0.5f);
    const int proportional_width = MulDiv(work_area_width, kWorkAreaPercent, 100);
    return (std::max)(1, (std::min)(comfortable_width, proportional_width));
}

static std::wstring to_wstr(const std::string& s) {
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (len <= 1) return {};
    std::wstring ws(len - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &ws[0], len);
    return ws;
}

class LayoutFont {
public:
    LayoutFont(const std::string& font_name, int font_size, UINT dpi)
        : LayoutFont(font_name, static_cast<float>(font_size), dpi) {}
    // A fractional size: the glass look's labels and annotations (80% and 74%).
    LayoutFont(const std::string& font_name, float font_size, UINT dpi) {
        const std::wstring wfont = to_wstr(font_name);
        handle_ = CreateFontW(
            -static_cast<int>(font_size * static_cast<float>(dpi) / 72.0f + 0.5f),
            0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE,
            wfont.c_str());
    }

    LayoutFont(const LayoutFont&) = delete;
    LayoutFont& operator=(const LayoutFont&) = delete;
    LayoutFont(LayoutFont&&) = delete;
    LayoutFont& operator=(LayoutFont&&) = delete;

    ~LayoutFont() {
        if (handle_) {
            DeleteObject(handle_);
        }
    }

    HFONT get() const { return handle_; }

private:
    HFONT handle_ = nullptr;
};

static int get_font_height(HDC hdc, HFONT hf) {
    TEXTMETRICW tm = {};
    if (hf) {
        HFONT old = static_cast<HFONT>(SelectObject(hdc, hf));
        GetTextMetricsW(hdc, &tm);
        SelectObject(hdc, old);
    }
    return tm.tmHeight;
}

static SIZE measure_wstr(HDC hdc, HFONT hf, const std::wstring& text) {
    SIZE sz = {};
    if (hf) {
        HFONT old = static_cast<HFONT>(SelectObject(hdc, hf));
        GetTextExtentPoint32W(hdc, text.c_str(), static_cast<int>(text.size()), &sz);
        SelectObject(hdc, old);
    }
    return sz;
}

static int text_render_slack(int row_height) {
    return std::max(2, row_height / 4);
}

static std::string to_utf8(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                     nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return {};
    }
    std::string utf8(length, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &utf8[0], length,
                        nullptr, nullptr);
    return utf8;
}

static std::string format_comment(const Candidate& candidate) {
    if (candidate.comment.empty()) {
        return {};
    }
    return " (" + candidate.comment + ")";
}

static int candidate_content_right(const CandidateRect& rect) {
    return rect.comment.empty() ? rect.text_rect.right : rect.comment_rect.right;
}

static std::string truncate_middle(HDC hdc, const std::string& text, HFONT hf,
                                   int available_width) {
    std::wstring wide_text = to_wstr(text);
    if (measure_wstr(hdc, hf, wide_text).cx <= available_width) {
        return text;
    }

    const std::wstring ellipsis = L"…";  // \x2026
    int ellipsis_width =
        static_cast<int>(measure_wstr(hdc, hf, ellipsis).cx);
    int target_width = (std::max)(0, available_width - ellipsis_width);
    int prefix_target = target_width * 7 / 10;
    int suffix_target = target_width - prefix_target;

    int lo = 0;
    int hi = static_cast<int>(wide_text.size());
    int best_prefix = 0;
    while (lo <= hi) {
        int middle = (lo + hi) / 2;
        if (measure_wstr(hdc, hf, wide_text.substr(0, middle)).cx <= prefix_target) {
            best_prefix = middle;
            lo = middle + 1;
        } else {
            hi = middle - 1;
        }
    }

    int text_length = static_cast<int>(wide_text.size());
    lo = 0;
    hi = text_length;
    int best_suffix = 0;
    while (lo <= hi) {
        int middle = (lo + hi) / 2;
        if (measure_wstr(hdc, hf, wide_text.substr(text_length - middle, middle)).cx <=
            suffix_target) {
            best_suffix = middle;
            lo = middle + 1;
        } else {
            hi = middle - 1;
        }
    }

    if (best_prefix + best_suffix >= text_length) {
        return text;
    }
    return to_utf8(wide_text.substr(0, best_prefix) + ellipsis +
                   wide_text.substr(text_length - best_suffix));
}

// The no-break space that keeps a sense's label with its word, and the dot between senses.
constexpr wchar_t kNoBreakSpace = L'\u00A0';
constexpr wchar_t kSenseDot = L'\u00B7';

// Chinese characters, kana and CJK punctuation: Chinese and Japanese have no spaces, so a line
// may break before or after any of them.
static bool breaks_around(wchar_t ch) {
    return (ch >= 0x3000 && ch <= 0x30FF) || (ch >= 0x3400 && ch <= 0x9FFF) ||
           (ch >= 0xF900 && ch <= 0xFAFF) || (ch >= 0xFF00 && ch <= 0xFFEF);
}

static std::wstring without_trailing_spaces(std::wstring text) {
    while (!text.empty() && text.back() == L' ') text.pop_back();
    return text;
}

std::vector<std::wstring> wrap_gloss_lines(HDC hdc, HFONT font, const std::wstring& text,
                                           int width) {
    // The pieces a line may end after: a word with its space, or one CJK character. A no-break
    // space keeps a label with its word (U+00A0: "v. develop", "v. 发"), and the " · " between
    // senses stays with the word before it, so no line starts with the dot.
    std::vector<std::wstring> pieces;
    std::wstring piece;
    for (wchar_t ch : text) {
        if (breaks_around(ch)) {
            if (!piece.empty() && piece.back() != kNoBreakSpace) {
                pieces.push_back(piece);
                piece.clear();
            }
            piece += ch;
            pieces.push_back(piece);
            piece.clear();
            continue;
        }
        piece += ch;
        if (ch == L' ') {
            if ((piece == L" " || piece == std::wstring{kSenseDot, L' '}) && !pieces.empty()) {
                pieces.back() += piece;
            } else {
                pieces.push_back(piece);
            }
            piece.clear();
        }
    }
    if (!piece.empty()) pieces.push_back(piece);

    const auto fits = [&](const std::wstring& line) {
        return measure_wstr(hdc, font, without_trailing_spaces(line)).cx <= width;
    };
    std::vector<std::wstring> lines;
    std::wstring line;
    for (const std::wstring& next : pieces) {
        if (fits(line + next)) {
            line += next;
            continue;
        }
        if (!line.empty()) lines.push_back(without_trailing_spaces(line));
        line.clear();
        if (fits(next)) {
            line = next;
            continue;
        }
        // One word wider than a line: broken where it must be (a surrogate pair stays whole).
        for (std::size_t i = 0; i < next.size(); ++i) {
            std::wstring ch(1, next[i]);
            if (IS_HIGH_SURROGATE(next[i]) && i + 1 < next.size()) ch += next[++i];
            if (!line.empty() && !fits(line + ch)) {
                lines.push_back(without_trailing_spaces(line));
                line.clear();
            }
            line += ch;
        }
    }
    line = without_trailing_spaces(line);
    if (!line.empty()) lines.push_back(line);
    return lines;
}

// ===== Horizontal layout (Weasel-style) =====

LayoutResult calculate_horizontal_layout(HDC hdc,
    const std::vector<Candidate>& candidates,
    const std::string& font_name, int font_size,
    const LayoutConfig& cfg, int page_total, UINT dpi, bool letter_labels,
    const GlassLayout& glass, int min_gloss_lines) {
    LayoutResult result;
    LayoutFont font(font_name, font_size, dpi);
    const HFONT hf = font.get();
    // The glass look measures labels and annotations in their own smaller fonts.
    LayoutFont label_font(font_name, font_size * kGlassLabelScale, dpi);
    LayoutFont annotation_font(font_name, font_size * kGlassAnnotationScale, dpi);
    const HFONT lf = glass.enabled ? label_font.get() : hf;
    const HFONT af = glass.enabled ? annotation_font.get() : hf;
    if (candidates.empty()) {
        result.width = cfg.min_width;
        result.row_height = get_font_height(hdc, hf);
        result.height = result.row_height + cfg.margin_y * 2;
        return result;
    }

    int rh = get_font_height(hdc, hf);
    result.row_height = rh;
    int text_slack = text_render_slack(rh);

    int max_w = cfg.max_width > 0 ? cfg.max_width : 600;
    int nav_extra = 0;
    if (page_total > 1) {
        const PageNavigationMetrics nav = candidate_page_navigation_metrics(dpi, glass.enabled);
        const int nav_buttons_width = nav.button_width * 2 + nav.gap;
        int nav_overlap = cfg.hilite_padding_x + nav.leading_gap - cfg.candidate_spacing;
        // Glass: the buttons follow the last pill, and the edge follows them.
        nav_extra = glass.enabled ? nav.leading_gap + nav_buttons_width
                                  : nav_buttons_width + (std::max)(0, nav_overlap);
        max_w = (std::max)(1, max_w - nav_extra);
    }
    int min_w = (std::max)(0, cfg.min_width - nav_extra);
    if (min_w > max_w) {
        min_w = max_w;
    }

    // Learning mode translations: under the candidate in the smaller font, in lines at most ten
    // times the gloss line height wide (200 px at 14 pt and 96 DPI, following the font size and
    // the DPI), where most translations fit on one line (docs/learning-mode.md).
    LayoutFont gloss_font(font_name, gloss_font_point(font_size), dpi);
    const HFONT gf = gloss_font.get();
    const int gloss_line_h = get_font_height(hdc, gf);
    const int gloss_wrap_w = gloss_line_h * 10;
    int gloss_lines = (std::max)(0, min_gloss_lines);

    int x = cfg.margin_x, y = cfg.margin_y;

    for (int i = 0; i < (int)candidates.size(); ++i) {
        std::wstring label = candidate_label(i, letter_labels);
        SIZE lsz = measure_wstr(hdc, lf, label);
        std::string comment = format_comment(candidates[i]);
        SIZE text_size = measure_wstr(hdc, hf, to_wstr(candidates[i].text));
        SIZE comment_size = measure_wstr(hdc, af, to_wstr(comment));

        const int mark_w = candidates[i].recommended ? recommendation_mark_width(rh) : 0;
        int label_w = lsz.cx, text_w = text_size.cx + comment_size.cx + text_slack + mark_w;

        // All senses, never cut: a long translation takes more lines.
        std::vector<std::wstring> gloss;
        int gloss_w = 0;
        if (!candidates[i].gloss.empty()) {
            std::wstring shown;
            for (const GlossPart& part : decode_candidate_gloss(candidates[i].gloss)) {
                if (!shown.empty()) shown += std::wstring{L' ', kSenseDot, L' '};
                if (!part.label.empty()) shown += to_wstr(part.label) + kNoBreakSpace;
                shown += to_wstr(part.text);
            }
            gloss = wrap_gloss_lines(hdc, gf, shown, gloss_wrap_w);
            for (const std::wstring& line : gloss) {
                gloss_w = (std::max)(gloss_w, static_cast<int>(measure_wstr(hdc, gf, line).cx));
            }
            // Room for the renderer: DirectWrite draws a little wider than GDI measures.
            if (gloss_w > 0) gloss_w += text_slack + gloss_w / 20;
        }
        // The translation starts under the number, so the candidate is as wide as the wider of the two.
        int total_w = (std::max)(label_w + cfg.hilite_spacing + text_w, gloss_w);

        // Non-first candidate doesn't fit → stop (first candidate always added)
        if (x > cfg.margin_x && x + total_w + cfg.candidate_spacing > max_w + cfg.margin_x)
            break;

        CandidateRect cr;
        cr.index = i;
        cr.label = candidate_label(i, letter_labels);
        cr.text = candidates[i].text;
        cr.comment = std::move(comment);
        cr.recommended = candidates[i].recommended;
        cr.label_rect = {x, y, x + label_w, y + rh};
        int text_left = x + label_w + cfg.hilite_spacing;
        cr.text_rect = {text_left, y, text_left + text_size.cx + text_slack, y + rh};
        if (!cr.comment.empty()) {
            cr.comment_rect = {text_left + text_size.cx, y,
                            text_left + text_size.cx + comment_size.cx + text_slack,
                            y + rh};
        }

        const int content_right = candidate_content_right(cr);
        cr.mark_rect = {content_right, y, content_right + mark_w, y + rh};
        if (!gloss.empty()) {
            for (const std::wstring& line : gloss) {
                if (!cr.gloss.empty()) cr.gloss += '\n';
                cr.gloss += to_utf8(line);
            }
            cr.gloss_line_height = gloss_line_h;
            const int lines = static_cast<int>(gloss.size());
            cr.gloss_rect = {x, y + rh, x + gloss_w, y + rh + lines * gloss_line_h};
            gloss_lines = (std::max)(gloss_lines, lines);
        }
        RECT bounds = {cr.label_rect.left, y,
                       (std::max)(content_right + mark_w, static_cast<int>(cr.gloss_rect.right)),
                       y + rh};
        cr.highlight_rect = bounds;
        InflateRect(&cr.highlight_rect, cfg.hilite_padding_x, cfg.hilite_padding_y);

        result.rects.push_back(cr);
        x += total_w + cfg.candidate_spacing;
    }

    // Every candidate's box takes the page's gloss lines, its own translation at their top.
    const int gloss_h = gloss_lines * gloss_line_h;
    for (CandidateRect& cr : result.rects) cr.highlight_rect.bottom += gloss_h;
    result.gloss_lines = gloss_lines;

    // Middle truncation: single candidate that exceeds available width
    if (result.rects.size() == 1) {
        auto& cr = result.rects[0];
        int text_avail = max_w - cfg.margin_x * 2
                         - (cr.text_rect.left - cr.label_rect.left) - cfg.candidate_spacing;
        int comment_width = cr.comment.empty()
                                ? 0
                                : measure_wstr(hdc, af, to_wstr(cr.comment)).cx;
        int main_text_width = (std::max)(0, text_avail - comment_width - text_slack);
        std::string truncated = truncate_middle(hdc, cr.text, hf, main_text_width);
        if (truncated != cr.text) {
            cr.text = std::move(truncated);
            int width = measure_wstr(hdc, hf, to_wstr(cr.text)).cx;
            cr.text_rect.right = cr.text_rect.left + width + text_slack;
            if (!cr.comment.empty()) {
                cr.comment_rect.left = cr.text_rect.left + width;
                cr.comment_rect.right = cr.comment_rect.left + comment_width + text_slack;
            }
            const int mark_w = cr.mark_rect.right - cr.mark_rect.left;
            cr.mark_rect.left = candidate_content_right(cr);
            cr.mark_rect.right = cr.mark_rect.left + mark_w;
            cr.highlight_rect.right =
                (std::max)(cr.mark_rect.right, cr.gloss_rect.right) + cfg.hilite_padding_x;
        }
    }

    // Final width: last candidate's right edge + margin, capped to max_w
    int content_w = cfg.margin_x;
    if (!result.rects.empty())
        content_w = (std::max)({candidate_content_right(result.rects.back()),
                                static_cast<int>(result.rects.back().mark_rect.right),
                                static_cast<int>(result.rects.back().gloss_rect.right)}) +
                    cfg.candidate_spacing;
    result.width = content_w + cfg.margin_x;
    if (glass.enabled && !result.rects.empty()) {
        // The window ends `edge` after the last pill (its padding is in the highlight).
        result.width = result.rects.back().highlight_rect.right + glass.edge;
    }
    if (result.width > max_w) result.width = max_w;
    if (result.width < min_w) result.width = min_w;
    // Add back nav space for window sizing
    result.width += nav_extra;
    result.height = rh + gloss_h + cfg.margin_y * 2;
    return result;
}

// ===== Vertical layout (Weasel-style) =====

LayoutResult calculate_vertical_layout(HDC hdc,
    const std::vector<Candidate>& candidates,
    const std::string& font_name, int font_size,
    const LayoutConfig& cfg, UINT dpi, bool letter_labels, const GlassLayout& glass, bool reverse) {
    LayoutResult result;
    LayoutFont font(font_name, font_size, dpi);
    const HFONT hf = font.get();
    LayoutFont label_font(font_name, font_size * kGlassLabelScale, dpi);
    LayoutFont annotation_font(font_name, font_size * kGlassAnnotationScale, dpi);
    const HFONT lf = glass.enabled ? label_font.get() : hf;
    const HFONT af = glass.enabled ? annotation_font.get() : hf;
    if (candidates.empty()) {
        result.width = cfg.min_width;
        result.row_height = get_font_height(hdc, hf);
        result.height = result.row_height + cfg.margin_y * 2;
        return result;
    }

    int rh = get_font_height(hdc, hf);
    result.row_height = rh;
    int text_slack = text_render_slack(rh);

    int max_w = cfg.max_width > 0 ? cfg.max_width : 600;
    int max_h = cfg.max_height > 0 ? cfg.max_height : 0;  // 0 = no limit

    // Learning mode translations: a column after the candidates in a smaller font, with the
    // senses that fit.
    LayoutFont gloss_font(font_name, gloss_font_point(font_size), dpi);
    const HFONT gf = gloss_font.get();
    std::vector<std::size_t> sense_counts(candidates.size(), 0);
    int widest_gloss = 0;

    // First pass: measure all to find widest label/text columns
    int widest_label = 0, widest_text = 0;
    for (int i = 0; i < (int)candidates.size(); ++i) {
        std::wstring label = candidate_label(i, letter_labels);
        int lw = measure_wstr(hdc, lf, label).cx;
        std::string comment = format_comment(candidates[i]);
        int tw = measure_wstr(hdc, hf, to_wstr(candidates[i].text)).cx +
                 measure_wstr(hdc, af, to_wstr(comment)).cx + text_slack +
                 (candidates[i].recommended ? recommendation_mark_width(rh) : 0);
        if (lw > widest_label) widest_label = lw;
        if (tw > widest_text) widest_text = tw;
        if (!candidates[i].gloss.empty()) {
            sense_counts[i] = decode_candidate_gloss(candidates[i].gloss).size();
            const int gw = measure_wstr(hdc, gf, to_wstr(gloss_display_text(
                                                     candidates[i].gloss, sense_counts[i]))).cx;
            if (gw > widest_gloss) widest_gloss = gw;
        }
    }

    // Room for the renderer: DirectWrite draws a little wider than GDI measures.
    const int gloss_slack = widest_gloss > 0 ? text_slack + widest_gloss / 20 : 0;
    widest_gloss += gloss_slack;
    int text_x = cfg.margin_x + widest_label + cfg.hilite_spacing;
    const int gloss_gap = widest_gloss > 0 ? rh * 3 / 5 : 0;

    // Clamp the columns to the available space: the translations give way first.
    int avail_text_w = max_w - text_x - cfg.hilite_padding_x - cfg.margin_x;
    if (widest_gloss > 0 && widest_text + gloss_gap + widest_gloss > avail_text_w) {
        widest_gloss = (std::max)(rh * 4, avail_text_w - widest_text - gloss_gap);
    }
    if (widest_text + gloss_gap + widest_gloss > avail_text_w) {
        widest_text = (std::max)(0, avail_text_w - gloss_gap - widest_gloss);
    }
    const int gloss_x = text_x + widest_text + gloss_gap;

    // Second pass: add candidates, stop when height exceeded. 反向展示时先确定能放下几行，
    // 再把这些逻辑候选倒着放在从上到下的位置上：底部始终是 1 号、紧挨着光标。
    int y = cfg.margin_y;
    int visible_count = static_cast<int>(candidates.size());
    if (max_h > 0) {
        visible_count = 0;
        int slot_y = y;
        while (visible_count < static_cast<int>(candidates.size()) &&
               slot_y + rh + cfg.margin_y <= max_h) {
            ++visible_count;
            slot_y += rh + cfg.row_spacing;
        }
    }
    for (int slot = 0; slot < visible_count; ++slot) {
        const int i = reverse ? visible_count - 1 - slot : slot;
        // Height limit: stop if this row wouldn't fit
        if (max_h > 0 && y + rh + cfg.margin_y > max_h)
            break;

        CandidateRect cr;
        cr.index = i;
        cr.label = candidate_label(i, letter_labels);
        cr.text = candidates[i].text;
        cr.comment = format_comment(candidates[i]);
        cr.recommended = candidates[i].recommended;
        cr.label_rect = {cfg.margin_x, y, cfg.margin_x + widest_label, y + rh};
        int text_width = measure_wstr(hdc, hf, to_wstr(cr.text)).cx;
        int text_right = cr.comment.empty() ? text_x + widest_text
                                            : text_x + text_width + text_slack;
        cr.text_rect = {text_x, y, text_right, y + rh};
        if (!cr.comment.empty()) {
            int comment_width =
                measure_wstr(hdc, af, to_wstr(cr.comment)).cx;
            cr.comment_rect = {text_x + text_width, y,
                               text_x + text_width + comment_width + text_slack, y + rh};
        }

        if (cr.recommended) {
            const int right = cr.comment.empty() ? text_x + text_width + text_slack
                                                 : static_cast<int>(cr.comment_rect.right);
            cr.mark_rect = {right, y, right + recommendation_mark_width(rh), y + rh};
        }
        if (sense_counts[i] > 0) {
            // Drop senses from the end until the rest fit; one sense is kept (cut with "…").
            std::size_t count = sense_counts[i];
            cr.gloss = gloss_display_text(candidates[i].gloss, count);
            while (count > 1 &&
                   measure_wstr(hdc, gf, to_wstr(cr.gloss)).cx + gloss_slack > widest_gloss) {
                cr.gloss = gloss_display_text(candidates[i].gloss, --count);
            }
            cr.gloss_rect = {gloss_x, y, gloss_x + widest_gloss, y + rh};
        }
        RECT bounds = {cr.label_rect.left, y,
                       widest_gloss > 0 ? gloss_x + widest_gloss : text_x + widest_text, y + rh};
        cr.highlight_rect = bounds;
        InflateRect(&cr.highlight_rect, cfg.hilite_padding_x, cfg.hilite_padding_y);

        result.rects.push_back(cr);
        y += rh + cfg.row_spacing;
    }

    // Middle truncation: single candidate that exceeds available width
    if (result.rects.size() == 1) {
        auto& cr = result.rects[0];
        int comment_width = cr.comment.empty()
                                ? 0
                                : measure_wstr(hdc, af, to_wstr(cr.comment)).cx;
        int main_text_width = (std::max)(0, widest_text - comment_width - text_slack);
        std::string truncated = truncate_middle(hdc, cr.text, hf, main_text_width);
        if (truncated != cr.text) {
            cr.text = std::move(truncated);
            int width = measure_wstr(hdc, hf, to_wstr(cr.text)).cx;
            cr.text_rect.right = cr.text_rect.left + width + text_slack;
            if (!cr.comment.empty()) {
                cr.comment_rect.left = cr.text_rect.left + width;
                cr.comment_rect.right = cr.comment_rect.left + comment_width + text_slack;
            }
        }
    }

    // The width follows the content: min_width (a horizontal-layout floor) would leave an
    // empty strip on the right of short words (#51). The preedit and the page buttons widen
    // the window on their own.
    result.width = (widest_gloss > 0 ? gloss_x + widest_gloss : text_x + widest_text) +
                   cfg.hilite_padding_x + (glass.enabled ? glass.edge : cfg.margin_x);
    if (cfg.max_width > 0 && result.width > cfg.max_width) result.width = cfg.max_width;
    if (!result.rects.empty())
        y -= cfg.row_spacing;
    result.height = y + cfg.margin_y;
    return result;
}

} // namespace cxxime
