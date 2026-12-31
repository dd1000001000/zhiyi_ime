// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 混输: the line and its keys (mixed_input.h).

#include <cxxime/mixed_input.h>

#include <algorithm>
#include <iterator>
#include <utility>

#include <cxxime/expanded_cells.h>
#include <cxxime/word_gap.h>

namespace cxxime {
namespace {

bool continues(char byte) { return (static_cast<unsigned char>(byte) & 0xC0) == 0x80; }

std::size_t characters(const std::string& text) {
    return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](char byte) { return !continues(byte); }));
}

std::size_t before(const std::string& text, std::size_t at) {
    do --at;
    while (at > 0 && continues(text[at]));
    return at;
}

std::size_t after(const std::string& text, std::size_t at) {
    do ++at;
    while (at < text.size() && continues(text[at]));
    return at;
}

MixedInput::Outcome handled(MixedInput::Do what = MixedInput::Do::kNothing) {
    MixedInput::Outcome outcome;
    outcome.handled = true;
    outcome.what = what;
    return outcome;
}

// The syllables of a word's characters; "" where they are not known. Empty: it is not all Chinese.
std::vector<std::string> syllables_of(const CandidateEntry& word) {
    const std::string& text = word.candidate.text;
    std::size_t count = 0;
    for (std::size_t at = 0; at < text.size(); ++count) {
        if (!is_han(utf8_code_point_at(text, &at))) return {};
    }
    std::vector<std::string> syllables(1);
    for (const char c : word.candidate.syllables) {
        if (c == ':') syllables.emplace_back();
        else syllables.back() += c;
    }
    return syllables.size() == count ? syllables : std::vector<std::string>(count);
}

}  // namespace

CandidateEntry plain_entry(const std::string& text) {
    Candidate candidate;
    candidate.text = text;
    candidate.source = CandidateSource::kPhrase;
    return make_text_candidate_entry(std::move(candidate), 0);
}

MixedInput::MixedInput(std::size_t max_keys, bool space, int page_size, bool space_parts)
    : max_keys_(max_keys), space_(space), page_size_(static_cast<std::size_t>((std::max)(1, page_size))),
      space_parts_(space_parts) {}

// ---- Keys ----

MixedInput::Outcome MixedInput::key(Key key, std::string_view text, bool starts, char original_key) {
    original_key_ = original_key;
    const bool typed = key == Key::kText || key == Key::kNumberPad;
    if (typed && text.empty()) return {};
    if (state_ == State::kEmpty) {
        const std::string line = cleared_line_;
        const std::vector<bool> number_pad = cleared_number_pad_;
        auto typed_bytes = std::move(cleared_typed_bytes_);
        forget_cleared();
        if (key == Key::kShiftBackspace && !line.empty()) {
            take_line(line, number_pad, std::move(typed_bytes));
            return handled();
        }
        if (!typed || !starts) return {};
        return type(text, key == Key::kNumberPad);
    }
    if (key == Key::kShiftEnter) return commit(original(0, line_.size()), true);
    switch (state_) {
    case State::kLetters: return letters_key(key, text);
    case State::kConverted: return converted_key(key, text);
    case State::kList: return list_key(key, text);
    case State::kCorrecting: return correcting_key(key, text);
    default: break;
    }

    // kConverting: a letter goes on typing, Backspace, Delete and Esc only stop it.
    switch (key) {
    case Key::kText:
    case Key::kNumberPad: return correction_ ? handled(Do::kNoWait) : type(text, key == Key::kNumberPad);
    case Key::kSpace:
    case Key::kEnter: commit_waits_ = true; break;
    case Key::kBackspace:
    case Key::kShiftBackspace:
    case Key::kDelete:
    case Key::kEscape: back_to_letters(); break;
    default: break;
    }
    return handled();
}

MixedInput::Outcome MixedInput::letters_key(Key key, std::string_view text) {
    switch (key) {
    case Key::kText:
    case Key::kNumberPad: return type(text, key == Key::kNumberPad);
    case Key::kSpace: {
        const bool parts = caret_ > first_letter() && line_[caret_ - 1] != ' ' &&
                           (caret_ == line_.size() || line_[caret_] != ' ');
        return parts ? type(" ", false) : handled();
    }
    case Key::kTab:
        if (line_.find_first_not_of(' ') == std::string::npos) return handled();
        state_ = State::kConverting;
        notice_ = Notice::kNone;
        changed_line();
        return handled(kept_end() > 0 ? Do::kRewrite : Do::kConvert);
    case Key::kEnter: return commit(shown_text(), groups_.empty());
    case Key::kBackspace:
    case Key::kShiftBackspace: return caret_ > first_letter() ? erase(before(line_, caret_), caret_) : handled();
    case Key::kDelete: return caret_ < line_.size() ? erase(caret_, after(line_, caret_)) : handled();
    case Key::kEscape:
        if (groups_.empty()) {
            clear(true);
        } else {
            groups_.clear();
            tail_ = kNoTail;
            back_to_letters();
        }
        break;
    case Key::kLeft:
        if (caret_ > first_letter()) caret_ = before(line_, caret_);
        break;
    case Key::kRight:
        if (caret_ < line_.size()) caret_ = after(line_, caret_);
        break;
    case Key::kHome: caret_ = first_letter(); break;
    case Key::kEnd: caret_ = line_.size(); break;
    default: break;
    }
    return handled();
}

