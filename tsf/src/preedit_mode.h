// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_PREEDIT_MODE_H_
#define CXXIME_TSF_PREEDIT_MODE_H_

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cxxime_tsf {

struct PreeditText {
    std::wstring text;
    size_t cursor = 0;
    size_t converted_prefix = 0;
    size_t focused_start = 0;
    size_t focused_end = 0;
    // F1 aux codes: UTF-16 units at the end of text that are the lead key and letters.
    size_t aux_suffix = 0;
    // Issue #64: the typed keys the highlighted candidate reads as other letters, units
    // [corrected_start, corrected_end) of text (drawn faded); equal: none.
    size_t corrected_start = 0;
    size_t corrected_end = 0;
};

struct PreeditDecision {
    std::wstring inline_text;   // Text written to TSF composition (app inline area)
    size_t inline_cursor = 0;   // UTF-16 offset within inline_text
    size_t inline_converted_prefix = 0;
    size_t inline_focused_start = 0;
    size_t inline_focused_end = 0;
    bool inline_focus_converted = false;
    // F1 aux codes: UTF-16 units at the end of inline_text that are the lead key and letters, and
    // whether they match no candidate (drawn as an input error).
    size_t inline_aux_suffix = 0;
    bool inline_aux_error = false;
    // Issue #64: units [start, end) of inline_text that are typed keys read as other letters.
    size_t inline_corrected_start = 0;
    size_t inline_corrected_end = 0;
    // Logical text to retain if the host ends a composition containing generated boundaries.
    std::optional<std::wstring> host_termination_text;
    bool show_preedit_in_popup; // Whether candidate window shows raw input
    bool start_composition;     // Whether to write inline preedit to the TSF composition
};

inline size_t clamp_preedit_cursor(size_t cursor, size_t preedit_length) {
    return (cursor < preedit_length) ? cursor : preedit_length;
}

// Decide what to show inline vs. in the candidate window popup.
//
// inline_preedit=false: candidate window shows raw input; the host composition uses a
//   placeholder for layout and lifecycle tracking. preedit_type is ignored.
// inline_preedit=true: TSF composition active.
//   composition shows the display preedit inline and hides duplicate popup preedit.
//   preview shows the highlighted candidate after the converted prefix and keeps logical
//   preedit in the popup. Without a candidate, an existing converted prefix keeps the active
//   raw suffix inline; otherwise the popup remains the only raw-input surface. When the aux codes
//   match nothing (aux_error) no candidate is chosen: preview shows the typed text, which is
//   what Enter commits.
inline PreeditText normalize_preedit_text(PreeditText preedit) {
    preedit.cursor = clamp_preedit_cursor(preedit.cursor, preedit.text.size());
    preedit.converted_prefix = clamp_preedit_cursor(preedit.converted_prefix, preedit.cursor);
    if (preedit.focused_start == 0 && preedit.focused_end == 0) {
        preedit.focused_start = preedit.converted_prefix;
        preedit.focused_end = preedit.text.size();
    }
    preedit.focused_start =
        (std::max)(preedit.converted_prefix,
                   clamp_preedit_cursor(preedit.focused_start, preedit.text.size()));
    preedit.focused_end =
        (std::max)(preedit.focused_start,
                   clamp_preedit_cursor(preedit.focused_end, preedit.text.size()));
    preedit.aux_suffix = clamp_preedit_cursor(preedit.aux_suffix,
                                              preedit.text.size() - preedit.converted_prefix);
    if (preedit.corrected_start < preedit.converted_prefix ||
        preedit.corrected_start >= preedit.corrected_end ||
        preedit.corrected_end > preedit.text.size() - preedit.aux_suffix) {
        preedit.corrected_start = 0;
        preedit.corrected_end = 0;
    }
    return preedit;
}

// The marks on the composition text written to the document: the F1 aux suffix (UTF-16 units at
// the end) and whether it matches nothing (an input error), and issue #64's typed keys read as
// other letters (units [corrected_start, corrected_end), drawn faded).
struct CompositionMarks {
    size_t aux_suffix = 0;
    bool aux_error = false;
    size_t corrected_start = 0;
    size_t corrected_end = 0;
};

// style.preedit_type for the text typed now. A line of 混输 or a sentence whose words are edited is never replaced by
// a candidate: it is always shown as in the composition style.
inline std::string preedit_type_shown(const std::string& preedit_type, bool sentence) {
    return sentence ? "composition" : preedit_type;
}

inline PreeditDecision decide_preedit(bool inline_preedit, const std::string& preedit_type,
                                      PreeditText logical_preedit,
                                      PreeditText display_preedit,
                                      const std::vector<std::wstring>& candidates,
                                      int highlighted = 0,
                                      bool display_has_generated_boundaries = false,
                                      bool aux_error = false) {
    PreeditDecision d;
    logical_preedit = normalize_preedit_text(std::move(logical_preedit));
    display_preedit = normalize_preedit_text(std::move(display_preedit));

    if (!inline_preedit) {
        d.inline_text.clear();
        d.inline_cursor = 0;
        d.show_preedit_in_popup = true;
        d.start_composition = false;
    } else {
        d.start_composition = true;
        const bool preview_mode = preedit_type == "preview";
        if (preview_mode) {
            if (aux_error) {
                d.inline_text = logical_preedit.text;
                d.inline_cursor = logical_preedit.cursor;
                d.inline_converted_prefix = logical_preedit.converted_prefix;
                d.inline_focused_start = logical_preedit.focused_start;
                d.inline_focused_end = logical_preedit.focused_end;
                d.inline_aux_suffix = logical_preedit.aux_suffix;
                d.inline_corrected_start = logical_preedit.corrected_start;
                d.inline_corrected_end = logical_preedit.corrected_end;
                d.host_termination_text = logical_preedit.text;
            } else if (!candidates.empty()) {
                const size_t selected =
                    highlighted >= 0 && static_cast<size_t>(highlighted) < candidates.size()
                        ? static_cast<size_t>(highlighted)
                        : 0;
                d.inline_text = logical_preedit.text.substr(
                    0, logical_preedit.converted_prefix) + candidates[selected];
                d.inline_cursor = d.inline_text.size();
                d.inline_converted_prefix = logical_preedit.converted_prefix;
                d.inline_focused_start = logical_preedit.converted_prefix;
                d.inline_focused_end = d.inline_text.size();
                d.inline_focus_converted = true;
            } else if (logical_preedit.converted_prefix > 0) {
                d.inline_text = logical_preedit.text;
                d.inline_cursor = logical_preedit.cursor;
                d.inline_converted_prefix = logical_preedit.converted_prefix;
                d.inline_focused_start = logical_preedit.focused_start;
                d.inline_focused_end = logical_preedit.focused_end;
                d.inline_aux_suffix = logical_preedit.aux_suffix;
                d.inline_corrected_start = logical_preedit.corrected_start;
                d.inline_corrected_end = logical_preedit.corrected_end;
            }
        } else {
            d.inline_text = display_preedit.text;
            d.inline_cursor = display_preedit.cursor;
            d.inline_converted_prefix = display_preedit.converted_prefix;
            d.inline_focused_start = display_preedit.focused_start;
            d.inline_focused_end = display_preedit.focused_end;
            d.inline_aux_suffix = display_preedit.aux_suffix;
            d.inline_corrected_start = display_preedit.corrected_start;
            d.inline_corrected_end = display_preedit.corrected_end;
            if (display_has_generated_boundaries &&
                display_preedit.text != logical_preedit.text) {
                d.host_termination_text = logical_preedit.text;
            }
        }
        d.show_preedit_in_popup = preview_mode;
        d.inline_aux_error = aux_error && d.inline_aux_suffix != 0;
    }

    return d;
}

// Whether the candidate window shows the typed text on its own line above the candidates. Always
// when the host draws no composition (ui_element_only), in the preview style, and when there is
// nothing else to show (no candidates: English typed inline, a code nothing matches). With
// style.pinyin_in_candidates (issue #61) also in Chinese mode while composing, next to the same
// text in the document; never in English mode. Next words (no composition) have no line at all:
// they are not shown through here.
inline bool popup_shows_preedit(bool ui_element_only, bool show_preedit_in_popup,
                                bool has_candidates, bool pinyin_in_candidates,
                                bool chinese_mode) {
    return ui_element_only || show_preedit_in_popup || !has_candidates ||
           (pinyin_in_candidates && chinese_mode);
}

// PR #88: English begun by Shift+letter has nothing to offer (composition_only): no candidate
// window while the document shows the text. Where it does not (the program draws no composition,
// the preview style's empty inline text) the window still shows it, the only place it is seen.
inline bool composition_only_hides_window(bool composition_only, bool ui_element_only,
                                          const PreeditDecision& decision) {
    return composition_only && !ui_element_only && decision.start_composition &&
           !decision.inline_text.empty();
}

inline bool empty_composition_requires_placeholder(bool immersive_mode, bool composition_active,
                                                   const std::wstring& current_text,
                                                   const std::wstring& next_text) {
    if (!next_text.empty()) {
        return false;
    }
    return immersive_mode || (composition_active && !current_text.empty());
}

inline bool should_wait_for_composition_layout(bool empty_placeholder_active,
                                               bool tsf_caret_resolved,
                                               bool trusted_caret_resolved) {
    return empty_placeholder_active && !tsf_caret_resolved &&
        !trusted_caret_resolved;
}

inline bool should_defer_candidate_show(bool commit_continues, bool starts_composition,
                                        bool tsf_caret_resolved,
                                        bool trusted_caret_resolved) {
    return commit_continues || (starts_composition && !trusted_caret_resolved) ||
        (!tsf_caret_resolved && !trusted_caret_resolved);
}

} // namespace cxxime_tsf

#endif // CXXIME_TSF_PREEDIT_MODE_H_
