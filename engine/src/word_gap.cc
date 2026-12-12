// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/word_gap.h>

#include <cxxime/candidate.h>

namespace cxxime {

namespace {

bool is_latin_letter(char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// The characters an English word is kept apart from: Chinese characters and Latin letters.
bool is_word_char(char32_t c) { return is_han(c) || is_latin_letter(c); }

TextEdge edge(char32_t ch, bool english) { return TextEdge{ch, english && is_latin_letter(ch)}; }

} // namespace

bool is_han(char32_t c) {
    return c == 0x3007 || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x2FA1F) || (c >= 0x30000 && c <= 0x323AF);
}

char32_t utf8_code_point_at(std::string_view text, std::size_t* i) {
    const auto byte = [&](std::size_t k) { return static_cast<unsigned char>(text[k]); };
    const unsigned char lead = byte(*i);
    std::size_t length = 0;
    char32_t value = 0;
    if (lead < 0x80) {
        ++*i;
        return lead;
    } else if ((lead & 0xE0) == 0xC0) {
        length = 2;
        value = lead & 0x1F;
    } else if ((lead & 0xF0) == 0xE0) {
        length = 3;
        value = lead & 0x0F;
    } else if ((lead & 0xF8) == 0xF0) {
        length = 4;
        value = lead & 0x07;
    } else {
        ++*i;
        return 0xFFFD;
    }
    if (*i + length > text.size()) {
        ++*i;
        return 0xFFFD;
    }
    for (std::size_t k = 1; k < length; ++k) {
        const unsigned char c = byte(*i + k);
        if ((c & 0xC0) != 0x80) {
            ++*i;
            return 0xFFFD;
        }
        value = (value << 6) | (c & 0x3F);
    }
    static constexpr char32_t kMinimum[] = {0, 0, 0x80, 0x800, 0x10000};
    if (value < kMinimum[length] || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        ++*i;
        return 0xFFFD;
    }
    *i += length;
    return value;
}

TextEdge first_edge(std::string_view text, bool english) {
    if (text.empty()) return {};
    std::size_t i = 0;
    return edge(utf8_code_point_at(text, &i), english);
}

TextEdge last_edge(std::string_view text, bool english) {
    if (text.empty()) return {};
    // Back over the continuation bytes (10xxxxxx) to the last character's lead byte.
    std::size_t start = text.size() - 1;
    while (start > 0 && text.size() - start < 4 && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) {
        --start;
    }
    return edge(utf8_code_point_at(text, &start), english);
}

TextEdge caret_edge(char32_t ch) { return edge(ch, true); }

bool word_gap(TextEdge left, TextEdge right) {
    return (left.english && is_word_char(right.ch)) || (right.english && is_word_char(left.ch));
}

bool english_candidate_text(const Candidate& candidate) {
    return candidate.source == CandidateSource::kEnglish || candidate.literal_letters;
}

void SpacedText::append(std::string_view piece, bool english_start, bool english_end) {
    if (piece.empty()) return;
    if (spaced_ && word_gap(last_, first_edge(piece, english_start))) text_ += ' ';
    text_ += piece;
    last_ = last_edge(piece, english_end);
}

void SpacedText::append_as_typed(std::string_view piece) {
    if (piece.empty()) return;
    text_ += piece;
    last_ = {};
}

} // namespace cxxime
