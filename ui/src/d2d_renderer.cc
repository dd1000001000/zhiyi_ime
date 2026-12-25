// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/renderer.h>

#include <algorithm>
#include <string>

#include <cxxime/config.h>
#include <cxxime/mixed_layout.h>
#include <cxxime/skin_painter.h>

#include "sparkle.h"

namespace cxxime {

static D2D1_COLOR_F c2d(const Color& c) { return D2D1::ColorF(c.r/255.0f, c.g/255.0f, c.b/255.0f, c.a/255.0f); }

static D2D1_COLOR_F separator_color(const Theme* theme) {
    if (!theme)
        return D2D1::ColorF(160.0f / 255.0f, 160.0f / 255.0f, 160.0f / 255.0f, 1.0f);
    return D2D1::ColorF(
        (float)(theme->background.r * 3 + theme->text.r) / 4.0f / 255.0f,
        (float)(theme->background.g * 3 + theme->text.g) / 4.0f / 255.0f,
        (float)(theme->background.b * 3 + theme->text.b) / 4.0f / 255.0f,
        1.0f);
}

static std::wstring dec(const std::string& s) {
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (len <= 1) return {};
    std::wstring ws(len - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &ws[0], len);
    return ws;
}

// The line height and baseline of `format` (pixels).
static void line_metrics(IDWriteFactory* factory, IDWriteTextFormat* format, float* height,
                         float* baseline) {
    *height = 0;
    *baseline = 0;
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(factory->CreateTextLayout(L"\x56FD" L"Ag", 3, format, 10000.0f, 10000.0f,
                                         &layout)) ||
        !layout) {
        return;
    }
    DWRITE_LINE_METRICS metrics = {};
    UINT32 count = 0;
    if (SUCCEEDED(layout->GetLineMetrics(&metrics, 1, &count)) && count == 1) {
        *height = metrics.height;
        *baseline = metrics.baseline;
    }
    layout->Release();
}

static IDWriteTextFormat* mkfmt(IDWriteFactory* f, const wchar_t* name, float sz, DWRITE_TEXT_ALIGNMENT ha) {
    IDWriteTextFormat* fmt = nullptr;
    f->CreateTextFormat(name, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                        sz, L"zh-cn", &fmt);
    if (fmt) {
        fmt->SetTextAlignment(ha);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt->SetTrimming(&trimming, nullptr);
    }
    return fmt;
}

bool D2DRenderer::initialize(const Theme& theme, UINT dpi, bool per_pixel_alpha) {
    per_pixel_alpha_ = per_pixel_alpha;
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_factory_);
    if (FAILED(hr)) {
        finalize();
        return false;
    }
    // Draw into the paint DC rather than presenting to the HWND: an HWND target is tied to one
    // adapter, and on a monitor driven by another GPU its presents can show nothing at all.
    // CandidateWindow computes layout and HWND size in physical pixels. Keep D2D coordinates
    // in the same pixel space; otherwise high-DPI targets read our rectangles as DIP.
    // A layered window is drawn into memory, so there it is rendered in software.
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        per_pixel_alpha ? D2D1_RENDER_TARGET_TYPE_SOFTWARE : D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, per_pixel_alpha
                                                          ? D2D1_ALPHA_MODE_PREMULTIPLIED
                                                          : D2D1_ALPHA_MODE_IGNORE),
        static_cast<float>(USER_DEFAULT_SCREEN_DPI), static_cast<float>(USER_DEFAULT_SCREEN_DPI));
    hr = d2d_factory_->CreateDCRenderTarget(&properties, &render_target_);
    if (FAILED(hr)) {
        finalize();
        return false;
    }
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &text_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Gray), &comment_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &bg_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::DodgerBlue), &highlight_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &highlight_text_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(0.68f, 0.85f, 1.0f, 0.5f), &hover_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Gray), &preedit_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Gray),
                                          &preedit_separator_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::DodgerBlue),
                                          &preedit_cursor_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Gray), &label_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Gray), &nav_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Gray), &border_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White),
                                          &highlight_label_brush_);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White),
                                          &highlight_comment_brush_);
    if (!highlight_label_brush_ || !highlight_comment_brush_ ||
        !text_brush_ || !comment_brush_ || !bg_brush_ || !highlight_brush_ ||
        !highlight_text_brush_ || !hover_brush_ || !preedit_brush_ ||
        !preedit_separator_brush_ || !preedit_cursor_brush_ || !label_brush_ ||
        !nav_brush_ || !border_brush_) {
        finalize();
        return false;
    }
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(&dwrite_factory_));
    if (FAILED(hr)) {
        finalize();
        return false;
    }
    float fsize = (float)theme.font_size * dpi / 72.0f;
    float psize = (float)theme.preedit_font_size * dpi / 72.0f;
    fmt_left_ = mkfmt(dwrite_factory_, theme.font_name.c_str(), fsize,
                        DWRITE_TEXT_ALIGNMENT_LEADING);
    fmt_right_ = mkfmt(dwrite_factory_, theme.font_name.c_str(), fsize,
                        DWRITE_TEXT_ALIGNMENT_LEADING);
    fmt_preedit_ = mkfmt(dwrite_factory_, theme.font_name.c_str(), psize,
                         DWRITE_TEXT_ALIGNMENT_LEADING);
    fmt_small_ = mkfmt(dwrite_factory_, theme.font_name.c_str(), 9.0f * dpi / 72.0f,
                        DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt_gloss_ = mkfmt(dwrite_factory_, theme.font_name.c_str(),
                       (float)gloss_font_point(theme.font_size) * dpi / 72.0f,
                       DWRITE_TEXT_ALIGNMENT_LEADING);
    if (!fmt_left_ || !fmt_right_ || !fmt_preedit_ || !fmt_small_ || !fmt_gloss_) {
        finalize();
        return false;
    }
    if (SUCCEEDED(dwrite_factory_->CreateEllipsisTrimmingSign(fmt_gloss_, &gloss_ellipsis_))) {
        DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        fmt_gloss_->SetTrimming(&trimming, gloss_ellipsis_);
    }
    // The glass look's smaller labels and annotations, placed on the candidates' baseline.
    fmt_label_ = mkfmt(dwrite_factory_, theme.font_name.c_str(), fsize * kGlassLabelScale,
                       DWRITE_TEXT_ALIGNMENT_LEADING);
    fmt_annotation_ = mkfmt(dwrite_factory_, theme.font_name.c_str(),
                            fsize * kGlassAnnotationScale, DWRITE_TEXT_ALIGNMENT_LEADING);
    render_target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &scratch_);
    if (!fmt_label_ || !fmt_annotation_ || !scratch_) {
        finalize();
        return false;
    }
    fmt_label_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    fmt_annotation_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    float unused = 0;
    line_metrics(dwrite_factory_, fmt_left_, &main_line_height_, &main_baseline_);
    line_metrics(dwrite_factory_, fmt_label_, &unused, &label_baseline_);
    line_metrics(dwrite_factory_, fmt_annotation_, &unused, &annotation_baseline_);
    const D2D1_STROKE_STYLE_PROPERTIES stroke = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND);
    d2d_factory_->CreateStrokeStyle(stroke, nullptr, 0, &round_stroke_);
    return true;
}