MixedInput::Outcome MixedInput::converted_key(Key key, std::string_view text) {
    const auto go = [&](std::size_t group) {
        if (group < groups_.size()) focus_ = group;
    };
    switch (key) {
    case Key::kText:
    case Key::kNumberPad: return type(text, key == Key::kNumberPad);
    case Key::kSpace:
    case Key::kEnter: return commit(shown_text(), false);
    case Key::kBackspace:
    case Key::kShiftBackspace:
    case Key::kDelete:
    case Key::kEscape: back_to_letters(); break;
    case Key::kLeft: go(next_group(focus_, false)); break;
    case Key::kRight:
        if (focus_ < groups_.size()) focus_ = next_group(focus_ + 1, true);
        break;
    case Key::kHome: go(next_group(0, true)); break;
    case Key::kEnd: focus_ = groups_.size(); break;
    case Key::kDown:
        if (focus_ == groups_.size()) focus_ = next_group(focus_, false);  // behind the sentence: its last word
        return handled(focus_ < groups_.size() ? Do::kOpenList : Do::kNothing);
    case Key::kUp: correct(); break;
    default: break;
    }
    return handled();
}

MixedInput::Outcome MixedInput::list_key(Key key, std::string_view text) {
    if (list_.more) {
        const std::size_t next_page = page_begin() + page_words();
        const bool next = key == Key::kRight || key == Key::kTab || key == Key::kDown;
        const bool turns = key == Key::kPageDown || (next && highlighted_ + 1 >= next_page);
        if ((turns && next_page + page_size_ > list_.words.size()) || (key == Key::kDown && panel_allowed_)) {
            return handled(Do::kMoreWords);
        }
    }
    if (panel_.open) {
        if (std::optional<Outcome> outcome = panel_key(key, text)) return *outcome;
    } else if (key == Key::kDown && open_panel(panel_)) {
        highlight_as_panel();
        return handled();
    }
    const std::size_t last = list_.words.size() - 1, next_page = page_begin() + page_words();
    switch (key) {
    case Key::kText:
        if (text.size() == 1 && text[0] >= '0' && text[0] <= '9') return pick(text[0] == '0' ? 9 : text[0] - '1');
        break;
    case Key::kEnter:
        if (!steps_.empty() && !mark_moved_) return settle();
        return pick_entry(highlighted_);
    case Key::kSpace: return pick_entry(highlighted_);
    case Key::kTab:
    case Key::kRight:
    case Key::kDown:
        mark((std::min)(highlighted_ + 1, last));
        return handled();
    case Key::kUp:
        if (highlighted_ == 0 || (side_by_side_ && !panel_.open)) return settle();
        mark(highlighted_ - 1);
        return handled();
    case Key::kShiftTab:
    case Key::kLeft:
        if (highlighted_ > 0) mark(highlighted_ - 1);
        return handled();
    case Key::kHome: mark(page_begin()); return handled();
    case Key::kEnd: mark(next_page - 1); return handled();
    case Key::kPageUp:
        if (pages_.size() > 1) mark(pages_[pages_.size() - 2]);
        return handled();
    case Key::kPageDown:
        if (next_page <= last) mark(next_page);
        return handled();
    case Key::kBackspace:
    case Key::kShiftBackspace:
    case Key::kDelete:
    case Key::kEscape:
        if (!steps_.empty()) return step_back();
        close_list();
        return handled();
    default: break;
    }
    // Typing on closes the list and goes behind the sentence.
    const Outcome closed = settle();
    Outcome outcome = converted_key(key, text);
    if (state_ == State::kConverted) return closed;  // the line is full
    outcome.cut = closed.cut;
    return outcome;
}

// The keys of issue #69's panel (docs/candidate-window.md).
std::optional<MixedInput::Outcome> MixedInput::panel_key(Key key, std::string_view text) {
    const int row = expanded_row_of(panel_, panel_.highlighted);
    switch (key) {
    case Key::kText: {
        if (text.size() != 1 || text[0] < '0' || text[0] > '9') return std::nullopt;
        const int place = text[0] == '0' ? 9 : text[0] - '1';
        if (place >= expanded_row_size(panel_, row)) return handled();
        return pick_word(panel_.row_first[static_cast<std::size_t>(row)] + place);
    }
    case Key::kSpace:
    case Key::kEnter: return pick_word(panel_.highlighted);
    case Key::kHome: step_panel(panel_.row_first[static_cast<std::size_t>(row)] - panel_.highlighted); break;
    case Key::kEnd:
        step_panel(panel_.row_first[static_cast<std::size_t>(row)] + expanded_row_size(panel_, row) - 1 - panel_.highlighted);
        break;
    case Key::kDown:
    case Key::kPageDown: move_panel_to_row(row + 1); break;
    case Key::kUp:
        if (row == 0) expanded_close(panel_);
        else move_panel_to_row(row - 1);
        break;
    case Key::kPageUp: move_panel_to_row(row - 1); break;
    case Key::kRight:
    case Key::kTab: step_panel(1); break;
    case Key::kLeft:
    case Key::kShiftTab: step_panel(-1); break;
    case Key::kEscape: expanded_close(panel_); break;
    default: return std::nullopt;
    }
    return handled();
}

