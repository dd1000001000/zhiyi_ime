// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Typed full-pinyin keys cut into units: syllables, initials, English words, digits and symbols. The 0.5B model was
// trained on keys cut by this very code, so 混输 (mixed_keys.h) cuts them with it too.
#ifndef CXXIME_KEY_SEGMENTS_H_
#define CXXIME_KEY_SEGMENTS_H_

#include <cstddef>
#include <string>
#include <vector>

namespace cxxime {

class Dict;
class EnglishLexicon;
class PinyinResourceSet;

struct KeySegment {
    std::size_t begin = 0, end = 0;  // bytes of the keys
    // f a syllable in full, p an initial or an unfinished syllable, e an English word, a two letters that are an
    // English word or two initials (pr, ok / dn, xf), x letters nothing reads, d digits, ' the typed separator,
    // s any other character.
    char type = 's';
};

struct KeySegmentOptions {
    // The English lane (english_sentence_lane.h). When its time is up the path without it is taken.
    unsigned lane_deadline_ms = 50;
    double lane_weight = 0.01;           // english.sentence_weight
    std::size_t lane_sentences = 4;      // english.sentence_max_paths
    double lane_lead_margin = 6.907755;  // english.sentence_progress_margin
};

// - The keys are split into runs: letters (a-z, any case), digits (one unit a run) and any other character (one unit
//   each). A typed space is an edge, not a unit.
// - A letter run (lowercased) is cut by a path over full syllables, English words of the list, initials and an
//   unfinished last syllable, or by the English lane's first sentence when that reads more of the letters. A run next
//   to a typed space that is one English word stays whole.
std::vector<KeySegment> segment_keys(const std::string& keys, const PinyinResourceSet& resources, const Dict& dict,
                                     const EnglishLexicon& english, const KeySegmentOptions& options = {});

}  // namespace cxxime

#endif  // CXXIME_KEY_SEGMENTS_H_
