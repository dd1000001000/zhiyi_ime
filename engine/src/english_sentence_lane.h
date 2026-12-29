// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// F2 中英混输 (english.mixed_in_sentence; design dev/skin_model_plugin_design/v4/F2_mixed_input_design.md):
// English words typed in lowercase inside a pinyin sentence ("nijuedewodeenglishhaoma" -> 你觉得我的English好吗).
//
// The English lane reads the typed letters as one lattice of
//   - Chinese words: dictionary words over syllables typed in full (normal spellings, in full pinyin typed exactly
//     as the syllable, ü as v), scored as the plain composer scores a word (composed_word_score);
//   - English words: every key of the English word list made of a-z letters whose text spells it without a space
//     (the user's own words with their spaces, which go when the sentence is not spaced), scored as a word of frequency
//     weight * 1e9 * 10^(Zipf - 9); an English word never spans ' or ; (no digits, no symbols);
//   - one unfinished syllable at the very end (the best character of a syllable the letters begin, + ln 0.05).
// It gives the best readings with at least one English word (best first, distinct texts) and the reference: the
// best reading without English (one word or one syllable included), or, when there is none, the best one that
// ends in the unfinished syllable (the "mid-syllable" state); rule J (user 2026-12-08): when a sentence exists, the
// better of that and the best reading without English whose words may type syllables as their initials (ln -10 an
// initial, words of at most 4 syllables, capped for time: english_sentence_lane.cc), the mid-syllable state staying
// the full-syllable reading's (an input read only with initials has a complete reference). It never touches the
// model, the translator's candidates or its caches: the engine places its first sentence by english_lane_place
// after every ranking stage, so the pinyin reading the page would show without it stays first or second.
#ifndef CXXIME_ENGLISH_SENTENCE_LANE_H_
#define CXXIME_ENGLISH_SENTENCE_LANE_H_

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/translation_result.h>

#include "candidate_placement.h"

