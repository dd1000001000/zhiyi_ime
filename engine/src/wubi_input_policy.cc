// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/wubi_input_policy.h>

#include <cxxime/table_keys.h>

namespace cxxime {

namespace {

bool first_candidate_is_wubi(const TranslationResult& result) {
    return !result.entries.empty() &&
           result.entries.front().candidate.source == CandidateSource::kWubi;
}

bool no_candidates(const TranslationResult& result) {
    return result.entries.empty() && result.extent.known_count == 0 &&
           result.extent.state == CandidateExtentState::kExhausted;
}

} // namespace

WubiFifthKeyAction WubiInputPolicy::fifth_key_action(CompositionScheme scheme,
                                                     const std::string& active_input,
                                                     std::size_t cursor,
                                                     const TranslationResult& result,
                                                     const Config& config,
                                                     char code_key,
                                                     bool code_continues) {
    if (config.wubi_sentence_input()) return WubiFifthKeyAction::kNone;
    const bool wubi_mode = scheme == CompositionScheme::kWubi;
    if (code_key != 0 && !code_continues && wubi_mode && cursor == active_input.size() &&
        first_candidate_is_wubi(result)) {
        return WubiFifthKeyAction::kCommitFirstAndRestart;
    }
    if (code_key == 0 || active_input.size() != full_code_length(config) ||
        cursor != active_input.size()) {
        return WubiFifthKeyAction::kNone;
    }
    // A unique full code that did not commit itself (auto_commit_unique off) commits here too.
    if (config.table.commit_on_overflow && wubi_mode && first_candidate_is_wubi(result)) {
        return WubiFifthKeyAction::kCommitFirstAndRestart;
    }
    // empty_code "hint" (and "clear", whose code is gone before): the key starts a new code;
    // "keep": it is added to the code.
    if (config.table.empty_code != "keep" && wubi_mode && no_candidates(result)) {
        return WubiFifthKeyAction::kRestartAfterMiss;
    }
    return WubiFifthKeyAction::kNone;
}

bool WubiInputPolicy::looks_ahead(CompositionScheme scheme, const std::string& active_input, std::size_t cursor,
                                  const TranslationResult& result, const Config& config) {
    return !config.wubi_sentence_input() && config.table.commit_before_empty_code && scheme == CompositionScheme::kWubi && !active_input.empty() && cursor == active_input.size() &&
           active_input.size() < full_code_length(config) && first_candidate_is_wubi(result);
}

// A unique full code (four keys in Wubi 86) commits itself: only the code's one Wubi candidate on
// the page. A custom phrase (快捷短语) the user gave the same code is a second entry, so that code does not commit and
// shows both (2 candidates): the phrase must stay reachable, and committing the word would hide
// the phrase the user defined for that very code (decided 2026-12-12, D6).
bool WubiInputPolicy::should_auto_commit(CompositionScheme scheme,
                                         const std::string& active_input,
                                         const TranslationResult& result,
                                         const Config& config) {
    return !config.wubi_sentence_input() && config.table.auto_commit_unique && scheme == CompositionScheme::kWubi &&
           active_input.size() == full_code_length(config) && result.entries.size() == 1 &&
           result.extent.known_count == 1 &&
           result.extent.state == CandidateExtentState::kExhausted &&
           first_candidate_is_wubi(result);
}

bool WubiInputPolicy::should_clear_empty_code(CompositionScheme scheme,
                                              const TranslationResult& result,
                                              const Config& config) {
    return !config.wubi_sentence_input() && config.table.empty_code == "clear" && scheme == CompositionScheme::kWubi &&
           no_candidates(result);
}

} // namespace cxxime
