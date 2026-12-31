// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#pragma once

#include <string>
#include <string_view>

namespace cxxime {

// Semantic admission for external personal data, not wire validation: text, mixed text, or
// emoji alone; not other symbols alone (the \ symbol input offers those).
// Use at load/import/edit boundaries, not candidate queries or commit learning.
bool is_ordinary_candidate_text(const std::string& text);

// For a validated UTF-8 list field. Text-default emoji without VS16
// count only in a field consisting entirely of such symbols and spaces.
bool contains_emoji(std::string_view text);

// Extract a lookup key from a mixed text + emoji candidate. Keep the original UTF-8
// bytes of the text, including ordinary punctuation. Empty if invalid or unmixed.
std::string emoji_candidate_word(const std::string& text);

} // namespace cxxime
