// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "engine_response.h"

#include <algorithm>
#include <utility>
#include <vector>

#include <windows.h>

namespace cxxime_tsf {
namespace {

template <std::size_t Capacity>
bool read_field(const char (&field)[Capacity], std::string* value) {
    const std::size_t length = strnlen_s(field, Capacity);
    if (length == Capacity) {
        return false;
    }
    value->assign(field, length);
    return true;
}

// commit_text or preedit: whole from long_text when the field holds only its start (a line of 混输).
template <std::size_t Capacity>
bool read_line(const cxxime::IPCResponse& response, const char (&field)[Capacity],
               std::uint32_t kind, std::string* value) {
    if (response.long_text_kind != kind) return read_field(field, value);
    if (response.long_text_bytes > sizeof(response.long_text)) return false;
    value->assign(response.long_text, response.long_text_bytes);
    return true;
}

bool utf8_prefix_to_utf16(const std::string& text, std::size_t bytes, std::size_t* utf16_units) {
    if (!utf16_units || bytes > text.size() ||
        (bytes < text.size() && (static_cast<unsigned char>(text[bytes]) & 0xc0) == 0x80)) {
        return false;
    }
    if (bytes == 0) {
        *utf16_units = 0;
        return true;
    }
    const int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                          static_cast<int>(bytes), nullptr, 0);
    if (units <= 0) {
        return false;
    }
    *utf16_units = static_cast<std::size_t>(units);
    return true;
}

bool is_utf8_offset(const std::string& text, std::size_t bytes) {
    std::size_t ignored = 0;
    return utf8_prefix_to_utf16(text, bytes, &ignored);
}

bool utf8_to_utf16(const std::string& text, std::wstring* result) {
    if (text.empty()) {
        result->clear();
        return true;
    }
    const int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                          static_cast<int>(text.size()), nullptr, 0);
    if (units <= 0) {
        return false;
    }
    result->assign(static_cast<std::size_t>(units), L'\0');
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                               static_cast<int>(text.size()), &(*result)[0], units) == units;
}

} // namespace

