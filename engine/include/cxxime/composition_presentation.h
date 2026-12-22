// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_COMPOSITION_PRESENTATION_H_
#define CXXIME_COMPOSITION_PRESENTATION_H_

#include <cstddef>
#include <string>
#include <vector>

#include <cxxime/composition_state.h>

namespace cxxime {

class PinyinResourceSet;

struct CompositionPresentation {
    std::string logical_preedit;
    std::string display_preedit;
    std::string preview_preedit;
    std::size_t cursor_bytes = 0;
    std::size_t converted_prefix_bytes = 0;
    std::size_t display_cursor_bytes = 0;
    std::size_t display_converted_prefix_bytes = 0;
    std::size_t focused_preedit_start_bytes = 0;
    std::size_t focused_preedit_end_bytes = 0;
    // F1 aux state: the lead key and the letters at the end of all three texts (the cursor after
    // them); or the uppercase letters typed as the aux code (aux_letter_bytes below); 0 otherwise.
    std::size_t aux_suffix_bytes = 0;
    // Issue #64: the typed keys the highlighted candidate reads as other letters, bytes
    // [corrected_start_bytes, corrected_end_bytes) of display_preedit (drawn faded); equal: none.
    std::size_t corrected_start_bytes = 0;
    std::size_t corrected_end_bytes = 0;

    bool fits_transport() const;
};

// Issue #96: the codes inside the input show where they were typed, with a boundary after them
// ("zhen`js'xian"), and cut the syllables as an apostrophe does.
CompositionPresentation derive_composition_presentation(const CompositionState& state);
// `word_boundaries` (F2 中英混输, optional): where the highlighted candidate separates the active
// input (TextSelectionAction::preedit_boundaries); when given and not empty they replace the
// syllable path.
// `aux_letter_bytes` (F1, Engine::typed_aux_input_bytes): the last bytes of the active input are
// uppercase letters typed as the aux code ("shiR"). User 2026-12-09: they show as the lead key's
// letters do, the aux suffix: no syllable boundary before or in them, never in the focus, and
// aux_suffix_bytes is their length. Ignored in the aux state and when not a strict tail.
// `corrected_keys` (issue #64, optional): the keys of the active input the highlighted candidate
// reads as other letters (TextSelectionAction::corrected_keys), given back as
// corrected_start_bytes / corrected_end_bytes.
// `spaced_words` (engine.auto_space, Context::word_spacing().on): the confirmed parts spaced as a commit
// spaces them (word_gap.h).
CompositionPresentation derive_composition_presentation(const CompositionState& state,
                                                        const PinyinResourceSet* pinyin_resources,
                                                        std::size_t focused_input_bytes,
                                                        bool show_syllable_boundaries,
                                                        const std::string& preferred_syllables = {},
                                                        bool terminal_completion = false,
                                                        bool enable_fuzzy = true,
                                                        uint16_t fuzzy_groups = 0x3FF,
                                                        const std::vector<std::size_t>* word_boundaries = nullptr,
                                                        std::size_t aux_letter_bytes = 0,
                                                        const std::vector<std::size_t>* corrected_keys = nullptr,
                                                        bool spaced_words = false);

} // namespace cxxime

#endif // CXXIME_COMPOSITION_PRESENTATION_H_
