// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 混输: the line and its keys (mixed_input.h).

#include <cxxime/mixed_input.h>

#include <algorithm>
#include <utility>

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

}  // namespace

MixedInput::MixedInput(std::size_t max_keys, bool space, int page_size)
    : max_keys_(max_keys), space_(space), page_size_(static_cast<std::size_t>((std::max)(1, page_size))) {}

// ---- Keys ----

MixedInput::Outcome MixedInput::key(Key key, std::string_view text, bool starts) {
    const bool typed = key == Key::kText || key == Key::kNumberPad;
    if (typed && text.empty()) return {};
    if (state_ == State::kEmpty) {
        const std::string line = cleared_line_;
        const std::vector<bool> number_pad = cleared_number_pad_;
        forget_cleared();
        if (key == Key::kShiftBackspace && !line.empty()) {
            line_ = line;
            number_pad_ = number_pad;
            caret_ = line_.size();
            state_ = State::kLetters;
            changed_line();
            return handled();
        }
        if (!typed || !starts) return {};
        return type(text, key == Key::kNumberPad);
    }
    if (key == Key::kShiftEnter) return commit(line_, true);
    switch (state_) {
    case State::kLetters: return letters_key(key, text);
    case State::kConverted: return converted_key(key, text);
    case State::kList: return list_key(key, text);
    default: break;
    }

    // kConverting: a letter goes on typing, Backspace, Delete and Esc only stop it.
    switch (key) {
    case Key::kText:
    case Key::kNumberPad: return type(text, key == Key::kNumberPad);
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
        return handled(kept_groups() > 0 ? Do::kRewrite : Do::kConvert);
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
    case Key::kRight: go(next_group(focus_ + 1, true)); break;
    case Key::kHome: go(next_group(0, true)); break;
    case Key::kEnd: go(next_group(groups_.size(), false)); break;
    case Key::kDown: return handled(focus_ < groups_.size() ? Do::kOpenList : Do::kNothing);
    default: break;
    }
    return handled();
}

MixedInput::Outcome MixedInput::list_key(Key key, std::string_view text) {
    const std::size_t page = highlighted_ / page_size_;
    switch (key) {
    case Key::kText:
        if (text.size() == 1 && text[0] >= '0' && text[0] <= '9') return pick(text[0] == '0' ? 9 : text[0] - '1');
        break;
    case Key::kSpace:
    case Key::kEnter: return pick_entry(highlighted_);
    case Key::kTab:
    case Key::kDown:
        if (highlighted_ + 1 < words_.size()) ++highlighted_;
        return handled();
    case Key::kShiftTab:
    case Key::kUp:
        if (highlighted_ > 0) --highlighted_;
        return handled();
    case Key::kPageUp:
        if (page > 0) highlighted_ = (page - 1) * page_size_;
        return handled();
    case Key::kPageDown:
        if ((page + 1) * page_size_ < words_.size()) highlighted_ = (page + 1) * page_size_;
        return handled();
    case Key::kBackspace:
    case Key::kShiftBackspace:
    case Key::kDelete:
    case Key::kEscape: close_list(); return handled();
    default: break;
    }
    // Letters and ← → Home End leave the list and do what they do without it.
    close_list();
    return converted_key(key, text);
}

MixedInput::Outcome MixedInput::type(std::string_view text, bool number_pad) {
    if (full_ || characters(line_) >= max_keys_) return handled();
    if (state_ != State::kLetters) {
        // Behind a sentence (a kept one goes on after Tab: its tail stays one).
        if (state_ == State::kConverted) tail_ = line_.size();
        state_ = State::kLetters;
        caret_ = line_.size();
        commit_waits_ = rewriting_ = false;
        notice_ = Notice::kNone;
    }
    line_.insert(caret_, text);
    number_pad_.insert(number_pad_.begin() + static_cast<std::ptrdiff_t>(caret_), text.size(), number_pad);
    caret_ += text.size();
    changed_line();
    return handled();
}

MixedInput::Outcome MixedInput::erase(std::size_t begin, std::size_t end) {
    line_.erase(begin, end - begin);
    number_pad_.erase(number_pad_.begin() + static_cast<std::ptrdiff_t>(begin),
                      number_pad_.begin() + static_cast<std::ptrdiff_t>(end));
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
    state_ = State::kLetters;
    caret_ = line_.size();
    commit_waits_ = rewriting_ = false;
    notice_ = Notice::kNone;
    changed_line();
}

MixedInput::Outcome MixedInput::commit(std::string text, bool as_typed) {
    Outcome outcome = handled(Do::kCommit);
    outcome.commit = std::move(text);
    outcome.as_typed = as_typed;
    for (MixedGroup& group : groups_) {
        if (!as_typed && group.picked) outcome.picked.push_back(std::move(*group.picked));
    }
    clear(false);
    return outcome;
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
    const std::size_t entry = highlighted_ / page_size_ * page_size_ + static_cast<std::size_t>((std::max)(index, 0));
    if (index < 0 || static_cast<std::size_t>(index) >= page_size_ || entry >= words_.size()) return handled();
    return pick_entry(entry);
}

