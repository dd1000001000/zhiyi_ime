// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_MIXED_SHORTCUT_H_
#define CXXIME_MIXED_SHORTCUT_H_

#include <cxxime/config.h>

namespace cxxime {

// The configured binding is still validated and saved when the feature is
// off. Only the active key may toggle mixed input, once its model is ready.
inline KeyboardShortcut active_mixed_shortcut(const Config& config, bool model_enabled) {
    return model_enabled && mixed_wanted(config) ? usable_mixed_shortcut(config) : KeyboardShortcut{};
}

inline KeyboardShortcut active_mixed_shortcut(const Config& config) {
    return active_mixed_shortcut(config, config.uni.enable);
}

}  // namespace cxxime

#endif  // CXXIME_MIXED_SHORTCUT_H_
