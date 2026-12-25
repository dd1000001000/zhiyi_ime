// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/skin_render.h>

#include <algorithm>
#include <cmath>
#include <optional>

#include <cxxime/candidate_window.h>
#include <cxxime/config_skin.h>
#include <cxxime/window_position.h>

#include "skin_layers.h"

namespace cxxime {
namespace {

bool fail(std::string* error, const char* message) {
    if (error) *error = message;
    return false;
}

// The window's pixels with the alpha the screen would give them.
SkinBitmap render_box(CandidateWindow& window, const SIZE& size) {
    skin::Surface surface;
    if (!surface.reset(size.cx, size.cy)) return {};
    window.paint_offscreen(surface.dc(), RECT{0, 0, size.cx, size.cy});
    SkinBitmap box = surface.to_bitmap();
    if (window.uses_per_pixel_alpha()) {
        if (!window.draws_with_d2d()) skin::make_opaque(&box, window.box_corner_radius());
        return box;
    }
    // Opaque: what the window region cuts off is clear.
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    // In the window's own DPI awareness, or a program without it gets the region scaled.
    const DPI_AWARENESS_CONTEXT previous =
        SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(window.native_handle()));
    const bool shaped = region && GetWindowRgn(window.native_handle(), region) != ERROR;
    if (previous) SetThreadDpiAwarenessContext(previous);
    for (int y = 0; y < box.height; ++y) {
        for (int x = 0; x < box.width; ++x) {
            std::uint8_t* pixel = box.pixel(x, y);
            if (!shaped || PtInRegion(region, x, y)) {
                pixel[3] = 255;
            } else {
                std::fill(pixel, pixel + 4, static_cast<std::uint8_t>(0));
            }
        }
    }
    if (region) DeleteObject(region);
    return box;
}

}  // namespace

bool render_skin_preview(const Config& config, std::shared_ptr<const SkinPackage> skin,
                         const SkinPreviewState& state, SkinPreview* preview,
                         std::string* error) {
    if (!preview) return false;
    *preview = SkinPreview{};
    if (state.dpi < 48 || state.dpi > 960 || state.monitor.cx <= 0 || state.monitor.cy <= 0) {
        return fail(error, "invalid DPI or monitor size");
    }
    Config applied = config;
    applied.layout = state.layout;
    applied.skin_package.reset();
    applied.unskinned_config.reset();
    if (skin) {
        applied.theme = skin->base == "moon_dark" ? "moon_dark" : "moon_light";
        apply_skin_to_config(&applied, skin);
    }

    CandidateWindow window;
    window.set_offscreen(state.dpi, state.monitor.cx, state.high_contrast);
    window.set_skin_painter(make_skin_painter());
    window.set_layout(state.layout);
    if (!window.create(nullptr, applied)) return fail(error, "cannot create the window");
    window.set_letter_labels(state.letter_labels);
    window.set_page_info(state.page_current, state.page_total);
    const std::size_t cursor = (std::min)(state.preedit_cursor, state.preedit.size());
    if (state.converted_prefix > 0 || state.syllable_boundaries) {
        window.set_preedit(state.preedit, cursor, state.converted_prefix, state.converted_prefix,
                           state.preedit.size(), state.syllable_boundaries);
    } else {
        window.set_preedit(state.preedit, cursor);
    }
    window.set_hovered_candidate(state.hovered);
    window.set_mixed(state.mixed, state.mixed_texts);
    window.set_expanded(state.expanded);
    window.update(state.page);
    const SIZE size = window.layout_size();
    preview->box = render_box(window, size);
    if (preview->box.empty()) return fail(error, "cannot draw the window");
    preview->layered = window.uses_per_pixel_alpha();
    preview->font = applied.font_name;

    const float scale = state.dpi / 96.0f;
    const auto pixels = [scale](int dips) {
        return static_cast<int>(std::lround(dips * scale));
    };
    const RECT monitor = {0, 0, state.monitor.cx, state.monitor.cy};
    const int caret_x = state.monitor.cx / 3;
    const int caret_y = state.above_caret ? state.monitor.cy - pixels(30) : state.monitor.cy / 3;
    const RECT caret = {caret_x, caret_y, caret_x + (std::max)(1, pixels(1)),
                        caret_y + pixels(20)};
    const CandidateWindowPlacement place = calculate_candidate_window_position(
        caret, size.cx, size.cy, kCandidateCaretGapPx, monitor, CandidatePlacementSide::Unset);
    const RECT box = {place.position.x, place.position.y, place.position.x + size.cx,
                      place.position.y + size.cy};
    preview->monitor_rect = monitor;
    preview->caret_rect = caret;
    preview->box_rect = box;
    preview->above_caret = place.side == CandidatePlacementSide::Above;

    // The skin shows pictures around the box only with Direct2D and outside high contrast.
    const SkinCandidate* look =
        skin && !state.high_contrast && window.draws_with_d2d() ? &skin->candidate(state.layout)
                                                                : nullptr;
    std::vector<SkinDecorationPlacement> placements;
    RECT below = {}, above = {};
    if (look) {
        placements = place_skin_decorations(look->decorations, box, scale, preview->above_caret,
                                            &caret, monitor);
        below = skin::layer_bounds(*look, placements, SkinDecorationLayer::kBack, box, scale,
                                   monitor);
        above = skin::layer_bounds(*look, placements, SkinDecorationLayer::kTop, box, scale,
                                   monitor);
        if (look->shadow) preview->shadow_rect = skin_shadow_rect(*look->shadow, box, scale);
        for (const SkinDecorationPlacement& placement : placements) {
            const SkinDecoration& decoration = look->decorations[placement.index];
            preview->decorations.push_back({decoration.id,
                                            decoration.layer == SkinDecorationLayer::kBack,
                                            placement.rect, placement.visible,
                                            placement.reason});
        }
    }
    RECT bounds = box;
    for (const RECT* layer : {&below, &above}) {
        if (!IsRectEmpty(layer)) {
            const RECT before = bounds;
            UnionRect(&bounds, &before, layer);
        }
    }
    preview->window_rect = bounds;
    preview->window = make_skin_bitmap(bounds.right - bounds.left, bounds.bottom - bounds.top);
    if (preview->window.empty()) return fail(error, "cannot compose the picture");
    skin::ScaledImages cache;
    const auto add_layer = [&](const RECT& area, SkinDecorationLayer layer) {
        if (!look || IsRectEmpty(&area)) return;
        composite_skin_bitmap(&preview->window,
                              skin::compose_layer(*look, placements, layer, area, box,
                                                  window.box_corner_radius(), scale, &cache),
                              area.left - bounds.left, area.top - bounds.top);
    };
    add_layer(below, SkinDecorationLayer::kBack);
    composite_skin_bitmap(&preview->window, preview->box, box.left - bounds.left,
                          box.top - bounds.top);
    add_layer(above, SkinDecorationLayer::kTop);
    return true;
}

}  // namespace cxxime