MixedInput::Outcome MixedInput::type(std::string_view text, bool number_pad) {
    if (full_ || characters(line_) >= max_keys_) return handled();
    if (state_ != State::kLetters && !correction_) {
        // Behind a sentence (a kept one goes on after Tab: its tail stays one).
        if (state_ == State::kConverted) tail_ = line_.size();
        state_ = State::kLetters;
        caret_ = line_.size();
        commit_waits_ = rewriting_ = false;
        notice_ = Notice::kNone;
    }
    if (original_key_ && typed_bytes_.empty()) {
        for (char byte : line_) typed_bytes_.emplace_back(1, byte);
    }
    if (original_key_ || !typed_bytes_.empty()) {
        typed_bytes_.insert(typed_bytes_.begin() + static_cast<std::ptrdiff_t>(caret_), text.size(), std::string());
        if (original_key_) {
            typed_bytes_[caret_] = original_key_;
        } else {
            for (std::size_t i = 0; i < text.size(); ++i) typed_bytes_[caret_ + i] = text[i];
        }
    }
    line_.insert(caret_, text);
    number_pad_.insert(number_pad_.begin() + static_cast<std::ptrdiff_t>(caret_), text.size(), number_pad);
    if (correction_) {
        notice_ = Notice::kNone;
        std::vector<Letters>& letters = correction_->letters;
        Letters& marked = letters[focus_];
        const bool parts = text == " " && space_parts_ && (caret_ <= marked.begin || caret_ >= marked.end);
        const std::size_t behind = parts && caret_ <= marked.begin ? focus_ : focus_ + 1;
        if (!parts) marked = {(std::min)(marked.begin, caret_), (std::max)(marked.end, caret_) + text.size()};
        for (std::size_t i = behind; i < letters.size(); ++i) {
            letters[i].begin += text.size();
            letters[i].end += text.size();
        }
    }
    caret_ += text.size();
    changed_line();
    return handled();
}

MixedInput::Outcome MixedInput::erase(std::size_t begin, std::size_t end) {
    line_.erase(begin, end - begin);
    if (!typed_bytes_.empty()) {
        typed_bytes_.erase(typed_bytes_.begin() + static_cast<std::ptrdiff_t>(begin),
                           typed_bytes_.begin() + static_cast<std::ptrdiff_t>(end));
    }
    number_pad_.erase(number_pad_.begin() + static_cast<std::ptrdiff_t>(begin),
                      number_pad_.begin() + static_cast<std::ptrdiff_t>(end));
    if (correction_) {
        notice_ = Notice::kNone;
        const auto moved = [&](std::size_t at) { return at <= begin ? at : (std::max)(at, end) - (end - begin); };
        for (Letters& letters : correction_->letters) letters = {moved(letters.begin), moved(letters.end)};
    }
    caret_ = begin;
    changed_line();
    if (line_.empty()) {
        clear(false);
    } else if (tail_ == line_.size()) {  // the sentence alone again
        tail_ = kNoTail;
        state_ = State::kConverted;
    }
    return handled();
}

void MixedInput::back_to_letters() {
    if (state_ == State::kConverted) groups_.clear();
    state_ = correction_ ? State::kCorrecting : State::kLetters;
    if (!correction_) caret_ = line_.size();
    commit_waits_ = rewriting_ = false;
    notice_ = Notice::kNone;
    changed_line();
}

MixedInput::Outcome MixedInput::commit(std::string text, bool as_typed) {
    Outcome outcome = handled(Do::kCommit);
    outcome.commit = std::move(text);
    outcome.as_typed = as_typed;
    if (!as_typed) {
        outcome.sentence = {std::move(groups_), std::move(reading_)};
        outcome.line = line_;
        outcome.typed_bytes = std::move(typed_bytes_);
    }
    clear(false);
    return outcome;
}

// ---- Correcting the letters ----

void MixedInput::correct() {
    if (focus_ == groups_.size()) focus_ = next_group(focus_, false);
    if (focus_ == groups_.size()) --focus_;  // marks alone
    correction_ = Correction{line_, number_pad_, focus_, {}, typed_bytes_};
    for (const MixedGroup& group : groups_) correction_->letters.push_back({group.begin, group.end});
    caret_ = groups_[focus_].end;
    state_ = State::kCorrecting;
}

MixedInput::Outcome MixedInput::correcting_key(Key key, std::string_view text) {
    const Letters before_caret{caret_ > 0 ? before(line_, caret_) : 0, caret_};
    const Letters behind_caret{caret_, caret_ < line_.size() ? after(line_, caret_) : caret_};
    switch (key) {
    case Key::kTab:
    case Key::kEnter:
    case Key::kDown:
        if (line_.find_first_not_of(' ') == std::string::npos) {
            clear(false);
        } else if (line_ != correction_->line || number_pad_ != correction_->number_pad) {
            state_ = State::kConverting;
            changed_line();
            return handled(Do::kConvert);
        } else {
            correction_.reset();
            state_ = State::kConverted;
            stand_at(groups_[focus_].begin);
        }
        return handled();
    case Key::kEscape:
        line_ = std::move(correction_->line);
        number_pad_ = std::move(correction_->number_pad);
        typed_bytes_ = std::move(correction_->typed_bytes);
        focus_ = correction_->focus;
        correction_.reset();
        state_ = State::kConverted;
        return handled();
    case Key::kLeft:
    case Key::kBackspace:
    case Key::kShiftBackspace: go_over(before_caret, false); break;
    case Key::kRight:
    case Key::kDelete: go_over(behind_caret, true); break;
    case Key::kHome: go_over({0, after(line_, 0)}, false); break;
    case Key::kEnd: go_over({before(line_, line_.size()), line_.size()}, true); break;
    default: break;
    }
    return letters_key(key, text);  // the rest as in a line that is not converted
}

