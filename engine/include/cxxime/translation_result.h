// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TRANSLATION_RESULT_H_
#define CXXIME_TRANSLATION_RESULT_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/aux_code.h>
#include <cxxime/candidate.h>
#include <cxxime/candidate_presentation.h>
#include <cxxime/candidate_selection.h>
#include <cxxime/translation_policy.h>
#include <cxxime/word_gap.h>

namespace cxxime {

struct QueryBudget;
struct QueryScratch;
struct QueryTrace;
class SpanScorer;

enum class TranslationStatus {
    kSuccess,
    // A stable candidate prefix exists, but the requested extent could not be completed.
    kStableDegraded,
    kFailed,
};

// Auxiliary codes (F1, aux_code.h) for one translation. `active`: the lead key was pressed, so the
// candidates are the ones that spell the whole pinyin (no partial ones), those matching `aux` first
// (the matching block), the rest after (the tail). `table` is the snapshot the whole translation
// uses (AuxCodeTable::shared, taken once); it is never null while `active`.
struct AuxConstraint {
    bool active = false;
    std::shared_ptr<const AuxCodeTable> table;
    AuxScheme scheme = AuxScheme::kComponents;
    AuxMatchMode mode = AuxMatchMode::kLast;
    std::string aux;  // the typed letters after the lead key (a-z); may be empty

    bool on() const { return active && table != nullptr; }
    std::uint64_t table_version() const { return table ? table->version() : 0; }
};

// Issue #96: an aux code typed inside the input, for the character whose syllable ends at the byte `at` (before
// the separators typed there); or that character itself, which stays as it is.
struct SlotAux {
    std::size_t at = 0;
    std::string code;   // a-z, or the character (not ASCII)
    bool kept = false;  // one of ActiveSegment::kept, not a corrected one (AuxMark::corrected)

    bool is_character() const { return !code.empty() && static_cast<unsigned char>(code[0]) > 0x7f; }
};

// The codes of one translation (ActiveSegment::aux_marks). Unlike AuxConstraint, which orders the list, they are
// binding: a candidate whose character there lacks the code is not listed. The last-character match, whatever
// advanced.aux_code_match says: the place names the character.
struct SlotAuxConstraint {
    std::shared_ptr<const AuxCodeTable> table;
    AuxScheme scheme = AuxScheme::kComponents;
    std::vector<SlotAux> marks;  // by rising `at`

