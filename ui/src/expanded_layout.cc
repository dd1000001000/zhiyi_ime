// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/expanded_layout.h>

namespace cxxime {

// Issue #69: calculate_expanded_layout is in layout.cc, next to the horizontal bar it starts
// from (it shares its measuring helpers).
int expanded_button_width(UINT dpi, bool glass) {
    return candidate_page_navigation_metrics(dpi, glass).button_width;
}

} // namespace cxxime