// The caret goes over a letter, or it is deleted: the caret is in its group then. Not in a mark or a space when a word begins
// (or ends) right behind it.
void MixedInput::go_over(Letters letter, bool forward) {
    if (letter.begin == letter.end) return;
    const std::vector<Letters>& letters = correction_->letters;
    const auto group_at = [&](std::size_t at) {
        const auto found = std::find_if(letters.begin(), letters.end(),
                                        [&](const Letters& group) { return group.begin <= at && at < group.end; });
        return static_cast<std::size_t>(found - letters.begin());
    };
    std::size_t group = group_at(letter.begin);
    if (group == letters.size() || groups_[group].symbol) {
        const std::size_t next = forward            ? group_at(letter.end)
                                 : letter.begin > 0 ? group_at(before(line_, letter.begin))
                                                    : letters.size();
        if (next < letters.size() && (group == letters.size() || !groups_[next].symbol)) group = next;
    }
    if (group == letters.size()) {  // a space at an end of the line: the word before it, else the one behind it
        for (std::size_t i = 0; i < letters.size(); ++i) {
            if (letters[i].begin < letters[i].end && (group == letters.size() || letters[i].begin < letter.begin)) group = i;
        }
    }
    if (group < letters.size()) focus_ = group;
}

MixedInput::Letters MixedInput::letters_of(std::size_t group) const {
    return correction_ ? correction_->letters[group] : Letters{groups_[group].begin, groups_[group].end};
}

bool MixedInput::same_letters(std::size_t group) const {
    const Letters now = letters_of(group), old{groups_[group].begin, groups_[group].end};
    if (now.end - now.begin != old.end - old.begin) return false;
    const auto begin = static_cast<std::ptrdiff_t>(old.begin), end = static_cast<std::ptrdiff_t>(old.end);
    return line_.compare(now.begin, now.end - now.begin, correction_->line, old.begin, old.end - old.begin) == 0 &&
           std::equal(correction_->number_pad.begin() + begin, correction_->number_pad.begin() + end,
                      number_pad_.begin() + static_cast<std::ptrdiff_t>(now.begin));
}

std::size_t MixedInput::corrected_place() const {
    std::size_t group = 0;
    while (group < groups_.size() && same_letters(group)) ++group;
    return letters_of(group < groups_.size() ? group : focus_).begin;
}

MixedSentence MixedInput::corrected() const {
    MixedSentence sentence;
    std::string gone;  // the text in front that has no letters any more
    for (std::size_t i = 0; i < groups_.size(); ++i) {
        const Letters now = letters_of(i);
        MixedGroup group = groups_[i];
        if (line_.substr(now.begin, now.end - now.begin).find_first_not_of(' ') == std::string::npos) {
            gone = group.text;
            continue;
        }
        group.changed = !same_letters(i);
        if (group.changed) {
            group.begin = now.begin;
            group.end = now.end;
            group.pieces.clear();
            group.fixed = group.unsure = false;
        } else {
            const std::size_t old = group.begin;
            const auto move = [&](auto* part) {
                part->begin = part->begin - old + now.begin;
                part->end = part->end - old + now.begin;
            };
            for (MixedUnit unit : reading_.units) {
                if (unit.begin < group.begin || unit.end > group.end) continue;
                move(&unit);
                sentence.reading.units.push_back(std::move(unit));
            }
            for (MixedPiece& piece : group.pieces) move(&piece);
            move(&group);
        }
        sentence.groups.push_back(std::move(group));
        const std::size_t last = sentence.groups.size() - 1;
        if (!gone.empty() && last > 0) fit_space(&sentence.groups, last, gone, sentence.groups[last - 1].text, line_);
        gone.clear();
    }
    return sentence;
}

// ---- Groups and words ----

std::size_t MixedInput::next_group(std::size_t from, bool forward) const {
    if (forward) {
        while (from < groups_.size() && groups_[from].symbol) ++from;
        return from;
    }
    for (from = (std::min)(from, groups_.size()); from > 0; --from) {
        if (!groups_[from - 1].symbol) return from - 1;
    }
    return groups_.size();
}

MixedInput::Outcome MixedInput::pick(int index) {
    if (state_ != State::kList) return {};
    if (index < 0 || static_cast<std::size_t>(index) >= page_words()) return handled();
    return pick_entry(page_begin() + static_cast<std::size_t>(index));
}

