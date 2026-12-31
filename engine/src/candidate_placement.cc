// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "candidate_placement.h"

#include <algorithm>
#include <deque>

namespace cxxime {

namespace {

// #135. The fixed requests have already taken their places in 'owner'.
// Reserve the manually pinned words where they would have been without
// private alternatives. Then reserve the requested group heads. At each
// remaining slot a pending alternative wins over the next ordinary word.
// Work only on the first page and its small overflow, never the whole table.
void place_follower_groups(std::vector<CandidateEntry>& entries, const std::vector<int>& owner) {
    const std::size_t size = entries.size();
    std::size_t groups = 0;
    for (const auto& entry : entries) groups = (std::max)(groups, static_cast<std::size_t>(entry.follower_group));
    if (!groups) return;
    const auto fixed = [&](std::size_t i) { return !owner.empty() && owner[i] >= 0; };
    std::vector<std::size_t> reserved(size, size);
    std::vector<std::size_t> ordinary, positioned;
    std::vector<std::vector<std::size_t>> tails(groups + 1);
    std::size_t rank = 0;
    for (std::size_t i = 0; i < size; ++i) {
        const auto& entry = entries[i];
        if (fixed(i)) {
            reserved[i] = i;
            continue;
        }
        while (rank < size && fixed(rank)) ++rank;
        if (entry.follower_group && (entry.candidate.word_follower || entry.candidate.source == CandidateSource::kSymbol)) {
            tails[entry.follower_group].push_back(i);
        } else if (entry.candidate.pinned) {
            reserved[rank] = i;
        } else if (entry.follower_position) {
            positioned.push_back(i);
        } else {
            ordinary.push_back(i);
        }
        if (!entry.candidate.word_follower) ++rank;  // built-in emoji count towards the original order
    }
    std::stable_sort(positioned.begin(), positioned.end(), [&](std::size_t a, std::size_t b) {
        return entries[a].follower_position < entries[b].follower_position;
    });
    for (const auto index : positioned) {
        std::size_t place = (std::min)(size, static_cast<std::size_t>(entries[index].follower_position)) - 1;
        while (place < size && reserved[place] != size) ++place;
        if (place == size) {
            place = size - 1;
            while (reserved[place] != size) --place;
        }
        reserved[place] = index;
    }

    std::deque<std::size_t> pending;
    std::vector<std::size_t> order;
    order.reserve(size);
    auto next = ordinary.begin();
    for (std::size_t i = 0; i < size; ++i) {
        std::size_t at = reserved[i];
        if (at == size && !pending.empty()) {
            at = pending.front();
            pending.pop_front();
        } else if (at == size && next != ordinary.end()) {
            at = *next++;
        } else if (at == size) {
            // Not enough words to reach the requested slot. Bring the next
            // group forward instead of leaving a hole or moving a shortcut.
            auto head = std::find_if(reserved.begin() + i + 1, reserved.end(), [&](std::size_t k) {
                return k != size && !fixed(k) && entries[k].follower_position;
            });
            if (head == reserved.end()) {
                head = std::find_if(reserved.begin() + i + 1, reserved.end(), [size](std::size_t k) { return k != size; });
            }
            if (head == reserved.end()) return;  // incomplete group, retain the original order
            at = *head;
            *head = size;
        }
        const auto group = entries[at].follower_group;
        if (group && !tails[group].empty()) {
            pending.insert(pending.end(), tails[group].begin(), tails[group].end());
            tails[group].clear();
        }
        order.push_back(at);
    }
    std::vector<CandidateEntry> placed;
    placed.reserve(size);
    for (const auto index : order) placed.push_back(std::move(entries[index]));
    entries = std::move(placed);
}

}  // namespace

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

// Display labels may be the same for different multi-line outputs, or for a Wubi
// prefix and a phrase covering all the keys. Compare what selection actually does.
bool same_slot_text(const CandidateEntry& a, const CandidateEntry& b) {
    if (a.candidate.text != b.candidate.text) return false;
    const auto* x = std::get_if<TextSelectionAction>(&a.selection);
    const auto* y = std::get_if<TextSelectionAction>(&b.selection);
    if (!x || !y) return x == y;
    if (a.candidate.source == CandidateSource::kPhrase || b.candidate.source == CandidateSource::kPhrase ||
        a.candidate.source == CandidateSource::kWubi || b.candidate.source == CandidateSource::kWubi) {
        return x->text == y->text && x->consumed_input_bytes == y->consumed_input_bytes;
    }
    return true;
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
                return same_slot_text(k.entry, request.entry);
            })) {
            continue;
        }
        if (request.yields_to_ranked && ranked_has(text)) continue;
        if (request.never_first && !entries.empty() && entries.front().candidate.text == text) continue;
        kept.push_back(std::move(request));
    }
    // A shortcut can also be the anchor itself. Keep its alternatives
    // attached to the surviving occurrence instead of dropping the group.
    for (SlotRequest& request : kept) {
        const auto head = std::find_if(entries.begin(), entries.end(), [&](const CandidateEntry& e) {
            return e.follower_group && !e.candidate.word_follower && e.candidate.source != CandidateSource::kSymbol &&
                   same_slot_text(e, request.entry);
        });
        if (head != entries.end()) request.entry.follower_group = head->follower_group;
    }
    entries.erase(std::remove_if(entries.begin(), entries.end(),
                                 [&](const CandidateEntry& entry) {
                                     return std::any_of(kept.begin(), kept.end(), [&](const SlotRequest& k) {
                                         return same_slot_text(k.entry, entry);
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
        // Templates and built-ins take the next free places without displacing a user's shortcut,
        // pinned word or explicitly positioned follower group. Compact towards the
        // front when the list is short, keeping output order even at the end.
        std::vector<bool> pinned_reserved;
        for (std::size_t k = 0; k < kept.size(); ++k) {
            if (kept[k].priority == PlacementPriority::kTemplate || kept[k].priority == PlacementPriority::kBuiltinPhrase) {
                std::size_t stop = k;
                while (stop < kept.size() && kept[stop].priority == kept[k].priority) ++stop;
                // Give manual pins real places. Merely leaving their slots empty would
                // still shift them when a template occupies an earlier ranked slot.
                // owner >= kept.size() refers to an entry in the original ranked list.
                std::size_t rank = 0;
                for (std::size_t i = 0; i < entries.size(); ++i) {
                    if (entries[i].candidate.word_follower || (!pinned_reserved.empty() && pinned_reserved[i])) continue;
                    while (owner[rank] >= 0) ++rank;
                    if (entries[i].candidate.pinned) {
                        owner[rank] = static_cast<int>(kept.size() + i);
                        if (pinned_reserved.empty()) pinned_reserved.resize(entries.size());
                        pinned_reserved[i] = true;
                    }
                    ++rank;
                }
                std::vector<bool> reserved(total);
                std::vector<std::size_t> available;
                for (const auto& e : entries) {
                    if (e.candidate.pinned || e.follower_position <= 0) continue;
                    std::size_t pos = (std::min)(total, static_cast<std::size_t>(e.follower_position)) - 1;
                    while (pos < total && (reserved[pos] || owner[pos] >= 0)) ++pos;
                    if (pos == total) {
                        do { --pos; } while (reserved[pos] || owner[pos] >= 0);
                    }
                    reserved[pos] = true;
                }
                for (std::size_t i = 0; i < total; ++i) {
                    if (owner[i] < 0 && !reserved[i]) available.push_back(i);
                }
                std::stable_sort(kept.begin() + k, kept.begin() + stop, [](const SlotRequest& a, const SlotRequest& b) {
                    return a.slot < b.slot;
                });
                std::size_t at = 0;
                for (; k < stop; ++k) {
                    const auto wanted = static_cast<std::size_t>((std::max)(1, kept[k].slot) - 1);
                    while (at + (stop - k) < available.size() && available[at] < wanted) ++at;
                    owner[available[at++]] = static_cast<int>(k);
                }
                --k;
                continue;
            }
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
                const auto index = static_cast<std::size_t>(owner[place]);
                placed.push_back(index < kept.size() ? std::move(kept[index].entry)
                                                     : std::move(entries[index - kept.size()]));
            } else {
                while (!pinned_reserved.empty() && pinned_reserved[next]) ++next;
                placed.push_back(std::move(entries[next++]));
            }
        }
        entries = std::move(placed);
        place_follower_groups(entries, owner);
    } else {
        place_follower_groups(entries, {});
    }
    if (limit > 0 && static_cast<int>(entries.size()) > limit) {
        entries.resize(static_cast<std::size_t>(limit));
    }
}

}  // namespace cxxime
