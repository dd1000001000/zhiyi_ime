// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#ifndef CXXIME_CONFIG_SKIN_H_
#define CXXIME_CONFIG_SKIN_H_

#include <memory>

#include <cxxime/config.h>
#include <cxxime/skin_package.h>

namespace cxxime {

// Puts a skin on an effective configuration (themes already loaded): its colors, flattened to
// opaque ones, replace the scheme of config->theme, its geometry the layout values and its font
// the font, for config->layout. A skin is one look: the colors it does not give come from the
// scheme named by skin->base, and choosing a skin sets config->theme to that base (shared
// skin_selection_patch), so the input box's mode and the skin agree. config->skin_package is
// set, and config->unskinned_config keeps the configuration as it was (for what is not the
// candidate window). The result is for display only: it must never be saved as the user's
// settings.
void apply_skin_to_config(Config* config, std::shared_ptr<const SkinPackage> skin);

// User 2026-12-09: the built-in moon_light / moon_dark became the glass look; a skin keeps the
// look it was made for. The colours it does not give come from these, the two themes as
// data/themes.json had them until then (resolved as load_themes resolves them), never from the
// current themes.json. Null for another name.
const Config::SchemeColors* skin_base_scheme(const std::string& base);

}  // namespace cxxime

#endif  // CXXIME_CONFIG_SKIN_H_