MixedInput::Outcome MixedInput::pick_word(int index) {
    if (state_ != State::kList) return {};
    if (index < 0 || static_cast<std::size_t>(index) >= list_.words.size()) return handled();
    return pick_entry(panel_entry(panel_, static_cast<std::size_t>(index)));
}

MixedInput::Outcome MixedInput::pick_entry(std::size_t entry) {
    const std::size_t end = list_.ends[entry];
    return take_step({std::move(list_.words[entry]), list_.begin, end}, end >= list_.end);
}

MixedInput::Outcome MixedInput::take_step(Step step, bool last) {
    if (steps_.empty()) whole_ = groups_[focus_];
    steps_.push_back(std::move(step));
    drop_words();
    if (last) return finish_group();
    show_steps();
    state_ = State::kConverted;
    return handled(Do::kOpenList);  // the words of what is left
}

MixedInput::Outcome MixedInput::step_back() {
    steps_.pop_back();
    if (steps_.empty()) groups_[focus_] = whole_;
    else show_steps();
    drop_words();
    state_ = State::kConverted;
    return handled(Do::kOpenList);
}

MixedInput::Outcome MixedInput::settle() {
    if (steps_.empty()) {
        close_list();
        return handled();
    }
    std::string shown = rest_text();
    const std::string typed = line_.substr(rest(), list_.begin - rest());  // it stays without being picked
    if (shown.compare(0, typed.size(), typed) == 0) shown.erase(0, typed.size());
    for (std::size_t i = 0; i < list_.words.size(); ++i) {
        if (list_.words[i].candidate.text == shown && list_.ends[i] >= list_.end) return pick_entry(i);
    }
    return take_step({plain_entry(shown), list_.begin, whole_.end}, true);
}

// The group is what its steps picked, with the letters typed around them: one word, if nothing stands between them.
MixedInput::Outcome MixedInput::finish_group() {
    MixedGroup& group = groups_[focus_];
    std::vector<MixedPiece> pieces;
    std::size_t at = whole_.begin;
    const auto as_typed = [&](std::size_t end) {
        if (at >= end) return;
        MixedPiece piece;
        piece.begin = at;
        piece.end = at = end;
        piece.text = line_.substr(piece.begin, end - piece.begin);
        pieces.push_back(std::move(piece));
    };
    for (Step& step : steps_) {
        const std::vector<std::string> syllables = syllables_of(step.word);
        const bool goes_on = at == step.begin && !pieces.empty();
        as_typed(step.begin);
        if (!goes_on) {
            MixedPiece piece;
            piece.begin = step.begin;
            piece.syllables = syllables;
            pieces.push_back(std::move(piece));
        } else if (syllables.empty() || pieces.back().syllables.empty()) {
            pieces.back().syllables.clear();
        } else {
            pieces.back().syllables.insert(pieces.back().syllables.end(), syllables.begin(), syllables.end());
        }
        pieces.back().text += step.word.candidate.text;
        pieces.back().end = at = step.end;
        pieces.back().picked.push_back(std::move(step.word));
    }
    steps_.clear();
    // The word that stood there, picked: the space behind it stays (选词 2.0).
    std::string picked;
    for (const MixedPiece& piece : pieces) picked += piece.text;
    const bool space = at < whole_.end && whole_.text == picked + ' ' + line_.substr(at, whole_.end - at);
    as_typed(whole_.end);
    if (space) pieces.back().text.insert(0, 1, ' ');
    for (MixedPiece& piece : pieces) piece.fixed = true;
    pieces.front().space_before = whole_.space_before;
    group = group_of(std::move(pieces));

    const bool same = group.text == whole_.text;
    const bool last = focus_ + 1 >= kept_end();
    fit_space(&groups_, focus_, whole_.text, group.text, line_);
    fit_space(&groups_, focus_ + 1, whole_.text, group.text, line_);

    const std::size_t next = next_group(focus_ + 1, true);
    // What stands behind the word may read otherwise now. An earlier question for what is behind the last picked word is
    // dropped by this pick: asked again.
    const bool waits = rewriting_ || rewritten_ || notice_ == Notice::kLoading;
    const bool rewrite = ((last && !same) || waits) && next_group(kept_end(), true) < groups_.size();
    focus_ = next;
    rewritten_.reset();
    state_ = State::kConverted;
    rewriting_ = rewrite;
    changed_line();
    Outcome outcome = handled(rewrite ? Do::kRewrite : Do::kNothing);
    outcome.cut = true;
    return outcome;
}

std::size_t MixedInput::rest() const { return steps_.empty() ? groups_[focus_].begin : steps_.back().end; }

std::size_t MixedInput::rest_in_text() const {
    std::size_t bytes = 0, at = whole_.begin;
    for (const Step& step : steps_) {
        bytes += step.begin - at + step.word.candidate.text.size();
        at = step.end;
    }
    return bytes;
}

// What stood for the letters nothing is picked for yet, where the group has a character for every unit; else the letters.
std::string MixedInput::rest_text() const {
    std::size_t units = 0, picked = 0;
    bool parts = false;  // the last step ends where a unit does
    for (const MixedUnit& unit : reading_.units) {
        if (unit.begin < whole_.begin || unit.end > whole_.end) continue;
        ++units;
        if (unit.end <= rest()) ++picked;
        parts = parts || unit.end == rest();
    }
    if (!parts || units != characters(whole_.text)) return line_.substr(rest(), whole_.end - rest());
    std::size_t at = 0;
    for (; picked > 0; --picked) at = after(whole_.text, at);
    return whole_.text.substr(at);
}

