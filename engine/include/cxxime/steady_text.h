// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The text before the caret as every model gets it: the built-in ones and the plugins. A window that slides would begin
// elsewhere with every word typed, and what a model (or the service behind a plugin) keeps of a prompt it has read is of
// use only while the prompt begins the same. So the text is dropped in blocks: when it is full a quarter goes at once,
// and the new start stays until that quarter is typed again. When the caret has gone back so far that less than half of
// the room would be left behind that start, the text is cut anew.
#ifndef CXXIME_STEADY_TEXT_H_
#define CXXIME_STEADY_TEXT_H_

#include <cstddef>
#include <string>

namespace cxxime {

// Of UTF-8 text.
std::size_t count_characters(const std::string& text);
std::string first_characters(const std::string& text, std::size_t count);
std::string last_characters(const std::string& text, std::size_t count);

// The end of `text` to send, at most `room` characters. *start: how the last one began, kept by the caller, one for each
// use of a model. Under 64 characters nothing is dropped in blocks: the last `room` characters.
std::string steady_text(const std::string& text, std::size_t room, std::string* start);

}  // namespace cxxime

#endif  // CXXIME_STEADY_TEXT_H_
