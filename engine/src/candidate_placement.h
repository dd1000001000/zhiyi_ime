// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Candidates at fixed places on the page (docs/candidate-ordering.md): the user's custom phrases
// (phrases.ini, "dh,1=..."), the date and time (rq / sj / xq), an English word typed in Chinese
// mode (english.position_in_pinyin), the user's own long word not typed to the end yet (issue #119,
// Engine::own_word_request), the English lane's sentence (F2) and a typo correction (issue #64 step 2,
// pinyin_typo.h; the translator asks for it). They go in after the ranking (the
// translator's order, learning, the user's manual order, the context model), which never sees or
// moves them, on the first page only; the later pages come from the paging pool
// (Engine::translate_later_page).
#ifndef CXXIME_CANDIDATE_PLACEMENT_H_
#define CXXIME_CANDIDATE_PLACEMENT_H_

#include <string>
#include <vector>

#include <cxxime/composition_state.h>
#include <cxxime/translation_result.h>

namespace cxxime {

// PlacementPriority and SlotRequest: translation_result.h (a translator asks for slots too).

bool same_slot_text(const CandidateEntry& a, const CandidateEntry& b);

// Puts each request at its slot, the highest priority first (equal ones in order); a slot taken
// passes to the next free one, and one past the end goes last. A ranked candidate with the text
// of a request goes (shown once), as does a lower request with the text of a higher one; a request
// that yields_to_ranked goes instead when a ranked candidate has its text or none is ranked, and one
// that is never_first when the first ranked candidate has its text or none is ranked. One with a learned_slot goes
// there when that is better, never before a ranked candidate pinned by hand. The
// ranked candidates fill the other places in their order; the list is then cut to `limit` (0:
// not cut): the candidates pushed out reappear on the next page.
void place_slot_requests(std::vector<SlotRequest> requests, std::vector<CandidateEntry>& entries,
                         int limit);

// Nothing matched `input`, neither pinyin nor an English word: the page offers the typed letters themselves.
bool typed_text_due(const CompositionState& state, const std::string& input, const TranslationResult& result);
CandidateEntry typed_text_entry(const std::string& input);

}  // namespace cxxime

#endif  // CXXIME_CANDIDATE_PLACEMENT_H_
