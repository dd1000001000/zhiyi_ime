// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_COMMIT_LEARNING_H_
#define CXXIME_COMMIT_LEARNING_H_

#include <string>
#include <vector>

#include <cxxime/candidate.h>
#include <cxxime/candidate_selection.h>

namespace cxxime {

class CompositionState;
struct ConvertedSegment;

struct CandidatePreferenceLearningEvent {
    LearningTarget target = LearningTarget::kNone;
    Candidate candidate;
    std::string typed_code;
};

// What one commit teaches the candidate preferences (candidate-ordering.md): each picked word
// under the letters typed for it, and a pinyin sentence picked segment by segment or committed
// as a composed sentence as one more entry (origin kComposed: a sentence in
// learning_pinyin.tsv).
struct CommitLearningPlan {
    std::vector<CandidatePreferenceLearningEvent> candidate_preferences;
    // Issue #64: the letters committed as typed while a typo correction was shown for them
    // (Context::raw_learning_plan): not corrected again (typo_suppressions.h).
    std::string typo_suppression;
    // Issue #126: the keys, when a direct aux reading (CandidateEntry::aux_reading) was picked and the first page's first
    // is a usual candidate, or the other way round; and which of the two was picked.
    std::string aux_choice;
    bool aux_reading_picked = false;

    bool empty() const { return candidate_preferences.empty() && typo_suppression.empty() && aux_choice.empty(); }
};

CommitLearningPlan make_candidate_learning_plan(const CompositionState& state,
                                                const TextSelectionAction& final_action);
CommitLearningPlan make_raw_learning_plan(const CompositionState& state);
// Issue #96: the converted segments alone, nothing typed after them (a sentence locked with Tab): what picking
// them teaches.
CommitLearningPlan make_converted_learning_plan(const CompositionState& state);
// The same of the parts of a pinyin sentence; `whole` false: there is something between them that nothing reads.
CommitLearningPlan make_segments_learning_plan(const std::vector<ConvertedSegment>& segments, bool whole);
CommitLearningPlan make_partial_raw_learning_plan(const CompositionState& state,
                                                  const TextSelectionAction& partial_action);

} // namespace cxxime

#endif // CXXIME_COMMIT_LEARNING_H_
