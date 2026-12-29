// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// From the readings of the candidate search (lattice/lattice.h) to the candidates of the pages: the final score, which
// sentences the first page shows, a reading as a CandidateEntry, and the order of the pages after the first. Without an
// Engine or a model; engine_lattice.cc calls it.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/context.h>
#include <cxxime/dict.h>
#include <cxxime/translation_result.h>

#include "lattice/readings.h"
#include "lattice_source.h"

namespace cxxime {

class PagingAdmission;

// What the search found for a composition.
struct LatticeFound {
    std::vector<lattice::Reading> whole;  // of all the keys, or of as many as can be read; best first
    std::vector<lattice::Reading> parts;  // the words from the first key that leave keys for later
    // Of both, the characters hardly ever used and the sentences made with one (國, 中國): they come behind all others.
    // Where nothing else reads all the keys they stay in `whole`.
    std::vector<lattice::Reading> rare;
    SlotAuxConstraint slots;  // the codes and characters they stand with
    std::vector<std::string> zhuyin_keys;  // zhuyin: what was read, by the syllables of the input
    bool code_error = false;  // no character has a code typed inside the input: only the parts before it are here
};

// Not one word: put together by the search, or written by the sentence model (no words then).
inline bool is_sentence(const lattice::Reading& reading) { return reading.words.size() != 1; }

// Whether a reading has a character of the dictionary that is hardly ever used, standing alone.
bool is_rare(const lattice::Reading& reading, const LatticeWords& words);
// Moves the rare readings out of LatticeFound::whole and parts.
void set_rare_apart(LatticeFound& found, const LatticeWords& words);

// "ni:hao" of a reading.
std::string syllables_of(const lattice::Reading& reading);
// Its keys without separators, its slips put right.
std::string keys_meant(const lattice::Reading& reading, const std::string& input, const lattice::LatticeTables& tables);
// The same as pinyin letters, whatever the keys of the method are: "nihao" for xiaohe "nihc", "nih" for "nih".
std::string pinyin_meant(const lattice::Reading& reading);
// Zhuyin: its symbols with the tones typed, a space between the syllables ("ㄋㄧˇ ㄏㄠˇ"; ㄐ for ㄐ alone).
std::string zhuyin_meant(const lattice::Reading& reading);
std::string zhuyin_meant(const lattice::ReadSyllable& syllable);
// Zhuyin: readings of the keys typed (`keys`, by syllable) become readings of `input`, the pinyin written for them. A part
// that ends inside a syllable of it cannot be picked: it goes.
void place_in_pinyin(std::vector<lattice::Reading>& readings, const std::vector<std::string>& keys, const std::string& input);
// Traditional: a sentence the model wrote in Taiwan's forms, in those shown. Each character becomes the dictionary's most
// frequent one of that form and syllable (著 stays in 著名 zhu, and is 着 for zhe), then the region's.
std::string in_shown_forms(const std::string& written, const std::vector<lattice::ReadSyllable>& syllables,
                           const lattice::LatticeTables& tables);
// Another text for the same keys, read the same way: a sentence the sentence model wrote. `language`: its ln P.
lattice::Reading written_as(const lattice::Reading& path, const std::string& text, double language,
                            const lattice::LatticeTables& tables);

// What the models give the first readings of the list, by place.
struct ModelScores {
    std::vector<double> words;                    // the word-choice model's ln P; empty: it did not read them
    std::vector<std::optional<double>> sentences;  // how far below the sentence model's best; empty: none yet
};
// Puts the readings the models read in the order of the total score (LatticeConfig), written to Reading::score. The
// others keep theirs, behind. `own`: how many of them the search found; the page showed those before the pause.
void sort_by_total(std::vector<lattice::Reading>& readings, const ModelScores& models, std::size_t own,
                   const LatticeConfig& config);

// A long input, or one whose last syllables are still being typed (issue #89): the first page then shows one sentence, or
// two close ones, and the parts to pick one by one.
bool shows_few_sentences(const lattice::Reading& first, const Config& config);
// Takes the sentences the first page does not show out of `readings`; they open the next page. `few`: as for a long input.
std::vector<lattice::Reading> take_extra_sentences(std::vector<lattice::Reading>& readings, bool few, const Config& config);
// 我们去吃饭 of 我们去吃饭吧 for "womenquchifanb": the sentence without the syllables still being typed.
std::optional<lattice::Reading> finished_part(const lattice::Reading& sentence);
// 我们去 of 我们去吃饭: the sentence without its last word, which people mostly correct.
std::optional<lattice::Reading> without_last_word(const lattice::Reading& sentence);

// A reading as a candidate of `input`; `whole`: the best reading of all its keys, null when there is none. `dict` knows
// which words the user added.
CandidateEntry lattice_entry(const lattice::Reading& reading, const lattice::Reading* whole, const LatticeWords& words,
                             const Dict& dict, const std::string& input);

// Candidates in the order they are listed, each text once.
class LatticeListing {
public:
    // `whole`: as in lattice_entry.
    LatticeListing(const lattice::Reading* whole, const LatticeWords& words, const Dict& dict, const std::string& input);
    void add(const lattice::Reading& reading);
    void add(const std::vector<lattice::Reading>& readings);
    void add(CandidateEntry entry);
    // Goes on behind these: the list as it was changed meanwhile.
    void go_on_behind(std::vector<CandidateEntry> listed);

    std::vector<CandidateEntry> entries;

private:
    const lattice::Reading* whole_;
    const LatticeWords& words_;
    const Dict& dict_;
    const std::string& input_;
    std::unordered_set<std::string> texts_;
};

// Everything the keys read, in the order of the later pages: one list by the score (Reading::place), the characters of
// a syllable typed in full before what reads only its beginning, then the words that go on after the keys, then the
// rare characters. `first_words`: Lattice::all_first_words.
std::vector<CandidateEntry> lattice_list(const LatticeFound& found, std::vector<lattice::Reading> first_words,
                                         const LatticeWords& words, const Dict& dict, const std::string& input);

// The pages after the first (PagingState::seq): what the first page left (`left`, its order kept), then `list`, each
// text once. Within an aux code's list what has the code comes first: `left_block` and `list_block` say how many do.
struct LatticePages {
    std::vector<CandidateEntry> left;
    std::vector<CandidateEntry> list;
    int left_block = 0;
    int list_block = 0;
};
void continue_lattice_pages(LatticePages pages, PagingAdmission& admission, PagingState& state);
// A long input with advanced.later_page_segments: a few of the sentences the first page held back, a page of the parts to
// pick one by one, some of them single characters, then other sentences and the rest. Parts that end behind the caret
// cannot be picked: they go.
void put_parts_first(LatticePages& pages, const PagingAdmission& shown, std::size_t caret, std::size_t page_size);

}  // namespace cxxime
