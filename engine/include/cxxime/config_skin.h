// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#ifndef CXXIME_CONFIG_SKIN_H_
#define CXXIME_CONFIG_SKIN_H_

#include <memory>

#include <cxxime/config.h>
#include <cxxime/skin_package.h>

namespace cxxime {

// Puts a skin on an effective configuration (themes already loaded): its colors, flattened to
// opaque ones, replace the scheme of config->theme, its geometry the layout values and its font
// the font, for config->layout. config->skin_package is set, and config->unskinned_config keeps
// the configuration as it was (for what is not the candidate window). The result is for display
// only: it must never be saved as the user's settings.
void apply_skin_to_config(Config* config, std::shared_ptr<const SkinPackage> skin);

}  // namespace cxxime

#endif  // CXXIME_CONFIG_SKIN_H_
