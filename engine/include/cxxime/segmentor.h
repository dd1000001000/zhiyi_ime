// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_SEGMENTOR_H_
#define CXXIME_SEGMENTOR_H_

#include <string>
#include <vector>

namespace cxxime {

class PinyinSegmentor {
public:
    PinyinSegmentor();
    std::vector<std::vector<std::string>> segment(const std::string& pinyin);
    std::vector<std::string> segment_best(const std::string& pinyin);
    bool is_syllable(const std::string& syllable) const;
    // As people type them: also ü as v after j q x y (xv, yvan) and lue, nue. The 0.5B model was trained with these letters.
    bool is_typed_syllable(const std::string& letters) const;

private:
    std::vector<std::string> syllables_;
};

} // namespace cxxime

#endif // CXXIME_SEGMENTOR_H_