bool decode_engine_presentation(const cxxime::IPCResponse& response,
                                DecodedEnginePresentation* presentation) {
    if (!presentation || response.candidate_count > cxxime::kCandidateCapacity) {
        return false;
    }

    std::string& preedit = presentation->preedit;
    if (!read_line(response, response.preedit, cxxime::kLongTextPreedit, &preedit)) {
        return false;
    }
    constexpr std::uint32_t kSyllableBoundaryFlag = cxxime::preedit_presentation_flag(
        cxxime::PreeditPresentationFlag::SyllableBoundaries);
    constexpr std::uint32_t kLetterLabelsFlag =
        cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::LetterLabels);
    constexpr std::uint32_t kAuxSuffixFlag =
        cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::AuxSuffix);
    constexpr std::uint32_t kAuxErrorFlag =
        cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::AuxError);
    constexpr std::uint32_t kNoHighlightFlag =
        cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::NoHighlight);
    constexpr std::uint32_t kCompositionOnlyFlag =
        cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::CompositionOnly);
    constexpr std::uint32_t kSentenceFlag =
        cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::Sentence);
    if ((response.preedit_presentation_flags &
         ~(kSyllableBoundaryFlag | kLetterLabelsFlag | kAuxSuffixFlag | kAuxErrorFlag | kNoHighlightFlag |
           kCompositionOnlyFlag | kSentenceFlag)) != 0) {
        return false;
    }
    // The aux suffix: flag and length together (AuxError only with them), after the converted
    // prefix, starting at a character.
    const bool has_aux_suffix = (response.preedit_presentation_flags & kAuxSuffixFlag) != 0;
    const std::size_t aux_suffix_bytes = response.aux_suffix_bytes;
    if (has_aux_suffix != (aux_suffix_bytes != 0) ||
        ((response.preedit_presentation_flags & kAuxErrorFlag) != 0 && !has_aux_suffix) ||
        response.converted_prefix_bytes > preedit.size() ||
        aux_suffix_bytes > preedit.size() - response.converted_prefix_bytes ||
        !is_utf8_offset(preedit, preedit.size() - aux_suffix_bytes)) {
        return false;
    }
    presentation->aux_suffix_bytes = aux_suffix_bytes;
    presentation->aux_error = (response.preedit_presentation_flags & kAuxErrorFlag) != 0;
    presentation->has_syllable_boundaries =
        (response.preedit_presentation_flags & kSyllableBoundaryFlag) != 0;
    presentation->letter_labels = (response.preedit_presentation_flags & kLetterLabelsFlag) != 0;
    presentation->composition_only = (response.preedit_presentation_flags & kCompositionOnlyFlag) != 0;
    presentation->sentence = (response.preedit_presentation_flags & kSentenceFlag) != 0;
    std::size_t focused_start = response.focused_preedit_start_bytes;
    std::size_t focused_end = response.focused_preedit_end_bytes;
    if (focused_start == 0 && focused_end == 0) {
        if (response.ime_status.input_mode == cxxime::InputMode::PINYIN) {
            focused_start = response.converted_prefix_bytes;
            focused_end = preedit.size();
        } else {
            focused_start = preedit.size();
            focused_end = preedit.size();
        }
    }
    if (response.converted_prefix_bytes > response.preedit_cursor ||
        focused_start < response.converted_prefix_bytes || focused_start > focused_end ||
        focused_end > preedit.size()) {
        return false;
    }
    std::string logical_preedit;
    logical_preedit.reserve(preedit.size());
    std::vector<std::size_t> logical_offsets(preedit.size() + 1, 0);
    for (std::size_t index = 0; index < preedit.size(); ++index) {
        logical_offsets[index] = logical_preedit.size();
        if (!presentation->has_syllable_boundaries || index < response.converted_prefix_bytes ||
            index >= preedit.size() - aux_suffix_bytes || preedit[index] != '\'') {
            logical_preedit.push_back(preedit[index]);
        } else if (response.ime_status.input_mode == cxxime::InputMode::WUBI) {
            // #152: the wire marker is shared with pinyin. Display a space between groups
            // without adding a key to the host's logical text or changing byte offsets.
            preedit[index] = ' ';
        }
    }
    logical_offsets[preedit.size()] = logical_preedit.size();
    if (!is_utf8_offset(preedit, response.preedit_cursor) ||
        !is_utf8_offset(preedit, response.converted_prefix_bytes) ||
        !is_utf8_offset(preedit, focused_start) || !is_utf8_offset(preedit, focused_end) ||
        !utf8_to_utf16(preedit, &presentation->display_preedit.text) ||
        !utf8_to_utf16(logical_preedit, &presentation->logical_preedit.text) ||
        !utf8_prefix_to_utf16(logical_preedit, logical_offsets[response.preedit_cursor],
                              &presentation->logical_preedit.cursor) ||
        !utf8_prefix_to_utf16(logical_preedit, logical_offsets[response.converted_prefix_bytes],
                              &presentation->logical_preedit.converted_prefix) ||
        !utf8_prefix_to_utf16(logical_preedit, logical_offsets[focused_start],
                              &presentation->logical_preedit.focused_start) ||
        !utf8_prefix_to_utf16(logical_preedit, logical_offsets[focused_end],
                              &presentation->logical_preedit.focused_end) ||
        !utf8_prefix_to_utf16(preedit, response.preedit_cursor,
                              &presentation->display_preedit.cursor) ||
        !utf8_prefix_to_utf16(preedit, response.converted_prefix_bytes,
                              &presentation->display_preedit.converted_prefix) ||
        !utf8_prefix_to_utf16(preedit, focused_start,
                              &presentation->display_preedit.focused_start) ||
        !utf8_prefix_to_utf16(preedit, focused_end,
                              &presentation->display_preedit.focused_end)) {
        return false;
    }
    presentation->display_focused_preedit_start_bytes = focused_start;
    presentation->display_focused_preedit_end_bytes = focused_end;
    std::size_t aux_suffix_start = 0;
    if (!utf8_prefix_to_utf16(preedit, preedit.size() - aux_suffix_bytes, &aux_suffix_start)) {
        return false;
    }
    presentation->display_preedit.aux_suffix =
        presentation->display_preedit.text.size() - aux_suffix_start;
    presentation->logical_preedit.aux_suffix = presentation->display_preedit.aux_suffix;
    // Issue #64: the faded keys, in the active text before the aux suffix.
    presentation->corrected_keys.clear();
    presentation->display_preedit.corrected_keys.clear();
    presentation->logical_preedit.corrected_keys.clear();
    for (const cxxime::KeyRange& keys :
         cxxime::key_ranges_within(cxxime::corrected_keys_of(response), response.converted_prefix_bytes,
                                   preedit.size() - aux_suffix_bytes)) {
        if (!is_utf8_offset(preedit, keys.begin) || !is_utf8_offset(preedit, keys.end)) continue;
        cxxime::KeyRange display, logical;
        if (!utf8_prefix_to_utf16(preedit, keys.begin, &display.begin) ||
            !utf8_prefix_to_utf16(preedit, keys.end, &display.end) ||
            !utf8_prefix_to_utf16(logical_preedit, logical_offsets[keys.begin], &logical.begin) ||
            !utf8_prefix_to_utf16(logical_preedit, logical_offsets[keys.end], &logical.end)) {
            return false;
        }
        presentation->corrected_keys.push_back(keys);
        presentation->display_preedit.corrected_keys.push_back(display);
        presentation->logical_preedit.corrected_keys.push_back(logical);
    }

    cxxime::CandidatePresentationPage page;
    page.page_index = response.page_current > 0 ? static_cast<int>(response.page_current - 1) : 0;
    page.page_offset = static_cast<int>(response.candidate_offset);
    page.page_size = response.candidate_count > 0 ? static_cast<int>(response.candidate_count) : 9;
    page.extent.known_count = static_cast<int>(response.candidate_known_count);
    page.extent.state = response.candidate_extent_state;
    page.extent.complete = response.candidate_extent_complete != 0;
    page.extent.known_count = (std::max)(
        page.extent.known_count,
        page.page_offset + static_cast<int>(response.candidate_count));
    // Next words before an arrow key: no highlight (NoHighlight).
    page.highlighted = response.candidate_count > 0 && (response.preedit_presentation_flags & kNoHighlightFlag) == 0
                           ? static_cast<int>(response.highlighted)
                           : -1;
    page.items.reserve(response.candidate_count);
    for (std::uint32_t index = 0; index < response.candidate_count; ++index) {
        cxxime::CandidatePresentationItem item;
        if (!read_field(response.candidates[index], &item.text) || item.text.empty() ||
            !read_field(response.candidate_comments[index], &item.hint)) {
            return false;
        }
        std::wstring ignored;
        if (!utf8_to_utf16(item.text, &ignored) || !utf8_to_utf16(item.hint, &ignored)) {
            return false;
        }
        item.recommended = (response.candidate_recommended_mask >> index & 1u) != 0;
        item.learned = (response.candidate_learned_mask >> index & 1u) != 0;
        // A translation that does not read as UTF-8 is left out; the candidate stays.
        std::wstring gloss_check;
        if (!read_field(response.candidate_glosses[index], &item.gloss) ||
            !utf8_to_utf16(item.gloss, &gloss_check)) {
            item.gloss.clear();
        }
        page.items.push_back(std::move(item));
    }
    if (page.highlighted >= static_cast<int>(page.items.size())) {
        return false;
    }
    presentation->candidates = std::move(page);
    return true;
}

bool decode_engine_commit_text(const cxxime::IPCResponse& response, std::wstring* commit_text) {
    if (!commit_text) {
        return false;
    }
    std::string utf8;
    return read_line(response, response.commit_text, cxxime::kLongTextCommit, &utf8) &&
           utf8_to_utf16(utf8, commit_text);
}

CompositionAnswer composition_answer(const cxxime::IPCResponse& response) {
    CompositionAnswer answer;
    answer.composing = response.composing != 0;
    answer.committed = response.commit_text[0] != '\0';
    DecodedEnginePresentation decoded;
    if (answer.composing && decode_engine_presentation(response, &decoded)) {
        answer.text = decoded.logical_preedit.text;
        answer.cursor = decoded.logical_preedit.cursor;
        answer.converted_prefix = decoded.logical_preedit.converted_prefix;
    }
    return answer;
}

} // namespace cxxime_tsf