void MixedInput::show_steps() {
    std::string text;
    std::size_t at = whole_.begin;
    for (const Step& step : steps_) {
        text += line_.substr(at, step.begin - at) + step.word.candidate.text;
        at = step.end;
    }
    groups_[focus_].text = text + rest_text();
}

std::size_t MixedInput::page_words() const {
    const std::size_t shown = visible_words_ > 0 ? (std::min)(page_size_, static_cast<std::size_t>(visible_words_)) : page_size_;
    return (std::min)(shown, list_.words.size() - page_begin());
}

// #145. Keep the original on the first page if it fits. Otherwise move it and
// its replacement end together to the first place after the visible candidates.
void MixedInput::place_original(std::size_t shown) {
    if (original_at_ == kNoTail || shown == 0) return;
    if (highlighted_ >= shown) highlighted_ = 0;
    if (original_at_ <= shown) return;
    const auto move = [&](auto& items) {
        auto first = items.begin() + static_cast<std::ptrdiff_t>(shown);
        auto last = items.begin() + static_cast<std::ptrdiff_t>(original_at_);
        std::rotate(first, last, last + 1);
    };
    move(list_.words);
    move(list_.ends);
    original_at_ = shown;
}

// The word may be the next page's first or on a page before.
void MixedInput::mark(std::size_t entry) {
    highlighted_ = entry;
    mark_moved_ = true;
    if (entry >= page_begin() + page_words()) {
        pages_.push_back(entry);
        visible_words_ = 0;
    }
    while (entry < page_begin()) {
        const std::size_t end = page_begin();
        pages_.pop_back();
        visible_words_ = static_cast<int>(end - page_begin());
    }
}

void MixedInput::list(List list) {
    if (state_ != State::kConverted || focus_ >= groups_.size()) return;
    if (list.words.empty()) {
        if (!steps_.empty()) groups_[focus_] = whole_;
        steps_.clear();
        return;
    }
    list_ = std::move(list);
    list_.begin = (std::max)(list_.begin, rest());
    if (list_.end == 0) list_.end = groups_[focus_].end;
    list_.ends.resize(list_.words.size(), list_.end);
    highlighted_ = (std::min)({list_.marked, list_.words.size() - 1, page_size_ - 1});
    original_at_ = kNoTail;
    if (!list_.original.empty()) {
        const std::size_t end = groups_[focus_].end;
        const std::size_t count = list_.words.size();
        original_at_ = 0;
        while (original_at_ < count && (list_.ends[original_at_] != end ||
               list_.words[original_at_].candidate.text != list_.original)) ++original_at_;
        if (original_at_ == count) {
            list_.words.push_back(plain_entry(list_.original));
            list_.ends.push_back(end);
        }
        place_original(page_size_);
    }
    pages_ = {0};
    mark_moved_ = false;
    visible_words_ = 0;
    state_ = State::kList;
}

void MixedInput::add_words(std::vector<CandidateEntry> words, std::vector<std::size_t> ends) {
    if (state_ != State::kList) return;
    list_.more = false;
    std::move(words.begin(), words.end(), std::back_inserter(list_.words));
    list_.ends.insert(list_.ends.end(), ends.begin(), ends.end());
}

void MixedInput::close_list() {
    drop_words();
    state_ = State::kConverted;
    if (rewritten_) take_rewritten(*std::exchange(rewritten_, std::nullopt));
}

void MixedInput::drop_words() {
    expanded_close(panel_);
    list_ = {};
    original_at_ = kNoTail;
    pages_ = {0};
    highlighted_ = 0;
}

void MixedInput::cut(std::vector<MixedGroup> groups) {
    if (groups_.empty() || groups.empty() || !steps_.empty()) return;
    replace_groups(std::move(groups));
}

void MixedInput::replace_groups(std::vector<MixedGroup> groups) {
    const std::optional<std::size_t> place =
        focus_ < groups_.size() ? std::optional<std::size_t>(groups_[focus_].begin) : std::nullopt;
    groups_ = std::move(groups);
    if (place) stand_at(*place);
    else focus_ = groups_.size();
}

// ---- The words in several rows ----

void MixedInput::set_window(bool allowed, int visible, bool side_by_side) {
    panel_allowed_ = allowed;
    side_by_side_ = side_by_side;
    if (visible > 0) visible_words_ = visible;
    if (!allowed) expanded_close(panel_);
    if (visible > 0 && state_ == State::kList && !panel_.open && page_begin() == 0) place_original(page_words());
}

bool MixedInput::open_panel(ExpandedPanelState& panel) const {
    if (!panel_allowed_ || state_ != State::kList) return false;
    panel.first_row_limit = 0;
    const std::size_t offset = page_begin();
    std::size_t shown = page_words();
    if (offset == 0 && original_at_ != kNoTail) {
        // The expanded row can be shorter than the page. Only the panel's indices
        // change: closing and paging again must bring back the same words.
        const int columns = static_cast<int>(page_size_);
        shown = expanded_first_row_count(static_cast<int>(shown), columns, [&](std::size_t i) {
            const auto& entry = list_.words[i];
            return expanded_candidate_units(entry.candidate.text, entry.hint, entry.candidate.recommended);
        });
        if (original_at_ >= shown) panel.first_row_limit = static_cast<int>(shown);
    }
    if (offset + shown >= list_.words.size()) return false;
    return expanded_open(panel, static_cast<int>(page_size_), static_cast<int>(offset), static_cast<int>(shown),
                         [&](int row) { hold_words(panel, row); });
}

