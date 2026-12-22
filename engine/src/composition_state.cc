// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/composition_state.h>

#include <algorithm>
#include <iterator>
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

std::size_t marks_text_size(const std::vector<AuxMark>& marks) {
    std::size_t size = 0;
    for (const AuxMark& mark : marks) size += mark.text().size();
    return size;
}

} // namespace

std::string AuxMark::text() const {
    if (gathered) return code + lead;
    std::string text = lead + code;
    if (closed_by_key) text += lead;
    return text;
}

const AuxMark* ActiveSegment::mark_at(std::size_t at) const {
    const auto it = std::find_if(aux_marks.begin(), aux_marks.end(), [&](const AuxMark& mark) { return mark.at == at; });
    return it != aux_marks.end() ? &*it : nullptr;
}

AuxMark ActiveSegment::trailing_mark() const {
    return {input.size(), aux, aux_lead, aux_gathered, aux_closed_by_key};
}

std::string ActiveSegment::typed_text() const {
    std::string text;
    std::size_t begin = 0;
    for (const AuxMark& mark : aux_marks) {
        text.append(input, begin, mark.at - begin);
        text += mark.text();
        begin = mark.at;
    }
    text.append(input, begin, std::string::npos);
    if (aux_active) text += trailing_mark().text();
    return text;
}

std::size_t ActiveSegment::typed_offset(std::size_t at) const {
    std::size_t offset = at;
    for (const AuxMark& mark : aux_marks) {
        if (mark.at <= at) offset += mark.text().size();
    }
    return offset;
}

ActiveSegment ActiveSegment::after(std::size_t consumed) const {
    ActiveSegment rest = *this;
    rest.input.erase(0, consumed);
    rest.cursor = cursor > consumed ? cursor - consumed : 0;
    rest.aux_marks.clear();
    for (const AuxMark& mark : aux_marks) {
        if (mark.at <= consumed) continue;
        rest.aux_marks.push_back(mark);
        rest.aux_marks.back().at -= consumed;
    }
    return rest;
}

bool CompositionState::is_composing() const {
    return !converted_segments_.empty() || !active_.input.empty();
}

std::size_t CompositionState::raw_input_size() const {
    return segments_input_size() + active_.input.size() + marks_text_size(active_.aux_marks);
}

std::size_t CompositionState::segments_input_size() const {
    std::size_t size = 0;
    for (const auto& segment : converted_segments_) {
        size += segment.raw_input.size() + marks_text_size(segment.aux_marks);
    }
    return size;
}

bool CompositionState::has_room(std::size_t extra) const {
    return raw_input_size() + aux_suffix().size() + extra <= kMaxInputCodeLength &&
           text_size() + extra < kCandidateTextCapacity;
}

bool CompositionState::set_scheme(CompositionScheme scheme) {
    if (active_.scheme == scheme) {
        return true;
    }
    clear_codes();
    active_.scheme = scheme;
    touch();
    return true;
}

bool CompositionState::set_active_input(std::string input, std::size_t cursor) {
    if (cursor > input.size() || !valid_ascii_input(input) ||
        segments_input_size() + input.size() > kMaxInputCodeLength ||
        converted_text_size(converted_segments_) + input.size() >= kCandidateTextCapacity) {
        return false;
    }
    clear_codes();
    if (active_.input != input || active_.cursor != cursor) {
        active_.input = std::move(input);
        active_.cursor = cursor;
        touch();
    }
    return true;
}

bool CompositionState::restore_active(ActiveSegment active) {
    const std::size_t typed = active.typed_text().size();
    if (segments_input_size() + typed > kMaxInputCodeLength ||
        converted_text_size(converted_segments_) + typed >= kCandidateTextCapacity) {
        return false;
    }
    active_ = std::move(active);
    touch();
    return true;
}

void CompositionState::truncate_input(std::size_t size) {
    if (size >= active_.input.size() && !active_.aux_active) return;
    reset_aux();
    active_.input.resize((std::min)(size, active_.input.size()));
    active_.cursor = (std::min)(active_.cursor, active_.input.size());
    while (active_.last_mark() > active_.input.size()) active_.aux_marks.pop_back();
    settle_marks();
    touch();
}

