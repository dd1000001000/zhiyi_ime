// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "slot_aux.h"

#include <algorithm>
#include <functional>

namespace cxxime {

namespace {

std::vector<std::string> split_reading(const std::string& syllables) {
    std::vector<std::string> parts;
    for (std::size_t begin = 0; begin < syllables.size();) {
        const std::size_t end = (std::min)(syllables.find(':', begin), syllables.size());
        parts.push_back(syllables.substr(begin, end - begin));
        begin = end + 1;
    }
    return parts;
}

}  // namespace

SpanLookupLimits every_character_limits() {
    constexpr std::uint32_t kEveryReading = 4096;  // more than any syllable has
    SpanLookupLimits limits;
    limits.max_range_queries = 1;
    limits.max_entry_scans = kEveryReading;
    limits.max_results = kEveryReading;
    limits.max_candidates_per_range = kEveryReading;
    return limits;
}

std::vector<std::string> utf8_characters(const std::string& text) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < text.size();) {
        std::size_t n = 1;
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c >= 0xF0) n = 4;
        else if (c >= 0xE0) n = 3;
        else if (c >= 0xC0) n = 2;
        out.push_back(text.substr(i, n));
        i += n;
    }
    return out;
}

std::size_t letters_end(const std::string& input, std::size_t at) {
    at = (std::min)(at, input.size());
    while (at > 0 && input[at - 1] == '\'') --at;
    return at;
}

bool has_codes(const SlotAuxConstraint& slots, const std::string& character, const std::vector<std::string>& codes) {
    return std::all_of(codes.begin(), codes.end(), [&](const std::string& code) {
        if (SlotAux{0, code}.is_character()) return character == code;
        return slots.table && slots.table->match(character, code, slots.scheme, AuxMatchMode::kLast).matched;
    });
}

std::string slots_key(const std::string& input, const SlotAuxConstraint& slots, bool whole_syllables) {
    const std::string key = slots.on() ? input + '\x1f' + slots.key() : input;
    return whole_syllables ? key + '\x1e' : key;
}

std::string codes_key(const SlotCodeList& codes, std::size_t first, std::size_t count) {
    std::string key;
    bool any = false;
    for (std::size_t i = first; i < first + count && i < codes.size(); ++i) {
        for (const std::string& code : codes[i]) {
            key += code + '+';
            any = true;
        }
        key += ',';
    }
    return any ? key : std::string();
}

std::optional<SlotCodeList> path_slot_codes(const SlotAuxConstraint& slots, const std::string& input,
                                            const std::vector<std::uint16_t>& input_lengths) {
    SlotCodeList codes(input_lengths.size());
    std::vector<std::size_t> ends;
    std::size_t end = 0;
    for (const std::uint16_t length : input_lengths) ends.push_back(letters_end(input, end += length));
    for (const SlotAux& mark : slots.marks) {
        if (ends.empty() || mark.at > ends.back()) continue;
        const auto found = std::find(ends.begin(), ends.end(), mark.at);
        if (found == ends.end()) return std::nullopt;
        codes[static_cast<std::size_t>(found - ends.begin())].push_back(mark.code);
    }
    return codes;
}

bool word_has_codes(const SlotAuxConstraint& slots, const SlotCodeList& codes, std::size_t first,
                    const std::string& text) {
    const std::vector<std::string> characters = utf8_characters(text);
    for (std::size_t i = first; i < codes.size(); ++i) {
        if (codes[i].empty()) continue;
        if (i - first >= characters.size()) break;
        if (!has_codes(slots, characters[i - first], codes[i])) return false;
    }
    return true;
}

void keep_words_with_codes(const SlotAuxConstraint& slots, const SlotCodeList& codes, std::size_t first,
                           std::vector<Candidate>& words) {
    words.erase(std::remove_if(words.begin(), words.end(),
                               [&](const Candidate& word) { return !word_has_codes(slots, codes, first, word.text); }),
                words.end());
}

