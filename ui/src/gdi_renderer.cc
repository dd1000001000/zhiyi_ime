// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "gdi_renderer.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <cxxime/config.h>
#include <cxxime/mixed_layout.h>
#include <cxxime/skin_painter.h>

#include "sparkle.h"

namespace cxxime {

static std::wstring to_wstr(const std::string& s) {
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (len <= 1) return {};
    std::wstring ws(len - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &ws[0], len);
    return ws;
}
static COLORREF clr(Color c) { return RGB(c.r, c.g, c.b); }

static Color separator_color(const Theme* theme) {
    if (!theme)
        return {160, 160, 160, 255};
    return {
        (uint8_t)((theme->background.r * 3 + theme->text.r) / 4),
        (uint8_t)((theme->background.g * 3 + theme->text.g) / 4),
        (uint8_t)((theme->background.b * 3 + theme->text.b) / 4),
        255,
    };
}

// GDI has no alpha: a skin color with alpha, mixed with what is under it.
static Color over(const Color& color, const Color& under) {
    const auto channel = [&](uint8_t top, uint8_t bottom) {
        return (uint8_t)((top * color.a + bottom * (255 - color.a) + 127) / 255);
    };
    return {channel(color.r, under.r), channel(color.g, under.g), channel(color.b, under.b), 255};
}

// The skin's color if it has one, mixed with the background; else `fallback`.
static COLORREF skin_color(const RenderContext& ctx, std::optional<Color> SkinStyle::*member,
                           COLORREF fallback) {
    return ctx.skin && ctx.theme && ctx.skin->*member
               ? clr(over(*(ctx.skin->*member), ctx.theme->background))
               : fallback;
}

// The glass look in GDI (no alpha): its colours mixed onto the opaque box.
static bool glass(const RenderContext& ctx) { return ctx.theme && ctx.theme->glass_style; }

static void draw_preedit_separator(HDC dc, const RECT& clip, const RenderContext& ctx,
                                   int margin) {
    auto* cfg = ctx.layout_cfg;
    int sep_y = ctx.preedit_rect.bottom + (cfg ? cfg->spacing / 3 : 5);
    const Color color = ctx.high_contrast ? ctx.theme->border
                        : glass(ctx) ? over(ctx.theme->glass.divider, ctx.theme->background)
                        : ctx.skin && ctx.skin->divider
                            ? over(*ctx.skin->divider, ctx.theme->background)
                            : separator_color(ctx.theme);
    HPEN sep = CreatePen(PS_SOLID, 1, clr(color));
    HPEN old_p = (HPEN)SelectObject(dc, sep);
    MoveToEx(dc, margin + 2, sep_y, nullptr);
    LineTo(dc, clip.right - margin - 2, sep_y);
    SelectObject(dc, old_p);
    DeleteObject(sep);
}

static void draw_border(HDC dc, const RECT& clip, const RenderContext& ctx) {
    auto* cfg = ctx.layout_cfg;
    if (glass(ctx)) {
        // Where DWM draws no border: 1 px, rounded as the drawn box is.
        if (!ctx.draw_edge) return;
        const Color edge = ctx.high_contrast
                               ? ctx.theme->border
                               : over(ctx.theme->glass.edge_opaque, ctx.theme->background);
        HPEN pen = CreatePen(PS_SOLID, 1, clr(edge));
        HPEN old_pen = (HPEN)SelectObject(dc, pen);
        HBRUSH old_brush = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
        const int ellipse = static_cast<int>(ctx.glass_corner * 2.0f + 0.5f);
        RoundRect(dc, 0, 0, clip.right, clip.bottom, ellipse, ellipse);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(pen);
        return;
    }
    if (!ctx.theme || !cfg || cfg->border_width <= 0)
        return;
    int bw = cfg->border_width;
    int inset = bw / 2;
    HPEN border_pen = CreatePen(PS_SOLID, bw, clr(ctx.theme->border));
    HPEN old_pen = (HPEN)SelectObject(dc, border_pen);
    HBRUSH old_brush = (HBRUSH)SelectObject(dc, GetStockObject(NULL_BRUSH));
    // RoundRect takes the size of the corner ellipse, as the window region does.
    const int ellipse = ctx.true_corner ? (std::max)(0, cfg->round_corner_ex * 2 - bw)
                                        : cfg->round_corner_ex;
    RoundRect(dc, inset, inset, clip.right - inset, clip.bottom - inset, ellipse, ellipse);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(border_pen);
}

static void draw_preedit(HDC dc, const RenderContext& ctx, HFONT font, COLORREF text_color,
                         COLORREF cursor_color) {
    if (ctx.preedit.empty() || ctx.preedit_rect.right <= ctx.preedit_rect.left || !font ||
        !ctx.theme) {
        return;
    }

    HFONT old_font = static_cast<HFONT>(SelectObject(dc, font));
    SetBkMode(dc, TRANSPARENT);
    for (const auto& run : ctx.preedit_runs) {
        COLORREF color = ctx.high_contrast ? clr(ctx.theme->preedit_text) : text_color;
        if (!ctx.high_contrast && run.kind == PreeditRunKind::Converted) {
            color = clr(ctx.theme->text);
        } else if (!ctx.high_contrast && run.kind == PreeditRunKind::Separator) {
            color = skin_color(ctx, &SkinStyle::preedit_separator,
                               clr(ctx.theme->preedit_separator));
        } else if (!ctx.high_contrast && run.kind == PreeditRunKind::AuxSuffix) {
            color = clr(ctx.theme->preedit_cursor);
        } else if (!ctx.high_contrast && run.kind == PreeditRunKind::AuxError) {
            color = clr(glass(ctx) ? ctx.theme->glass.aux_error : kAuxErrorColor);
        } else if (!ctx.high_contrast && run.kind == PreeditRunKind::Corrected) {
            // Issue #64: the text at half alpha over what is under it (GDI has no alpha).
            const Color half{GetRValue(text_color), GetGValue(text_color),
                             GetBValue(text_color), 128};
            color = clr(over(half, ctx.theme->background));
        }
        SetTextColor(dc, color);
        // Issue #64: struck through as well (the only mark left in high contrast).
        HFONT struck_font = nullptr;
        if (run.kind == PreeditRunKind::Corrected) {
            LOGFONTW logfont = {};
            if (GetObjectW(font, sizeof(logfont), &logfont) == sizeof(logfont)) {
                logfont.lfStrikeOut = TRUE;
                struck_font = CreateFontIndirectW(&logfont);
            }
            if (struck_font) SelectObject(dc, struck_font);
        }
        const std::wstring text = to_wstr(run.text);
        DrawTextW(dc, text.c_str(), -1, const_cast<RECT*>(&run.rect),
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (struck_font) {
            SelectObject(dc, font);
            DeleteObject(struck_font);
        }
    }

    if (ctx.preedit_cursor_rect.right > ctx.preedit_cursor_rect.left) {
        if (ctx.high_contrast) {
            cursor_color = clr(ctx.theme->preedit_cursor);
        } else if (ctx.preedit_cursor_in_focus) {
            if (ctx.preedit_cursor_emphasized) {
                cursor_color = clr(ctx.theme->preedit_cursor);
            } else {
                cursor_color = clr(ctx.preedit_cursor_idle);
            }
        }
        HBRUSH cursor_brush = CreateSolidBrush(cursor_color);
        FillRect(dc, &ctx.preedit_cursor_rect, cursor_brush);
        DeleteObject(cursor_brush);
    }

    SelectObject(dc, old_font);
}

// 混输: the shapes and texts of MixedLayout as they are placed.
static void draw_mixed(HDC dc, const RenderContext& ctx, HFONT font, HFONT small_font) {
    const auto color = [&](MixedPaint paint) { return clr(over(mixed_color(ctx, paint), ctx.theme->background)); };
    const auto draw = [&](const MixedShape& shape) {
        const RECT& r = shape.rect;
        const bool outline = shape.paint == MixedPaint::kKeyBox;
        HBRUSH brush = CreateSolidBrush(color(shape.paint));
        if (shape.radius == 0) {
            FillRect(dc, &r, brush);
        } else {
            HPEN pen = CreatePen(PS_SOLID, 1, color(shape.paint));
            HGDIOBJ old_brush = SelectObject(dc, outline ? GetStockObject(NULL_BRUSH) : brush);
            HGDIOBJ old_pen = SelectObject(dc, pen);
            RoundRect(dc, r.left, r.top, r.right, r.bottom, shape.radius * 2, shape.radius * 2);
            SelectObject(dc, old_pen);
            SelectObject(dc, old_brush);
            DeleteObject(pen);
        }
        DeleteObject(brush);
    };
    SetBkMode(dc, TRANSPARENT);
    for (const MixedShape& shape : ctx.mixed->behind) draw(shape);
    HGDIOBJ old_font = GetCurrentObject(dc, OBJ_FONT);
    for (const MixedText& text : ctx.mixed->texts) {
        SelectObject(dc, text.small_font ? small_font : font);
        SetTextColor(dc, color(text.paint));
        RECT rect = text.rect;
        DrawTextW(dc, text.text.c_str(), static_cast<int>(text.text.size()), &rect,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
    }
    SelectObject(dc, old_font);
    for (const MixedShape& shape : ctx.mixed->over) draw(shape);
}

void GdiRenderer::initialize(HWND hwnd, const Theme& theme, UINT dpi) {
    hwnd_ = hwnd;
    bg_brush_      = CreateSolidBrush(clr(theme.background));
    hl_brush_      = CreateSolidBrush(clr(theme.hilited_back));
    text_color_    = clr(theme.text);
    comment_color_ = clr(theme.comment_text);
    hl_text_color_ = clr(theme.hilited_text);
    preedit_color_ = clr(theme.preedit_text);
    preedit_cursor_color_ = clr(theme.preedit_cursor);
    label_color_   = clr(theme.label_text);
    nav_color_     = clr(theme.prev_page);

    BYTE hr = (BYTE)((theme.hilited_back.r + theme.background.r) / 2);
    BYTE hg = (BYTE)((theme.hilited_back.g + theme.background.g) / 2);
    BYTE hb = (BYTE)((theme.hilited_back.b + theme.background.b) / 2);
    hover_brush_ = CreateSolidBrush(RGB(hr, hg, hb));

    hfont_ = CreateFontW(-MulDiv(theme.font_size, dpi, 72),
                         0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, theme.font_name.c_str());
    preedit_font_ = CreateFontW(-MulDiv(theme.preedit_font_size, dpi, 72),
                                0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                DEFAULT_PITCH | FF_DONTCARE, theme.font_name.c_str());
    nav_font_ = CreateFontW(-MulDiv(9, dpi, 72),
                            0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH | FF_DONTCARE, theme.font_name.c_str());
    gloss_font_ = CreateFontW(-MulDiv(gloss_font_point(theme.font_size), dpi, 72),
                              0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE, theme.font_name.c_str());
    if (theme.glass_style) {
        // The same rounding as layout.cc's LayoutFont.
        const auto font = [&](float scale) {
            return CreateFontW(-static_cast<int>(theme.font_size * scale * dpi / 72.0f + 0.5f),
                               0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, theme.font_name.c_str());
        };
        label_font_ = font(kGlassLabelScale);
        annotation_font_ = font(kGlassAnnotationScale);
        DeleteObject(hover_brush_);
        hover_brush_ = CreateSolidBrush(clr(over(theme.glass.hover, theme.background)));
    }
}

// The glass look: `text` in the smaller `font`, on the baseline of candidate text (`main`)
// centred in `row` as DT_VCENTER centres it.
static void draw_on_baseline(HDC dc, HFONT main, HFONT font, const std::wstring& text,
                             const RECT& row) {
    TEXTMETRICW metrics = {};
    HFONT old = (HFONT)SelectObject(dc, main);
    GetTextMetricsW(dc, &metrics);
    const int baseline =
        row.top + (row.bottom - row.top - metrics.tmHeight) / 2 + metrics.tmAscent;
    SelectObject(dc, font);
    const UINT old_align = SetTextAlign(dc, TA_BASELINE | TA_LEFT | TA_NOUPDATECP);
    ExtTextOutW(dc, row.left, baseline, 0, nullptr, text.c_str(),
                static_cast<UINT>(text.size()), nullptr);
    SetTextAlign(dc, old_align);
    SelectObject(dc, old);
}

// Issue #69: the expanded panel's scroll bar (a thin thumb over a fainter track, the text colour
// mixed into the background) and its open / close button (a chevron down, or up when open).
static void draw_expanded_panel_parts(HDC dc, const RenderContext& ctx, HBRUSH hover_brush,
                                      COLORREF nav_color) {
    if (!ctx.theme) return;
    const Color back = ctx.theme->background;
    const RECT& track = ctx.scrollbar_track_rect;
    const RECT& thumb = ctx.scrollbar_thumb_rect;
    if (track.right > track.left && track.bottom > track.top) {
        const int round = track.right - track.left;
        HPEN old_pen = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
        Color color = ctx.theme->text;
        // High contrast: no faint track, the thumb in the full text colour.
        const bool solid = ctx.scrollbar_solid;
        for (const auto& [part, alpha] : {std::pair{track, solid ? 0 : 26},
                                          std::pair{thumb, solid ? 255 : 102}}) {
            if (part.bottom <= part.top || alpha == 0) continue;
            color.a = static_cast<uint8_t>(alpha);
            HBRUSH brush = CreateSolidBrush(clr(over(color, back)));
            HBRUSH old_brush = (HBRUSH)SelectObject(dc, brush);
            RoundRect(dc, part.left, part.top, part.right + 1, part.bottom + 1, round, round);
            SelectObject(dc, old_brush);
            DeleteObject(brush);
        }
        SelectObject(dc, old_pen);
    }
    const RECT& r = ctx.expand_button_rect;
    if (r.right <= r.left) return;
    if (ctx.hovered_target == CandidateHoverTarget::ExpandButton) {
        HBRUSH ob = (HBRUSH)SelectObject(dc, hover_brush);
        HPEN op = (HPEN)SelectObject(dc, GetStockObject(NULL_PEN));
        const int c = static_cast<int>(8 * ctx.scale + 0.5f);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, c, c);
        SelectObject(dc, op);
        SelectObject(dc, ob);
    }
    LOGBRUSH brush = {BS_SOLID, glass(ctx) ? clr(ctx.theme->glass.nav) : nav_color, 0};
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
                            (std::max)(1, static_cast<int>(1.7f * ctx.scale + 0.5f)), &brush, 0,
                            nullptr);
    HPEN op = (HPEN)SelectObject(dc, pen);
    const float s = ctx.scale;
    const float left = (r.left + r.right) / 2.0f - 5.0f * s;
    const float top = (r.top + r.bottom) / 2.0f - 5.0f * s;
    const bool up = ctx.expand_button_open;
    const auto at = [&](float x, float y) {
        return POINT{static_cast<LONG>(std::lround(left + x * s)),
                     static_cast<LONG>(std::lround(top + (up ? 10.0f - y : y) * s))};
    };
    const POINT points[] = {at(1.6f, 3.3f), at(5.0f, 6.7f), at(8.4f, 3.3f)};
    Polyline(dc, points, 3);
    SelectObject(dc, op);
    DeleteObject(pen);
}

void GdiRenderer::render(HDC hdc, const RECT& clip, const RenderContext& ctx) {
    HDC target_dc = hdc;
    HDC buffer_dc = nullptr;
    HBITMAP buffer_bitmap = nullptr;
    HBITMAP old_bitmap = nullptr;
    int width = clip.right - clip.left;
    int height = clip.bottom - clip.top;

    if (width > 0 && height > 0) {
        buffer_dc = CreateCompatibleDC(hdc);
        buffer_bitmap = CreateCompatibleBitmap(hdc, width, height);
        if (buffer_dc && buffer_bitmap) {
            old_bitmap = (HBITMAP)SelectObject(buffer_dc, buffer_bitmap);
            SetViewportOrgEx(buffer_dc, -clip.left, -clip.top, nullptr);
            target_dc = buffer_dc;
        } else {
            if (buffer_dc) {
                DeleteDC(buffer_dc);
                buffer_dc = nullptr;
            }
            if (buffer_bitmap) {
                DeleteObject(buffer_bitmap);
                buffer_bitmap = nullptr;
            }
        }
    }

    FillRect(target_dc, &clip, bg_brush_);
    auto* cfg = ctx.layout_cfg;
    int margin = cfg ? cfg->margin_x : 12;
    int corner = cfg ? cfg->round_corner : 4;
    if (glass(ctx)) corner *= 2;  // RoundRect takes the ellipse; the glass pill has radius 4

    if (!ctx.rects || ctx.rects->empty()) {
        // No candidates — show preedit if available, otherwise placeholder
        if (ctx.mixed) {
            draw_mixed(target_dc, ctx, hfont_, preedit_font_);
        } else if (!ctx.preedit.empty() && ctx.preedit_rect.right > ctx.preedit_rect.left && preedit_font_) {
            draw_preedit(target_dc, ctx, preedit_font_, preedit_color_,
                         preedit_cursor_color_);
        } else {
            SetBkMode(target_dc, TRANSPARENT);
            SetTextColor(target_dc,
                         skin_color(ctx, &SkinStyle::placeholder_text, preedit_color_));
            DrawTextW(target_dc, L"知意输入法", -1, const_cast<RECT*>(&clip), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        if (!ctx.preedit.empty() && ctx.preedit_rect.right > ctx.preedit_rect.left)
            draw_preedit_separator(target_dc, clip, ctx, margin);
        draw_border(target_dc, clip, ctx);
        if (buffer_dc) {
            BitBlt(hdc, clip.left, clip.top, width, height, buffer_dc, 0, 0, SRCCOPY);
            SelectObject(buffer_dc, old_bitmap);
            DeleteObject(buffer_bitmap);
            DeleteDC(buffer_dc);
        }
        return;
    }

    HFONT old_font = (HFONT)SelectObject(target_dc, hfont_);
    SetBkMode(target_dc, TRANSPARENT);

    if (ctx.mixed) draw_mixed(target_dc, ctx, hfont_, preedit_font_);

    // Preedit (smaller font)
    if (!ctx.preedit.empty() && ctx.preedit_rect.right > ctx.preedit_rect.left && preedit_font_) {
        draw_preedit(target_dc, ctx, preedit_font_, preedit_color_,
                     preedit_cursor_color_);
        // Thin separator line between preedit and candidates
        draw_preedit_separator(target_dc, clip, ctx, margin);
    }

    // Candidates
    for (const auto& cr : *ctx.rects) {
        int i = cr.index;
        bool hl = (i == ctx.highlighted);
        bool hv = ctx.hovered_target == CandidateHoverTarget::Candidate &&
                  i == ctx.hovered_candidate_index;

        const bool recommended = cr.recommended && cr.mark_rect.right > cr.mark_rect.left &&
                                 ctx.theme;
        if (hl && recommended) {
            // The gradient highlight of a recommended candidate.
            const Color start = glass(ctx) ? ctx.theme->glass.recommend_from
                                : over(recommend_color(ctx.skin, false, true),
                                       ctx.theme->background);
            const Color end = glass(ctx) ? ctx.theme->glass.recommend_to
                              : over(recommend_color(ctx.skin, true, true),
                                     ctx.theme->background);
            TRIVERTEX v[2] = {};
            v[0].x = cr.highlight_rect.left;
            v[0].y = cr.highlight_rect.top;
            v[0].Red = start.r << 8;
            v[0].Green = start.g << 8;
            v[0].Blue = start.b << 8;
            v[1].x = cr.highlight_rect.right;
            v[1].y = cr.highlight_rect.bottom;
            v[1].Red = end.r << 8;
            v[1].Green = end.g << 8;
            v[1].Blue = end.b << 8;
            GRADIENT_RECT gr = {0, 1};
            HRGN round = CreateRoundRectRgn(cr.highlight_rect.left, cr.highlight_rect.top,
                                            cr.highlight_rect.right + 1,
                                            cr.highlight_rect.bottom + 1, corner, corner);
            const int saved = SaveDC(target_dc);
            ExtSelectClipRgn(target_dc, round, RGN_AND);
            GradientFill(target_dc, v, 2, &gr, 1, GRADIENT_FILL_RECT_H);
            RestoreDC(target_dc, saved);
            DeleteObject(round);
        } else if (hl || hv) {
            HBRUSH use = hl ? hl_brush_ : hover_brush_;
            HBRUSH skin_hover = nullptr;
            if (!hl && ctx.skin && ctx.skin->hover_background && ctx.theme) {
                skin_hover = CreateSolidBrush(
                    clr(over(*ctx.skin->hover_background, ctx.theme->background)));
                if (skin_hover) use = skin_hover;
            }
            HBRUSH ob = (HBRUSH)SelectObject(target_dc, use);
            HPEN op = (HPEN)SelectObject(target_dc, GetStockObject(NULL_PEN));
            RoundRect(target_dc, cr.highlight_rect.left, cr.highlight_rect.top,
                cr.highlight_rect.right, cr.highlight_rect.bottom, corner, corner);
            SelectObject(target_dc, op);
            SelectObject(target_dc, ob);
            if (skin_hover) DeleteObject(skin_hover);
        }

        // The glass look's secondary colour on the pill, mixed onto it.
        const COLORREF glass_on_pill =
            glass(ctx) ? clr(over(ctx.theme->glass.on_highlight_secondary,
                                  recommended ? ctx.theme->glass.recommend_from
                                              : ctx.theme->hilited_back))
                       : hl_text_color_;
        // Label "N. "
        SetTextColor(target_dc,
                     hl ? (glass(ctx) ? glass_on_pill
                                      : skin_color(ctx, &SkinStyle::highlight_label,
                                                   hl_text_color_))
                        : label_color_);
        const std::wstring label = cr.label.empty() ? candidate_label(i) : cr.label;
        if (cr.label_hidden) {
            // Issue #69: a row of the expanded panel other than the highlight's.
        } else if (glass(ctx) && label_font_) {
            draw_on_baseline(target_dc, hfont_, label_font_, label, cr.label_rect);
        } else {
            DrawTextW(target_dc, label.c_str(), -1, const_cast<RECT*>(&cr.label_rect),
                DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }

        // Candidate text
        const COLORREF greyed = glass(ctx) ? clr(ctx.theme->glass.greyed) : comment_color_;
        SetTextColor(target_dc,
                     hl ? hl_text_color_ : (ctx.candidates_greyed ? greyed : text_color_));
        DrawTextW(target_dc, to_wstr(cr.text).c_str(), -1, const_cast<RECT*>(&cr.text_rect),
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (recommended) {
            // GDI fallback: a solid star (white on the gradient highlight, purple elsewhere).
            const SparkleStar star = sparkle_star(cr.mark_rect, ctx.sparkle_t);
            if (star.r >= 0.5f) {
                const Color c =
                    glass(ctx) ? over(hl ? ctx.theme->glass.star_selected_to
                                         : ctx.theme->glass.star_to,
                                      hl ? ctx.theme->glass.recommend_to : ctx.theme->background)
                    : hl ? Color{255, 255, 255, 255}
                         : over(recommend_color(ctx.skin, true, false), ctx.theme->background);
                HBRUSH brush = CreateSolidBrush(RGB(c.r, c.g, c.b));
                HBRUSH ob = (HBRUSH)SelectObject(target_dc, brush);
                HPEN op = (HPEN)SelectObject(target_dc, GetStockObject(NULL_PEN));
                const auto pts = sparkle_polygon(star);
                Polygon(target_dc, pts.data(), static_cast<int>(pts.size()));
                SelectObject(target_dc, op);
                SelectObject(target_dc, ob);
                DeleteObject(brush);
            }
        }
        const COLORREF hl_comment =
            glass(ctx) ? glass_on_pill
                       : skin_color(ctx, &SkinStyle::highlight_comment, hl_text_color_);
        if (!cr.comment.empty() && glass(ctx) && annotation_font_) {
            SetTextColor(target_dc, hl ? hl_comment : comment_color_);
            draw_on_baseline(target_dc, hfont_, annotation_font_, to_wstr(cr.comment),
                             cr.comment_rect);
        } else if (!cr.comment.empty()) {
            SetTextColor(target_dc, hl ? hl_comment : (hv ? text_color_ : comment_color_));
            DrawTextW(target_dc, to_wstr(cr.comment).c_str(), -1,
                    const_cast<RECT*>(&cr.comment_rect),
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        if (!cr.gloss.empty() && gloss_font_) {
            HFONT row_font = (HFONT)SelectObject(target_dc, gloss_font_);
            SetTextColor(target_dc,
                         hl ? hl_comment
                            : glass(ctx) ? clr(ctx.theme->glass.gloss) : comment_color_);
            for (auto [line, line_rect] : gloss_lines(cr)) {
                DrawTextW(target_dc, to_wstr(line).c_str(), -1, &line_rect,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
            SelectObject(target_dc, row_font);
        }
    }

    // Page nav (always visible, dimmed when disabled)
    if (glass(ctx) && ctx.page_total > 1) {
        const Color back = ctx.theme->background;
        if (ctx.nav_separator_x > 0) {
            HPEN line = CreatePen(PS_SOLID, 1, clr(over(ctx.theme->glass.divider, back)));
            HPEN old_pen = (HPEN)SelectObject(target_dc, line);
            const int inset = static_cast<int>(4 * ctx.scale + 0.5f);
            MoveToEx(target_dc, ctx.nav_separator_x, ctx.prev_button_rect.top + inset, nullptr);
            LineTo(target_dc, ctx.nav_separator_x, ctx.prev_button_rect.bottom - inset);
            SelectObject(target_dc, old_pen);
            DeleteObject(line);
        }
        const auto button = [&](const RECT& r, bool next, bool enabled, bool hovered) {
            if (hovered) {
                HBRUSH ob = (HBRUSH)SelectObject(target_dc, hover_brush_);
                HPEN op = (HPEN)SelectObject(target_dc, GetStockObject(NULL_PEN));
                const int c = static_cast<int>(8 * ctx.scale + 0.5f);
                RoundRect(target_dc, r.left, r.top, r.right, r.bottom, c, c);
                SelectObject(target_dc, op);
                SelectObject(target_dc, ob);
            }
            const Color color = enabled ? ctx.theme->glass.nav
                                        : over(ctx.theme->glass.nav_disabled, back);
            LOGBRUSH brush = {BS_SOLID, clr(color), 0};
            HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
                                    (std::max)(1, static_cast<int>(1.7f * ctx.scale + 0.5f)),
                                    &brush, 0, nullptr);
            HPEN op = (HPEN)SelectObject(target_dc, pen);
            const float s = ctx.scale;
            const float left = (r.left + r.right) / 2.0f - 5.0f * s;
            const float top = (r.top + r.bottom) / 2.0f - 5.0f * s;
            const auto at = [&](float x, float y) {
                return POINT{static_cast<LONG>(std::lround(left + (next ? 10.0f - x : x) * s)),
                             static_cast<LONG>(std::lround(top + y * s))};
            };
            const POINT points[] = {at(6.4f, 1.6f), at(3.0f, 5.0f), at(6.4f, 8.4f)};
            Polyline(target_dc, points, 3);
            SelectObject(target_dc, op);
            DeleteObject(pen);
        };
        const bool pe = ctx.page_current > 1, ne = ctx.page_current < ctx.page_total;
        button(ctx.prev_button_rect, false, pe,
               pe && ctx.hovered_target == CandidateHoverTarget::PreviousPage);
        button(ctx.next_button_rect, true, ne,
               ne && ctx.hovered_target == CandidateHoverTarget::NextPage);
    } else if (ctx.page_total > 1 && nav_font_) {
        HFONT old_nav = (HFONT)SelectObject(target_dc, nav_font_);
        int nc = corner > 2 ? corner - 1 : 1;
        bool pe = (ctx.page_current > 1), ne = (ctx.page_current < ctx.page_total);
        // Dim color for disabled state: close to background
        COLORREF dim = clr({(uint8_t)((ctx.theme->background.r * 3 + ctx.theme->text.r) / 4),
            (uint8_t)((ctx.theme->background.g * 3 + ctx.theme->text.g) / 4),
            (uint8_t)((ctx.theme->background.b * 3 + ctx.theme->text.b) / 4), 255});
        // <
        {
            bool h = pe && ctx.hovered_target == CandidateHoverTarget::PreviousPage;
            if (h) {
                HBRUSH ob = (HBRUSH)SelectObject(target_dc, hl_brush_);
                HPEN op = (HPEN)SelectObject(target_dc, GetStockObject(NULL_PEN));
                RoundRect(target_dc, ctx.prev_button_rect.left, ctx.prev_button_rect.top,
                    ctx.prev_button_rect.right, ctx.prev_button_rect.bottom, nc, nc);
                SelectObject(target_dc, op);
                SelectObject(target_dc, ob);
            }
            SetTextColor(target_dc, h ? hl_text_color_ : (pe ? nav_color_ : dim));
            DrawTextW(target_dc, L"<", 1, const_cast<RECT*>(&ctx.prev_button_rect), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        // >
        {
            bool h = ne && ctx.hovered_target == CandidateHoverTarget::NextPage;
            if (h) {
                HBRUSH ob = (HBRUSH)SelectObject(target_dc, hl_brush_);
                HPEN op = (HPEN)SelectObject(target_dc, GetStockObject(NULL_PEN));
                RoundRect(target_dc, ctx.next_button_rect.left, ctx.next_button_rect.top,
                    ctx.next_button_rect.right, ctx.next_button_rect.bottom, nc, nc);
                SelectObject(target_dc, op);
                SelectObject(target_dc, ob);
            }
            SetTextColor(target_dc, h ? hl_text_color_ : (ne ? nav_color_ : dim));
            DrawTextW(target_dc, L">", 1, const_cast<RECT*>(&ctx.next_button_rect), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SelectObject(target_dc, old_nav);
    }

    draw_expanded_panel_parts(target_dc, ctx, hover_brush_, nav_color_);
    draw_border(target_dc, clip, ctx);

    SelectObject(target_dc, old_font);

    if (buffer_dc) {
        BitBlt(hdc, clip.left, clip.top, width, height, buffer_dc, 0, 0, SRCCOPY);
        SelectObject(buffer_dc, old_bitmap);
        DeleteObject(buffer_bitmap);
        DeleteDC(buffer_dc);
    }
}

void GdiRenderer::finalize() {
    if (hfont_)        { DeleteObject(hfont_); hfont_ = nullptr; }
    if (preedit_font_) { DeleteObject(preedit_font_); preedit_font_ = nullptr; }
    if (nav_font_)     { DeleteObject(nav_font_); nav_font_ = nullptr; }
    if (gloss_font_)   { DeleteObject(gloss_font_); gloss_font_ = nullptr; }
    if (label_font_)   { DeleteObject(label_font_); label_font_ = nullptr; }
    if (annotation_font_) { DeleteObject(annotation_font_); annotation_font_ = nullptr; }
    if (bg_brush_)     { DeleteObject(bg_brush_); bg_brush_ = nullptr; }
    if (hl_brush_)     { DeleteObject(hl_brush_); hl_brush_ = nullptr; }
    if (hover_brush_)  { DeleteObject(hover_brush_); hover_brush_ = nullptr; }
}

} // namespace cxxime