std::size_t MixedInput::panel_entry(const ExpandedPanelState& panel, std::size_t index) const {
    if (!panel.open || !panel.first_row_limit || original_at_ == kNoTail) return index;
    const auto first = static_cast<std::size_t>(panel.first_row_limit);
    if (index < first || index > original_at_) return index;
    return index == first ? original_at_ : index - 1;
}

// All the words are known: every row is from the start.
void MixedInput::hold_words(ExpandedPanelState& panel, int row) const {
    const int start = panel.row_first[static_cast<std::size_t>(row)];
    // One more than the cells: it tells whether the last row on screen ends there.
    const auto end = (std::min)(list_.words.size(), static_cast<std::size_t>(start) + kExpandedCandidateCapacity + 1);
    std::vector<CandidateEntry> cells;
    cells.reserve(end - start);
    for (std::size_t i = static_cast<std::size_t>(start); i < end; ++i) cells.push_back(list_.words[panel_entry(panel, i)]);
    expanded_take_cells(panel, start, std::move(cells), end == list_.words.size());
}

void MixedInput::move_panel_to_row(int row) {
    if (expanded_move_to_row(panel_, row, [this](int first) { hold_words(panel_, first); })) highlight_as_panel();
}

void MixedInput::step_panel(int step) {
    for (; step != 0; step += step > 0 ? -1 : 1) {
        if (!expanded_step(panel_, step > 0 ? 1 : -1, [this](int row) { hold_words(panel_, row); })) return;
        highlight_as_panel();
    }
}

// On a word of the row it was opened over the highlight stays when the panel closes.
void MixedInput::highlight_as_panel() {
    mark_moved_ = true;
    if (panel_.highlighted < panel_.grid_offset) highlighted_ = static_cast<std::size_t>(panel_.highlighted);
}

MixedInput::Outcome MixedInput::panel(ExpandedPanelAction action) {
    if (state_ != State::kList) return {};
    switch (action) {
    case ExpandedPanelAction::kOpen:
        if (list_.more) return handled(Do::kMoreWords);
        if (!panel_.open && open_panel(panel_)) highlight_as_panel();
        break;
    case ExpandedPanelAction::kClose: expanded_close(panel_); break;
    case ExpandedPanelAction::kStepNext: step_panel(1); break;
    case ExpandedPanelAction::kStepPrevious: step_panel(-1); break;
    default: break;
    }
    return handled();
}

ExpandedCandidateView MixedInput::panel_view() const {
    ExpandedCandidateView view;
    if (panel_.open) {
        view = expanded_view(panel_);
    } else {
        ExpandedPanelState opened;
        view.revision = panel_.revision;
        view.expandable = open_panel(opened) || (panel_allowed_ && state_ == State::kList && list_.more);
    }
    view.allowed = panel_allowed_;
    return view;
}

// ---- The owner's answers ----

bool MixedInput::converted(std::uint64_t generation, MixedSentence sentence, Notice notice) {
    if (generation != generation_ || sentence.groups.empty()) return false;
    if (state_ == State::kConverting) {
        const std::size_t place = correction_ ? corrected_place() : 0;
        groups_ = std::move(sentence.groups);
        reading_ = std::move(sentence.reading);
        tail_ = kNoTail;
        state_ = State::kConverted;
        if (std::exchange(correction_, std::nullopt)) stand_at(place);
        else focus_ = groups_.size();  // behind the sentence, as the user may only type on
    } else if (state_ == State::kList) {
        rewritten_ = std::move(sentence);
        rewriting_ = false;
    } else if (state_ == State::kConverted) {
        take_rewritten(std::move(sentence));
    } else if (state_ == State::kCorrecting) {  // no letter was changed yet
        const std::size_t caret = caret_;
        take_rewritten(std::move(sentence));
        correct();
        caret_ = caret;
        if (caret_ > 0) go_over({before(line_, caret_), caret_}, true);
    } else {
        return false;
    }
    notice_ = notice;
    return true;
}

void MixedInput::take_rewritten(MixedSentence sentence) {
    rewriting_ = false;
    // What stood on the same keys; "" when they were cut in another way.
    const auto text_before = [&](const MixedGroup& group) {
        std::string text;
        std::size_t end = group.begin;
        const auto add = [&](const auto& old) {
            if (old.begin < group.begin || old.end > group.end) return;
            text += old.text;
            end = old.end;
        };
        for (const MixedGroup& old : groups_) {
            if (old.pieces.empty()) add(old);
            for (const MixedPiece& piece : old.pieces) add(piece);
        }
        return end == group.end ? text : std::string();
    };
    for (MixedGroup& group : sentence.groups) group.changed = group.text != text_before(group);
    reading_ = std::move(sentence.reading);
    replace_groups(std::move(sentence.groups));
}

