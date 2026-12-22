// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The text of the files a user imports: word lists, My words and phrases.
#ifndef CXXIME_IMPORT_TEXT_H_
#define CXXIME_IMPORT_TEXT_H_

#include <string>
#include <string_view>

namespace cxxime {

// A line no encoding could read is this alone (U+FFFD).
inline constexpr std::string_view kUnreadableText = "\xEF\xBF\xBD";

// The bytes as UTF-8, whatever the program that wrote them used: the encodings of decode_cjk_text
// (table_source.h: UTF-8 even with a few damaged lines, UTF-16, GB18030, Big5). The line ends of
// an old Mac file (CR alone) become LF.
std::string decode_import_text(std::string_view bytes);

}  // namespace cxxime

#endif  // CXXIME_IMPORT_TEXT_H_
