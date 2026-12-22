// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_PINYIN_PATH_FILTER_H_
#define CXXIME_PINYIN_PATH_FILTER_H_

#include <cstddef>
#include <string>
#include <vector>

#include <cxxime/candidate.h>
#include <cxxime/syllabifier.h>

namespace cxxime {

class Dict;
struct QueryDeadline;

bool path_consumes_entire_input(const std::string& input, const SegmentedPath& path);
// Whether a reading has a letter unit (U盘's u, letter_units.h), in a letter word or not.
bool path_has_letter_unit(const SegmentedPath& path);
// THE letter-word rule's dictionary half (letter_units.h): a letter unit is a reading only inside a
// letter word. The syllabifier reads a letter by its key wherever every unit is typed in full, and
// keeps the readings without letters as well when the letters read farther (they end earlier).
// This keeps the readings whose every letter unit lies in a run of syllables that is a letter word
// (U盘 in wo:yong:u:pan, TV版 in t:v:ban); when one is kept, the readings that end earlier go (TV版
// for "tvban", not 他). The other readings with a letter go: the input reads as it did before letter
// words (了 for "leu", 都 for "doi", 主机 / 珠海 for "zhuhi": no reading le:u, d:o:i, zhu:h:i).
// Call it on every segmentation the dictionary is looked up with. Long input with letters takes a few
// milliseconds (every run of a reading looked up): past `deadline` it stops and returns false, the
// readings left only partly filtered (the caller treats the segmentation as cut by the deadline).
bool keep_letter_word_readings(Dict& dict, std::vector<SegmentedPath>& paths,
                               const QueryDeadline* deadline = nullptr);
bool is_normal_composition_path(const std::string& input, const SegmentedPath& path);
// Shuangpin composition: two or more whole syllables, every one a normal spelling. No letter unit
// (U盘's u, letter_units.h), as in full pinyin's is_normal_composition_path: a letter takes one key
// and would shift the pairs after it (xiaohe "djiuggc" D级升高, "deybytkbchj" 的音乐K宝汉). A
// letter key is a key alone, and the bridge reads those (shuangpin_bridge_readings: 我用U盘 for
// "woysupj", after the key's initials: 股市收盘 before 股市U盘 for "guuiupj").
bool is_complete_normal_path(const std::string& input, const SegmentedPath& path);
bool is_repeated_short_code_path(const std::string& input, const SegmentedPath& path);
// The input without its syllable separators ("xi'an" -> "xian"): the code the learned words, the
// user's candidate order and the user dictionary are kept under.
std::string without_separators(const std::string& input);
// Issue #96: full pinyin with a separator at every mark (AuxMark::at, rising, inside the input): a mark cuts
// the syllables as a typed apostrophe does (xian`..gan is not xiang'an).
struct MarkedInput {
    std::string text;
    std::vector<std::size_t> inserted;  // where the separators added are in `text`; those typed are not listed

    // A byte offset of the plain input in `text` and back; at a mark, after its separator.
    std::size_t from_plain(std::size_t at) const;
    std::size_t to_plain(std::size_t at) const;
};
// None is added where one was typed.
MarkedInput with_mark_separators(const std::string& input, const std::vector<std::size_t>& marks);
// Whether `syllables` (a:b:c) read the input with every typed separator between two syllables,
// each syllable typed in full (ü as v) or by its initial: a learned word kept under the letters
// alone (显示 for "xianshi") does not answer "xi'anshi". True when the input has no separator or
// the candidate no syllables.
bool respects_separators(const std::string& input, const std::string& syllables);
// Drops the candidates that do not respect the separators typed in `input`.
void keep_separator_matches(const std::string& input, std::vector<Candidate>& candidates);

} // namespace cxxime

#endif // CXXIME_PINYIN_PATH_FILTER_H_
