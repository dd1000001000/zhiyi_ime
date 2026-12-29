// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_PINYIN_USER_CODE_H_
#define CXXIME_PINYIN_USER_CODE_H_

#include <string>
#include <string_view>

#include <cxxime/pinyin_scheme.h>

namespace cxxime {

class PinyinResourceSet;

bool is_canonical_pinyin_user_code(std::string_view code, std::string_view syllables = {});

bool canonicalize_pinyin_user_code(std::string_view input, PinyinSchemeKind input_scheme,
                                   const PinyinResourceSet* pinyin_resources, std::string* code,
                                   std::string* syllables);

// The readings of a code in full pinyin with so many syllables, ':' between them: a word with one syllable per
// character mostly has one, where the code alone could be read in several ways (haoyong: hao:yong, ha:o:yong).
std::vector<std::string> pinyin_readings_of(std::string_view code, std::size_t syllable_count);

} // namespace cxxime

#endif // CXXIME_PINYIN_USER_CODE_H_
