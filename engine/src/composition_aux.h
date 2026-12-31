// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// The aux codes in effect for a composition (aux_code.h): the one after the input and those typed inside it.
#pragma once

#include <cstddef>
#include <string>

#include <cxxime/composition_state.h>
#include <cxxime/config.h>
#include <cxxime/translation_result.h>

namespace cxxime {

AuxMatchMode aux_match_mode(const Config& config, const CompositionState& state, bool direct = false);
AuxConstraint make_aux_constraint(const Config& config, const CompositionState& state, bool direct = false);
SlotAuxConstraint slot_aux_table(const Config& config);
SlotAuxConstraint make_slot_aux(const Config& config, const CompositionState& state);
void drop_entries_breaking_marks(const SlotAuxConstraint& slots, std::size_t input_size, TranslationResult& result);
bool aux_matches(const AuxConstraint& aux, const std::string& text);

}  // namespace cxxime
