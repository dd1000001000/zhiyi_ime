// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "candidate_placement.h"

#include <algorithm>

namespace cxxime {

// Nothing matched (neither pinyin nor an English word): the typed text itself is offered. Only for a
// completed query: a failed or degraded one keeps the engine's retry and retention behaviour.
bool typed_text_due(const CompositionState& state, const std::string& input, const TranslationResult& result) {
    return result.entries.empty() && input.size() >= 2 && state.converted_segments().empty() &&
           result.status == TranslationStatus::kSuccess && result.extent.complete &&
           std::all_of(input.begin(), input.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

CandidateEntry typed_text_entry(const std::string& input) {
    Candidate raw;
    raw.text = input;
    raw.source = CandidateSource::kEnglish;
    raw.code = input;
    raw.input_code = input;
    return make_text_candidate_entry(std::move(raw), input.size(), input);
}

void place_slot_requests(std::vector<SlotRequest> requests, std::vector<CandidateEntry>& entries,
                         int limit) {
    std::stable_sort(requests.begin(), requests.end(), [](const SlotRequest& a, const SlotRequest& b) {
        return static_cast<int>(a.priority) > static_cast<int>(b.priority);
    });
    const auto ranked_has = [&](const std::string& text) {
        return std::any_of(entries.begin(), entries.end(),
                           [&](const CandidateEntry& entry) { return entry.candidate.text == text; });
    };
    std::vector<SlotRequest> kept;
    for (SlotRequest& request : requests) {
        const std::string& text = request.entry.candidate.text;
        if (text.empty() || std::any_of(kept.begin(), kept.end(), [&](const SlotRequest& k) {
                return k.entry.candidate.text == text;
            })) {
            continue;
        }
        if (request.yields_to_ranked && ranked_has(text)) continue;
        if (request.never_first && !entries.empty() && entries.front().candidate.text == text) continue;
        kept.push_back(std::move(request));
    }
    entries.erase(std::remove_if(entries.begin(), entries.end(),
                                 [&](const CandidateEntry& entry) {
                                     return std::any_of(kept.begin(), kept.end(), [&](const SlotRequest& k) {
                                         return k.entry.candidate.text == entry.candidate.text;
                                     });
                                 }),
                  entries.end());
    if (entries.empty()) {  // nothing ranked: no first candidate to stay ahead of
        kept.erase(std::remove_if(kept.begin(), kept.end(),
                                  [](const SlotRequest& k) { return k.yields_to_ranked || k.never_first; }),
                   kept.end());
    }

    if (!kept.empty()) {
        // Every place is filled: the requests take theirs, the ranked candidates the rest.
        const std::size_t total = entries.size() + kept.size();
        std::vector<int> owner(total, -1);
        // The place right after the first `count` free ones: the ranked candidates fill those.
        const auto after_ranked = [&](std::size_t count) {
            std::size_t place = 0;
            for (; count > 0 && place < total; ++place) {
                if (owner[place] < 0) --count;
            }
            return place;
        };
        std::size_t pinned = 0;  // the ranked candidates up to the last one pinned by hand
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].candidate.pinned) pinned = i + 1;
        }
        for (std::size_t k = 0; k < kept.size(); ++k) {
            std::size_t place = (std::min)(static_cast<std::size_t>((std::max)(1, kept[k].slot) - 1),
                                           total - 1);
            if (kept[k].yields_to_ranked) {
                // After the ranked first candidate: it takes the first place still free (the
                // requests above this one are placed). One ranked candidate at least leaves a free
                // place after it.
                place = (std::max)(place, after_ranked(1));
            }
            if (kept[k].learned_slot > 0) {
                place = (std::min)(place, (std::max)(static_cast<std::size_t>(kept[k].learned_slot - 1),
                                                     after_ranked(pinned)));
            }
            while (place < total && owner[place] >= 0) ++place;
            if (place == total) {  // past the end: the last free place
                place = total - 1;
                while (owner[place] >= 0) --place;
            }
            owner[place] = static_cast<int>(k);
        }
        std::vector<CandidateEntry> placed;
        placed.reserve(total);
        std::size_t next = 0;
        for (std::size_t place = 0; place < total; ++place) {
            if (owner[place] >= 0) {
                placed.push_back(std::move(kept[static_cast<std::size_t>(owner[place])].entry));
            } else {
                placed.push_back(std::move(entries[next++]));
            }
        }
        entries = std::move(placed);
    }
    if (limit > 0 && static_cast<int>(entries.size()) > limit) {
        entries.resize(static_cast<std::size_t>(limit));
    }
}

}  // namespace cxxime
