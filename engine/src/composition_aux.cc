// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
#include "composition_aux.h"

#include <algorithm>
#include <string>
#include <utility>

#include "slot_aux.h"

namespace cxxime {

// Issue #149: a direct letter at the end and the gather key's two letters belong to the last
// syllable. Only a lead key or uppercase letters can ask for any character in the word.
AuxMatchMode aux_match_mode(const Config& config, const CompositionState& state, bool direct) {
    AuxMatchMode mode = AuxMatchMode::kLast;
    if (!direct && !state.active().aux_gathered) parse_aux_match_mode(config.advanced.aux_code_match, &mode);
    return mode;
}

// The table is the scheme's (AuxCodeTable::shared), taken once for the translation.
AuxConstraint make_aux_constraint(const Config& config, const CompositionState& state, bool direct) {
    AuxConstraint aux;
    // (#97: the gather key pressed for a phrase alone is no aux code.)
    const bool active = state.active().aux_active && !state.active().phrase_gathered();
    if (!config.advanced.aux_code || state.active().scheme != CompositionScheme::kPinyin || !active) {
        return aux;
    }
    AuxScheme scheme = AuxScheme::kComponents;
    if (!parse_aux_scheme(config.advanced.aux_code_scheme, &scheme)) return aux;
    std::shared_ptr<const AuxCodeTable> table = AuxCodeTable::shared(config.advanced.aux_code_scheme);
    if (!table || !table->ready_for(config.advanced.aux_code_scheme)) return aux;
    aux.active = active;
    aux.table = std::move(table);
    aux.scheme = scheme;
    aux.mode = aux_match_mode(config, state, direct);
    if (active) aux.aux = state.active().aux;
    return aux;
}

// The aux table in use, for codes inside the input: no codes yet, and no table when it is not ready.
SlotAuxConstraint slot_aux_table(const Config& config) {
    SlotAuxConstraint slots;
    std::shared_ptr<const AuxCodeTable> table = AuxCodeTable::shared(config.advanced.aux_code_scheme);
    if (config.advanced.aux_code && parse_aux_scheme(config.advanced.aux_code_scheme, &slots.scheme) && table &&
        table->ready_for(config.advanced.aux_code_scheme)) {
        slots.table = std::move(table);
    }
    return slots;
}

// Issue #96: the codes typed inside the input, and with them or a correction's code at the end the characters that
// stay as they are (ActiveSegment::kept, AuxMark::corrected); off as the aux state is.
SlotAuxConstraint make_slot_aux(const Config& config, const CompositionState& state) {
    const ActiveSegment& active = state.active();
    if (active.scheme != CompositionScheme::kPinyin) return {};
    if (active.aux_marks.empty() && active.kept.empty() && !active.aux_corrected) return {};
    SlotAuxConstraint slots = slot_aux_table(config);
    if (!slots.table) return slots;
    const auto add_corrected = [&](std::size_t at, const std::optional<std::string>& character) {
        const auto kept_there = [&](const KeptCharacter& kept) { return kept.at == at; };
        if (character && !character->empty() && std::none_of(active.kept.begin(), active.kept.end(), kept_there)) {
            slots.marks.push_back({at, *character});
        }
    };
    for (const AuxMark& mark : active.aux_marks) {
        if (mark.code.empty()) continue;  // the lead key just typed
        const std::size_t at = letters_end(active.input, mark.at);
        slots.marks.push_back({at, mark.code});
        add_corrected(at, mark.corrected);
    }
    add_corrected(letters_end(active.input, active.input.size()), active.aux_corrected);
    if (slots.marks.empty() && active.aux.empty()) return slots;  // no letter of a code yet: the page stays
    for (const KeptCharacter& character : active.kept) {
        slots.marks.push_back({character.at, character.text, /*kept=*/true});
    }
    std::stable_sort(slots.marks.begin(), slots.marks.end(),
                     [](const SlotAux& a, const SlotAux& b) { return a.at < b.at; });
    return slots;
}

// Issue #96: the entries whose characters lack a code typed inside the input go (a sentence a model or a
// plugin wrote; the translator lists none). The aux state's block counts what is left of it.
void drop_entries_breaking_marks(const SlotAuxConstraint& slots, std::size_t input_size, TranslationResult& result) {
    if (!slots.on()) return;
    const SlotAuxConstraint part_slots = slots.without_kept();
    const auto breaks = [&](const CandidateEntry& entry) {
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        if (!action) return true;
        const std::size_t consumed = action->consumed_input_bytes;
        return !candidate_has_codes(consumed < input_size ? part_slots : slots, entry.candidate, consumed);
    };
    const auto block =
        result.entries.begin() + (std::clamp)(result.aux_block_size, 0, static_cast<int>(result.entries.size()));
    result.aux_block_size -= static_cast<int>(std::count_if(result.entries.begin(), block, breaks));
    result.entries.erase(std::remove_if(result.entries.begin(), result.entries.end(), breaks), result.entries.end());
}

// Whether `text` is in the matching block of `aux` (an empty code: every text).
bool aux_matches(const AuxConstraint& aux, const std::string& text) {
    return aux.aux.empty() || (aux.table && aux.table->match(text, aux.aux, aux.scheme, aux.mode).matched);
}

}  // namespace cxxime
