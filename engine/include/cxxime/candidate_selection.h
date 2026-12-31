// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_CANDIDATE_SELECTION_H_
#define CXXIME_CANDIDATE_SELECTION_H_

#include <algorithm>
#include <cstddef>
#include <string>
#include <variant>
#include <vector>

#include <cxxime/candidate.h>

namespace cxxime {

// Highest-ranked full-span choices kept ahead of segmented-selection candidates.
inline constexpr std::size_t kLeadingFullSpanCandidateCount = 10;
// Bounded segmented choices materialized before lower-ranked full-span candidates.
inline constexpr std::size_t kMaxSegmentedPartialCandidateCount = 32;

enum class CompositionScheme {
    kPinyin,
    kWubi,
    kSymbol,
    kInlineAscii,
    kUvMode,  // U mode and V mode (uv_mode.h): the input starts with the u or v
    // Issue #76: a table method's temporary pinyin (Engine::table_pinyin_trigger): the input starts
    // with the lead key (TableKeys::pinyin_lead), then pinyin; each candidate shows its code.
    kTablePinyin,
};

enum class LearningTarget {
    kNone,
    kPinyin,
    kWubi,
    // An English word that is the whole input, offered among Chinese candidates (AI for "ai").
    kEnglish,
};

struct CandidateProvenance {
    CandidateSource source = CandidateSource::kPinyin;
    CandidateOrigin origin = CandidateOrigin::kSystem;
};

struct CandidateCanonicalVariant {
    CandidateProvenance provenance;
    std::string input_code;
    std::string code;
    std::string syllables;
    int frequency = 0;
    int source_frequency = 0;
    LearningTarget learning_target = LearningTarget::kNone;
};

struct WubiWord {
    Candidate word;
    bool picked = false;
};

struct TextSelectionAction {
    std::string text;
    std::size_t consumed_input_bytes = 0;
    std::vector<CandidateCanonicalVariant> variants;
    std::size_t primary_variant = 0;
    // F2 中英混输: where the preedit separates the input for this candidate (byte offsets of the
    // active input, ascending; an English word is one piece). Empty: the syllable path decides.
    std::vector<std::size_t> preedit_boundaries;
    // Issue #64 typo correction (pinyin_typo.h): the keys of the active input (byte offsets,
    // ascending) this candidate reads as other letters. Empty: read as typed.
    std::vector<std::size_t> corrected_keys;
    // engine.auto_space (word_gap.h): the text starts / ends with an English word. Both from the candidate
    // (english_candidate_text, make_text_candidate_entry); F2's sentences by their first and last words.
    bool english_start = false;
    bool english_end = false;
    // A composed Wubi choice, one word per group of four keys (the last can be shorter).
    // A group's text may have several characters. Only used in the engine, never sent over IPC.
    std::vector<WubiWord> wubi_words;
};

struct ReplaceActiveInputAction {
    CompositionScheme scheme = CompositionScheme::kSymbol;
    std::string input;
    std::size_t cursor = 0;
};

using CandidateSelection = std::variant<TextSelectionAction, ReplaceActiveInputAction>;

inline bool same_candidate_variant(const CandidateCanonicalVariant& left,
                                   const CandidateCanonicalVariant& right) {
    return left.provenance.source == right.provenance.source &&
           left.provenance.origin == right.provenance.origin &&
           left.input_code == right.input_code && left.code == right.code &&
           left.syllables == right.syllables;
}

inline void merge_candidate_variants(TextSelectionAction& target,
                                     const TextSelectionAction& source) {
    for (const auto& variant : source.variants) {
        const bool exists = std::any_of(target.variants.begin(), target.variants.end(),
                                        [&](const CandidateCanonicalVariant& current) {
                                            return same_candidate_variant(current, variant);
                                        });
        if (!exists) {
            target.variants.push_back(variant);
        }
    }
}

inline bool same_selection_action(const CandidateSelection& left,
                                  const CandidateSelection& right) {
    if (left.index() != right.index()) {
        return false;
    }
    if (const auto* left_text = std::get_if<TextSelectionAction>(&left)) {
        const auto& right_text = std::get<TextSelectionAction>(right);
        return left_text->text == right_text.text &&
               left_text->consumed_input_bytes == right_text.consumed_input_bytes;
    }
    const auto& left_replace = std::get<ReplaceActiveInputAction>(left);
    const auto& right_replace = std::get<ReplaceActiveInputAction>(right);
    return left_replace.scheme == right_replace.scheme &&
           left_replace.input == right_replace.input &&
           left_replace.cursor == right_replace.cursor;
}

// Identical visible text appears once: prefer a continuing partial action, then the
// partial action that consumes the longest prefix.
inline bool should_prefer_visible_selection(const CandidateSelection& candidate,
                                            const CandidateSelection& current,
                                            std::size_t full_input_bytes) {
    const auto* candidate_text = std::get_if<TextSelectionAction>(&candidate);
    const auto* current_text = std::get_if<TextSelectionAction>(&current);
    if (!candidate_text || !current_text) {
        return false;
    }
    const bool candidate_is_partial = candidate_text->consumed_input_bytes < full_input_bytes;
    const bool current_is_partial = current_text->consumed_input_bytes < full_input_bytes;
    if (candidate_is_partial != current_is_partial) {
        return candidate_is_partial;
    }
    return candidate_is_partial &&
           candidate_text->consumed_input_bytes > current_text->consumed_input_bytes;
}

} // namespace cxxime

#endif // CXXIME_CANDIDATE_SELECTION_H_