void D2DRenderer::finalize() {
    if (round_stroke_) { round_stroke_->Release(); round_stroke_ = nullptr; }
    if (scratch_) { scratch_->Release(); scratch_ = nullptr; }
    if (gloss_ellipsis_) { gloss_ellipsis_->Release(); gloss_ellipsis_ = nullptr; }
    for (auto* p : {&fmt_annotation_, &fmt_label_, &fmt_gloss_, &fmt_small_, &fmt_preedit_,
                    &fmt_right_, &fmt_left_}) { if (*p) { (*p)->Release(); *p = nullptr; } }
    if (dwrite_factory_) { dwrite_factory_->Release(); dwrite_factory_ = nullptr; }
    for (auto* p : {&highlight_comment_brush_, &highlight_label_brush_,
                    &border_brush_, &nav_brush_, &label_brush_, &preedit_cursor_brush_,
                    &preedit_separator_brush_, &preedit_brush_, &hover_brush_,
                    &highlight_text_brush_, &highlight_brush_, &bg_brush_, &comment_brush_,
                    &text_brush_})
    { if (*p) { (*p)->Release(); *p = nullptr; } }
    if (render_target_) { render_target_->Release(); render_target_ = nullptr; }
    if (d2d_factory_) { d2d_factory_->Release(); d2d_factory_ = nullptr; }
}

