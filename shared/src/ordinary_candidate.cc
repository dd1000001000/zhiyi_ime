// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/ordinary_candidate.h>

#include <algorithm>
#include <cstdint>
#include <iterator>

#include <cxxime/user_dict_validation.h>

#include "symbol_ranges.inc"

namespace cxxime {
namespace {

// The caller has already checked UTF-8 validity.
std::uint32_t next_codepoint(std::string_view text, std::size_t& offset) {
    const auto lead = static_cast<unsigned char>(text[offset++]);
    if (lead < 0x80) {
        return lead;
    }
    const int count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
    std::uint32_t point = lead & (0x7f >> count);
    for (int index = 0; index < count; ++index) {
        point = (point << 6) | (static_cast<unsigned char>(text[offset++]) & 0x3f);
    }
    return point;
}

template <std::size_t N>
bool in_ranges(const SymbolRange (&ranges)[N], std::uint32_t point) {
    const auto found = std::lower_bound(
        std::begin(ranges), std::end(ranges), point,
        [](const SymbolRange& range, std::uint32_t value) { return range.last < value; });
    return found != std::end(ranges) && found->first <= point;
}

bool is_symbol(std::uint32_t point) { return in_ranges(kSymbolRanges, point); }

bool consume_keycap_suffix(std::string_view text, std::size_t& offset) {
    if (offset == text.size()) return false;
    std::size_t end = offset;
    auto suffix = next_codepoint(text, end);
    if (suffix == 0xfe0f && end < text.size()) suffix = next_codepoint(text, end);
    if (suffix != 0x20e3) return false;
    offset = end;
    return true;
}

bool is_sequence_component(std::uint32_t point) {
    return point == 0x200d || point == 0xfe0e || point == 0xfe0f ||
           point == 0x20e3 || (point >= 0xe0020 && point <= 0xe007f);
}

bool is_emoji(std::uint32_t point, bool emoji_style) {
    return in_ranges(kEmojiPresentationRanges, point) || (emoji_style && in_ranges(kEmojiRanges, point));
}

} // namespace

bool contains_emoji(std::string_view text) {
    bool symbol = false, other_text = false;
    std::size_t offset = 0;
    while (offset < text.size()) {
        const auto point = next_codepoint(text, offset);
        if (point == ' ') continue;
        // Plain digits, # and * only count when they form a keycap.
        if ((point >= '0' && point <= '9') || point == '#' || point == '*') {
            if (consume_keycap_suffix(text, offset)) return true;
        } else if (is_emoji(point, true)) {
            auto end = offset;
            if (is_emoji(point, false) || (end < text.size() && next_codepoint(text, end) == 0xfe0f)) return true;
            // Text-default symbols alone are OpenCC alternatives. Inside a
            // definition ("版权 © 2026") they are ordinary text.
            symbol = true;
            continue;
        }
        other_text = true;
    }
    return symbol && !other_text;
}

bool is_ordinary_candidate_text(const std::string& text) {
    if (!is_valid_user_dict_text(text)) {
        return false;
    }
    // Emoji are admitted on their own (😄, ❤️, 1️⃣), other symbols only beside text.
    bool has_text = false;
    bool has_emoji = false;
    bool has_symbol = false;
    std::size_t offset = 0;
    while (offset < text.size()) {
        const std::uint32_t point = next_codepoint(text, offset);
        // Digits remain text unless they form a keycap sequence.
        if (point >= '0' && point <= '9' && consume_keycap_suffix(text, offset)) {
            has_emoji = true;
            continue;
        }
        if (is_sequence_component(point)) continue;
        std::size_t end = offset;
        const bool emoji_style = end < text.size() && next_codepoint(text, end) == 0xfe0f;
        if (!is_symbol(point)) {
            has_text = true;
        } else if (is_emoji(point, emoji_style)) {
            has_emoji = true;
        } else {
            has_symbol = true;
        }
    }
    return has_text || (has_emoji && !has_symbol);
}

std::string emoji_candidate_word(const std::string& text) {
    if (!is_valid_user_dict_text(text)) return {};
    std::string word;
    bool in_emoji = false;
    bool joined = false;
    std::size_t offset = 0;
    while (offset < text.size()) {
        const auto start = offset;
        const auto point = next_codepoint(text, offset);
        // Keep selectors, joiners and flag tags out of the key only when attached to emoji.
        if (in_emoji && is_sequence_component(point)) {
            joined = point == 0x200d;
            continue;
        }
        if ((point >= '0' && point <= '9') || point == '#' || point == '*') {
            in_emoji = consume_keycap_suffix(text, offset);
        } else {
            auto end = offset;
            const auto suffix = end < text.size() ? next_codepoint(text, end) : 0;
            // Text-default bases can also be part of modifier and ZWJ sequences.
            const bool modified = suffix >= 0x1f3fb && suffix <= 0x1f3ff;
            in_emoji = is_emoji(point, suffix == 0xfe0f || modified || joined || suffix == 0x200d);
        }
        joined = false;
        if (!in_emoji) word.append(text, start, offset - start);
    }
    if (word.size() == text.size()) return {};
    return word;
}

} // namespace cxxime
