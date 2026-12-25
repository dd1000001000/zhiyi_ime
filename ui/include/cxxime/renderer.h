// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_RENDERER_H_
#define CXXIME_RENDERER_H_

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include <cxxime/render_context.h>

namespace cxxime {

class D2DRenderer {
public:
    // per_pixel_alpha: for a premultiplied surface (a layered window): the box is drawn with
    // its own alpha and rounded corners, and text is grayscale.
    bool initialize(const Theme& theme, UINT dpi, bool per_pixel_alpha = false);
    void finalize();
    // Draws into the window's paint DC. A failure means nothing was drawn;
    // D2DERR_RECREATE_TARGET asks for a new renderer.
    HRESULT render(HDC hdc, const RECT& rect, const RenderContext& ctx);

private:
    void draw_preedit(const RenderContext& ctx);
    void draw_mixed(const RenderContext& ctx);
    // Laya recommendation: the gradient wash under the candidate, and the star over it.
    // `glass`: the glass look's colours (else the old ones, or the skin's).
    void draw_recommend_wash(const D2D1_ROUNDED_RECT& box, const RECT& mark, float t,
                             bool highlighted, float wash_opacity, const SkinStyle* skin,
                             const GlassColors* glass = nullptr);
    void draw_sparkle(const RECT& mark, float t, bool highlighted, const SkinStyle* skin,
                      const GlassColors* glass = nullptr);
    // Blue-to-purple from the bottom-left to the top-right of `area`.
    ID2D1LinearGradientBrush* make_recommend_gradient(const D2D1_RECT_F& area, const Color& from,
                                                      const Color& to, float opacity);
    // The glass look (User 2026-12-09, dev/candidate_glass/NOTES.md): the box, its edge and the
    // vector page arrows; `scratch_` takes the colour of each.
    void draw_glass_box(const RenderContext& ctx, const D2D1_SIZE_F& size);
    void draw_glass_edge(const RenderContext& ctx, const D2D1_SIZE_F& size);
    void draw_glass_page_button(const RenderContext& ctx, const RECT& button, bool next,
                                bool enabled, bool hovered);
    // Issue #69: the expanded panel's scroll bar and open / close button (when the context has
    // them); its cells are candidate rects like any other.
    void draw_expanded_panel_parts(const RenderContext& ctx);
    // A smaller font's text on the baseline of candidate text centred in `row`.
    void draw_on_baseline(const std::wstring& text, IDWriteTextFormat* format, float baseline,
                          const RECT& row, ID2D1Brush* brush);
    ID2D1SolidColorBrush* scratch(const Color& color);

    bool per_pixel_alpha_ = false;
    ID2D1Factory* d2d_factory_ = nullptr;
    ID2D1DCRenderTarget* render_target_ = nullptr;
    ID2D1SolidColorBrush* text_brush_ = nullptr;
    ID2D1SolidColorBrush* comment_brush_ = nullptr;
    ID2D1SolidColorBrush* bg_brush_ = nullptr;
    ID2D1SolidColorBrush* highlight_brush_ = nullptr;
    ID2D1SolidColorBrush* highlight_text_brush_ = nullptr;
    ID2D1SolidColorBrush* hover_brush_ = nullptr;
    ID2D1SolidColorBrush* preedit_brush_ = nullptr;
    ID2D1SolidColorBrush* preedit_separator_brush_ = nullptr;
    ID2D1SolidColorBrush* preedit_cursor_brush_ = nullptr;
    ID2D1SolidColorBrush* label_brush_ = nullptr;
    ID2D1SolidColorBrush* nav_brush_ = nullptr;
    ID2D1SolidColorBrush* border_brush_ = nullptr;
    ID2D1SolidColorBrush* highlight_label_brush_ = nullptr;
    ID2D1SolidColorBrush* highlight_comment_brush_ = nullptr;
    IDWriteFactory* dwrite_factory_ = nullptr;
    IDWriteTextFormat* fmt_left_ = nullptr;
    IDWriteTextFormat* fmt_right_ = nullptr;
    IDWriteTextFormat* fmt_preedit_ = nullptr;
    IDWriteTextFormat* fmt_small_ = nullptr;
    IDWriteTextFormat* fmt_gloss_ = nullptr;      // learning mode translations, cut with "…"
    IDWriteInlineObject* gloss_ellipsis_ = nullptr;
    // The glass look's labels and annotations (80% and 74%, top-aligned), the baselines of the
    // three sizes and the candidate line's height (DIPs = pixels here).
    IDWriteTextFormat* fmt_label_ = nullptr;
    IDWriteTextFormat* fmt_annotation_ = nullptr;
    float main_line_height_ = 0, main_baseline_ = 0, label_baseline_ = 0,
          annotation_baseline_ = 0;
    ID2D1SolidColorBrush* scratch_ = nullptr;
    ID2D1StrokeStyle* round_stroke_ = nullptr;  // page arrows: round caps and joins
};

} // namespace cxxime
#endif
