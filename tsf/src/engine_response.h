// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_ENGINE_RESPONSE_H_
#define CXXIME_TSF_ENGINE_RESPONSE_H_

#include <cstddef>
#include <string>

#include <cxxime/candidate_presentation.h>
#include <cxxime/ipc_protocol.h>

#include "preedit_mode.h"
#include "typed_keys.h"

namespace cxxime_tsf {

struct DecodedEnginePresentation {
    std::string preedit;  // the display preedit in UTF-8, whole (IPCResponse::long_text)
    PreeditText logical_preedit;
    PreeditText display_preedit;
    std::size_t display_focused_preedit_start_bytes = 0;
    std::size_t display_focused_preedit_end_bytes = 0;
    bool has_syllable_boundaries = false;
    bool letter_labels = false;  // V mode: candidates labelled a, b, c ...
    // PR #88: English begun by Shift+letter, nothing to offer (PreeditPresentationFlag::CompositionOnly).
    bool composition_only = false;
    bool sentence = false;  // issue #103: its words are being edited (PreeditPresentationFlag::Sentence)
    // F1 aux codes: bytes at the end of the display preedit that are the lead key and letters
    // (also in PreeditText::aux_suffix of both texts, in UTF-16 units), and whether they match no
    // candidate (nothing is highlighted; Enter and Finalize commit the typed text).
    std::size_t aux_suffix_bytes = 0;
    bool aux_error = false;
    // Issue #64: bytes of the display preedit (also PreeditText::corrected_keys of both texts, in units).
    cxxime::KeyRanges corrected_keys;
    cxxime::CandidatePresentationPage candidates;
};

bool decode_engine_presentation(const cxxime::IPCResponse& response,
                                DecodedEnginePresentation* presentation);
bool decode_engine_commit_text(const cxxime::IPCResponse& response, std::wstring* commit_text);
// For TypedKeys: no text when the preedit cannot be read.
CompositionAnswer composition_answer(const cxxime::IPCResponse& response);

} // namespace cxxime_tsf

#endif // CXXIME_TSF_ENGINE_RESPONSE_H_