void D2DRenderer::draw_preedit(const RenderContext& ctx) {
    if (ctx.preedit.empty() || ctx.preedit_rect.right <= ctx.preedit_rect.left ||
        !preedit_brush_ || !ctx.theme) {
        return;
    }

    const bool glass = ctx.theme->glass_style;
    D2D1_COLOR_F faded = preedit_brush_->GetColor();  // issue #64: the text at half alpha
    faded.a *= 0.5f;
    for (const auto& run : ctx.preedit_runs) {
        const std::wstring text = dec(run.text);
        ID2D1SolidColorBrush* brush = preedit_brush_;
        ID2D1SolidColorBrush* run_brush = nullptr;  // F1 aux codes, issue #64: made for the run
        if (run.kind == PreeditRunKind::Converted) {
            brush = text_brush_;
        } else if (run.kind == PreeditRunKind::Separator) {
            brush = preedit_separator_brush_;
        } else if ((run.kind == PreeditRunKind::AuxSuffix ||
                    run.kind == PreeditRunKind::AuxError ||
                    run.kind == PreeditRunKind::Corrected) && !ctx.high_contrast &&
                   SUCCEEDED(render_target_->CreateSolidColorBrush(
                       run.kind == PreeditRunKind::Corrected ? faded
                       : run.kind == PreeditRunKind::AuxError
                           ? c2d(glass ? ctx.theme->glass.aux_error : kAuxErrorColor)
                           : c2d(ctx.theme->preedit_cursor),
                       &run_brush)) &&
                   run_brush) {
            brush = run_brush;
        }
        if (ctx.high_contrast) brush = preedit_brush_;
        const D2D1_RECT_F rect = {
            static_cast<float>(run.rect.left), static_cast<float>(run.rect.top),
            static_cast<float>(run.rect.right), static_cast<float>(run.rect.bottom),
        };
        const UINT32 length = static_cast<UINT32>(text.length());
        IDWriteTextLayout* layout = nullptr;
        if (run.kind == PreeditRunKind::Corrected &&
            SUCCEEDED(dwrite_factory_->CreateTextLayout(text.c_str(), length, fmt_preedit_,
                                                        rect.right - rect.left,
                                                        rect.bottom - rect.top, &layout)) &&
            layout) {
            // Issue #64: struck through as well (the only mark left in high contrast).
            layout->SetStrikethrough(TRUE, {0, length});
            render_target_->DrawTextLayout({rect.left, rect.top}, layout, brush,
                                           D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            layout->Release();
        } else {
            render_target_->DrawText(text.c_str(), length, fmt_preedit_, rect, brush,
                                     D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        }
        if (run_brush) run_brush->Release();
    }

    if (preedit_cursor_brush_ &&
        ctx.preedit_cursor_rect.right > ctx.preedit_cursor_rect.left) {
        render_target_->FillRectangle(
            D2D1::RectF(static_cast<float>(ctx.preedit_cursor_rect.left),
                        static_cast<float>(ctx.preedit_cursor_rect.top),
                        static_cast<float>(ctx.preedit_cursor_rect.right),
                        static_cast<float>(ctx.preedit_cursor_rect.bottom)),
            preedit_cursor_brush_);
    }
}

// 混输: the shapes and texts of MixedLayout as they are placed.
void D2DRenderer::draw_mixed(const RenderContext& ctx) {
    const auto draw = [&](const MixedShape& shape) {
        const D2D1_RECT_F rect = D2D1::RectF(
            static_cast<float>(shape.rect.left), static_cast<float>(shape.rect.top),
            static_cast<float>(shape.rect.right), static_cast<float>(shape.rect.bottom));
        const float radius = static_cast<float>(shape.radius);
        ID2D1SolidColorBrush* brush = scratch(mixed_color(ctx, shape.paint));
        if (shape.paint == MixedPaint::kKeyBox) {
            render_target_->DrawRoundedRectangle(
                {D2D1::RectF(rect.left + 0.5f, rect.top + 0.5f, rect.right - 0.5f, rect.bottom - 0.5f), radius,
                 radius},
                brush, 1.0f);
        } else if (radius > 0) {
            render_target_->FillRoundedRectangle({rect, radius, radius}, brush);
        } else {
            render_target_->FillRectangle(rect, brush);
        }
    };
    for (const MixedShape& shape : ctx.mixed->behind) draw(shape);
    for (const MixedText& text : ctx.mixed->texts) {
        // As wide as GDI measured it, or the caret and the lines under words would drift from a long text.
        const float height = static_cast<float>(text.rect.bottom - text.rect.top);
        const UINT32 length = static_cast<UINT32>(text.text.length());
        const int pixels = text.small_font ? ctx.mixed->small_font_px : ctx.mixed->font_px;
        IDWriteTextLayout* layout = nullptr;
        if (FAILED(dwrite_factory_->CreateGdiCompatibleTextLayout(
                text.text.c_str(), length, fmt_left_,
                static_cast<float>(text.rect.right - text.rect.left) + height, height, 1.0f, nullptr, FALSE,
                &layout)) ||
            !layout) {
            continue;
        }
        layout->SetFontSize(static_cast<float>(pixels), {0, length});
        render_target_->DrawTextLayout(
            {static_cast<float>(text.rect.left), static_cast<float>(text.rect.top)}, layout,
            scratch(mixed_color(ctx, text.paint)), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        layout->Release();
    }
    for (const MixedShape& shape : ctx.mixed->over) draw(shape);
}

HRESULT D2DRenderer::render(HDC hdc, const RECT& rect, const RenderContext& ctx) {
    if (!render_target_) return E_POINTER;
    HRESULT hr = render_target_->BindDC(hdc, &rect);
    if (FAILED(hr)) return hr;
    render_target_->BeginDraw();
    if (per_pixel_alpha_) {
        render_target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    const SkinStyle* skin = ctx.skin;
    SkinPainter* painter = ctx.painter;
    auto* cfg = ctx.layout_cfg;
    float corner = cfg ? (float)cfg->round_corner : 4.0f;
    float margin = cfg ? (float)cfg->margin_x : 12.0f;

    if (ctx.theme) {
        bg_brush_->SetColor(c2d(ctx.theme->background));
        text_brush_->SetColor(c2d(ctx.theme->text));
        comment_brush_->SetColor(c2d(ctx.theme->comment_text));
        highlight_brush_->SetColor(c2d(ctx.theme->hilited_back));
        highlight_text_brush_->SetColor(c2d(ctx.theme->hilited_text));
        preedit_brush_->SetColor(c2d(ctx.theme->preedit_text));
        preedit_separator_brush_->SetColor(c2d(ctx.theme->preedit_separator));
        Color cursor_color = ctx.theme->preedit_cursor;
        if (!ctx.high_contrast && ctx.preedit_cursor_in_focus && !ctx.preedit_cursor_emphasized) {
            cursor_color = ctx.preedit_cursor_idle;
        }
        preedit_cursor_brush_->SetColor(c2d(cursor_color));
        label_brush_->SetColor(c2d(ctx.theme->label_text));
        nav_brush_->SetColor(c2d(ctx.theme->prev_page));
        border_brush_->SetColor(c2d(ctx.theme->border));
        D2D1::ColorF hover_col((ctx.theme->background.r + ctx.theme->hilited_back.r) / 2.0f / 255.0f,
                                (ctx.theme->background.g + ctx.theme->hilited_back.g) / 2.0f / 255.0f,
                                (ctx.theme->background.b + ctx.theme->hilited_back.b) / 2.0f / 255.0f, 1.0f);
        hover_brush_->SetColor(hover_col);
        highlight_label_brush_->SetColor(c2d(ctx.theme->hilited_text));
        highlight_comment_brush_->SetColor(c2d(ctx.theme->hilited_text));
    }
    if (skin) {
        const auto set = [](ID2D1SolidColorBrush* brush, const std::optional<Color>& color) {
            if (color) brush->SetColor(c2d(*color));
        };
        set(preedit_separator_brush_, skin->preedit_separator);
        set(highlight_label_brush_, skin->highlight_label);
        set(highlight_comment_brush_, skin->highlight_comment);
        set(hover_brush_, skin->hover_background);
        if (per_pixel_alpha_) {  // the fills keep the skin's alpha
            set(bg_brush_, skin->background);
            set(border_brush_, skin->border);
            set(highlight_brush_, skin->highlight_background);
        }
    }

    // The box, which is the bound rectangle (never the render target's size).
    const D2D1_SIZE_F sz = D2D1::SizeF(static_cast<float>(rect.right - rect.left),
                                       static_cast<float>(rect.bottom - rect.top));
    const float box_radius = cfg ? (float)cfg->round_corner_ex : 0.0f;
    const bool glass = ctx.theme && ctx.theme->glass_style;
    if (glass) {
        draw_glass_box(ctx, sz);
    } else if (per_pixel_alpha_) {
        render_target_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        const SIZE box = {rect.right - rect.left, rect.bottom - rect.top};
        // A skin with "glass": the backdrop shows through its background colour (the tint).
        if (ctx.translucent) bg_brush_->SetColor(c2d(ctx.backdrop_tint));
        const float radius = ctx.translucent ? ctx.glass_corner : box_radius;
        if (!painter || !painter->draw_background(render_target_, box,
                                                  cfg ? cfg->round_corner_ex : 0, ctx.scale)) {
            const D2D1_ROUNDED_RECT shape = {D2D1::RectF(0, 0, sz.width, sz.height),
                                             radius, radius};
            render_target_->FillRoundedRectangle(shape, bg_brush_);
        }
    } else {
        render_target_->FillRectangle(D2D1::RectF(0,0,sz.width,sz.height), bg_brush_);
    }

    auto draw_preedit_separator = [&]() {
        if (ctx.preedit.empty() || ctx.preedit_rect.right <= ctx.preedit_rect.left ||
            !preedit_brush_)
            return;
        float sep_y = (float)ctx.preedit_rect.bottom + (cfg ? (float)cfg->spacing/3 : 5.0f);
        preedit_brush_->SetColor(ctx.high_contrast ? c2d(ctx.theme->border)
                                 : glass                 ? c2d(ctx.theme->glass.divider)
                                 : skin && skin->divider ? c2d(*skin->divider)
                                                         : separator_color(ctx.theme));
        render_target_->DrawLine({margin + 2.0f, sep_y}, {sz.width - margin - 2.0f, sep_y},
                                 preedit_brush_, 1.0f);
        if (ctx.theme) {
            preedit_brush_->SetColor(c2d(ctx.theme->preedit_text));
        }
    };

    auto draw_border = [&]() {
        if (glass) {
            draw_glass_edge(ctx, sz);
            return;
        }
        if (ctx.theme && cfg && cfg->border_width > 0 && border_brush_) {
            float bw = (float)cfg->border_width;
            float inset = bw / 2.0f;
            // With a skin the outer edge of the border is the box's rounded shape.
            const float radius = per_pixel_alpha_ || ctx.true_corner
                                     ? (std::max)(0.0f, box_radius - inset)
                                     : box_radius;
            D2D1_ROUNDED_RECT rr = {
                D2D1::RectF(inset, inset, sz.width - inset, sz.height - inset),
                radius,
                radius,
            };
            render_target_->DrawRoundedRectangle(rr, border_brush_, bw);
        }
    };

    auto draw_preedit_icon = [&]() {
        if (painter && ctx.preedit_icon_rect.right > ctx.preedit_icon_rect.left) {
            painter->draw_preedit_icon(render_target_, ctx.preedit_icon_rect);
        }
    };

    if (!ctx.rects || ctx.rects->empty()) {
        // No candidates — show preedit if available, otherwise placeholder
        if (ctx.mixed) {
            draw_mixed(ctx);
        } else if (!ctx.preedit.empty() && ctx.preedit_rect.right > ctx.preedit_rect.left) {
            draw_preedit(ctx);
            draw_preedit_icon();
        } else {
            if (skin && skin->placeholder_text) {
                preedit_brush_->SetColor(c2d(*skin->placeholder_text));
            }
            render_target_->DrawText(L"知意输入法", 5, fmt_left_, D2D1::RectF(0,0,sz.width,sz.height), preedit_brush_);
            if (ctx.theme) preedit_brush_->SetColor(c2d(ctx.theme->preedit_text));
        }
        draw_preedit_separator();
        draw_border();
        return render_target_->EndDraw();
    }

    if (ctx.mixed) draw_mixed(ctx);

    // Preedit
    if (!ctx.preedit.empty() && ctx.preedit_rect.right > ctx.preedit_rect.left) {
        draw_preedit(ctx);
        draw_preedit_icon();
        draw_preedit_separator();
    }

    // Candidates. The glass look greys them in a colour of its own (aux code matching nothing).
    ID2D1SolidColorBrush* greyed_brush = nullptr;
    if (glass && ctx.candidates_greyed) {
        render_target_->CreateSolidColorBrush(c2d(ctx.theme->glass.greyed), &greyed_brush);
    }
    struct BrushRelease {
        ID2D1SolidColorBrush* brush;
        ~BrushRelease() { if (brush) brush->Release(); }
    } greyed_release{greyed_brush};
    if (glass && ctx.candidates_greyed && !greyed_brush) greyed_brush = comment_brush_;
    for (const auto& cr : *ctx.rects) {
        int i = cr.index;
        bool hl = (i == ctx.highlighted);
        bool hv = ctx.hovered_target == CandidateHoverTarget::Candidate &&
                  i == ctx.hovered_candidate_index;
        D2D1_RECT_F hr = {(float)cr.highlight_rect.left, (float)cr.highlight_rect.top,
                          (float)cr.highlight_rect.right, (float)cr.highlight_rect.bottom};
        const bool recommended = cr.recommended && cr.mark_rect.right > cr.mark_rect.left;
        const D2D1_ROUNDED_RECT rr = {hr, corner, corner};
        // A skin's highlight picture is the selection, recommended or not; the recommendation then
        // shows as the light wash and the colored star on it. Without a picture a recommended
        // selection is the gradient itself.
        const bool highlight_picture =
            hl && painter && painter->draw_highlight(render_target_, cr.highlight_rect, ctx.scale);
        const bool gradient_highlight = hl && !highlight_picture;
        if (hl && !recommended && !highlight_picture) {
            render_target_->FillRoundedRectangle(rr, highlight_brush_);
        } else if (hv && !hl && !(glass && recommended)) {
            // The glass look never stacks the hover tint on the recommendation's wash: the two
            // together took the labels below 4.5:1 over the worst backdrop (NOTES §1).
            render_target_->FillRoundedRectangle(
                rr, glass ? scratch(ctx.theme->glass.hover) : hover_brush_);
        }
        if (recommended) {
            draw_recommend_wash(rr, cr.mark_rect, ctx.sparkle_t, gradient_highlight,
                                glass      ? ctx.theme->glass.wash_opacity
                                : ctx.theme ? recommend_wash_opacity(ctx.theme->background)
                                            : 0.13f,
                                skin, glass ? &ctx.theme->glass : nullptr);
        }
        // The glass look's label, annotation and translation on the pill: the secondary colour.
        ID2D1SolidColorBrush* on_pill = highlight_comment_brush_;
        if (glass && hl) {
            on_pill = scratch(ctx.theme->glass.on_highlight_secondary);
        }
        // Label
        const std::wstring label = cr.label.empty() ? candidate_label(i) : cr.label;
        D2D1_RECT_F lr = {(float)cr.label_rect.left, (float)cr.label_rect.top,
                          (float)cr.label_rect.right, (float)cr.label_rect.bottom};
        if (cr.label_hidden) {
            // Issue #69: a row of the expanded panel other than the highlight's.
        } else if (glass) {
            draw_on_baseline(label, fmt_label_, label_baseline_, cr.label_rect,
                             hl ? static_cast<ID2D1Brush*>(on_pill) : label_brush_);
        } else {
            render_target_->DrawText(label.c_str(), (UINT32)label.length(), fmt_right_, lr,
                                     hl ? highlight_label_brush_ : label_brush_);
        }
        // Text
        auto wt = dec(cr.text);
        D2D1_RECT_F tr = {(float)cr.text_rect.left, (float)cr.text_rect.top,
                          (float)cr.text_rect.right, (float)cr.text_rect.bottom};
        ID2D1SolidColorBrush* text_brush =
            hl ? highlight_text_brush_
               : !ctx.candidates_greyed ? text_brush_
               : glass ? greyed_brush : comment_brush_;
        // Emoji candidates in colour.
        render_target_->DrawText(wt.c_str(), (UINT32)wt.length(), fmt_left_, tr, text_brush,
                                 D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        if (!cr.comment.empty()) {
            auto wc = dec(cr.comment);
            D2D1_RECT_F comment_rect = {
                (float)cr.comment_rect.left, (float)cr.comment_rect.top,
                (float)cr.comment_rect.right, (float)cr.comment_rect.bottom,
            };
            if (glass) {
                draw_on_baseline(wc, fmt_annotation_, annotation_baseline_, cr.comment_rect,
                                 hl ? static_cast<ID2D1Brush*>(on_pill) : comment_brush_);
            } else {
                auto* brush =
                    hl ? highlight_comment_brush_ : (hv ? text_brush_ : comment_brush_);
                render_target_->DrawText(wc.c_str(), (UINT32)wc.length(), fmt_left_,
                                         comment_rect, brush);
            }
        }
        if (!cr.gloss.empty() && fmt_gloss_) {
            ID2D1SolidColorBrush* brush = hl ? on_pill : comment_brush_;
            if (glass && !hl) brush = scratch(ctx.theme->glass.gloss);
            for (const auto& [line, line_rect] : gloss_lines(cr)) {
                auto wg = dec(line);
                D2D1_RECT_F gloss_rect = {
                    (float)line_rect.left, (float)line_rect.top,
                    (float)line_rect.right, (float)line_rect.bottom,
                };
                render_target_->DrawText(wg.c_str(), (UINT32)wg.length(), fmt_gloss_, gloss_rect,
                                         brush);
            }
        }
        if (recommended) {
            draw_sparkle(cr.mark_rect, ctx.sparkle_t, gradient_highlight, skin,
                         glass ? &ctx.theme->glass : nullptr);
        }
    }

    // Page nav (always visible, grayed when disabled)
    if (glass && ctx.page_total > 1) {
        if (ctx.nav_separator_x > 0) {
            const float x = static_cast<float>(ctx.nav_separator_x) + 0.5f;
            const float inset = 4.0f * ctx.scale;
            render_target_->DrawLine(
                {x, static_cast<float>(ctx.prev_button_rect.top) + inset},
                {x, static_cast<float>(ctx.prev_button_rect.bottom) - inset},
                scratch(ctx.theme->glass.divider), 1.0f);
        }
        const bool pe = ctx.page_current > 1, ne = ctx.page_current < ctx.page_total;
        draw_glass_page_button(ctx, ctx.prev_button_rect, false, pe,
                               pe && ctx.hovered_target == CandidateHoverTarget::PreviousPage);
        draw_glass_page_button(ctx, ctx.next_button_rect, true, ne,
                               ne && ctx.hovered_target == CandidateHoverTarget::NextPage);
    } else if (ctx.page_total > 1 && fmt_small_) {
        float nc = corner > 2 ? corner-1 : 1;
        bool pe = (ctx.page_current > 1), ne = (ctx.page_current < ctx.page_total);
        // <
        {
            D2D1_RECT_F pr = {(float)ctx.prev_button_rect.left, (float)ctx.prev_button_rect.top,
                              (float)ctx.prev_button_rect.right, (float)ctx.prev_button_rect.bottom};
            bool h = pe && ctx.hovered_target == CandidateHoverTarget::PreviousPage;
            if (h) { D2D1_ROUNDED_RECT rr = {pr, nc, nc}; render_target_->FillRoundedRectangle(rr, highlight_brush_); }
            auto* b = h ? highlight_text_brush_ : (pe ? nav_brush_ : preedit_brush_);
            render_target_->DrawText(L"<", 1, fmt_small_, pr, b);
        }
        // >
        {
            D2D1_RECT_F nr = {(float)ctx.next_button_rect.left, (float)ctx.next_button_rect.top,
                              (float)ctx.next_button_rect.right, (float)ctx.next_button_rect.bottom};
            bool h = ne && ctx.hovered_target == CandidateHoverTarget::NextPage;
            if (h) { D2D1_ROUNDED_RECT rr = {nr, nc, nc}; render_target_->FillRoundedRectangle(rr, highlight_brush_); }
            auto* b = h ? highlight_text_brush_ : (ne ? nav_brush_ : preedit_brush_);
            render_target_->DrawText(L">", 1, fmt_small_, nr, b);
        }
    }

    draw_expanded_panel_parts(ctx);
    draw_border();

    return render_target_->EndDraw();
}

void D2DRenderer::draw_expanded_panel_parts(const RenderContext& ctx) {
    const bool glass = ctx.theme && ctx.theme->glass_style;
    // Issue #69: the scroll bar, a thin rounded thumb over a fainter track in the text colour.
    const RECT& track = ctx.scrollbar_track_rect;
    const RECT& thumb = ctx.scrollbar_thumb_rect;
    if (ctx.theme && track.right > track.left && track.bottom > track.top) {
        const float radius = (track.right - track.left) / 2.0f;
        Color color = ctx.theme->text;
        // High contrast: no faint track, the thumb in the full text colour.
        if (!ctx.scrollbar_solid) {
            color.a = 26;
            render_target_->FillRoundedRectangle(
                {D2D1::RectF((float)track.left, (float)track.top, (float)track.right,
                             (float)track.bottom), radius, radius},
                scratch(color));
        }
        if (thumb.bottom > thumb.top) {
            color.a = ctx.scrollbar_solid ? 255 : 102;
            render_target_->FillRoundedRectangle(
                {D2D1::RectF((float)thumb.left, (float)thumb.top, (float)thumb.right,
                             (float)thumb.bottom), radius, radius},
                scratch(color));
        }
    }
    // The open / close button: a chevron down (opens) or up (closes), like the page arrows.
    const RECT& button = ctx.expand_button_rect;
    if (!ctx.theme || button.right <= button.left) return;
    const D2D1_RECT_F area = D2D1::RectF((float)button.left, (float)button.top,
                                         (float)button.right, (float)button.bottom);
    if (ctx.hovered_target == CandidateHoverTarget::ExpandButton) {
        const float corner = 4.0f * ctx.scale;
        render_target_->FillRoundedRectangle({area, corner, corner},
                                             glass ? scratch(ctx.theme->glass.hover)
                                                   : static_cast<ID2D1Brush*>(hover_brush_));
    }
    ID2D1PathGeometry* path = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (FAILED(d2d_factory_->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) {
        if (path) path->Release();
        return;
    }
    // In a 10 x 10 DIP box: M1.6 3.3 5 6.7 8.4 3.3, upside down when open.
    const float s = ctx.scale;
    const float left = (area.left + area.right) / 2.0f - 5.0f * s;
    const float top = (area.top + area.bottom) / 2.0f - 5.0f * s;
    const bool up = ctx.expand_button_open;
    const auto at = [&](float x, float y) {
        return D2D1::Point2F(left + x * s, top + (up ? 10.0f - y : y) * s);
    };
    sink->BeginFigure(at(1.6f, 3.3f), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddLine(at(5.0f, 6.7f));
    sink->AddLine(at(8.4f, 3.3f));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    sink->Release();
    render_target_->DrawGeometry(path, glass ? scratch(ctx.theme->glass.nav) : nav_brush_,
                                 1.7f * s, round_stroke_);
    path->Release();
}

ID2D1LinearGradientBrush* D2DRenderer::make_recommend_gradient(const D2D1_RECT_F& area,
                                                             const Color& from, const Color& to,
                                                             float opacity) {
    const D2D1_GRADIENT_STOP stops[] = {{0.0f, c2d(from)}, {1.0f, c2d(to)}};
    ID2D1GradientStopCollection* collection = nullptr;
    if (FAILED(render_target_->CreateGradientStopCollection(stops, 2, &collection))) {
        return nullptr;
    }
    ID2D1LinearGradientBrush* brush = nullptr;
    render_target_->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(area.left, area.bottom),
                                            D2D1::Point2F(area.right, area.top)),
        D2D1::BrushProperties(opacity), collection, &brush);
    collection->Release();
    return brush;
}

void D2DRenderer::draw_recommend_wash(const D2D1_ROUNDED_RECT& box, const RECT& mark, float t,
                                      bool highlighted, float wash_opacity,
                                      const SkinStyle* skin, const GlassColors* glass) {
    const Color start = glass ? glass->recommend_from : recommend_color(skin, false, highlighted);
    const Color end = glass ? glass->recommend_to : recommend_color(skin, true, highlighted);
    // Highlighted: the highlight itself turns blue-to-purple. Otherwise a light wash.
    if (ID2D1LinearGradientBrush* wash = make_recommend_gradient(
            box.rect, start, end, highlighted ? 1.0f : wash_opacity)) {
        render_target_->FillRoundedRectangle(box, wash);
        wash->Release();
    }
    // A soft glow behind the star, inside the candidate box.
    const SparkleStar star = sparkle_star(mark, t);
    Color glow = highlighted ? Color{255, 255, 255, 255} : recommend_color(skin, true, false);
    float glow_alpha = highlighted ? 0.30f : 0.32f;
    if (glass) {
        glow = highlighted ? glass->glow_selected : glass->glow;
        glow_alpha = glow.a / 255.0f;
        if (glow.a == 0) return;
    }
    const D2D1_GRADIENT_STOP stops[] = {
        {0.0f, D2D1::ColorF(glow.r / 255.0f, glow.g / 255.0f, glow.b / 255.0f, glow_alpha)},
        {1.0f, D2D1::ColorF(glow.r / 255.0f, glow.g / 255.0f, glow.b / 255.0f, 0.0f)},
    };
    ID2D1GradientStopCollection* collection = nullptr;
    if (FAILED(render_target_->CreateGradientStopCollection(stops, 2, &collection))) return;
    ID2D1RadialGradientBrush* brush = nullptr;
    const float radius = (box.rect.bottom - box.rect.top) * 0.85f;
    render_target_->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(D2D1::Point2F(star.cx, star.cy), D2D1::Point2F(),
                                            radius, radius),
        collection, &brush);
    collection->Release();
    if (brush) {
        render_target_->FillRoundedRectangle(box, brush);
        brush->Release();
    }
}

void D2DRenderer::draw_sparkle(const RECT& mark, float t, bool highlighted,
                               const SkinStyle* skin, const GlassColors* glass) {
    const SparkleStar star = sparkle_star(mark, t);
    if (star.r < 0.5f) return;
    ID2D1PathGeometry* path = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(d2d_factory_->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
        const auto c = sparkle_curve(star);
        sink->BeginFigure(D2D1::Point2F(c[0].x, c[0].y), D2D1_FIGURE_BEGIN_FILLED);
        for (size_t i = 1; i + 2 < c.size(); i += 3) {
            sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(c[i].x, c[i].y),
                                                D2D1::Point2F(c[i + 1].x, c[i + 1].y),
                                                D2D1::Point2F(c[i + 2].x, c[i + 2].y)));
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        // White on the gradient highlight; blue-to-purple elsewhere.
        const D2D1_RECT_F area = {star.cx - star.r, star.cy - star.r, star.cx + star.r,
                                  star.cy + star.r};
        ID2D1Brush* brush = nullptr;
        if (glass) {
            // Light glass: sg-d, white on the pill; dark glass: sg-c, sg-b on the pill.
            brush = make_recommend_gradient(
                area, highlighted ? glass->star_selected_from : glass->star_from,
                highlighted ? glass->star_selected_to : glass->star_to, 1.0f);
        } else if (highlighted) {
            ID2D1SolidColorBrush* white = nullptr;
            render_target_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f), &white);
            brush = white;
        } else {
            brush = make_recommend_gradient(area, recommend_color(skin, false, false),
                                            recommend_color(skin, true, false), 1.0f);
        }
        if (brush) {
            render_target_->FillGeometry(path, brush);
            brush->Release();
        }
    }
    if (sink) sink->Release();
    if (path) path->Release();
}

ID2D1SolidColorBrush* D2DRenderer::scratch(const Color& color) {
    scratch_->SetColor(c2d(color));
    return scratch_;
}

void D2DRenderer::draw_on_baseline(const std::wstring& text, IDWriteTextFormat* format,
                                   float baseline, const RECT& row, ID2D1Brush* brush) {
    // fmt_left_ centres its line in the row: the candidates' baseline is there.
    const float row_height = static_cast<float>(row.bottom - row.top);
    const float main_baseline =
        static_cast<float>(row.top) + (row_height - main_line_height_) / 2.0f + main_baseline_;
    const float top = main_baseline - baseline;
    render_target_->DrawText(text.c_str(), static_cast<UINT32>(text.length()), format,
                             D2D1::RectF(static_cast<float>(row.left), top,
                                         static_cast<float>(row.right) + row_height, top + row_height),
                             brush);
}

void D2DRenderer::draw_glass_box(const RenderContext& ctx, const D2D1_SIZE_F& size) {
    const GlassColors& g = ctx.theme->glass;
    if (per_pixel_alpha_) render_target_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    // Over the backdrop the tint; else the opaque box (in high contrast: the system's window).
    const Color fill = ctx.translucent ? ctx.backdrop_tint : ctx.theme->background;
    const float radius = ctx.glass_corner;
    const D2D1_RECT_F box = D2D1::RectF(0, 0, size.width, size.height);
    if (radius > 0) {
        render_target_->FillRoundedRectangle({box, radius, radius}, scratch(fill));
    } else {
        render_target_->FillRectangle(box, scratch(fill));
    }
    // The inner highlight along the top (NOTES §1), inside the corners.
    if (g.rim.a > 0 && !ctx.high_contrast) {
        const float inset = (std::max)(radius, 1.0f);
        render_target_->DrawLine({inset, 1.5f}, {size.width - inset, 1.5f}, scratch(g.rim), 1.0f);
    }
}

void D2DRenderer::draw_glass_edge(const RenderContext& ctx, const D2D1_SIZE_F& size) {
    // Where DWM draws no border (Windows 10, high contrast, previews): 1 px of the edge colour.
    if (!ctx.draw_edge) return;
    const GlassColors& g = ctx.theme->glass;
    const Color edge = ctx.high_contrast ? ctx.theme->border
                       : ctx.translucent ? g.edge
                                         : g.edge_opaque;
    const float radius = (std::max)(0.0f, ctx.glass_corner - 0.5f);
    const D2D1_RECT_F box = D2D1::RectF(0.5f, 0.5f, size.width - 0.5f, size.height - 0.5f);
    render_target_->DrawRoundedRectangle({box, radius, radius}, scratch(edge), 1.0f);
}

void D2DRenderer::draw_glass_page_button(const RenderContext& ctx, const RECT& button, bool next,
                                         bool enabled, bool hovered) {
    if (button.right <= button.left) return;
    const GlassColors& g = ctx.theme->glass;
    const D2D1_RECT_F area = D2D1::RectF(static_cast<float>(button.left),
                                         static_cast<float>(button.top),
                                         static_cast<float>(button.right),
                                         static_cast<float>(button.bottom));
    if (hovered) {
        const float corner = 4.0f * ctx.scale;
        render_target_->FillRoundedRectangle({area, corner, corner}, scratch(g.hover));
    }
    // A chevron in a 10 x 10 DIP box: M6.4 1.6 3 5 6.4 8.4 (mirrored for "next"), 1.7 wide.
    ID2D1PathGeometry* path = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (FAILED(d2d_factory_->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) {
        if (path) path->Release();
        return;
    }
    const float s = ctx.scale;
    const float left = (area.left + area.right) / 2.0f - 5.0f * s;
    const float top = (area.top + area.bottom) / 2.0f - 5.0f * s;
    const auto at = [&](float x, float y) {
        return D2D1::Point2F(left + (next ? 10.0f - x : x) * s, top + y * s);
    };
    sink->BeginFigure(at(6.4f, 1.6f), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddLine(at(3.0f, 5.0f));
    sink->AddLine(at(6.4f, 8.4f));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    sink->Release();
    render_target_->DrawGeometry(path, scratch(enabled ? g.nav : g.nav_disabled), 1.7f * s,
                                 round_stroke_);
    path->Release();
}

} // namespace cxxime
