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

bool is_character_start(char byte) { return (static_cast<unsigned char>(byte) & 0xC0) != 0x80; }

TypedCapitals first_keys(TypedCapitals capitals, std::size_t count) {
    return capitals & ~(TypedCapitals{}.set() << count);
}

void insert_keys(TypedCapitals& capitals, std::size_t at, std::size_t size, TypedCapitals inserted) {
    capitals = first_keys(capitals, at) | (inserted << at) | ((capitals >> at) << (at + size));
}

void restore_capitals(std::string& letters, const TypedCapitals& capitals) {
    if (capitals.none()) return;
    for (std::size_t i = 0; i < letters.size() && i < capitals.size(); ++i) {
        if (capitals[i] && letters[i] >= 'a' && letters[i] <= 'z') {
            letters[i] = static_cast<char>(letters[i] - 'a' + 'A');
        }
    }
}

} // namespace

std::string AuxMark::text() const {
    std::string text = code;
    restore_capitals(text, capitals);
    if (gathered) return text + lead;
    text.insert(text.begin(), lead);
    if (closed_by_key) text += closed_by_key;
    return text;
}

const AuxMark* ActiveSegment::mark_at(std::size_t at) const {
    const auto it = std::find_if(aux_marks.begin(), aux_marks.end(), [&](const AuxMark& mark) { return mark.at == at; });
    return it != aux_marks.end() ? &*it : nullptr;
}

AuxMark* ActiveSegment::mark_at(std::size_t at) { return const_cast<AuxMark*>(std::as_const(*this).mark_at(at)); }

AuxMark ActiveSegment::trailing_mark() const {
    return {input.size(), aux, aux_lead, aux_gathered, aux_closed_by_key, aux_corrected, aux_capitals};
}

std::string ActiveSegment::typed_text() const {
    std::string text = input;
    restore_capitals(text, capitals);
    // Marks refer to offsets in the input, so insert from the end to keep earlier offsets valid.
    for (auto it = aux_marks.rbegin(); it != aux_marks.rend(); ++it) text.insert(it->at, it->text());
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
    rest.end_correction();
    rest.correction.reset();
    const std::vector<AuxMark> marks = std::move(rest.aux_marks);
    const std::vector<KeptCharacter> characters = std::move(rest.kept);
    rest.input.erase(0, consumed);
    rest.capitals >>= consumed;
    rest.cursor = cursor > consumed ? cursor - consumed : 0;
    rest.aux_marks.clear();
    for (const AuxMark& mark : marks) {
        if (mark.at <= consumed) continue;
        rest.aux_marks.push_back(mark);
        rest.aux_marks.back().at -= consumed;
    }
    rest.kept.clear();
    for (const KeptCharacter& character : characters) {
        if (character.at > consumed) rest.kept.push_back({character.at - consumed, character.text});
    }
    return rest;
}

bool ActiveSegment::end_correction() {
    if (!mark_open) return false;
    const bool empty = code_typed().empty();
    mark_open = false;
    if (empty) {
        aux_marks.erase(aux_marks.begin() + (mark_at(correction->at) - aux_marks.data()));
        if (correction->replaced) put_mark(std::move(*correction->replaced));
        kept = std::move(correction->kept);
        correction.reset();
    }
    return true;
}

