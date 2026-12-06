// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the candidate window needs to draw a user skin beyond the colors, geometry and font the
// configuration already carries. The implementation (cxxime-ui-skin, which has the image codecs)
// is linked only into the programs that show skins. Elsewhere, as in the TSF modules, there is
// none and the window draws as without a skin.
#ifndef CXXIME_SKIN_PAINTER_H_
#define CXXIME_SKIN_PAINTER_H_

#include <memory>
#include <optional>
#include <string>

#include <windows.h>
#include <d2d1.h>

#include <cxxime/render_context.h>

namespace cxxime {

struct Config;

// The selected skin's look for one layout; an empty color keeps what is drawn without a skin.
struct SkinStyle {
    bool layered = false;  // the box needs a per-pixel-alpha window
    // Fills as the skin gives them, with alpha: for a per-pixel-alpha box (an opaque one uses
    // the theme, where they are already flattened).
    std::optional<Color> background, border, highlight_background;
    std::optional<Color> preedit_active_background, preedit_active_border;
    // Colors the theme does not have. Text colors are opaque (already mixed with what is under
    // them), the others keep their alpha.
    std::optional<Color> preedit_separator, highlight_label, highlight_comment, placeholder_text;
    std::optional<Color> hover_background, divider, recommend_start, recommend_end;
    // The preedit icon (DIP); a zero width: none.
    float preedit_icon_width = 0, preedit_icon_height = 0, preedit_icon_gap = 0;
};

// Where the box is, for the windows around it (shadow and decorations). Physical pixels.
struct SkinOverlayState {
    HWND box = nullptr;
    RECT box_rect{};
    float scale = 1.0f;     // DPI / 96
    int corner_radius = 0;  // of the box's visible shape
    bool above_caret = false;
    bool has_caret = false;  // the caret rectangle can be trusted
    RECT caret{};
};

class SkinPainter {
public:
    virtual ~SkinPainter() = default;

    // Takes the skin of `config` for `layout`; false: there is none.
    virtual bool select(const Config& config, const std::string& layout) = 0;
    virtual const SkinStyle& style() const = 0;

    // Around each drawing of the box with images (the crash guard, skin_package.h); `drawn`
    // false: it did not get to the screen's surface.
    virtual void begin_box(float scale) { (void)scale; }
    virtual void end_box(bool drawn) { (void)drawn; }

    // Images, drawn between BeginDraw and EndDraw in physical pixels. False: nothing was drawn
    // and the caller fills the shape as usual.
    virtual bool draw_background(ID2D1RenderTarget* target, const SIZE& box, int corner_radius,
                                 float scale) = 0;
    virtual bool draw_highlight(ID2D1RenderTarget* target, const RECT& rect, float scale) = 0;
    virtual void draw_preedit_icon(ID2D1RenderTarget* target, const RECT& rect) = 0;

    // A per-pixel-alpha box window: draw into the cleared surface of begin_frame (null: failed),
    // then put it on screen at once, at `position` when given.
    virtual HDC begin_frame(const SIZE& size) = 0;
    // After drawing without alpha (GDI): the rounded box shape becomes opaque.
    virtual void make_frame_opaque(int corner_radius) = 0;
    virtual bool present_frame(HWND window, const POINT* position) = 0;

    // The click-through windows behind and above the box.
    virtual void update_overlays(const SkinOverlayState& state) = 0;
    virtual void hide_overlays() = 0;
    virtual void destroy_overlays() = 0;
};

using SkinPainterFactory = std::unique_ptr<SkinPainter> (*)();

// Registered once by a program that links cxxime-ui-skin, before it creates candidate windows.
void set_skin_painter_factory(SkinPainterFactory factory);
// Null without a factory.
std::unique_ptr<SkinPainter> create_skin_painter();

}  // namespace cxxime

#endif  // CXXIME_SKIN_PAINTER_H_
