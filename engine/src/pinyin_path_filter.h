// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_PINYIN_PATH_FILTER_H_
#define CXXIME_PINYIN_PATH_FILTER_H_

#include <string>
#include <vector>

#include <cxxime/candidate.h>
#include <cxxime/syllabifier.h>

namespace cxxime {

class Dict;

bool path_consumes_entire_input(const std::string& input, const SegmentedPath& path);
// THE letter-word rule's dictionary half (letter_units.h): a letter unit is a reading only inside a
// letter word. The syllabifier reads a letter by its key wherever every unit is typed in full, and
// keeps the readings without letters as well when the letters read farther (they end earlier).
// This keeps the readings whose every letter unit lies in a run of syllables that is a letter word
// (U盘 in wo:yong:u:pan, TV版 in t:v:ban); when one is kept, the readings that end earlier go (TV版
// for "tvban", not 他). The other readings with a letter go: the input reads as it did before letter
// words (了 for "leu", 都 for "doi", 主机 / 珠海 for "zhuhi": no reading le:u, d:o:i, zhu:h:i).
// Call it on every segmentation the dictionary is looked up with.
void keep_letter_word_readings(Dict& dict, std::vector<SegmentedPath>& paths);
bool is_normal_composition_path(const std::string& input, const SegmentedPath& path);
// Shuangpin composition: every unit typed in full (normal spellings and the letter units of letter
// words, at least one whole syllable), two or more of them. Full pinyin keeps letter units out of
// is_normal_composition_path: there a letter is also an initial ("nikanx", "hhhh"), and the
// typed-span sentences (compose_typed_spans) compose 我用U盘 for "woyongupan".
bool is_complete_normal_path(const std::string& input, const SegmentedPath& path);
bool is_repeated_short_code_path(const std::string& input, const SegmentedPath& path);
// The input without its syllable separators ("xi'an" -> "xian"): the code the learned words, the
// user's candidate order and the user dictionary are kept under.
std::string without_separators(const std::string& input);
// Whether `syllables` (a:b:c) read the input with every typed separator between two syllables,
// each syllable typed in full (ü as v) or by its initial: a learned word kept under the letters
// alone (显示 for "xianshi") does not answer "xi'anshi". True when the input has no separator or
// the candidate no syllables.
bool respects_separators(const std::string& input, const std::string& syllables);
// Drops the candidates that do not respect the separators typed in `input`.
void keep_separator_matches(const std::string& input, std::vector<Candidate>& candidates);

} // namespace cxxime

#endif // CXXIME_PINYIN_PATH_FILTER_H_