bool candidate_has_codes(const SlotAuxConstraint& slots, const Candidate& candidate, std::size_t consumed) {
    const std::vector<std::string> characters = utf8_characters(candidate.text);
    return std::all_of(slots.marks.begin(), slots.marks.end(), [&](const SlotAux& mark) {
        if (mark.at > consumed) return true;
        const auto& ends = candidate.typed_ends;
        const auto found = std::find(ends.begin(), ends.end(), mark.at);
        return found != ends.end() && ends.size() == characters.size() &&
               has_codes(slots, characters[static_cast<std::size_t>(found - ends.begin())], {mark.code});
    });
}

SlotAuxFilter::SlotAuxFilter(const SlotAuxConstraint& slots, const std::string& input, SyllableGraph graph)
    : slots_(slots.within(input.size())), input_(input), graph_(std::move(graph)), reached_(input.size() + 1, 0) {
    reached_[0] = 1;
    for (const auto& [begin, edges] : graph_) {  // rising: every way to `begin` is known here
        if (!reached_[begin]) continue;
        for (const auto& [next, spelled] : edges) {
            if (spelled.empty() || !uncut(begin, letters_end(input_, next))) continue;
            reached_[next] = 1;
            read_end_ = (std::max)(read_end_, next);
        }
    }
}

bool SlotAuxFilter::uncut(std::size_t begin, std::size_t end) const {
    return std::none_of(slots_.marks.begin(), slots_.marks.end(),
                        [&](const SlotAux& mark) { return begin < mark.at && mark.at < end; });
}

bool SlotAuxFilter::align(Candidate& candidate) const {
    candidate.typed_ends.clear();
    const std::vector<std::string> syllables = split_reading(candidate.syllables);
    const std::vector<std::string> characters = utf8_characters(candidate.text);
    if (read_end_ == 0 || syllables.empty() || syllables.size() != characters.size()) return false;
    std::vector<std::uint16_t> ends(syllables.size(), 0);
    // Syllable i from the byte `position` on; `dead`: tried and leads nowhere.
    std::vector<std::vector<std::uint8_t>> dead(syllables.size(), std::vector<std::uint8_t>(input_.size() + 1, 0));
    const std::function<bool(std::size_t, std::size_t)> read = [&](std::size_t i, std::size_t position) {
        if (position == read_end_) {
            // The syllables of a longer word go on past the letters typed.
            const std::size_t end = letters_end(input_, read_end_);
            std::fill(ends.begin() + static_cast<std::ptrdiff_t>(i), ends.end(), static_cast<std::uint16_t>(end));
            return true;
        }
        if (i == syllables.size() || dead[i][position]) return false;
        dead[i][position] = 1;
        const auto edges = graph_.find(position);
        if (edges == graph_.end()) return false;
        for (const auto& [next, spelled] : edges->second) {
            const std::size_t end = letters_end(input_, next);
            if (!uncut(position, end) || std::none_of(spelled.begin(), spelled.end(), [&](const SyllableEdge& edge) {
                    return edge.syllable == syllables[i];
                })) {
                continue;
            }
            const bool coded = std::all_of(slots_.marks.begin(), slots_.marks.end(), [&](const SlotAux& mark) {
                return mark.at != end || has_codes(slots_, characters[i], {mark.code});
            });
            ends[i] = static_cast<std::uint16_t>(end);
            if (coded && read(i + 1, next)) return true;
        }
        return false;
    };
    if (!read(0, 0)) return false;
    candidate.typed_ends = std::move(ends);
    return true;
}

void SlotAuxFilter::keep_matches(std::vector<Candidate>& candidates) const {
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                    [&](Candidate& candidate) { return !align(candidate); }),
                     candidates.end());
}

std::vector<std::string> SlotAuxFilter::syllables_ending_at(std::size_t at) const {
    std::vector<std::string> syllables;
    for (const auto& [begin, edges] : graph_) {
        if (!reached_[begin]) continue;
        for (const auto& [next, spelled] : edges) {
            if (letters_end(input_, next) != at || !uncut(begin, at)) continue;
            for (const SyllableEdge& edge : spelled) {
                if (std::find(syllables.begin(), syllables.end(), edge.syllable) == syllables.end()) {
                    syllables.push_back(edge.syllable);
                }
            }
        }
    }
    return syllables;
}

}  // namespace cxxime