bool CompositionState::insert(char ch) {
    if (ch == '\0' || static_cast<unsigned char>(ch) > 0x7f || !has_room(1)) {
        return false;
    }
    if (active_.aux_active && active_.cursor == active_.input.size()) aux_to_mark();
    for (AuxMark& mark : active_.aux_marks) {
        if (mark.at > active_.cursor) ++mark.at;
    }
    active_.input.insert(active_.cursor, 1, ch);
    ++active_.cursor;
    touch();
    return true;
}

bool CompositionState::erase_before_cursor() {
    if (active_.aux_active && active_.cursor == active_.input.size()) {
        return erase_aux();
    }
    std::vector<AuxMark>& marks = active_.aux_marks;
    const auto mark = std::find_if(marks.begin(), marks.end(),
                                   [&](const AuxMark& m) { return m.at == active_.cursor; });
    if (mark != marks.end()) {
        if (mark->gathered) {  // the letters are pinyin again
            const std::string letters = mark->code;
            for (auto later = marks.erase(mark); later != marks.end(); ++later) later->at += letters.size();
            active_.input.insert(active_.cursor, letters);
            active_.cursor += letters.size();
        } else if (mark->closed_by_key) {
            mark->closed_by_key = false;
        } else {
            mark->code.pop_back();
            if (mark->code.empty()) marks.erase(mark);
        }
        touch();
        return true;
    }
    if (active_.cursor == 0) {
        return reopen_last_segment();
    }
    --active_.cursor;
    return erase_at_cursor();
}

bool CompositionState::erase_at_cursor() {
    if (active_.cursor >= active_.input.size()) {
        return clear_aux();
    }
    active_.input.erase(active_.cursor, 1);
    for (AuxMark& mark : active_.aux_marks) {
        if (mark.at > active_.cursor) --mark.at;
    }
    settle_marks();
    touch();
    return true;
}

