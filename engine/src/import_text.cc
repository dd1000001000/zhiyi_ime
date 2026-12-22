// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/import_text.h>

#include <algorithm>

#include <cxxime/table_source.h>

namespace cxxime {

std::string decode_import_text(std::string_view bytes) {
    // Without its BOM, so that damaged lines are looked for after one too.
    if (bytes.substr(0, 3) == "\xEF\xBB\xBF") bytes.remove_prefix(3);
    std::string text = decode_cjk_text(bytes, nullptr);
    if (text.find('\n') == std::string::npos) std::replace(text.begin(), text.end(), '\r', '\n');
    return text;
}

}  // namespace cxxime