MixedInput::Outcome MixedInput::pick_entry(std::size_t entry) {
    CandidateEntry word = std::move(words_[entry]);
    MixedGroup& group = groups_[focus_];
    const bool same = group.text == word.candidate.text;
    const bool last = focus_ + 1 >= kept_groups();
    const auto chinese = [](const std::string& text) { return is_han(first_edge(text, false).ch); };
    const bool other_sort = chinese(group.text) != chinese(word.candidate.text);
    group.text = word.candidate.text;
    group.fixed = true;
    group.unsure = group.changed = false;
    group.picked = std::move(word);
    // The spaces around it stay the model's, but it wrote them for a word: letters in the place of Chinese (or the
    // other way round) stand apart as in 中文, and from the English word beside them as they were typed.
    const auto part = [&](std::size_t right) {
        if (right == 0 || right >= groups_.size()) return;
        const std::size_t begin = groups_[right].begin;
        const TextEdge end = last_edge(groups_[right - 1].text, true), start = first_edge(groups_[right].text, true);
        if (end.english && start.english) {
            if (begin > 0 && line_[begin - 1] == ' ') groups_[right].space_before = true;
        } else if (other_sort) {
            groups_[right].space_before = word_gap(end, start);
        }
    };
    part(focus_);
    part(focus_ + 1);

    const std::size_t next = next_group(focus_ + 1, true);
    // What stands behind the word may read otherwise now. An earlier question for it is dropped by this pick: asked again.
    const bool rewrite = last && next < groups_.size() && (!same || rewriting_);
    if (next < groups_.size()) focus_ = next;
    words_.clear();
    rewritten_.reset();
    state_ = State::kConverted;
    rewriting_ = rewrite;
    changed_line();
    return handled(rewrite ? Do::kRewrite : Do::kNothing);
}

void MixedInput::list(std::vector<CandidateEntry> words) {
    if (state_ != State::kConverted || focus_ >= groups_.size() || words.empty()) return;
    words_ = std::move(words);
    highlighted_ = 0;
    state_ = State::kList;
}

void MixedInput::close_list() {
    words_.clear();
    state_ = State::kConverted;
    if (rewritten_) take_rewritten(*std::exchange(rewritten_, std::nullopt));
}

// ---- The owner's answers ----

bool MixedInput::converted(std::uint64_t generation, MixedSentence sentence, Notice notice) {
    if (generation != generation_ || sentence.groups.empty()) return false;
    if (state_ == State::kConverting) {
        groups_ = std::move(sentence.groups);
        reading_ = std::move(sentence.reading);
        tail_ = kNoTail;
        state_ = State::kConverted;
        focus_ = next_group(0, true);
    } else if (state_ == State::kList) {
        rewritten_ = std::move(sentence);
        rewriting_ = false;
    } else if (state_ == State::kConverted) {
        take_rewritten(std::move(sentence));
    } else {
        return false;
    }
    notice_ = notice;
    return true;
}

void MixedInput::take_rewritten(MixedSentence sentence) {
    rewriting_ = false;
    const std::size_t kept = kept_groups();
    std::vector<MixedGroup>& next = sentence.groups;
    if (next.size() < kept) return;
    // What stood on the same keys; "" when they were cut in another way.
    const auto text_before = [&](const MixedGroup& group) {
        std::string text;
        std::size_t end = group.begin;
        for (const MixedGroup& old : groups_) {
            if (old.begin < group.begin || old.end > group.end) continue;
            text += old.text;
            end = old.end;
        }
        return end == group.end ? text : std::string();
    };
    for (std::size_t i = 0; i < next.size(); ++i) {
        if (i < kept) next[i] = groups_[i];
        else next[i].changed = next[i].text != text_before(next[i]);
    }
    const std::size_t place = focus_ < groups_.size() ? groups_[focus_].begin : 0;
    groups_ = std::move(next);
    reading_ = std::move(sentence.reading);
    focus_ = 0;
    while (focus_ + 1 < groups_.size() && groups_[focus_].end <= place) ++focus_;
    const std::size_t word = next_group(focus_, true);
    focus_ = word < groups_.size() ? word : next_group(focus_, false);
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
    const int group = focus();
    return group >= 0 ? groups_[static_cast<std::size_t>(group)].begin : caret_;
}

std::size_t MixedInput::tail() const { return (std::min)(tail_, line_.size()); }

int MixedInput::focus() const {
    const bool stands = (state_ == State::kConverted || state_ == State::kList) && focus_ < groups_.size();
    return stands ? static_cast<int>(focus_) : -1;
}

int MixedInput::page() const { return static_cast<int>(highlighted_ / page_size_); }

int MixedInput::highlighted() const { return static_cast<int>(highlighted_ % page_size_); }

std::size_t MixedInput::kept_groups() const {
    std::size_t kept = groups_.size();
    while (kept > 0 && !groups_[kept - 1].fixed) --kept;
    return kept;
}

bool MixedInput::commit_waits() const { return commit_waits_; }

std::string MixedInput::shown_text() const {
    if (groups_.empty()) return line_;
    return join_mixed(groups_, 0, groups_.size(), space_) + line_.substr(tail());
}

std::string MixedInput::take_shown() {
    std::string text = shown_text();
    clear(false);
    return text;
}

void MixedInput::forget_cleared() {
    cleared_line_.clear();
    cleared_number_pad_.clear();
}

void MixedInput::clear(bool keep_for_restore) {
    cleared_line_ = keep_for_restore ? std::move(line_) : std::string();
    cleared_number_pad_ = keep_for_restore ? std::move(number_pad_) : std::vector<bool>();
    line_.clear();
    number_pad_.clear();
    groups_.clear();
    words_.clear();
    rewritten_.reset();
    tail_ = kNoTail;
    caret_ = focus_ = highlighted_ = 0;
    full_ = commit_waits_ = rewriting_ = false;
    notice_ = Notice::kNone;
    state_ = State::kEmpty;
    changed_line();
}

}  // namespace cxxime