void ActiveSegment::put_mark(AuxMark mark) {
    if (mark.at < input.size()) {
        const auto place = std::find_if(aux_marks.begin(), aux_marks.end(),
                                        [&](const AuxMark& other) { return other.at >= mark.at; });
        if (place != aux_marks.end() && place->at == mark.at) {
            *place = std::move(mark);
        } else {
            aux_marks.insert(place, std::move(mark));
        }
        return;
    }
    aux_active = true;
    aux_lead = mark.lead;
    aux = std::move(mark.code);
    aux_capitals = mark.capitals;
    aux_gathered = mark.gathered;
    aux_closed = true;
    aux_closed_by_key = mark.closed_by_key;
    aux_corrected = std::move(mark.corrected);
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
    if (active_.input != input || active_.cursor != cursor || active_.capitals.any()) {
        active_.input = std::move(input);
        active_.capitals.reset();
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
    const std::optional<AuxCorrection> correction = active.correction;
    const bool mark_open = active.mark_open;
    active_ = std::move(active);
    touch(active_.input.size());
    active_.correction = correction;  // Shift to English and back: the code goes on
    active_.mark_open = mark_open;
    return true;
}

void CompositionState::truncate_input(std::size_t size) {
    active_.end_correction();
    if (size >= active_.input.size() && !active_.aux_active) return;
    reset_aux();
    active_.input.resize((std::min)(size, active_.input.size()));
    active_.capitals = first_keys(active_.capitals, active_.input.size());
    active_.cursor = (std::min)(active_.cursor, active_.input.size());
    while (active_.last_mark() > active_.input.size()) active_.aux_marks.pop_back();
    settle_marks();
    touch(active_.input.size());
}

bool CompositionState::insert(char ch, bool upper) {
    if (ch == '\0' || static_cast<unsigned char>(ch) > 0x7f || !has_room(1)) {
        return false;
    }
    if (active_.end_correction()) active_.cursor = active_.input.size();  // the pinyin goes on at the end
    fix_corrected();
    if (active_.aux_active && active_.cursor == active_.input.size()) aux_to_mark();
    for (AuxMark& mark : active_.aux_marks) {
        if (mark.at > active_.cursor) ++mark.at;
    }
    active_.input.insert(active_.cursor, 1, ch);
    insert_keys(active_.capitals, active_.cursor, 1, TypedCapitals(upper));
    ++active_.cursor;
    touch();
    return true;
}

bool CompositionState::erase_before_cursor() {
    if (active_.correction && active_.correction->at < active_.input.size()) {
        erase_correction();
        return true;
    }
    if (active_.aux_active && active_.cursor == active_.input.size()) {
        return erase_aux();
    }
    std::vector<AuxMark>& marks = active_.aux_marks;
    const auto mark = std::find_if(marks.begin(), marks.end(),
                                   [&](const AuxMark& m) { return m.at == active_.cursor; });
    if (mark != marks.end()) {
        const std::size_t unchanged = mark->gathered ? 0 : active_.input.size();
        if (mark->gathered) {  // the letters are pinyin again
            fix_corrected();
            const std::string letters = mark->code;
            insert_keys(active_.capitals, active_.cursor, letters.size(), mark->capitals);
            for (auto later = marks.erase(mark); later != marks.end(); ++later) later->at += letters.size();
            active_.input.insert(active_.cursor, letters);
            active_.cursor += letters.size();
        } else {
            if (mark->corrected) mark->corrected->clear();  // another code may follow
            if (mark->closed_by_key) {
                mark->closed_by_key = 0;
            } else {
                mark->code.pop_back();
                mark->capitals.reset(mark->code.size());
                if (mark->code.empty()) marks.erase(mark);
            }
        }
        touch(unchanged);
        return true;
    }
    if (active_.cursor == 0) {
        return reopen_last_segment();
    }
    --active_.cursor;
    return erase_at_cursor();
}

bool CompositionState::erase_at_cursor() {
    active_.end_correction();
    if (active_.cursor >= active_.input.size()) {
        return drop_aux();
    }
    fix_corrected();
    active_.input.erase(active_.cursor, 1);
    active_.capitals = first_keys(active_.capitals, active_.cursor) |
                       ((active_.capitals >> (active_.cursor + 1)) << active_.cursor);
    for (AuxMark& mark : active_.aux_marks) {
        if (mark.at > active_.cursor) --mark.at;
    }
    settle_marks();
    touch();
    return true;
}

bool CompositionState::move_cursor_left() {
    leave_code();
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
    leave_code();
    ++active_.cursor;
    return true;
}

bool CompositionState::move_cursor_home() {
    const bool closed = leave_code();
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
    leave_code();
    active_.cursor = active_.input.size();
    return true;
}

void CompositionState::move_cursor_to(std::size_t at) {
    leave_code();
    active_.cursor = (std::min)(at, active_.input.size());
}

bool CompositionState::fits_converted(const TextSelectionAction& action, const ActiveSegment& rest) const {
    return converted_text_size(converted_segments_) + action.text.size() + 1 + rest.typed_text().size() <
           kCandidateTextCapacity;
}

bool CompositionState::confirm_prefix(const TextSelectionAction& action, std::vector<std::uint16_t> typed_ends) {
    // A choice after a correction: of the whole input, as with the cursor at its end.
    if (active_.end_correction()) active_.cursor = active_.input.size();
    fix_corrected();
    ActiveSegment rest = active_.after((std::min)(action.consumed_input_bytes, active_.input.size()));
    if (action.text.empty() || action.consumed_input_bytes == 0 ||
        action.consumed_input_bytes >= active_.input.size() ||
        action.consumed_input_bytes > active_.cursor ||
        action.primary_variant >= action.variants.size() || !fits_converted(action, rest)) {
        return false;
    }
    convert(action, std::move(typed_ends), std::move(rest));
    return true;
}

bool CompositionState::lock(const TextSelectionAction& action, std::vector<std::uint16_t> typed_ends) {
    if (action.consumed_input_bytes < active_.input.size()) return confirm_prefix(action, std::move(typed_ends));
    active_.end_correction();
    fix_corrected();
    ActiveSegment rest;
    rest.scheme = active_.scheme;
    if (action.text.empty() || active_.input.empty() || action.consumed_input_bytes != active_.input.size() ||
        action.primary_variant >= action.variants.size() || !fits_converted(action, rest)) {
        return false;
    }
    // The aux state's code goes with the characters; a lead key without letters just goes.
    if (active_.aux_active && !active_.aux.empty()) active_.aux_marks.push_back(active_.trailing_mark());
    convert(action, std::move(typed_ends), std::move(rest));
    return true;
}

void CompositionState::convert(const TextSelectionAction& action, std::vector<std::uint16_t> typed_ends,
                               ActiveSegment rest) {
    ConvertedSegment segment;
    segment.text = action.text;
    segment.raw_input = active_.input.substr(0, action.consumed_input_bytes);
    segment.capitals = first_keys(active_.capitals, action.consumed_input_bytes);
    std::copy_if(active_.aux_marks.begin(), active_.aux_marks.end(), std::back_inserter(segment.aux_marks),
                 [&](const AuxMark& mark) { return mark.at <= action.consumed_input_bytes; });
    segment.variants = action.variants;
    for (const auto& group : action.wubi_words) {
        if (group.picked) segment.wubi_picks.push_back(group.word);
    }
    segment.primary_variant = action.primary_variant;
    segment.english_start = action.english_start;
    segment.english_end = action.english_end;
    const auto characters = std::count_if(action.text.begin(), action.text.end(), is_character_start);
    if (static_cast<std::size_t>(characters) == typed_ends.size()) segment.typed_ends = std::move(typed_ends);
    converted_segments_.push_back(std::move(segment));
    active_ = std::move(rest);
    touch(active_.input.size());
}

bool CompositionState::set_converted(std::vector<ConvertedSegment> segments) {
    std::size_t input_size = 0;
    for (const ConvertedSegment& segment : segments) input_size += segment.raw_input.size();
    if (segments.empty() || input_size > kMaxInputCodeLength ||
        converted_text_size(segments) >= kCandidateTextCapacity) {
        return false;
    }
    for (ConvertedSegment& segment : segments) segment.from_word_editing = true;
    converted_segments_ = std::move(segments);
    ActiveSegment rest;
    rest.scheme = active_.scheme;
    active_ = std::move(rest);
    touch();
    return true;
}

bool CompositionState::release_last_character() {
    if (converted_segments_.empty() || converted_segments_.back().typed_ends.empty()) {
        return false;
    }
    fix_corrected();
    ConvertedSegment& last = converted_segments_.back();
    std::vector<std::uint16_t>& ends = last.typed_ends;
    // A word completed past the keys typed: the characters without keys of their own go together.
    std::size_t kept = ends.size() - 1;
    while (kept > 0 && ends[kept - 1] == ends.back()) --kept;
    std::size_t begin = kept > 0 ? ends[kept - 1] : 0;
    while (kept > 0 && begin < last.raw_input.size() && last.raw_input[begin] == '\'') ++begin;

    const std::size_t moved = last.raw_input.size() - begin;
    for (AuxMark& mark : active_.aux_marks) mark.at += moved;
    const auto first_moved = std::find_if(last.aux_marks.begin(), last.aux_marks.end(),
                                          [&](const AuxMark& mark) { return mark.at > begin; });
    for (auto mark = first_moved; mark != last.aux_marks.end(); ++mark) mark->at -= begin;
    active_.aux_marks.insert(active_.aux_marks.begin(), first_moved, last.aux_marks.end());
    active_.input.insert(0, last.raw_input, begin, std::string::npos);
    insert_keys(active_.capitals, 0, moved, last.capitals >> begin);
    active_.cursor = active_.input.size();
    if (kept == 0) {
        converted_segments_.pop_back();
    } else {
        for (std::size_t dropped = ends.size() - kept; dropped > 0; --dropped) {
            while (!is_character_start(last.text.back())) last.text.pop_back();
            last.text.pop_back();
        }
        last.raw_input.resize(begin);
        last.capitals = first_keys(last.capitals, begin);
        last.aux_marks.erase(first_moved, last.aux_marks.end());
        ends.resize(kept);
        last.variants.clear();
        last.primary_variant = 0;
    }
    settle_marks();
    touch();
    released_revision_ = revision_;
    return true;
}

bool CompositionState::released() const {
    return !converted_segments_.empty() && !converted_segments_.back().typed_ends.empty() &&
           released_revision_ == revision_ && active_.cursor == active_.input.size();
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
    active_.capitals.reset();
    active_.cursor = action.cursor;
    touch();
    return true;
}

bool CompositionState::reopen_last_segment() {
    if (converted_segments_.empty() || active_.cursor != 0) {
        return false;
    }
    fix_corrected();
    ConvertedSegment segment = std::move(converted_segments_.back());
    converted_segments_.pop_back();
    for (AuxMark& mark : active_.aux_marks) mark.at += segment.raw_input.size();
    active_.aux_marks.insert(active_.aux_marks.begin(), segment.aux_marks.begin(), segment.aux_marks.end());
    active_.input.insert(0, segment.raw_input);
    insert_keys(active_.capitals, 0, segment.raw_input.size(), segment.capitals);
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
    touch(active_.input.size() - 1);  // the last character may change
    return true;
}

bool CompositionState::enter_aux_at(char lead, std::size_t at, std::vector<KeptCharacter> kept) {
    leave_code();
    if (at == 0 || at > active_.input.size() || lead == '\0' || static_cast<unsigned char>(lead) > 0x7f) return false;
    AuxCorrection correction{at, active_.cursor, std::nullopt, active_.kept};
    const bool at_end = at == active_.input.size();
    if (at_end && active_.aux_active) {
        correction.replaced = active_.trailing_mark();
    } else if (const AuxMark* mark = at_end ? nullptr : active_.mark_at(at)) {
        correction.replaced = *mark;
    } else if (!has_room(1)) {
        return false;
    }
    if (at_end) {
        reset_aux();
        active_.aux_active = true;
        active_.aux_lead = lead;
        active_.aux_corrected.emplace();
    } else {
        AuxMark mark;
        mark.corrected.emplace();
        mark.at = at;
        mark.lead = lead;
        active_.put_mark(std::move(mark));
    }
    active_.cursor = at;
    touch();
    active_.correction = std::move(correction);
    active_.mark_open = !at_end;
    active_.kept = std::move(kept);
    return true;
}

bool CompositionState::append_aux(char letter, std::size_t max_letters, bool upper) {
    if (active_.correcting()) {
        AuxMark& mark = *active_.mark_at(active_.correction->at);
        std::string& code = mark.code;
        if (letter < 'a' || letter > 'z' || code.size() >= max_letters || !has_room(1)) return false;
        mark.capitals.set(code.size(), upper);
        code.push_back(letter);
        touch_code();
        if (code.size() == max_letters) close_aux(false);
        return true;
    }
    if (!active_.aux_open() || letter < 'a' || letter > 'z' || active_.aux.size() >= max_letters || !has_room(1)) {
        return false;
    }
    active_.aux_capitals.set(active_.aux.size(), upper);
    active_.aux.push_back(letter);
    touch_code();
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
    active_.aux_capitals = active_.capitals >> active_.input.size();
    active_.capitals = first_keys(active_.capitals, active_.input.size());
    active_.cursor = active_.input.size();
    active_.aux_active = true;
    active_.aux_lead = key;
    active_.aux_gathered = true;
    touch(active_.input.size() - 1);  // the last character may change
    return true;
}

bool CompositionState::close_aux(bool by_key, char closing_key) {
    if (active_.correcting()) {
        const bool dropped = active_.code_typed().empty();
        const bool written = by_key && !dropped && has_room(1);
        if (written) {
            AuxMark& mark = *active_.mark_at(active_.correction->at);
            mark.closed_by_key = closing_key ? closing_key : mark.lead;
        }
        active_.end_correction();
        active_.cursor = active_.input.size();
        if (written || dropped) touch_code();
        return true;
    }
    if (!active_.aux_active) {
        return false;
    }
    if (active_.aux.empty()) {
        return drop_aux();
    }
    if (!active_.aux_open()) {
        return false;  // ended already; a gathered code is complete
    }
    active_.aux_closed = true;
    if (by_key && has_room(1)) {
        active_.aux_closed_by_key = closing_key ? closing_key : active_.aux_lead;
        touch_code();
    }
    return true;
}

bool CompositionState::erase_aux() {
    if (!active_.aux_active) {
        return false;
    }
    if (!active_.aux.empty() && !active_.aux_gathered) {
        if (active_.aux_corrected) active_.aux_corrected->clear();  // another code may follow
        if (!active_.aux_closed_by_key) {
            active_.aux.pop_back();
            active_.aux_capitals.reset(active_.aux.size());
        }
        active_.aux_closed = false;
        active_.aux_closed_by_key = 0;
        touch_code();
        return true;
    }
    const std::optional<AuxCorrection> correction = active_.correction;
    drop_aux();
    if (correction) active_.cursor = correction->cursor;
    return true;
}

void CompositionState::erase_correction() {
    AuxMark& mark = *active_.mark_at(active_.correction->at);
    active_.cursor = mark.at;
    active_.mark_open = true;
    if (mark.closed_by_key) {
        mark.closed_by_key = 0;
    } else if (!mark.code.empty()) {
        mark.code.pop_back();
        mark.capitals.reset(mark.code.size());
    } else {
        active_.cursor = active_.correction->cursor;
        active_.end_correction();
    }
    touch_code();
}

bool CompositionState::drop_aux() {
    const std::optional<AuxCorrection> correction = active_.correction;
    if (!clear_aux()) return false;
    if (correction && correction->replaced) active_.put_mark(*correction->replaced);
    if (correction) active_.kept = correction->kept;
    return true;
}

bool CompositionState::leave_code() {
    if (active_.correcting() && active_.code_typed().empty()) touch_code();
    bool ended = active_.end_correction();
    ended |= close_aux(false);
    active_.correction.reset();
    return ended;
}

bool CompositionState::clear_aux() {
    if (!active_.aux_active) {
        return false;
    }
    if (active_.aux_gathered) {
        const bool at_end = active_.cursor == active_.input.size();
        active_.capitals |= active_.aux_capitals << active_.input.size();
        active_.input += active_.aux;
        if (at_end) active_.cursor = active_.input.size();
    }
    reset_aux();
    touch(active_.input.size());
    return true;
}

void CompositionState::clear_codes() {
    clear_aux();
    active_.kept.clear();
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
    active_.capitals.reset();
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
    active_.aux_closed_by_key = 0;
    active_.aux_capitals.reset();
    active_.aux_corrected.reset();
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
    active_.put_mark(std::move(last));
}

void CompositionState::fix_corrected() {
    const auto fix = [&](std::size_t at, std::optional<std::string>& corrected) {
        if (!corrected || !corrected->empty()) return;
        const auto shown = std::find_if(shown_corrected_.begin(), shown_corrected_.end(),
                                        [&](const KeptCharacter& character) { return character.at == at; });
        if (shown != shown_corrected_.end()) corrected = shown->text;
    };
    for (AuxMark& mark : active_.aux_marks) fix(mark.at, mark.corrected);
    fix(active_.input.size(), active_.aux_corrected);
}

void CompositionState::touch(std::size_t unchanged) {
    ++revision_;
    active_.correction.reset();
    active_.mark_open = false;
    std::vector<KeptCharacter>& kept = active_.kept;
    const auto changed = [&](const KeptCharacter& character) { return character.at > unchanged; };
    kept.erase(std::remove_if(kept.begin(), kept.end(), changed), kept.end());
    if (!active_.has_codes()) kept.clear();
}

} // namespace cxxime
