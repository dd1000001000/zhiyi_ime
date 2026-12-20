// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/composition_state.h>

#include <algorithm>
#include <utility>

#include <cxxime/input_limits.h>

namespace cxxime {

namespace {

bool valid_ascii_input(const std::string& input) {
    return std::all_of(input.begin(), input.end(), [](char ch) {
        return ch != '\0' && static_cast<unsigned char>(ch) <= 0x7f;
    });
}

// The segments' text with room for the spaces engine.auto_space may add (word_gap.h): one byte before
// each segment and one before what follows them.
std::size_t converted_text_size(const std::vector<ConvertedSegment>& segments) {
    std::size_t size = 1;
    for (const auto& segment : segments) {
        size += segment.text.size() + 1;
    }
    return size;
}

} // namespace

bool CompositionState::is_composing() const {
    return !converted_segments_.empty() || !active_.input.empty();
}

std::size_t CompositionState::raw_input_size() const {
    std::size_t size = active_.input.size();
    for (const auto& segment : converted_segments_) {
        size += segment.raw_input.size();
    }
    return size;
}

bool CompositionState::set_scheme(CompositionScheme scheme) {
    if (active_.scheme == scheme) {
        return true;
    }
    drop_aux();
    active_.scheme = scheme;
    touch();
    return true;
}

bool CompositionState::set_active_input(std::string input, std::size_t cursor) {
    if (cursor > input.size() || !valid_ascii_input(input) ||
        raw_input_size() - active_.input.size() + input.size() > kMaxInputCodeLength ||
        converted_text_size(converted_segments_) + input.size() >= kCandidateTextCapacity) {
        return false;
    }
    drop_aux();
    if (active_.input != input || active_.cursor != cursor) {
        active_.input = std::move(input);
        active_.cursor = cursor;
        touch();
    }
    return true;
}

bool CompositionState::insert(char ch) {
    if (ch == '\0' || static_cast<unsigned char>(ch) > 0x7f ||
        raw_input_size() >= kMaxInputCodeLength ||
        converted_text_size(converted_segments_) + active_.input.size() + 1 >=
            kCandidateTextCapacity) {
        return false;
    }
    drop_aux();
    active_.input.insert(active_.cursor, 1, ch);
    ++active_.cursor;
    touch();
    return true;
}

bool CompositionState::erase_before_cursor() {
    drop_aux();
    if (active_.cursor == 0) {
        return reopen_last_segment();
    }
    active_.input.erase(active_.cursor - 1, 1);
    --active_.cursor;
    touch();
    return true;
}

bool CompositionState::erase_at_cursor() {
    const bool dropped = clear_aux();
    if (active_.cursor >= active_.input.size()) {
        return dropped;
    }
    active_.input.erase(active_.cursor, 1);
    touch();
    return true;
}

bool CompositionState::move_cursor_left() {
    drop_aux();
    if (active_.cursor == 0) {
        return reopen_last_segment();
    }
    --active_.cursor;
    return true;
}

bool CompositionState::move_cursor_right() {
    if (active_.cursor >= active_.input.size()) {
        return false;
    }
    ++active_.cursor;
    return true;
}

bool CompositionState::move_cursor_home() {
    const bool dropped = clear_aux();
    if (active_.cursor == 0) {
        return dropped;
    }
    active_.cursor = 0;
    return true;
}

bool CompositionState::move_cursor_end() {
    if (active_.cursor == active_.input.size()) {
        return false;
    }
    active_.cursor = active_.input.size();
    return true;
}

bool CompositionState::confirm_prefix(const TextSelectionAction& action) {
    if (action.text.empty() || action.consumed_input_bytes == 0 ||
        action.consumed_input_bytes >= active_.input.size() ||
        action.consumed_input_bytes > active_.cursor ||
        action.primary_variant >= action.variants.size() ||
        converted_text_size(converted_segments_) + action.text.size() + 1 +
                active_.input.size() - action.consumed_input_bytes >=
            kCandidateTextCapacity) {
        return false;
    }

    drop_aux();
    ConvertedSegment segment;
    segment.text = action.text;
    segment.raw_input = active_.input.substr(0, action.consumed_input_bytes);
    segment.variants = action.variants;
    segment.primary_variant = action.primary_variant;
    segment.english_start = action.english_start;
    segment.english_end = action.english_end;
    converted_segments_.push_back(std::move(segment));
    active_.input.erase(0, action.consumed_input_bytes);
    active_.cursor -= action.consumed_input_bytes;
    touch();
    return true;
}

bool CompositionState::replace_active_input(const ReplaceActiveInputAction& action) {
    if (action.cursor > action.input.size() || !valid_ascii_input(action.input) ||
        raw_input_size() - active_.input.size() + action.input.size() > kMaxInputCodeLength ||
        converted_text_size(converted_segments_) + action.input.size() >= kCandidateTextCapacity) {
        return false;
    }
    drop_aux();
    active_.scheme = action.scheme;
    active_.input = action.input;
    active_.cursor = action.cursor;
    touch();
    return true;
}

bool CompositionState::reopen_last_segment() {
    if (converted_segments_.empty() || active_.cursor != 0) {
        return false;
    }
    drop_aux();
    ConvertedSegment segment = std::move(converted_segments_.back());
    converted_segments_.pop_back();
    active_.input.insert(0, segment.raw_input);
    active_.cursor = segment.raw_input.size();
    touch();
    return true;
}

std::string CompositionState::converted_text(const WordSpacing& spacing) const {
    return segments_text(spacing).take();
}

SpacedText CompositionState::segments_text(const WordSpacing& spacing) const {
    SpacedText text(spacing.on, spacing.left);
    for (const auto& segment : converted_segments_) {
        text.append(segment.text, segment.english_start, segment.english_end);
    }
    return text;
}

bool CompositionState::finalize_candidate(const TextSelectionAction& action, std::string& output,
                                          const WordSpacing& spacing) {
    if (action.text.empty() || action.consumed_input_bytes != active_.input.size() ||
        action.primary_variant >= action.variants.size()) {
        return false;
    }
    SpacedText text = segments_text(spacing);
    text.append(action.text, action.english_start, action.english_end);
    if (text.text().size() >= kCandidateTextCapacity) {
        return false;
    }
    output = text.take();
    cancel();
    return true;
}

std::size_t CompositionState::text_size() const {
    return converted_text_size(converted_segments_) + active_.input.size() + aux_suffix().size();
}

bool CompositionState::finalize_raw(std::string& output, const WordSpacing& spacing) {
    if (!is_composing() || text_size() >= kCandidateTextCapacity) {
        return false;
    }
    SpacedText text = segments_text(spacing);
    // The text as typed: in the aux state with the lead key and the letters after the pinyin. Keys
    // committed as typed are no English word (review v2 item 4: no space on either side), but inline
    // ASCII is: Shift+letters in Chinese mode type an English word (item 3: 用 PPT 做).
    const std::string typed = active_.input + aux_suffix();
    if (active_.scheme == CompositionScheme::kInlineAscii) {
        text.append(typed, true, true);
    } else {
        text.append_as_typed(typed);
    }
    output = text.take();
    cancel();
    return true;
}

void CompositionState::cancel() {
    const CompositionScheme scheme = active_.scheme;
    if (!converted_segments_.empty() || !active_.input.empty() || active_.cursor != 0) {
        converted_segments_.clear();
        active_ = {};
        active_.scheme = scheme;
        touch();
    }
}

bool CompositionState::enter_aux(char lead) {
    if (active_.aux_active || active_.input.empty() || static_cast<unsigned char>(lead) > 0x7f ||
        lead == '\0' || raw_input_size() + 1 > kMaxInputCodeLength ||
        converted_text_size(converted_segments_) + active_.input.size() + 1 >= kCandidateTextCapacity) {
        return false;
    }
    active_.cursor = active_.input.size();
    active_.aux_active = true;
    active_.aux_lead = lead;
    active_.aux.clear();
    touch();
    return true;
}

bool CompositionState::append_aux(char letter, std::size_t max_letters) {
    const std::size_t after = active_.aux.size() + 1;
    if (!active_.aux_active || letter < 'a' || letter > 'z' || after > max_letters ||
        raw_input_size() + 1 + after > kMaxInputCodeLength ||
        converted_text_size(converted_segments_) + active_.input.size() + 1 + after >=
            kCandidateTextCapacity) {
        return false;
    }
    active_.aux.push_back(letter);
    touch();
    return true;
}

bool CompositionState::gather_aux(char key, std::size_t letters) {
    const std::string& input = active_.input;
    if (active_.aux_active || letters == 0 || input.size() <= letters || static_cast<unsigned char>(key) > 0x7f ||
        key == '\0' || raw_input_size() + 1 > kMaxInputCodeLength ||
        converted_text_size(converted_segments_) + input.size() + 1 >= kCandidateTextCapacity ||
        !std::all_of(input.end() - static_cast<std::ptrdiff_t>(letters), input.end(),
                     [](char ch) { return ch >= 'a' && ch <= 'z'; })) {
        return false;
    }
    active_.aux = input.substr(input.size() - letters);
    active_.input.erase(input.size() - letters);
    active_.cursor = active_.input.size();
    active_.aux_active = true;
    active_.aux_lead = key;
    active_.aux_gathered = true;
    touch();
    return true;
}

bool CompositionState::erase_aux() {
    if (!active_.aux_active) {
        return false;
    }
    if (!active_.aux.empty() && !active_.aux_gathered) {
        active_.aux.pop_back();
        touch();
        return true;
    }
    return clear_aux();
}

bool CompositionState::clear_aux() {
    if (!active_.aux_active) {
        return false;
    }
    if (active_.aux_gathered) {
        active_.input += active_.aux;
        active_.cursor = active_.input.size();
    }
    active_.aux_active = false;
    active_.aux_lead = 0;
    active_.aux_gathered = false;
    active_.aux.clear();
    touch();
    return true;
}

std::string CompositionState::aux_suffix() const {
    if (!active_.aux_active) {
        return {};
    }
    if (active_.aux_gathered) return active_.aux + active_.aux_lead;
    return std::string(1, active_.aux_lead) + active_.aux;
}

bool CompositionState::aux_fits_as_text() const {
    if (!active_.aux_active) {
        return true;
    }
    const std::size_t suffix = 1 + active_.aux.size();
    return raw_input_size() + suffix <= kMaxInputCodeLength &&
           converted_text_size(converted_segments_) + active_.input.size() + suffix <
               kCandidateTextCapacity;
}

bool CompositionState::aux_to_text() {
    if (!active_.aux_active || !aux_fits_as_text()) {
        return false;
    }
    active_.input += aux_suffix();
    active_.cursor = active_.input.size();
    active_.aux_active = false;
    active_.aux_lead = 0;
    active_.aux_gathered = false;
    active_.aux.clear();
    touch();
    return true;
}

void CompositionState::drop_aux() { clear_aux(); }

void CompositionState::touch() { ++revision_; }

} // namespace cxxime
