// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/config_skin.h>

#include <optional>
#include <utility>

namespace cxxime {
namespace {

// Color schemes hold 0x00BBGGRR (data/themes.json).
SkinColor from_scheme(int value) {
    return {static_cast<std::uint8_t>(value), static_cast<std::uint8_t>(value >> 8),
            static_cast<std::uint8_t>(value >> 16), 255};
}

int to_scheme(const SkinColor& color) { return color.r | (color.g << 8) | (color.b << 16); }

// The skin's color, if given, flattened onto `under`; else the base scheme's value stays.
void put(const std::optional<SkinColor>& color, const SkinColor& under, int* value) {
    if (color) *value = to_scheme(skin_flatten(*color, under));
}

void put(const std::optional<int>& given, int* value) {
    if (given) *value = *given;
}

// Whatever cannot draw images or alpha (the TSF modules, GDI) gets these opaque colors, so a
// translucent color is composited onto what lies under it here.
Config::SchemeColors skin_scheme(const Config::SchemeColors& base, const SkinColors& colors) {
    Config::SchemeColors scheme = base;
    put(colors.background, from_scheme(base.back_color), &scheme.back_color);
    const SkinColor background = from_scheme(scheme.back_color);
    scheme.hilited_back_color = scheme.back_color;
    put(colors.border, background, &scheme.border_color);
    put(colors.text, background, &scheme.candidate_text_color);
    if (colors.text) scheme.text_color = scheme.candidate_text_color;
    put(colors.label, background, &scheme.label_text_color);
    put(colors.comment, background, &scheme.comment_text_color);
    put(colors.preedit_text, background, &scheme.hilited_text_color);
    put(colors.preedit_caret, background, &scheme.preedit_cursor_color);
    put(colors.preedit_active_background, background, &scheme.preedit_active_back_color);
    put(colors.preedit_active_border, background, &scheme.preedit_active_border_color);
    put(colors.highlight_background, background, &scheme.hilited_candidate_back_color);
    put(colors.highlight_text, from_scheme(scheme.hilited_candidate_back_color),
        &scheme.hilited_candidate_text_color);
    put(colors.page_arrow, background, &scheme.prevpage_color);
    put(colors.page_arrow, background, &scheme.nextpage_color);
    return scheme;
}

Config::SchemeColors frozen_scheme(const char* name, int back, int border, int text, int comment,
                                   int label, int preedit_text, int highlight_text,
                                   int highlight_back, int cursor, int active_back,
                                   int active_border, int page) {
    Config::SchemeColors c;
    c.name = name;
    c.back_color = back;
    c.border_color = border;
    c.text_color = text;
    c.candidate_text_color = text;
    c.comment_text_color = comment;
    c.label_text_color = label;
    c.hilited_text_color = preedit_text;
    c.hilited_back_color = back;
    c.hilited_candidate_text_color = highlight_text;
    c.hilited_candidate_back_color = highlight_back;
    c.preedit_cursor_color = cursor;
    c.preedit_active_back_color = active_back;
    c.preedit_active_border_color = active_border;
    c.prevpage_color = page;
    c.nextpage_color = page;
    return c;
}

}  // namespace

const Config::SchemeColors* skin_base_scheme(const std::string& base) {
    // data/themes.json before 2026-12-09 (0x00BBGGRR); the cursor colours were derived from the
    // others (default_preedit_cursor_color). test/ui/candidate_glass_test.cc loads that file and
    // compares.
    static const Config::SchemeColors light = frozen_scheme(
        "\xe6\xb5\x85\xe8\x89\xb2", 16777215, 13418937, 2562065, 7562587, 2562065, 3615007,
        16777215, 2562065, 722693, 15066082, 12499640, 2562065);
    static const Config::SchemeColors dark = frozen_scheme(
        "\xe6\xb7\xb1\xe8\x89\xb2", 2038295, 6115398, 16184563, 12695472, 14143691, 15460325,
        16777215, 9139300, 10061175, 3484710, 4865590, 14143691);
    if (base == "moon_light") return &light;
    if (base == "moon_dark") return &dark;
    return nullptr;
}

void apply_skin_to_config(Config* config, std::shared_ptr<const SkinPackage> skin) {
    if (!config || !skin) return;
    auto unskinned = std::make_shared<Config>(*config);
    unskinned->unskinned_config.reset();
    unskinned->skin_package.reset();
    unskinned->skin_applied = false;
    unskinned->skin_glass = false;

    const SkinCandidate& look = skin->candidate(config->layout);
    const auto current = config->preset_color_schemes.find(config->theme);
    const Config::SchemeColors* base = skin_base_scheme(skin->base);
    if (current != config->preset_color_schemes.end()) {
        // Under the name of the theme in use, so everything that chooses by theme still works.
        // The base is the frozen old theme (skin_base_scheme), whatever themes.json says now.
        current->second = skin_scheme(base ? *base : current->second, look.colors);
    }

    LayoutConfig& layout = config->layout_config;
    const SkinGeometry& geometry = look.geometry;
    put(geometry.corner_radius, &layout.round_corner_ex);
    put(geometry.border_width, &layout.border_width);
    put(geometry.padding_x, &layout.margin_x);
    put(geometry.padding_y, &layout.margin_y);
    put(geometry.preedit_gap, &layout.spacing);
    put(geometry.candidate_gap, &layout.candidate_spacing);
    put(geometry.row_gap, &layout.row_spacing);
    put(geometry.label_gap, &layout.hilite_spacing);
    put(geometry.highlight_padding_x, &layout.hilite_padding_x);
    put(geometry.highlight_padding_y, &layout.hilite_padding_y);
    put(geometry.highlight_corner_radius, &layout.round_corner);
    put(geometry.min_width, &layout.min_width);
    put(geometry.max_width, &layout.max_width);

    if (!look.font.empty()) config->font_name = look.font;
    config->skin_glass = skin->glass;
    config->skin_package = std::move(skin);
    config->skin_applied = true;
    config->unskinned_config = std::move(unskinned);
}

}  // namespace cxxime
