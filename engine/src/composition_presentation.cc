// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/composition_presentation.h>

#include <algorithm>
#include <vector>

#include <cxxime/input_limits.h>
#include <cxxime/pinyin_resource.h>

#include "pinyin_path_filter.h"

namespace cxxime {

namespace {

// The active input as shown: the codes inside it (#96) and, with `boundaries` (sorted), an apostrophe between
// the syllables.
struct ActiveText {
    std::string text;
    // Where the input's byte (or its end) is in `text`: before and after the apostrophe there; both right after
    // a code there.
    std::vector<std::size_t> before;
    std::vector<std::size_t> after;
};

ActiveText active_text(const ActiveSegment& active, const std::vector<std::size_t>* boundaries) {
    ActiveText shown;
    const std::string& input = active.input;
    for (std::size_t at = 0; at <= input.size(); ++at) {
        const AuxMark* mark = active.mark_at(at);
        if (mark) shown.text += mark->text();
        shown.before.push_back(shown.text.size());
        const bool boundary = boundaries && at > 0 && at < input.size() && input[at - 1] != '\'' &&
                              (mark ? input[at] != '\''
                                    : std::binary_search(boundaries->begin(), boundaries->end(), at));
        if (boundary) shown.text += '\'';
        shown.after.push_back(mark ? shown.before.back() : shown.text.size());
        if (at < input.size()) shown.text += input[at];
    }
    return shown;
}

} // namespace

bool CompositionPresentation::fits_transport() const {
    return logical_preedit.size() < kCandidateTextCapacity &&
           display_preedit.size() < kCandidateTextCapacity &&
           preview_preedit.size() < kCandidateTextCapacity &&
           cursor_bytes <= logical_preedit.size() &&
           converted_prefix_bytes <= logical_preedit.size() &&
           display_cursor_bytes <= display_preedit.size() &&
           display_converted_prefix_bytes <= display_preedit.size() &&
           focused_preedit_start_bytes <= focused_preedit_end_bytes &&
           focused_preedit_end_bytes <= display_preedit.size() &&
           aux_suffix_bytes <= logical_preedit.size() - converted_prefix_bytes &&
           key_ranges_within(corrected_keys, 0, display_preedit.size()).size() == corrected_keys.size();
}

CompositionPresentation derive_composition_presentation(const CompositionState& state) {
    return derive_composition_presentation(state, nullptr, state.active().input.size(), false);
}

CompositionPresentation derive_composition_presentation(const CompositionState& state,
                                                        const PinyinResourceSet* pinyin_resources,
                                                        std::size_t focused_input_bytes,
                                                        bool show_syllable_boundaries,
                                                        const std::string& preferred_syllables,
                                                        bool terminal_completion,
                                                        bool enable_fuzzy,
                                                        uint16_t fuzzy_groups,
                                                        const std::vector<std::size_t>* word_boundaries,
                                                        std::size_t aux_letter_bytes,
                                                        const std::vector<std::size_t>* corrected_keys,
                                                        bool spaced_words) {
    CompositionPresentation presentation;
    // The segments as they will be committed (engine.auto_space), without the space a commit may put
    // before them (the character before the caret is not shown).
    presentation.logical_preedit = state.converted_text(WordSpacing{spaced_words, {}});
    presentation.converted_prefix_bytes = presentation.logical_preedit.size();
    const ActiveText plain = active_text(state.active(), nullptr);
    presentation.logical_preedit += plain.text;
    presentation.preview_preedit = presentation.logical_preedit;
    presentation.cursor_bytes = presentation.converted_prefix_bytes + plain.after[state.active().cursor];

    std::vector<std::size_t> boundaries;
    const std::string& active_input = state.active().input;
    const auto is_upper = [](char ch) { return ch >= 'A' && ch <= 'Z'; };
    // F1: uppercase letters typed as the aux code (user 2026-12-09: shown like the lead key's
    // letters) start here; the input's end when there are none.
    const std::size_t aux_begin =
        !state.active().aux_active && aux_letter_bytes > 0 && aux_letter_bytes < active_input.size()
            ? active_input.size() - aux_letter_bytes
            : active_input.size();
    focused_input_bytes = (std::min)(focused_input_bytes, aux_begin);
    if (show_syllable_boundaries && word_boundaries && !word_boundaries->empty()) {
        // F2 中英混输: the highlighted candidate's own pieces (an English word whole).
        for (const std::size_t at : *word_boundaries) {
            if (at > 0 && at < active_input.size()) boundaries.push_back(at);
        }
        std::sort(boundaries.begin(), boundaries.end());
        boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
    } else if (pinyin_resources && show_syllable_boundaries &&
        std::any_of(active_input.begin(), active_input.end(), is_upper)) {
        // User 2026-12-08: an uppercase letter (Shift+letter) is a literal one-letter segment
        // (ni'hao'W); each lowercase part shows its own syllables.
        SyllabifierOptions options;
        options.enable_fuzzy = enable_fuzzy;
        options.fuzzy_groups = fuzzy_groups;
        options.enable_terminal_completion = terminal_completion;
        options.collect_path_metadata = true;
        std::size_t at = 0;
        while (at < active_input.size()) {
            std::size_t end = at + 1;
            if (!is_upper(active_input[at])) {
                while (end < active_input.size() && !is_upper(active_input[end]) && !state.active().mark_at(end)) ++end;
                const SegmentResult part = pinyin_resources->segment(active_input.substr(at, end - at), nullptr, options);
                const auto path = std::find_if(part.paths.begin(), part.paths.end(), [&](const SegmentedPath& candidate) {
                    std::size_t consumed = 0;
                    for (uint16_t length : candidate.input_lengths) consumed += length;
                    return !candidate.syllables.empty() && consumed == end - at;
                });
                if (path != part.paths.end()) {
                    std::size_t boundary = at;
                    for (std::size_t index = 0; index + 1 < path->input_lengths.size(); ++index) {
                        boundary += path->input_lengths[index];
                        boundaries.push_back(boundary);
                    }
                }
            }
            if (end < active_input.size()) boundaries.push_back(end);
            at = end;
        }
    } else if (pinyin_resources && show_syllable_boundaries && !state.active().input.empty()) {
        SyllabifierOptions options;
        options.enable_fuzzy = enable_fuzzy;
        options.fuzzy_groups = fuzzy_groups;
        options.enable_terminal_completion = terminal_completion;
        options.collect_path_metadata = true;
        // #96: every reading ends a syllable at each code inside the input: full pinyin reads a separator
        // there, a shuangpin reading that does not is left out.
        std::vector<std::size_t> marks;
        for (const AuxMark& mark : state.active().aux_marks) marks.push_back(mark.at);
        const bool shuangpin = pinyin_resources->kind() == PinyinSchemeKind::kShuangpin;
        const MarkedInput marked =
            with_mark_separators(active_input, shuangpin ? std::vector<std::size_t>{} : marks);
        std::size_t focus = marked.from_plain(focused_input_bytes);
        const SegmentResult segmented = pinyin_resources->segment(marked.text, nullptr, options);
        const auto ends_at = [](const SegmentedPath& candidate, std::size_t at) {
            std::size_t consumed = 0;
            for (uint16_t length : candidate.input_lengths) {
                consumed += length;
                if (consumed >= at) break;
            }
            return consumed == at;
        };
        std::vector<std::string> preferred_path;
        std::size_t begin = 0;
        while (begin < preferred_syllables.size()) {
            const std::size_t end = preferred_syllables.find(':', begin);
            preferred_path.push_back(preferred_syllables.substr(begin, end - begin));
            if (end == std::string::npos) {
                break;
            }
            begin = end + 1;
        }
        auto has_consistent_metadata = [&](const SegmentedPath& candidate) {
            if (candidate.syllables.empty() ||
                candidate.syllables.size() != candidate.spelling_types.size() ||
                candidate.syllables.size() != candidate.input_lengths.size()) {
                return false;
            }
            std::size_t consumed = 0;
            for (uint16_t length : candidate.input_lengths) {
                consumed += length;
            }
            return consumed == marked.text.size() &&
                   (!shuangpin || std::all_of(marks.begin(), marks.end(),
                                              [&](std::size_t at) { return ends_at(candidate, at); }));
        };
        auto contains_focus_boundary = [&](const SegmentedPath& candidate) {
            return focus >= marked.text.size() || (focus > 0 && ends_at(candidate, focus));
        };
        auto is_natural = [&](const SegmentedPath& candidate) {
            return has_consistent_metadata(candidate) &&
                   std::all_of(candidate.spelling_types.begin(), candidate.spelling_types.end(),
                               [](uint8_t type) { return type <= kFuzzySpelling; });
        };
        auto matches_preferred = [&](const SegmentedPath& candidate) {
            if (preferred_path.empty() || preferred_path.size() > candidate.syllables.size() ||
                !std::equal(preferred_path.begin(), preferred_path.end(),
                            candidate.syllables.begin())) {
                return false;
            }
            if (focus >= marked.text.size()) {
                return preferred_path.size() == candidate.syllables.size();
            }
            std::size_t consumed = 0;
            for (std::size_t index = 0; index < preferred_path.size(); ++index) {
                consumed += candidate.input_lengths[index];
            }
            return consumed == focus;
        };
        auto path = std::find_if(segmented.paths.begin(), segmented.paths.end(),
                                 [&](const SegmentedPath& candidate) {
                                     return is_natural(candidate) && matches_preferred(candidate);
                                 });
        if (path == segmented.paths.end()) {
            path = std::find_if(segmented.paths.begin(), segmented.paths.end(),
                                [&](const SegmentedPath& candidate) {
                                    return has_consistent_metadata(candidate) &&
                                           matches_preferred(candidate);
                                });
        }
        if (path == segmented.paths.end()) {
            path =
                std::find_if(segmented.paths.begin(), segmented.paths.end(),
                             [&](const SegmentedPath& candidate) {
                                 return is_natural(candidate) && contains_focus_boundary(candidate);
                             });
        }
        if (path == segmented.paths.end()) {
            path = std::find_if(segmented.paths.begin(), segmented.paths.end(),
                                [&](const SegmentedPath& candidate) {
                                    return has_consistent_metadata(candidate) &&
                                           contains_focus_boundary(candidate);
                                });
        }
        if (path == segmented.paths.end() && focus < marked.text.size()) {
            focused_input_bytes = active_input.size();
            path = std::find_if(segmented.paths.begin(), segmented.paths.end(), is_natural);
            if (path == segmented.paths.end()) {
                path = std::find_if(segmented.paths.begin(), segmented.paths.end(),
                                    has_consistent_metadata);
            }
        }
        if (path != segmented.paths.end()) {
            std::size_t boundary = 0;
            for (std::size_t index = 0; index + 1 < path->input_lengths.size(); ++index) {
                boundary += path->input_lengths[index];
                boundaries.push_back(marked.to_plain(boundary));
            }
        }
    }

    // The aux letters follow the pinyin as one suffix: no boundary before or in them.
    boundaries.erase(std::remove_if(boundaries.begin(), boundaries.end(),
                                    [&](std::size_t at) { return at >= aux_begin; }),
                     boundaries.end());
    ActiveText shown = active_text(state.active(), show_syllable_boundaries ? &boundaries : nullptr);

    // F1 aux state: the lead key and the letters follow the pinyin (aux_suffix_bytes).
    const std::string aux_suffix = state.aux_suffix();
    if (presentation.converted_prefix_bytes + shown.text.size() + aux_suffix.size() >= kCandidateTextCapacity) {
        shown = plain;
    }
    presentation.display_preedit =
        presentation.logical_preedit.substr(0, presentation.converted_prefix_bytes) + shown.text;
    auto mapped_active_offset = [&](std::size_t offset, bool include_boundary) {
        return presentation.converted_prefix_bytes + (include_boundary ? shown.after : shown.before)[offset];
    };

    focused_input_bytes = (std::min)(focused_input_bytes, state.active().input.size());
    presentation.display_converted_prefix_bytes = presentation.converted_prefix_bytes;
    presentation.display_cursor_bytes = mapped_active_offset(state.active().cursor, true);
    presentation.focused_preedit_start_bytes = presentation.display_converted_prefix_bytes;
    presentation.focused_preedit_end_bytes = mapped_active_offset(
        focused_input_bytes, focused_input_bytes == state.active().input.size());
    // Issue #64: the keys read as other letters, in the display text; two swapped are one range.
    if (corrected_keys && !corrected_keys->empty() && corrected_keys->back() < aux_begin) {
        std::size_t before = 0;
        for (const std::size_t key : *corrected_keys) {
            const std::size_t end = mapped_active_offset(key, true) + 1;
            if (!presentation.corrected_keys.empty() && key == before + 1) {
                presentation.corrected_keys.back().end = end;
            } else {
                presentation.corrected_keys.push_back({end - 1, end});
            }
            before = key;
        }
    }
    if (!aux_suffix.empty()) {
        presentation.logical_preedit += aux_suffix;
        presentation.preview_preedit += aux_suffix;
        presentation.display_preedit += aux_suffix;
        presentation.aux_suffix_bytes = aux_suffix.size();
        if (state.active().cursor == active_input.size()) {  // else moved back into the pinyin (#96)
            presentation.cursor_bytes = presentation.logical_preedit.size();
            presentation.display_cursor_bytes = presentation.display_preedit.size();
        }
    } else if (aux_begin < active_input.size()) {
        // The uppercase aux letters are already the end of all three texts (ASCII, no boundary in them).
        presentation.aux_suffix_bytes = active_input.size() - aux_begin;
    }
    return presentation;
}

} // namespace cxxime