    bool on() const { return table != nullptr && !marks.empty(); }
    // For the caches; empty when off.
    std::string key() const {
        if (!on()) return {};
        std::string key;
        for (const SlotAux& mark : marks) key += std::to_string(mark.at) + (mark.kept ? '=' : ':') + mark.code + ',';
        return key + '#' + std::to_string(static_cast<int>(scheme)) + '#' + std::to_string(table->version());
    }
    // The codes of the bytes [begin, end) read as an input of their own.
    SlotAuxConstraint part(std::size_t begin, std::size_t end) const {
        SlotAuxConstraint part{table, scheme, {}};
        for (const SlotAux& mark : marks) {
            if (begin < mark.at && mark.at <= end) part.marks.push_back({mark.at - begin, mark.code, mark.kept});
        }
        return part;
    }
    SlotAuxConstraint within(std::size_t size) const { return part(0, size); }
    // Without ActiveSegment::kept: the candidates for a part of the input are free of them.
    SlotAuxConstraint without_kept() const {
        return only([](const SlotAux& mark) { return !mark.kept; });
    }
    // Without any character that stays.
    SlotAuxConstraint codes_only() const {
        return only([](const SlotAux& mark) { return !mark.is_character(); });
    }
    void add(SlotAux mark) {
        const auto later = std::find_if(marks.begin(), marks.end(), [&](const SlotAux& m) { return m.at > mark.at; });
        marks.insert(later, std::move(mark));
    }

private:
    template <typename Keep>
    SlotAuxConstraint only(Keep keep) const {
        SlotAuxConstraint some{table, scheme, {}};
        std::copy_if(marks.begin(), marks.end(), std::back_inserter(some.marks), keep);
        return some;
    }
};

// The codes each syllable's character must have, a list a syllable (empty: any character).
using SlotCodeList = std::vector<std::vector<std::string>>;

struct TranslationRequest {
    CompositionScheme scheme = CompositionScheme::kPinyin;
    std::string input;
    // Issue #62 Z4 (zhuyin): the tone typed with each syllable of `input` (0 = any, kSpaceTone = the
    // first tone from Space, zhuyin_input.h), empty when none; the pinyin translator keeps the characters that take
    // them (filter_zhuyin_tones, zhuyin_input.h).
    std::vector<uint8_t> tones;
    bool tone_relax = true;     // zhuyin.tone_relax
    int space_tone_demote = 0;  // zhuyin.space_tone_demote
    int page_index = 0;
    int page_offset = 0;
    int page_size = 9;
    TranslationPolicy policy;
    QueryTrace* trace = nullptr;
    const QueryBudget* budget = nullptr;
    QueryScratch* scratch = nullptr;
    // Pinyin: a model scoring the words of the composed sentences (pinyin_composer.h); the
    // composer then offers the model's sentences. Owned by the caller for the call.
    SpanScorer* span_scorer = nullptr;
    // F1: off (both flags false) for every input outside the aux state; then nothing changes.
    AuxConstraint aux;
    // Issue #96: the codes inside the input (off: none).
    SlotAuxConstraint slots;
    // Issues #93, #96: `input` is whole two-key shuangpin syllables, found so by the direct aux codes
    // (direct_aux.h): no key is read as an initial and nothing is completed. Such readings only cost time there
    // (most of a translation of 8 syllables or more), and these requests have a few ms.
    bool whole_syllables = false;
    // Issue #57 (later_pages.h): the later pages' query of long pinyin. The single characters of the
    // first syllable are looked up first, with a scan budget and a limit of their own
    // (kMaxFirstSyllableCharCount), outside the 32 parts taken in turn. Off for every first page.
    bool first_syllable_chars = false;
    // Issue #57 §3.2b (engine/src/later_pages.h): the paging pool of the pages after the first, when > 0:
    // the candidates do not depend on it, it only cuts the whole-input entries to that many (the parts
    // all stay). Its scans are the translator's own (no cap; Wubi's budget scaled by paging_effort, pinyin's
    // prefix scan fixed); only the budget's deadline is read. Off for every first page.
    int paging = 0;
    uint32_t paging_effort = 0;
    // Engine will rank long sentences before trimming the first page. Include enough
    // parts to fill the slots vacated by the lower-ranked sentences.
    bool include_sentence_parts = false;
};

struct CandidateEntry {
    Candidate candidate;
    std::string hint;
    CandidateSelection selection;
    bool aux_reading = false;  // issues #93, #96: of a direct aux reading, its letters among the keys
    // Issue #126, with aux_reading: has more characters than were typed (我想 for wom: the m is 想's code, of which no
    // key was typed). Never the page's first.
    bool aux_longer = false;
    bool raw_input = false;  // #145: explicit choice of the original keys, never learned
    // #135. A group is local to this first page (the original ranked index + 1).
    // Only its head asks for a slot. A shortcut identical to a private choice
    // keeps its fixed place and the private commit flag, even on a later page.
    std::uint8_t follower_group = 0;
    std::uint8_t follower_position = 0;
    bool fixed_follower = false;
};

inline bool same_candidate_entry_identity(const CandidateEntry& left, const CandidateEntry& right) {
    return left.candidate.text == right.candidate.text &&
           same_selection_action(left.selection, right.selection);
}

// A candidate at a fixed place on the first page (candidate_placement.h has the rules): who wins a
// slot two requests ask for.
enum class PlacementPriority : int {
    kTypoCorrection = 0,   // issue #64 step 2 (pinyin_typo.h): a reading with one key changed, below all
    kEnglishSentence = 1,  // F2 中英混输: the English lane's sentence (english_sentence_lane.h)
    kOwnWord = 2,          // issue #119: the user's own long word, not typed to the end yet
    kEnglish = 3,
    kBuiltinPhrase = 4,  // rq / sj / xq
    kTemplate = 5,
    kUserPhrase = 6,     // phrases.ini
};

struct SlotRequest {
    CandidateEntry entry;
    int slot = 1;  // the place on the page, from 1, counting every candidate
    PlacementPriority priority = PlacementPriority::kEnglish;
    // The ranked list's first candidate stays first and a ranked candidate with the same text stays
    // where it is: such a request is left out when the ranked list is empty or already has its text
    // (it never changes the first choice).
    bool yields_to_ranked = false;
    // A ranked candidate with the same text comes up to the slot, but the ranked list's first one stays first:
    // such a request is left out when it is that one, or when nothing is ranked.
    bool never_first = false;
    // The place the user's picks give it (Engine::picked_english_slot; 0: never picked), taken when it is before
    // `slot`, but behind the ranked candidates the user pinned by hand.
    int learned_slot = 0;
};

struct TranslationResult {
    TranslationStatus status = TranslationStatus::kSuccess;
    int page_index = 0;
    int page_offset = 0;
    int page_size = 9;
    CandidateExtent extent;
    int highlighted = -1;
    std::vector<CandidateEntry> entries;
    // V mode: the candidates are labelled and chosen with a, b, c ... (its digits are input).
    bool letter_labels = false;
    // F1 aux state: no candidate matches the typed aux letters (the matching block is empty); or
    // (issue #96) no character has the code typed inside the input. The list is then the tail (#96: the
    // parts before that code), perhaps empty, nothing is highlighted, and Space, digits and punctuation
    // commit nothing (Context and Engine read context.translation().aux_error). See set_aux_error.
    bool aux_error = false;
    // F1 aux state: the first aux_block_size entries match (the matching block); the translator
    // reports it for the entries it returns, Engine::translate_composition uses it inside. Not
    // copied into a result made from another one.
    int aux_block_size = 0;
    // Issue #57: long pinyin whose pages after the first list the parts of the input (the pinyin
    // translator sets it: whole-input sentences of 4 syllables or more chosen among, or the sentence
    // of the syllables typed so far put first; the engine clears it in the F1 aux states). Read on
    // the first page when the next one is asked for (Engine::translate_later_page).
    bool segment_pages = false;
    // Issue #57: the first page's candidates fetched for a model or plugin to choose among
    // (laya_candidate_count) that the page did not keep, in their order after the stages
    // (Engine::translate_composition). The next pages start with them (Lead in later_pages.h): the
    // page could have shown them.
    std::vector<CandidateEntry> set_aside;
    // The first page's order is a plugin's (rank or compose, Engine::translate_composition): the later
    // pages keep set_aside in that order only while the plugin is still applied, else in the
    // translator's (issue #57 §3.2b).
    bool plugin_ordered = false;
    // The translator's candidates for fixed places on the first page (issue #64 step 2: a typo
    // correction at the 2nd place); Engine::translate_composition places them with its own requests.
    // Not copied into a result made from another one.
    std::vector<SlotRequest> slot_requests;