void MixedInput::stand_at(std::size_t place) {
    std::size_t at = 0;
    while (at + 1 < groups_.size() && groups_[at].end <= place) ++at;
    const MixedGroup& group = groups_[at];
    const bool picked = group.pieces.empty() ? group.fixed
                                             : std::all_of(group.pieces.begin(), group.pieces.end(), [&](const MixedPiece& piece) {
                                                   return piece.fixed || piece.end <= place;
                                               });
    if (group.begin < place && picked) {
        const std::size_t behind = next_group(at + 1, true);
        if (behind < groups_.size()) at = behind;
    }
    const std::size_t word = next_group(at, true);
    focus_ = word < groups_.size() ? word : next_group(at, false);
}

MixedInput::Outcome MixedInput::take_due_commit() {
    if (!commit_waits_ || state_ != State::kConverted) return {};
    return commit(shown_text(), false);
}

void MixedInput::clear_changed() {
    for (MixedGroup& group : groups_) group.changed = false;
}

void MixedInput::set_full(bool full) { full_ = full; }

// ---- What is there ----

std::size_t MixedInput::caret() const {
    if (correction_) return caret_;
    const int group = focus();
    if (group >= 0) return groups_[static_cast<std::size_t>(group)].begin;
    return state_ == State::kConverted ? line_.size() : caret_;
}

std::size_t MixedInput::tail() const { return (std::min)(tail_, line_.size()); }

int MixedInput::focus() const {
    const bool stands = (state_ == State::kConverted || state_ == State::kList || correction_) && focus_ < groups_.size();
    return stands ? static_cast<int>(focus_) : -1;
}

int MixedInput::page() const { return static_cast<int>(pages_.size()) - 1; }

int MixedInput::highlighted() const { return static_cast<int>(highlighted_ - page_begin()); }

std::size_t MixedInput::kept_end() const {
    const auto picked = [](const MixedGroup& group) {
        return group.fixed ||
               std::any_of(group.pieces.begin(), group.pieces.end(), [](const MixedPiece& piece) { return piece.fixed; });
    };
    std::size_t kept = groups_.size();
    while (kept > 0 && !picked(groups_[kept - 1])) --kept;
    return kept;
}

std::vector<MixedGroup> MixedInput::kept() const {
    std::vector<MixedGroup> kept(groups_.begin(), groups_.begin() + static_cast<std::ptrdiff_t>(kept_end()));
    if (!kept.empty() && !kept.back().fixed) {
        std::vector<MixedPiece> pieces = std::move(kept.back().pieces);
        while (!pieces.back().fixed) pieces.pop_back();
        kept.back() = group_of(std::move(pieces));
    }
    return kept;
}

bool MixedInput::commit_waits() const { return commit_waits_; }

std::string MixedInput::shown_text() const {
    if (groups_.empty()) return line_;
    return join_mixed(groups_, 0, groups_.size(), space_) + line_.substr(tail());
}

MixedInput::Outcome MixedInput::take_shown() {
    if (!steps_.empty()) settle();
    return commit(shown_text(), groups_.empty());
}

std::string MixedInput::original(std::size_t begin, std::size_t end) const {
    if (begin > end || end > line_.size()) return {};
    if (typed_bytes_.empty()) return line_.substr(begin, end - begin);
    std::string keys;
    for (std::size_t at = begin; at < end; ++at) keys += typed_bytes_[at];
    return keys;
}

void MixedInput::take_line(std::string line, std::vector<bool> number_pad, std::vector<std::string> typed_bytes) {
    line_ = std::move(line);
    number_pad_ = std::move(number_pad);
    typed_bytes_ = std::move(typed_bytes);
    if (typed_bytes_.size() != line_.size()) typed_bytes_.clear();
    caret_ = line_.size();
    state_ = State::kLetters;
    changed_line();
}

void MixedInput::open(std::string line, MixedSentence sentence, std::vector<std::string> typed_bytes) {
    clear(false);
    take_line(std::move(line), {}, std::move(typed_bytes));
    number_pad_.assign(line_.size(), false);
    groups_ = std::move(sentence.groups);
    reading_ = std::move(sentence.reading);
    focus_ = next_group(groups_.size(), false);
    state_ = State::kConverted;
}

void MixedInput::forget_cleared() {
    cleared_line_.clear();
    cleared_number_pad_.clear();
    cleared_typed_bytes_.clear();
}

void MixedInput::clear(bool keep_for_restore) {
    cleared_line_ = keep_for_restore ? std::move(line_) : std::string();
    cleared_number_pad_ = keep_for_restore ? std::move(number_pad_) : std::vector<bool>();
    cleared_typed_bytes_ = keep_for_restore ? std::move(typed_bytes_) : std::vector<std::string>();
    line_.clear();
    number_pad_.clear();
    typed_bytes_.clear();
    groups_.clear();
    steps_.clear();
    drop_words();
    rewritten_.reset();
    correction_.reset();
    tail_ = kNoTail;
    caret_ = focus_ = highlighted_ = 0;
    full_ = commit_waits_ = rewriting_ = false;
    notice_ = Notice::kNone;
    state_ = State::kEmpty;
    changed_line();
}

}  // namespace cxxime
