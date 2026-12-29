// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 混输: the sentence the model wrote, laid beside the typed keys and cut into word groups.
#ifndef CXXIME_MIXED_ALIGN_H_
#define CXXIME_MIXED_ALIGN_H_

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cxxime/mixed_keys.h>
#include <cxxime/translation_result.h>
#include <cxxime/word_counts.h>

namespace cxxime {

// What a Chinese group is made of: the characters of one typed syllable, or what the user picked at once. It is never cut.
struct MixedPiece {
    std::size_t begin = 0, end = 0;  // bytes of the line
    std::string text;
    std::vector<std::string> syllables;  // of its characters, "" when not known; empty: not Chinese, never one word with
                                         // its neighbours
    bool space_before = false;           // as MixedGroup's
    bool fixed = false, unsure = false;
    std::vector<CandidateEntry> picked;  // one after another (北, 经): learned when the line is committed
};

struct MixedGroup {
    std::size_t first = 0, count = 0;  // units of the reading
    std::size_t begin = 0, end = 0;    // bytes of the line
    std::string text;                  // without spaces at its ends
    bool space_before = false;         // the model wrote one, beside a number too
    bool symbol = false;               // punctuation: no stop for ← →, no mark
    bool fixed = false;                // all of it was picked by the user
    bool unsure = false, changed = false;
    bool english = false;              // word editing: an English word, not Chinese nor keys nothing reads
    std::vector<MixedPiece> pieces;    // empty: English, a number, a mark
};

struct MixedSentence {
    std::vector<MixedGroup> groups;
    MixedReading reading;  // the units the groups are made of
};

// Character -> its toneless syllables in a dictionary; built once per Dict.
class CharReadings {
public:
    static std::shared_ptr<const CharReadings> of(const Dict& dict, const PinyinResourceSet& resources);
    const std::vector<std::string>* find(std::string_view character) const;  // nullptr: not in the dictionary
    double log_total() const { return log_total_; }  // log10 of the sum of the dictionary's frequencies

private:
    std::unordered_map<char32_t, std::vector<std::string>> readings_;
    double log_total_ = 0.0;
};

// uni::Written without the parts that need Windows.
struct MixedWritten {
    std::string text;
    std::vector<std::pair<std::string, float>> tokens;  // text, probability
};

struct MixedMarks {  // playground.uni.mixed (Config::MixedConfig)
    double unsure = 0.70;
    int max_marks = 3;
};

// What Chinese typed without spaces is cut with.
struct MixedWords {
    std::shared_ptr<const WordCounts> list;  // of the script of the text; nullptr: the dictionary's words
    bool learned = true;                   // the words the program learned are the user's own too (candidate_learning)
    bool typed_borders = true;             // no word goes over a space or a ' typed
};

// The model's text cut into groups. nullopt: it lost or added a number or too much else (then the caller takes the engine's
// sentence). A symbol, a number, a link or an English word that looks different is put back as typed.
// `line`: the typed line the units of `reading` are places of. The sentence's own reading may be cut finer: Chinese typed
// right beside an address was read as part of it.
std::optional<MixedSentence> align_mixed(const MixedReading& reading, const std::string& line, const MixedWritten& written,
                                         MixedScheme scheme, Dict& dict, const CharReadings& readings,
                                         const MixedWords& words, const MixedMarks& marks);

// The pieces as one group (at least one).
MixedGroup group_of(std::vector<MixedPiece> pieces);

// The Chinese of a sentence cut into groups anew, with the words the user picked in it: one is never cut, but may be a part of
// a longer one (其 + 实). Nothing goes over what the first cutting did not go over. The groups' `changed` are dropped.
void cut_mixed(MixedSentence* sentence, const std::string& line, MixedScheme scheme, const Dict& dict,
               const CharReadings& readings, const MixedWords& words);

// The space before groups[right] where `is` stands now for `was`, beside it: the model wrote it for a word. Letters in the
// place of Chinese (or the other way round) stand apart as in 中文, and from the English word beside them as they were typed.
void fit_space(std::vector<MixedGroup>* groups, std::size_t right, const std::string& was, const std::string& is,
               const std::string& line);

// The text of groups [first, last), with the spaces the model wrote. `space` false (methods.mixed.space): none beside
// Chinese.
std::string join_mixed(const std::vector<MixedGroup>& groups, std::size_t first, std::size_t last, bool space);

}  // namespace cxxime

#endif  // CXXIME_MIXED_ALIGN_H_
