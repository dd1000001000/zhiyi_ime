// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#pragma once

#include <windows.h>

namespace cxxime {

inline bool high_contrast_on() {
    HIGHCONTRASTW contrast = {sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
           (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

}  // namespace cxxime