bool CompositionState::move_cursor_left() {
    close_aux(false);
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
    const bool closed = close_aux(false);
    if (active_.cursor == 0) {
        return closed;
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
    ActiveSegment rest = active_.after((std::min)(action.consumed_input_bytes, active_.input.size()));
    if (action.text.empty() || action.consumed_input_bytes == 0 ||
        action.consumed_input_bytes >= active_.input.size() ||
        action.consumed_input_bytes > active_.cursor ||
        action.primary_variant >= action.variants.size() ||
        converted_text_size(converted_segments_) + action.text.size() + 1 +
                rest.typed_text().size() >=
            kCandidateTextCapacity) {
        return false;
    }

    ConvertedSegment segment;
    segment.text = action.text;
    segment.raw_input = active_.input.substr(0, action.consumed_input_bytes);
    std::copy_if(active_.aux_marks.begin(), active_.aux_marks.end(), std::back_inserter(segment.aux_marks),
                 [&](const AuxMark& mark) { return mark.at <= action.consumed_input_bytes; });
    segment.variants = action.variants;
    segment.primary_variant = action.primary_variant;
    segment.english_start = action.english_start;
    segment.english_end = action.english_end;
    converted_segments_.push_back(std::move(segment));
    active_ = std::move(rest);
    touch();
    return true;
}

bool CompositionState::replace_active_input(const ReplaceActiveInputAction& action) {
    if (action.cursor > action.input.size() || !valid_ascii_input(action.input) ||
        segments_input_size() + action.input.size() > kMaxInputCodeLength ||
        converted_text_size(converted_segments_) + action.input.size() >= kCandidateTextCapacity) {
        return false;
    }
    clear_codes();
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
    ConvertedSegment segment = std::move(converted_segments_.back());
    converted_segments_.pop_back();
    for (AuxMark& mark : active_.aux_marks) mark.at += segment.raw_input.size();
    active_.aux_marks.insert(active_.aux_marks.begin(), segment.aux_marks.begin(), segment.aux_marks.end());
    active_.input.insert(0, segment.raw_input);
    active_.cursor = segment.raw_input.size();
    settle_marks();  // a mark at the end when nothing followed the segment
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
    return converted_text_size(converted_segments_) + active_.typed_text().size();
}

bool CompositionState::finalize_raw(std::string& output, const WordSpacing& spacing) {
    if (!is_composing() || text_size() >= kCandidateTextCapacity) {
        return false;
    }
    SpacedText text = segments_text(spacing);
    // The text as typed, the aux codes with their keys where they were typed. Keys
    // committed as typed are no English word (review v2 item 4: no space on either side), but inline
    // ASCII is: Shift+letters in Chinese mode type an English word (item 3: 用 PPT 做).
    const std::string typed = active_.typed_text();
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
        lead == '\0' || !has_room(1)) {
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
    if (!active_.aux_open() || letter < 'a' || letter > 'z' || active_.aux.size() >= max_letters || !has_room(1)) {
        return false;
    }
    active_.aux.push_back(letter);
    touch();
    return true;
}

bool CompositionState::gather_aux(char key, std::size_t letters) {
    const std::string& input = active_.input;
    if (active_.aux_active || input.size() - active_.last_mark() <= letters || static_cast<unsigned char>(key) > 0x7f ||
        key == '\0' || !has_room(1) ||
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

bool CompositionState::close_aux(bool by_key) {
    if (!active_.aux_active) {
        return false;
    }
    if (active_.aux.empty()) {
        return clear_aux();
    }
    if (!active_.aux_open()) {
        return false;  // ended already; a gathered code is complete
    }
    active_.aux_closed = true;
    if (by_key && has_room(1)) {
        active_.aux_closed_by_key = true;
        touch();
    }
    return true;
}

bool CompositionState::erase_aux() {
    if (!active_.aux_active) {
        return false;
    }
    if (!active_.aux.empty() && !active_.aux_gathered) {
        if (!active_.aux_closed_by_key) active_.aux.pop_back();
        active_.aux_closed = false;
        active_.aux_closed_by_key = false;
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
        const bool at_end = active_.cursor == active_.input.size();
        active_.input += active_.aux;
        if (at_end) active_.cursor = active_.input.size();
    }
    reset_aux();
    touch();
    return true;
}

void CompositionState::clear_codes() {
    clear_aux();
    if (active_.aux_marks.empty()) return;
    active_.aux_marks.clear();
    touch();
}

std::string CompositionState::aux_suffix() const {
    return active_.aux_active ? active_.trailing_mark().text() : std::string();
}

bool CompositionState::aux_fits_as_text() const { return !active_.has_codes() || has_room(0); }

bool CompositionState::aux_to_text() {
    if (!active_.has_codes() || !has_room(0)) {
        return false;
    }
    std::string text = active_.typed_text();
    active_.cursor = active_.cursor == active_.input.size() ? text.size() : active_.typed_offset(active_.cursor);
    active_.input = std::move(text);
    active_.aux_marks.clear();
    reset_aux();
    touch();
    return true;
}

void CompositionState::reset_aux() {
    active_.aux_active = false;
    active_.aux_lead = 0;
    active_.aux_gathered = false;
    active_.aux_closed = false;
    active_.aux_closed_by_key = false;
    active_.aux.clear();
}

void CompositionState::aux_to_mark() {
    if (!active_.aux.empty()) active_.aux_marks.push_back(active_.trailing_mark());
    reset_aux();
}

void CompositionState::settle_marks() {
    std::vector<AuxMark>& marks = active_.aux_marks;
    std::size_t previous = 0;
    for (auto mark = marks.begin(); mark != marks.end();) {
        if (mark->at <= previous) {
            mark = marks.erase(mark);
        } else {
            previous = mark->at;
            ++mark;
        }
    }
    if (active_.aux_active && active_.input.size() <= previous) clear_aux();
    if (marks.empty() || marks.back().at < active_.input.size() || active_.aux_active) return;
    AuxMark last = std::move(marks.back());
    marks.pop_back();
    active_.aux_active = true;
    active_.aux_lead = last.lead;
    active_.aux = std::move(last.code);
    active_.aux_gathered = last.gathered;
    active_.aux_closed = true;
    active_.aux_closed_by_key = last.closed_by_key;
}

void CompositionState::touch() { ++revision_; }

} // namespace cxxime