    bool usable() const { return status != TranslationStatus::kFailed; }

    // The error state is an answer to show, also when the search was cut short and lists nothing: dropped as
    // failed, the page would not say that no character has the code.
    void set_aux_error() {
        aux_error = true;
        highlighted = -1;
        if (!usable()) status = TranslationStatus::kStableDegraded;
    }

    CandidatePage candidate_page() const {
        CandidatePage page;
        page.page_index = page_index;
        page.page_offset = page_offset;
        page.page_size = page_size;
        page.extent = extent;
        page.extent.known_count = (std::max)(
            page.extent.known_count,
            page.page_offset + static_cast<int>(entries.size()));
        page.highlighted = highlighted;
        page.candidates.reserve(entries.size());
        for (const auto& entry : entries) {
            Candidate candidate = entry.candidate;
            candidate.comment = entry.hint;
            page.candidates.push_back(std::move(candidate));
        }
        return page;
    }

    CandidatePresentationPage presentation_page() const {
        CandidatePresentationPage page;
        page.page_index = page_index;
        page.page_offset = page_offset;
        page.page_size = page_size;
        page.extent = extent;
        page.extent.known_count = (std::max)(
            page.extent.known_count,
            page.page_offset + static_cast<int>(entries.size()));
        page.highlighted = highlighted;
        page.items.reserve(entries.size());
        for (const auto& entry : entries) {
            page.items.push_back({entry.candidate.text, entry.hint, entry.candidate.recommended,
                                  entry.candidate.learned});
        }
        return page;
    }
};

inline CandidateCanonicalVariant canonical_variant(const Candidate& candidate,
                                                   const std::string& input_code = {}) {
    CandidateCanonicalVariant variant;
    variant.provenance = {candidate.source, candidate.origin};
    variant.input_code = input_code.empty() ? candidate.input_code : input_code;
    variant.code = candidate.code;
    variant.syllables = candidate.syllables;
    variant.frequency = candidate.frequency;
    variant.source_frequency = candidate.source_frequency;
    if (candidate.source == CandidateSource::kPinyin) {
        variant.learning_target = LearningTarget::kPinyin;
    } else if (candidate.source == CandidateSource::kWubi) {
        variant.learning_target = LearningTarget::kWubi;
    }
    return variant;
}

inline CandidateEntry make_text_candidate_entry(Candidate candidate,
                                                std::size_t consumed_input_bytes,
                                                const std::string& input_code = {}) {
    CandidateEntry entry;
    entry.hint = candidate.comment;
    TextSelectionAction action;
    action.text = candidate.text;
    action.consumed_input_bytes = consumed_input_bytes;
    action.variants.push_back(canonical_variant(candidate, input_code));
    action.english_start = action.english_end = english_candidate_text(candidate);
    entry.candidate = std::move(candidate);
    entry.selection = std::move(action);
    return entry;
}

inline CandidateEntry make_raw_input_entry(const std::string& text, std::size_t consumed) {
    Candidate candidate;
    candidate.source = CandidateSource::kPhrase;
    candidate.text = text;
    CandidateEntry entry = make_text_candidate_entry(std::move(candidate), consumed);
    entry.raw_input = true;
    return entry;
}

inline TranslationResult make_translation_result(CandidatePage page,
                                                 std::size_t consumed_input_bytes) {
    TranslationResult result;
    result.page_index = page.page_index;
    result.page_offset = page.page_offset;
    result.page_size = page.page_size;
    result.extent = page.extent;
    result.extent.known_count = (std::max)(
        result.extent.known_count,
        result.page_offset + static_cast<int>(page.candidates.size()));
    result.highlighted = page.highlighted;
    result.entries.reserve(page.candidates.size());
    for (auto& candidate : page.candidates) {
        result.entries.push_back(
            make_text_candidate_entry(std::move(candidate), consumed_input_bytes));
    }
    return result;
}

} // namespace cxxime

#endif // CXXIME_TRANSLATION_RESULT_H_