namespace cxxime {

class Dict;
class EnglishLexicon;
class PinyinResourceSet;

struct EnglishLaneOptions {
    double weight = 0.01;            // english.sentence_weight (lambda)
    std::size_t max_sentences = 4;   // english.sentence_max_paths
    unsigned deadline_ms = 8;        // english.sentence_deadline_ms (0: none)
    bool shuangpin = false;          // the scheme is shuangpin (pairs; no ' separator)
    // The method's mixed_space (Config::mixed_spaced, word_gap.h): a space between an English word and the word
    // next to it (我用 python 写代码, python java), a user's spaced word keeps its spaces (New York).
    bool spaced = false;
};

struct EnglishLaneSentence {
    std::string text;                 // as committed: the words' texts, spaced as EnglishLaneOptions::spaced says
    double score = 0.0;               // ln, the plain composer's scale (sum of the words' scores)
    // Byte spans [start, end) of the English words in the input, in order.
    std::vector<std::pair<std::size_t, std::size_t>> english;
    std::size_t last_english_letters = 0;  // letters of the last word when it is English, else 0
    bool has_chinese = false;              // a Chinese character in it (a word or the unfinished syllable)
    bool ends_unfinished = false;          // ends in the unfinished syllable
    // Where the preedit separates the input (byte offsets, ascending, 0 and the end left out): after each
    // syllable and each English word, so an English word shows whole (ni'jue'de'wo'de'english'hao'ma).
    std::vector<std::size_t> boundaries;
};

struct EnglishLaneResult {
    std::vector<EnglishLaneSentence> sentences;  // best first, distinct texts
    bool has_reference = false;                  // a reading without English exists (initials allowed, rule J)
    double reference = 0.0;                      // its score (ref_C)
    bool mid_syllable = false;                   // no complete full-syllable reading without English, an unfinished one
    bool deadline_hit = false;                   // nothing given: the lane ran out of time
};

// The lane's letters: a-z, and ' in full pinyin / ; in shuangpin (a separator / code key, never in a word).
bool english_lane_input(const std::string& input, bool shuangpin);

// The lane for `input` (empty when english_lane_input is false or nothing reads it with an English word).
EnglishLaneResult run_english_lane(const std::string& input, const PinyinResourceSet& resources, const Dict& dict,
                                   const EnglishLexicon& lexicon, const EnglishLaneOptions& options);

// Where the first sentence goes (design §4.3), Delta = its score - the reference:
//   kFirst  - no reference; no mid-syllable state and Delta > 0.5 (rule T, user 2026-12-08); or mid-syllable,
//             Delta > margin and it does not end in an English word of 2-4 letters;
//   kSecond - otherwise when Delta >= -margin (the mid-syllable guard alone included);
//   kLater  - otherwise (the next page);
//   kNone   - no sentence.
enum class EnglishLanePlace { kNone, kFirst, kSecond, kLater };
EnglishLanePlace english_lane_place(const EnglishLaneResult& lane, double margin);

// The lane's candidates for the first page (design §4.3): `first` at `slot` (1 or
// english.sentence_ambiguous_position; rule S, user 2026-12-08: a whole input of two letters read as one English word
// alone, no Chinese, is never at 1 unless the user picks it: take_picked_word), the others for the next page in `later` (the first sentence when it
// goes there, then the English word it starts with as a candidate of its own when `partial` allows parts, then
// the other sentences). `whole_input_word`: the whole input is the English word the page already offers
// (english.mixed_in_chinese): the lane's readings made of English words alone go, and none goes on page 1.
// `taken(text)`: a candidate of the page or at a fixed place has that text; the lane's then goes (the page's
// stays) and nothing takes its place on page 1. Every entry is an English, composed candidate of the whole input
// (the word: of its letters); only one that is one English word alone is learned (LearningTarget::kEnglish). A sentence more than english.sentence_later_margin below the reading
// without English is not offered, nor the word it starts with. A sentence with Chinese in it is a mixed_sentence (learning mode
// reads it as Chinese); every entry carries the sentence's preedit boundaries and whether it starts and ends with
// an English word (TextSelectionAction). `spaced`: the English word alone keeps a user's spaces (New York).
struct EnglishLaneEntries {
    std::optional<CandidateEntry> first;
    int slot = 0;
    std::vector<CandidateEntry> later;
    std::optional<SlotRequest> picked;  // take_picked_word
};
EnglishLaneEntries english_lane_entries(const EnglishLaneResult& lane, const std::string& input,
                                        const Config::EnglishConfig& config, const EnglishLexicon& lexicon,
                                        bool whole_input_word, bool partial,
                                        const std::function<bool(const std::string&)>& taken, bool spaced = false);

// Picking `entry` counts as picking an English word for the letters typed (commit_learning.h).
void mark_english_word(CandidateEntry& entry);
bool is_english_word(const CandidateEntry& entry);  // so marked

// The one English word that is the whole input goes to the place the user's picks give it (`picked_slot` of its
// text; 0: never picked), unless it already has a better one.
void take_picked_word(EnglishLaneEntries& lane, const std::function<int(const CandidateEntry&)>& picked_slot);

// The same words: equal with the ASCII spaces left out, ASCII case ignored (卡拉 ok 吧 and 卡拉OK吧; review v2
// item 7: a sentence spaced by engine.auto_space is still the page's candidate without the spaces).
bool same_words(const std::string& a, const std::string& b);

// The engine's first pinyin page (Engine::translate_composition, after every ranking stage): the lane's entries
// for `input` (nothing when english.mixed_in_sentence is off, the scheme has no spellings, or the input is not the
// lane's letters). `requests`: the page's fixed-place requests (an English word request = the whole input is a
// word); texts of `result.entries` and of `requests` are taken (compared without spaces, case ignored: 卡拉 ok 吧 is
// 卡拉OK吧).
// `correction`: the page's first candidate reads wrong keys, which the lane does not: its letters as meant, less its
// price, are a reference too.
struct EnglishLaneCorrection {
    std::string letters;
    double price = 0.0;  // ln
};
std::optional<EnglishLaneEntries> english_lane_for_page(const std::string& input, const Config& config,
                                                        const PinyinResourceSet* resources, const Dict& dict,
                                                        bool partial, const TranslationResult& result,
                                                        const std::vector<SlotRequest>& requests,
                                                        const std::optional<EnglishLaneCorrection>& correction = {});

// place_slot_requests with the lane's first sentence as the lowest request, then the cut to `limit`: what the
// cut and the lane's other entries leave go first in result.set_aside (the next pages), and the extent then
// says there is more. A failed query showing the lane's sentence is kStableDegraded. The sentence never comes
// between a word and its emoji (keep_followers_with_their_word); a word the user picked does (its place is second).
void place_with_english_lane(std::vector<SlotRequest> requests, EnglishLaneEntries lane, int limit,
                             TranslationResult& result);

// Issue #59: the lane's sentence `text` (an English candidate) placed right after a word goes after that word's
// followers (emoji, symbols: later_pages.h is_follower), never between them.
void keep_followers_with_their_word(std::vector<CandidateEntry>& entries, const std::string& text);

// F1's aux state (aux orders, it does not filter): the lane's first sentence as the lowest request (moved out of
// `lane`); the engine places it in the matching block when its text matches the aux code, else in the tail.
SlotRequest english_lane_request(EnglishLaneEntries& lane);

// F1's aux state, before the cut to `limit`: the lane's sentence `text` when the cut would drop it, then the
// lane's other entries, go first in result.set_aside (the next pages); how many.
int set_aside_english_lane(std::vector<CandidateEntry> later, const std::string& text, int limit,
                           TranslationResult& result);

}  // namespace cxxime

#endif  // CXXIME_ENGLISH_SENTENCE_LANE_H_
