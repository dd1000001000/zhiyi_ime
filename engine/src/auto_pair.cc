// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/auto_pair.h>

namespace cxxime {

namespace {

struct SymbolPair {
    std::string_view open;
    std::string_view close;
};

// Every opening symbol the punctuation tables type, at half and full width, and the English ones.
constexpr SymbolPair kPairs[] = {
    {"“", "”"}, {"‘", "’"}, {"《", "》"}, {"〈", "〉"}, {"（", "）"}, {"【", "】"}, {"「", "」"},
    {"『", "』"}, {"〔", "〕"}, {"〖", "〗"}, {"｛", "｝"}, {"［", "］"}, {"(", ")"},   {"[", "]"},
    {"{", "}"},   {"\"", "\""}, {"'", "'"},
};

bool is_closing_symbol(std::string_view text) {
    for (const SymbolPair& pair : kPairs) {
        if (pair.close == text) return true;
    }
    return false;
}

// The one UTF-16 unit of `text`, or 0 when it is longer (or empty, or not UTF-8).
uint32_t single_unit(std::string_view text) {
    if (utf16_length(text) != 1) return 0;
    const auto byte = [&](std::size_t i) { return static_cast<uint32_t>(static_cast<unsigned char>(text[i])); };
    if (text.size() == 1) return byte(0);
    if (text.size() == 2) return ((byte(0) & 0x1F) << 6) | (byte(1) & 0x3F);
    return ((byte(0) & 0x0F) << 12) | ((byte(1) & 0x3F) << 6) | (byte(2) & 0x3F);
}

}  // namespace

std::string_view closing_symbol(std::string_view open) {
    for (const SymbolPair& pair : kPairs) {
        if (pair.open == open) return pair.close;
    }
    return {};
}

bool is_word_unit(uint32_t unit) {
    if (unit < 0x80) {
        return (unit >= '0' && unit <= '9') || (unit >= 'A' && unit <= 'Z') || (unit >= 'a' && unit <= 'z');
    }
    return (unit >= 0x00C0 && unit <= 0x024F && unit != 0x00D7 && unit != 0x00F7) ||  // Latin letters
           (unit >= 0x0370 && unit <= 0x052F) ||                                       // Greek, Cyrillic
           (unit >= 0x3040 && unit <= 0x30FF) ||                                       // kana
           (unit >= 0x3400 && unit <= 0x4DBF) || (unit >= 0x4E00 && unit <= 0x9FFF) ||  // CJK
           (unit >= 0xAC00 && unit <= 0xD7AF) ||                                       // hangul
           (unit >= 0xD800 && unit <= 0xDFFF) ||  // a surrogate: mostly rarer CJK characters
           (unit >= 0xF900 && unit <= 0xFAFF);    // CJK compatibility
}

int utf16_length(std::string_view text) {
    int length = 0;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if ((byte & 0xC0) == 0x80) continue;  // a continuation byte
        length += byte >= 0xF0 ? 2 : 1;       // four bytes: a surrogate pair
    }
    return length;
}

std::optional<AutoPair> auto_pair(std::string_view value, std::string_view entry_close, bool word_before,
                                  uint32_t after) {
    const std::string_view closer = !entry_close.empty() ? entry_close
                                    : is_closing_symbol(value) ? value
                                                               : std::string_view();
    if (after != 0 && single_unit(closer) == after) {
        AutoPair step;
        step.caret_shift = 1;
        return step;
    }
    const std::string_view close = !entry_close.empty() ? (value != entry_close ? entry_close : std::string_view())
                                                        : closing_symbol(value);
    if (close.empty() || is_word_unit(after) || (close == value && word_before)) return std::nullopt;
    AutoPair pair;
    pair.open = std::string(value);
    pair.close = std::string(close);
    pair.caret_shift = -utf16_length(close);
    return pair;
}

}  // namespace cxxime
