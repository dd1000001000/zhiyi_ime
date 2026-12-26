// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/steady_text.h>

#include <algorithm>

namespace cxxime {

namespace {

bool starts_character(char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }

}  // namespace

std::size_t count_characters(const std::string& text) {
    return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), starts_character));
}

std::string first_characters(const std::string& text, std::size_t count) {
    std::size_t end = 0;
    while (end < text.size() && (count > 0 || !starts_character(text[end]))) {
        if (starts_character(text[end])) --count;
        ++end;
    }
    return text.substr(0, end);
}

std::string last_characters(const std::string& text, std::size_t count) {
    std::size_t begin = text.size();
    while (begin > 0 && count > 0) {
        if (starts_character(text[--begin])) --count;
    }
    return text.substr(begin);
}

std::string steady_text(const std::string& text, std::size_t room, std::string* start) {
    constexpr std::size_t kStartChars = 32;  // enough to find the place again
    std::string kept = last_characters(text, room);
    // The window is counted in UTF-16 units with the line breaks of the program, so it is taken as full a little below
    // `room` characters. The first text of all is cut the same way: what is read ahead of it must still be its start one
    // word later.
    if (room >= 2 * kStartChars) {
        const std::size_t at = start->empty() ? std::string::npos : kept.find(*start);
        // Not when little is left behind the old start: the caret went back, or the same line stands there again.
        const bool same = at == 0 || (at != std::string::npos && count_characters(*start) == kStartChars &&
                                      count_characters(kept.substr(at)) >= room / 2);
        if (same) {
            kept.erase(0, at);
        } else if (count_characters(kept) >= room * 7 / 8) {
            kept = last_characters(kept, room * 3 / 4);
        }
    }
    *start = first_characters(kept, kStartChars);
    return kept;
}

}  // namespace cxxime
