// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The characters a model plugin's text may hold. Words and sentences a plugin suggests are refused
// whole when they break the rule (plain_text); the text of a translation or of speech recognition is
// folded instead (fold_plugin_text), because engines such as Whisper often end with a line break and
// a refused dictation would look like a failure (F3 design 7.6).
#ifndef CXXIME_SERVER_PLUGIN_TEXT_H_
#define CXXIME_SERVER_PLUGIN_TEXT_H_

#include <string>

namespace cxxime::plugin {

// A character that may never be in a word or a sentence a plugin proposes: the control characters
// (C0, DEL, C1), the line and paragraph separators, and the bidirectional controls (an override or
// an isolate flips what the user reads in the candidate bar and in the text).
bool refused_char(char32_t c);
// A character that is drawn as nothing or as blank space: spaces (no-break, ideographic, the U+2000
// block), zero-width characters (space, joiners, the byte order mark), the invisible operators,
// variation selectors and tags. They may stand inside a word (an emoji sequence needs the joiner),
// but a text made of nothing else is blank.
bool invisible_char(char32_t c);
// The code points of UTF-16 `units` (an unpaired surrogate stays as it is).
std::u32string code_points(const std::wstring& units);
// No refused character, and something that shows. The one rule of words and sentences.
bool plain_text(const std::u32string& chars);

// A translation's or a dictation's text as it may reach the user (UTF-8 in and out):
//  1. invalid UTF-8 becomes U+FFFD (one per bad sequence);
//  2. CR, LF, TAB and the other C0 controls, U+2028 and U+2029 become a space;
//  3. the other refused characters (DEL, C1, the bidirectional controls) are removed;
//  4. runs of spaces become one, and spaces at either end go;
//  5. a text with nothing visible (only invisible_char) is empty.
// The result never holds a character below U+0020, DEL or C1: a plugin's dictation committed at once
// (N1: the built-in commit rules) cannot press Enter or break a line in the user's program.
std::string fold_plugin_text(const std::string& text);

}  // namespace cxxime::plugin

#endif  // CXXIME_SERVER_PLUGIN_TEXT_H_
