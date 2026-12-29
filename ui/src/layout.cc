// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
// Layout calculation modeled after Weasel's HorizontalLayout / VerticalLayout.

#include <cxxime/layout.h>

#include <algorithm>
#include <utility>

#include <cxxime/config.h>
#include <cxxime/expanded_cells.h>
#include <cxxime/expanded_layout.h>
#include <cxxime/input_limits.h>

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

// Cuts `text` in the middle with "…" to fit `available_width` (70% of the room to the start).
// `keep_last` (the expanded grid's narrow cells, issue #69): keep at least the last character
// when the room is so small that the 30% share would hold none, so the cut is still in the
// middle; and the room the split leaves unused goes to the start.
static std::string truncate_middle(HDC hdc, const std::string& text, HFONT hf,
                                   int available_width, bool keep_last = false) {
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

    if (keep_last && best_suffix == 0 && text_length > 1) {
        // The last character takes the room the 70/30 split left over, else one of the start's.
        const int last_w = measure_wstr(hdc, hf, wide_text.substr(text_length - 1)).cx;
        const int prefix_w = measure_wstr(hdc, hf, wide_text.substr(0, best_prefix)).cx;
        if (prefix_w + last_w <= target_width) {
            best_suffix = 1;
        } else if (best_prefix > 1) {
            --best_prefix;
            best_suffix = 1;
        }
    }
    if (keep_last) {
        const int suffix_w =
            measure_wstr(hdc, hf, wide_text.substr(text_length - best_suffix)).cx;
        while (best_prefix + best_suffix < text_length &&
               measure_wstr(hdc, hf, wide_text.substr(0, best_prefix + 1)).cx + suffix_w <=
                   target_width) {
            ++best_prefix;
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

// A learning mode translation with all its senses, as the horizontal layout shows it.
static std::wstring all_senses(const Candidate& candidate) {
    std::wstring shown;
    for (const GlossPart& part : decode_candidate_gloss(candidate.gloss)) {
        if (!shown.empty()) shown += std::wstring{L' ', kSenseDot, L' '};
        if (!part.label.empty()) shown += to_wstr(part.label) + kNoBreakSpace;
        shown += to_wstr(part.text);
    }
    return shown;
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
    const GlassLayout& glass, int min_gloss_lines, int expand_button_width) {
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
    const bool page_arrows = page_total > 1;
    if (page_arrows || expand_button_width > 0) {
        const PageNavigationMetrics nav = candidate_page_navigation_metrics(dpi, glass.enabled);
        int nav_buttons_width = page_arrows ? nav.button_width * 2 + nav.gap : 0;
        if (expand_button_width > 0) {
            nav_buttons_width += (page_arrows ? nav.gap : 0) + expand_button_width;
        }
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
    int shown_lines = 0;  // of this page's longest translation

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
            gloss = wrap_gloss_lines(hdc, gf, all_senses(candidates[i]), gloss_wrap_w);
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
            shown_lines = (std::max)(shown_lines, lines);
        }
        RECT bounds = {cr.label_rect.left, y,
                       (std::max)(content_right + mark_w, static_cast<int>(cr.gloss_rect.right)),
                       y + rh};
        cr.highlight_rect = bounds;
        InflateRect(&cr.highlight_rect, cfg.hilite_padding_x, cfg.hilite_padding_y);

        result.rects.push_back(cr);
        x += total_w + cfg.candidate_spacing;
    }

    // Every candidate's box takes the page's gloss lines, its own translation at their top. The
    // lines only kept (min_gloss_lines) are spare height: the row is centred in it.
    const int gloss_lines = (std::max)(shown_lines, min_gloss_lines);
    const int gloss_h = gloss_lines * gloss_line_h;
    const int row_offset = (gloss_lines - shown_lines) * gloss_line_h / 2;
    for (CandidateRect& cr : result.rects) {
        cr.highlight_rect.bottom += shown_lines * gloss_line_h;
        for (RECT* rect : {&cr.label_rect, &cr.text_rect, &cr.comment_rect, &cr.mark_rect,
                           &cr.gloss_rect, &cr.highlight_rect}) {
            if (!IsRectEmpty(rect)) OffsetRect(rect, 0, row_offset);
        }
    }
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
    const LayoutConfig& cfg, UINT dpi, bool letter_labels, const GlassLayout& glass) {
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

    // Second pass: add candidates, stop when height exceeded
    int y = cfg.margin_y;
    for (int i = 0; i < (int)candidates.size(); ++i) {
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

// ===== Expanded panel of the horizontal layout (issue #69) =====

// One display unit of the expanded panel in pixels (expanded_cells.h), so that a cell of
// kExpandedCellUnits holds what the engine counted: half the text font's "中", wider when the
// comment font draws a character wider than the engine's count allows it
// (expanded_hint_advance at kExpandedHintPercent): a skin that draws comments as large as the
// text (no glass), or a font wider than Microsoft YaHei UI. The comment's width is the sum of
// its characters' advances, so each character's bound bounds the whole comment.
int expanded_unit_width(HDC hdc, HFONT text_font, HFONT comment_font) {
    int unit = (static_cast<int>(measure_wstr(hdc, text_font, L"中").cx) + 1) / 2;
    const auto bound = [&](std::uint32_t cp, const wchar_t* glyph) {
        const long long advance = measure_wstr(hdc, comment_font, glyph).cx;
        // advance <= units * unit, units = hint_advance * percent / 50000.
        const long long room = static_cast<long long>(expanded_hint_advance(cp)) *
                               kExpandedHintPercent;
        if (advance <= 0 || room <= 0) return;
        unit = (std::max)(unit, static_cast<int>((advance * 50000 + room - 1) / room));
    };
    for (wchar_t c = 0x20; c <= 0x7E; ++c) {
        const wchar_t glyph[2] = {c, 0};
        bound(c, glyph);
    }
    static constexpr wchar_t kOthers[] = L"\u00B7\u0101\u00E1\u01CE\u00E0\u0113\u00E9\u011B\u00E8"
                                         L"\u012B\u00ED\u01D0\u00EC\u014D\u00F3\u01D2\u00F2"
                                         L"\u016B\u00FA\u01D4\u00F9\u00FC\u01D6\u01D8\u01DA\u01DC"
                                         L"\u4E2D";
    for (const wchar_t* c = kOthers; *c; ++c) {
        const wchar_t glyph[2] = {*c, 0};
        bound(static_cast<std::uint32_t>(*c), glyph);
    }
    return unit;
}

ExpandedLayout calculate_expanded_layout(HDC hdc, const ExpandedLayoutRequest& request) {
    ExpandedLayout result;
    if (!request.row0 || !request.view || !request.cfg) return result;
    const ExpandedCandidateView& view = *request.view;
    const LayoutConfig& cfg = *request.cfg;
    const UINT dpi = request.dpi == 0 ? USER_DEFAULT_SCREEN_DPI : request.dpi;
    const auto px = [&](int dips) {
        return (std::max)(1, MulDiv(dips, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI));
    };
    const bool glass = request.glass.enabled;
    const int columns = (std::clamp)(view.columns, 1, static_cast<int>(kCandidateCapacity));

    // The page: the candidates the closed bar showed (the window's visible count).
    std::vector<Candidate> row0 = *request.row0;
    int row0_count = static_cast<int>(row0.size());
    if (view.row0_count > 0) row0_count = (std::min)(row0_count, view.row0_count);
    row0.resize(row0_count);
    // The closed bar of the same candidates: the row height, its learning mode lines and its
    // width (the panel is at least as wide).
    const LayoutResult bar = calculate_horizontal_layout(
        hdc, row0, request.font_name, request.font_size, cfg, request.page_total, dpi,
        request.letter_labels, request.glass, request.min_gloss_lines,
        expanded_button_width(dpi, glass));
    result.row0_count = row0_count;
    result.row_height = bar.row_height;
    const int rh = bar.row_height;
    const int text_slack = text_render_slack(rh);

    LayoutFont font(request.font_name, request.font_size, dpi);
    LayoutFont label_font(request.font_name, request.font_size * kGlassLabelScale, dpi);
    LayoutFont annotation_font(request.font_name, request.font_size * kGlassAnnotationScale, dpi);
    const HFONT hf = font.get();
    const HFONT lf = glass ? label_font.get() : hf;
    const HFONT af = glass ? annotation_font.get() : hf;

    // Equal cells: every column's label as wide as the widest, so a row's text does not move
    // when it gets or loses its labels. A cell holds a label and kExpandedCellUnits display
    // units (three Chinese characters, expanded_cells.h), at least the skin's narrowest cell.
    int label_w = 0;
    for (int c = 0; c < columns; ++c) {
        label_w = (std::max)(label_w, static_cast<int>(measure_wstr(
                                          hdc, lf, candidate_label(c, request.letter_labels)).cx));
    }
    const int inner_gap = (std::max)(0, cfg.candidate_spacing - cfg.hilite_padding_x * 2);
    // Measured on the first frame only: the panel's width (so its cells) stays while it is open.
    const int unit_px = request.panel_width > 0 ? 0 : expanded_unit_width(hdc, hf, af);
    const int min_cell = (std::max)(cfg.expanded_cell_min_width,
                                    label_w + cfg.hilite_spacing + kExpandedCellUnits * unit_px +
                                        text_slack + cfg.hilite_padding_x * 2 + inner_gap);
    // Outside the cells: what the closed bar has left of its first highlight; then a column at
    // the right for the close button (top) and the thin scroll bar (under it), whose room is
    // always kept: the cells do not change width when the bar shows, and the button stays clear
    // of the cells when row 0 scrolls out of view.
    const int side = (std::max)(0, cfg.margin_x - cfg.hilite_padding_x);
    const PageNavigationMetrics nav = candidate_page_navigation_metrics(dpi, glass);
    const int bar_w = px(4);
    const int column_w = (std::max)(bar_w, nav.button_width);
    const int column_gap = px(4);
    int panel = request.panel_width;
    if (panel <= 0) {
        // Every cell its full size (user 12-17: three characters are never cut), so max_width
        // does not narrow the panel; a long candidate never widens it (it spans cells, cut in
        // the middle only when wider than a row).
        panel = side * 2 + columns * min_cell - inner_gap + column_gap + column_w;
        panel = (std::max)(bar.width, panel);
    }
    result.panel_width = panel;
    result.width = panel;
    const int grid_left = side;
    const int grid_right = panel - side - column_gap - column_w;
    const int cell_w = (std::max)(1, (grid_right - grid_left + inner_gap) / columns);

    // The cells' rows, and the highlight's.
    const int cell_count = (std::min)(static_cast<int>(view.cells.size()),
                                      static_cast<int>(view.places.size()));
    int highlight_row = -1;
    int last_row = (std::max)(0, view.known_rows - 1);
    for (int i = 0; i < cell_count; ++i) {
        last_row = (std::max)(last_row, view.places[i].row);
        if (view.first_index + i == view.highlighted) highlight_row = view.places[i].row;
    }

    // Learning mode (user 12-17): the translations of the highlighted row's cells only, wrapped
    // to the cells they span, in a band of gloss_lines lines right under that row; the rows
    // after it move down by the band. The band is as tall wherever the highlight is (at least
    // min_gloss_lines, which the window keeps at the most lines it has shown), so the panel's
    // height does not change as the highlight goes from row to row.
    LayoutFont gloss_font(request.font_name, gloss_font_point(request.font_size), dpi);
    const HFONT gf = gloss_font.get();
    const int gloss_line_h = get_font_height(hdc, gf);
    std::vector<std::vector<std::wstring>> glosses(static_cast<std::size_t>(cell_count));
    int shown_lines = 0;  // of the row's longest translation: its boxes reach over these only
    for (int i = 0; i < cell_count; ++i) {
        if (highlight_row < 0 || view.places[i].row != highlight_row || view.cells[i].gloss.empty()) {
            continue;
        }
        const int span = (std::clamp)(view.places[i].span, 1, columns);
        const int width = span * cell_w - inner_gap - cfg.hilite_padding_x * 2 - text_slack;
        glosses[i] = wrap_gloss_lines(hdc, gf, all_senses(view.cells[i]),
                                      (std::max)(1, width * 20 / 21));
        shown_lines = (std::max)(shown_lines, static_cast<int>(glosses[i].size()));
    }
    const int gloss_lines = (std::max)(shown_lines, request.min_gloss_lines);
    const int gloss_h = gloss_lines * gloss_line_h;

    // Rows on screen: row 0 and `grid_rows` rows under it, fewer when the list has fewer. The
    // whole panel scrolls (user 12-16): from `first` on, row 0 only when first is 0.
    int grid_rows = (std::clamp)(request.grid_rows, 1, kExpandedVisibleGridRows);
    if (!view.has_more) grid_rows = (std::min)(grid_rows, (std::max)(1, last_row));
    const int shown_rows = grid_rows + 1;
    int first = (std::max)(0, request.first_row);
    if (!view.has_more && first + shown_rows - 1 > last_row) {
        first = (std::max)(0, last_row - shown_rows + 1);
    }
    // Not before the cells.
    if (cell_count > 0) first = (std::max)(first, view.places[0].row);
    if (highlight_row >= 0 && highlight_row < first) first = highlight_row;
    if (highlight_row >= first + shown_rows) first = highlight_row - shown_rows + 1;
    result.first_row = first;
    result.grid_rows = grid_rows;
    result.row0_shown = first == 0;

    // One cell: label, text and comment in the box of the columns it spans, labels on the
    // highlight's row only (the other rows keep their room). The text goes before its comment:
    // the comment shows only when the whole text fits with it. A candidate wider than its cells
    // (a whole row) is cut in the middle.
    const auto make_cell = [&](const Candidate& candidate, int row, const ExpandedCellPlace& place,
                               int place_in_row, int top) {
        const int span = (std::clamp)(place.span, 1, columns);
        const int column = (std::clamp)(place.column, 0, columns - span);
        const int left = grid_left + column * cell_w;
        const int right = left + span * cell_w - inner_gap;
        CandidateRect cr;
        cr.index = static_cast<int>(result.rects.size());
        cr.label = candidate_label(place_in_row, request.letter_labels);
        cr.label_hidden = row != highlight_row;
        cr.recommended = candidate.recommended;
        const int content_left = left + cfg.hilite_padding_x;
        const int content_right = right - cfg.hilite_padding_x;
        cr.label_rect = {content_left, top, content_left + label_w, top + rh};
        const int text_left = content_left + label_w + cfg.hilite_spacing;
        const int mark_w = cr.recommended ? recommendation_mark_width(rh) : 0;
        std::string comment = format_comment(candidate);
        int comment_w = comment.empty() ? 0 : measure_wstr(hdc, af, to_wstr(comment)).cx;
        const int room = content_right - text_left - text_slack - mark_w;
        const int full_text_w = measure_wstr(hdc, hf, to_wstr(candidate.text)).cx;
        if (comment_w > 0 && full_text_w + comment_w > room) {
            comment.clear();
            comment_w = 0;
        }
        cr.text = truncate_middle(hdc, candidate.text, hf, (std::max)(0, room - comment_w), true);
        const int text_w = measure_wstr(hdc, hf, to_wstr(cr.text)).cx;
        cr.text_rect = {text_left, top, text_left + text_w + text_slack, top + rh};
        if (!comment.empty()) {
            cr.comment = std::move(comment);
            cr.comment_rect = {text_left + text_w, top,
                               text_left + text_w + comment_w + text_slack, top + rh};
        }
        const int content_end = candidate_content_right(cr);
        cr.mark_rect = {content_end, top, content_end + mark_w, top + rh};
        cr.highlight_rect = {left, top - cfg.hilite_padding_y, right,
                             top + rh + cfg.hilite_padding_y};
        return cr;
    };

    // The rows one pitch apart from the top, the gloss band under the highlighted row (its
    // boxes reach down over its translations). Scrolled, the rows start at the top and the panel keeps its
    // height. Row 0's page candidates go by their place on the page (global_index -1, as the
    // closed bar's); every other cell by its global index.
    const int pitch = rh + cfg.hilite_padding_y * 2 + cfg.row_spacing;
    result.grid_row_pitch = pitch;
    const int band_after = highlight_row >= first ? highlight_row - first : shown_rows;
    int row_start = view.first_index;  // the global index of the row's first candidate
    for (int i = 0; i < cell_count; ++i) {
        const int global = view.first_index + i;
        const ExpandedCellPlace& place = view.places[i];
        if (i == 0 || place.row != view.places[i - 1].row) row_start = global;
        const int k = place.row - first;
        if (k < 0 || k >= shown_rows) continue;
        const int top = cfg.margin_y + k * pitch + (k > band_after ? gloss_h : 0);
        CandidateRect cr = make_cell(view.cells[i], place.row, place, global - row_start, top);
        const int page_place = global - view.row0_offset;
        if (place.row == 0 && global < view.grid_offset && page_place >= 0) {
            cr.index = page_place;
        } else {
            cr.global_index = global;
        }
        if (!glosses[static_cast<std::size_t>(i)].empty()) {
            for (const std::wstring& line : glosses[static_cast<std::size_t>(i)]) {
                if (!cr.gloss.empty()) cr.gloss += '\n';
                cr.gloss += to_utf8(line);
            }
            cr.gloss_line_height = gloss_line_h;
            const int gloss_top = top + rh;
            cr.gloss_rect = {cr.label_rect.left, gloss_top,
                             cr.highlight_rect.right - cfg.hilite_padding_x,
                             gloss_top + static_cast<int>(glosses[static_cast<std::size_t>(i)].size()) *
                                             gloss_line_h};
        }
        if (place.row == highlight_row) cr.highlight_rect.bottom += shown_lines * gloss_line_h;
        if (global == view.highlighted) result.highlighted = static_cast<int>(result.rects.size());
        result.rects.push_back(std::move(cr));
    }
    result.gloss_lines = gloss_lines;
    // The same height however far it scrolls and wherever the highlight is (no jitter, #81).
    result.height = cfg.margin_y * 2 + gloss_h + grid_rows * pitch + rh;

    // The close button at the top of the right column, centred on the top row's text, whichever
    // row that is.
    const int button_h = glass ? nav.button_height : rh + cfg.hilite_padding_y * 2;
    const int button_top = cfg.margin_y + rh / 2 - button_h / 2;
    result.expand_button = {panel - side - nav.button_width, button_top, panel - side,
                            button_top + button_h};

    // The scroll bar under the button: only when the list has more rows than show. One more row
    // counts for a list that may go on.
    const int total_rows =
        (std::max)(last_row, first + shown_rows - 1) + 1 + (view.has_more ? 1 : 0);
    if (total_rows > shown_rows) {
        const int track_top = (std::max)(cfg.margin_y + pitch - cfg.hilite_padding_y,
                                         static_cast<int>(result.expand_button.bottom) + px(2));
        const int track_bottom = result.height - cfg.margin_y + cfg.hilite_padding_y;
        const int bar_left = panel - side - (column_w + bar_w) / 2;
        result.scrollbar_track = {bar_left, track_top, bar_left + bar_w, track_bottom};
        const int track_h = track_bottom - track_top;
        const int thumb_h = (std::max)(px(12), track_h * shown_rows / total_rows);
        const int thumb_top =
            track_top + (track_h - thumb_h) * first / (std::max)(1, total_rows - shown_rows);
        result.scrollbar_thumb = {bar_left, thumb_top, bar_left + bar_w,
                                  (std::min)(track_bottom, thumb_top + thumb_h)};
    }
    return result;
}

} // namespace cxxime
