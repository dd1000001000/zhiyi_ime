// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
// Syllabifier — builds syllable graph from input using SpellingsIndex.
// Corresponds to librime Syllabifier (algo/syllabifier.cc) BuildSyllableGraph.

#ifndef CXXIME_SYLLABIFIER_H_
#define CXXIME_SYLLABIFIER_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/pinyin_scheme.h>
#include <cxxime/spellings_index.h>

namespace cxxime {

class PinyinResourceSet;

struct QueryDeadline;  // forward declaration

// A possible syllable at a graph edge
struct SyllableEdge {
    std::string syllable;
    int type = kNormalSpelling;
    float credibility = 0.0f;
    // ln of the syllable's share of the dictionary (syllable_frequency.h): orders the
    // enumeration of paths only, it is not part of a path's credibility.
    float weight = 0.0f;
};

// SyllableGraph: edges[start_pos] = map<end_pos, list<SyllableEdge>>
// Corresponds to librime SyllableGraph edges.
using SyllableGraph = std::map<size_t, std::map<size_t, std::vector<SyllableEdge>>>;

// A syllable segmentation path
using SyllablePath = std::vector<std::string>;

struct SegmentedPath {
    SyllablePath syllables;
    std::vector<uint8_t> spelling_types;
    std::vector<uint16_t> input_lengths;
    float credibility = 0.0f;
};

// Syllabifier segmentation result, including deadline status.
struct SegmentResult {
    std::vector<SegmentedPath> paths;
    bool truncated = false;
    bool deadline_exceeded = false;
};

// Whether the first `length` letters of `syllable` are an initial of the scheme: one letter, or a
// two-letter initial (zh / ch / sh in Mandarin pinyin; ng / gw / kw in jyutping, issue #62 J2).
bool is_initial_span(std::string_view syllable, size_t length, PinyinSchemeKind scheme = PinyinSchemeKind::kFullPinyin);

// Initials only: true when `syllables` ("zhong:guo:ren") has exactly one syllable per typed
// initial, each typed as its first letter or as its two-letter initial (is_initial_span: "zgr"
// and "zhgr" both match zhong:guo:ren; jyutping "ngd" and "nd" ngo:dei).
bool pinyin_matches_initials(std::string_view input, std::string_view syllables,
                             PinyinSchemeKind scheme = PinyinSchemeKind::kFullPinyin);
// Full pinyin mixed with initials: each syllable ("wo:shi:yi:ge") is typed in full or as its
// initial (is_initial_span), e.g. "wsyige", "woshiyg", "wshiyige".
bool pinyin_matches_mixed(std::string_view input, std::string_view syllables,
                          PinyinSchemeKind scheme = PinyinSchemeKind::kFullPinyin);

struct SyllabifierOptions {
    bool enable_fuzzy = true;
    uint16_t fuzzy_groups = kAllFuzzyGroups;  // enabled FuzzyGroup bits
    bool enable_terminal_completion = false;
    bool collect_path_metadata = false;
    // Syllables typed as their initials (abbreviation spellings). Jyutping's 只打聲母 off: false
    // (PinyinQueryPolicy::abbreviations).
    bool abbreviations = true;
};

class Syllabifier {
public:
    Syllabifier(const Syllabifier&) = delete;
    Syllabifier& operator=(const Syllabifier&) = delete;
    Syllabifier(Syllabifier&&) = delete;
    Syllabifier& operator=(Syllabifier&&) = delete;

    // Build syllable graph from input.
    // Corresponds to librime BuildSyllableGraph.
    SyllableGraph build_graph(const std::string& input,
                              const SyllabifierOptions& options = {}) const;

    // Segment input into syllable paths, sorted by quality.
    // Best (all-normal) paths first, then fuzzy, then abbreviation.
    // Optional deadline for internal checks during DFS.
    SegmentResult segment(const std::string& input, const QueryDeadline* deadline = nullptr,
                          const SyllabifierOptions& options = {}) const;
    bool has_fuzzy_path(const std::string& input,
                        const SyllabifierOptions& options = {}) const;
    // True when `syllables` ("zhong:guo") can be typed as `input` without fuzzy spellings
    // (full syllables, initials, the last syllable unfinished; syllables after the end of the
    // input are a dictionary continuation).
    bool matches_without_fuzzy(const std::string& input, const std::string& syllables) const;
    // Whether the keys spell a reading in full: TypedReadingMatcher (engine/src/reading_match.h).

private:
    friend class PinyinResourceSet;

    explicit Syllabifier(const SpellingsIndex& spellings);

    const SpellingsIndex& spellings_;
    // F8 §6.5: the key that types the erhua 儿 after a syllable: the r initial's key of the
    // scheme (ShuangpinPackInfo::erhua_key); 'r' for full pinyin; 0: no erhua (jyutping).
    char erhua_key_ = 'r';
    // The scheme's spelling rules (PinyinResourceSet::create). Jyutping (issue #62 J2) has no letter
    // units (its one-letter syllable m, 唔, is a syllable) and no Mandarin syllable frequencies.
    PinyinSchemeKind scheme_ = PinyinSchemeKind::kFullPinyin;
    bool letter_unit(std::string_view syllable) const;
    float syllable_weight(std::string_view syllable) const;

    // Best-first enumeration of the paths from 0 to end_pos, most plausible first.
    // Returns true if the deadline expired during enumeration.
    bool enumerate_paths(const SyllableGraph& graph, size_t end_pos,
                         std::vector<SegmentedPath>& results, const QueryDeadline* deadline,
                         bool collect_path_metadata, uint32_t& call_count) const;
};

} // namespace cxxime

#endif // CXXIME_SYLLABIFIER_H_
