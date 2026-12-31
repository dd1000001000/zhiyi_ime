// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/commit_learning.h>

#include <utility>

#include <cxxime/composition_state.h>
#include <cxxime/user_dict_validation.h>

#include "pinyin_path_filter.h"

namespace cxxime {
namespace {

// The whole sentence of a segmented commit: its text, the letters typed and the syllables.
struct SentenceParts {
    std::string text;
    std::string code;
    std::string syllables;
};

const CandidateCanonicalVariant* primary_variant(const ConvertedSegment& segment) {
    return segment.primary_variant < segment.variants.size()
               ? &segment.variants[segment.primary_variant]
               : nullptr;
}

const CandidateCanonicalVariant* primary_variant(const TextSelectionAction& action) {
    return action.primary_variant < action.variants.size()
               ? &action.variants[action.primary_variant]
               : nullptr;
}

void append_preference(CommitLearningPlan& plan, const std::string& text,
                       const std::string& typed_code, const CandidateCanonicalVariant* variant) {
    // An English word is learned only as the whole input (append_english_word).
    if (!variant || variant->learning_target == LearningTarget::kNone ||
        variant->learning_target == LearningTarget::kEnglish ||
        variant->provenance.origin == CandidateOrigin::kComposed) {
        return;
    }
    CandidatePreferenceLearningEvent event;
    event.target = variant->learning_target;
    // The letters typed, without syllable separators ("xi'an" learned as "xian").
    event.typed_code = without_separators(variant->input_code.empty() ? typed_code : variant->input_code);
    event.candidate.text = text;
    event.candidate.code = variant->code;
    event.candidate.syllables = variant->syllables;
    event.candidate.frequency = variant->frequency;
    event.candidate.source_frequency = variant->source_frequency;
    event.candidate.source = variant->provenance.source;
    event.candidate.origin = variant->provenance.origin;
    plan.candidate_preferences.push_back(std::move(event));
}

// The English word `action` is, picked for the whole input.
void append_english_word(CommitLearningPlan& plan, const TextSelectionAction& action) {
    const CandidateCanonicalVariant* variant = primary_variant(action);
    if (!variant || variant->learning_target != LearningTarget::kEnglish) return;
    CandidatePreferenceLearningEvent event;
    event.target = LearningTarget::kEnglish;
    event.typed_code = variant->input_code;
    event.candidate.text = action.text;
    event.candidate.code = variant->input_code;
    event.candidate.source = CandidateSource::kEnglish;
    plan.candidate_preferences.push_back(std::move(event));
}

bool append_sentence_part(SentenceParts& sentence, const std::string& text,
                          const std::string& raw_input, const CandidateCanonicalVariant* variant) {
    if (!variant || variant->learning_target != LearningTarget::kPinyin ||
        variant->provenance.source != CandidateSource::kPinyin || variant->syllables.empty()) {
        return false;
    }
    sentence.text += text;
    sentence.code += without_separators(variant->input_code.empty() ? raw_input : variant->input_code);
    if (!sentence.syllables.empty()) {
        sentence.syllables.push_back(':');
    }
    sentence.syllables += variant->syllables;
    return true;
}

// `segments`, then `final_action` or nothing for `input`.
CommitLearningPlan make_learning_plan(const std::vector<ConvertedSegment>& segments, CompositionScheme scheme,
                                      const std::string& input,
                                      const TextSelectionAction* final_action,
                                      bool include_sentence) {
    CommitLearningPlan plan;
    SentenceParts sentence;
    const CandidateCanonicalVariant* final_variant =
        final_action ? primary_variant(*final_action) : nullptr;
    bool sentence_is_valid =
        include_sentence && scheme == CompositionScheme::kPinyin &&
        (!segments.empty() ||
         (final_variant && final_variant->provenance.origin == CandidateOrigin::kComposed));
    const auto add_group = [&](const Candidate& word) {
        plan.candidate_preferences.push_back({LearningTarget::kWubi, word, word.code});
    };
    for (const ConvertedSegment& segment : segments) {
        for (const auto& word : segment.wubi_picks) add_group(word);
        const CandidateCanonicalVariant* variant = primary_variant(segment);
        append_preference(plan, segment.text, segment.raw_input, variant);
        sentence_is_valid =
            append_sentence_part(sentence, segment.text, segment.raw_input, variant) &&
            sentence_is_valid;
    }
    if (final_action) {
        const CandidateCanonicalVariant* variant = primary_variant(*final_action);
        append_preference(plan, final_action->text, input, variant);
        for (const auto& group : final_action->wubi_words) {
            if (group.picked) add_group(group.word);
        }
        sentence_is_valid = append_sentence_part(sentence, final_action->text,
                                                 input, variant) &&
                            sentence_is_valid;
    }
    if (sentence_is_valid && is_valid_user_dict_text(sentence.text) &&
        is_valid_user_dict_code(sentence.code) &&
        is_valid_user_dict_syllables(sentence.syllables)) {
        CandidatePreferenceLearningEvent event;
        event.target = LearningTarget::kPinyin;
        event.typed_code = sentence.code;
        event.candidate.text = std::move(sentence.text);
        event.candidate.code = std::move(sentence.code);
        event.candidate.syllables = std::move(sentence.syllables);
        event.candidate.source = CandidateSource::kPinyin;
        event.candidate.origin = CandidateOrigin::kComposed;
        plan.candidate_preferences.push_back(std::move(event));
    }
    return plan;
}

CommitLearningPlan make_learning_plan(const CompositionState& state, const TextSelectionAction* final_action,
                                      bool include_sentence) {
    return make_learning_plan(state.converted_segments(), state.active().scheme, state.active().input, final_action,
                              include_sentence);
}

} // namespace

CommitLearningPlan make_candidate_learning_plan(const CompositionState& state,
                                                const TextSelectionAction& final_action) {
    CommitLearningPlan plan = make_learning_plan(state, &final_action, true);
    if (state.converted_segments().empty()) append_english_word(plan, final_action);
    return plan;
}

CommitLearningPlan make_raw_learning_plan(const CompositionState& state) {
    return make_learning_plan(state, nullptr, false);
}

CommitLearningPlan make_converted_learning_plan(const CompositionState& state) {
    return make_segments_learning_plan(state.converted_segments(), state.active().scheme == CompositionScheme::kPinyin);
}

CommitLearningPlan make_segments_learning_plan(const std::vector<ConvertedSegment>& segments, bool whole) {
    // One segment is a sentence only when it was composed, as with a pick; a word is learned as itself.
    const CandidateCanonicalVariant* only = segments.size() == 1 ? primary_variant(segments.front()) : nullptr;
    const bool sentence = segments.size() > 1 || (only && only->provenance.origin == CandidateOrigin::kComposed);
    return make_learning_plan(segments, CompositionScheme::kPinyin, {}, nullptr, whole && sentence);
}

CommitLearningPlan make_partial_raw_learning_plan(const CompositionState& state,
                                                  const TextSelectionAction& partial_action) {
    return make_learning_plan(state, &partial_action, false);
}

} // namespace cxxime
