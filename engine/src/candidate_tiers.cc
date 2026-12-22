// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "candidate_tiers.h"

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace cxxime {

namespace {

#include "common_characters.inc"
#include "common_characters_hant.inc"

}  // namespace

bool is_common_character(std::string_view text, bool traditional) {
    // One UTF-8 code point of three bytes (all of the table is in the BMP, U+4E00 and up).
    if (text.size() != 3) return false;
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    if ((byte(0) & 0xF0) != 0xE0 || (byte(1) & 0xC0) != 0x80 || (byte(2) & 0xC0) != 0x80) return false;
    const auto point =
        static_cast<std::uint16_t>(((byte(0) & 0x0F) << 12) | ((byte(1) & 0x3F) << 6) | (byte(2) & 0x3F));
    if (traditional) {
        return std::binary_search(std::begin(kCommonCharactersHant), std::end(kCommonCharactersHant), point);
    }
    return std::binary_search(std::begin(kCommonCharacters), std::end(kCommonCharacters), point);
}

bool all_common_characters(std::string_view text, bool traditional) {
    for (std::size_t at = 0; at < text.size(); at += 3) {  // each is three bytes, or is_common_character is false
        if (!is_common_character(text.substr(at, 3), traditional)) return false;
    }
    return true;
}

}  // namespace cxxime
