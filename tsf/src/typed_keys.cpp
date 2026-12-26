// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "typed_keys.h"

#include <algorithm>

#include <windows.h>

#include <cxxime/key_event.h>

namespace cxxime_tsf {
namespace {

bool with_ctrl_or_alt(const TypedKey& key) {
    return (key.modifiers & (cxxime::kKeyModifierControl | cxxime::kKeyModifierAlt)) != 0;
}

// Ctrl+Left / Ctrl+Right: a character back or on in the word (issue #96), the input method's own while composing.
bool moves_by_character(const TypedKey& key) {
    constexpr uint32_t kCombining = cxxime::kKeyModifierControl | cxxime::kKeyModifierAlt | cxxime::kKeyModifierShift;
    return (key.code == VK_LEFT || key.code == VK_RIGHT) &&
           (key.modifiers & kCombining) == cxxime::kKeyModifierControl;
}

bool is_letter(const TypedKey& key) {
    return key.code >= 'A' && key.code <= 'Z' && !with_ctrl_or_alt(key);
}

wchar_t letter_of(const TypedKey& key) {
    const bool shift = (key.modifiers & cxxime::kKeyModifierShift) != 0;
    const bool caps_lock = (key.modifiers & cxxime::kKeyModifierCapsLock) != 0;
    return static_cast<wchar_t>(shift != caps_lock ? key.code : key.code - 'A' + 'a');
}

bool same_page(const cxxime::CandidatePresentationPage& a, const cxxime::CandidatePresentationPage& b) {
    return a.highlighted == b.highlighted &&
           std::equal(a.items.begin(), a.items.end(), b.items.begin(), b.items.end(),
                      [](const auto& x, const auto& y) { return x.text == y.text; });
}

// Keys that only edit or move, whatever the page: their answer shows what comes of it.
bool edits_or_moves(uint32_t code) {
    switch (code) {
    case VK_BACK:
    case VK_DELETE:
    case VK_ESCAPE:
    case VK_TAB:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
        return true;
    default:
        return false;
    }
}

}  // namespace

std::optional<TypedKey> pick_key(uint32_t index) {
    if (index >= 9) return std::nullopt;
    return TypedKey{'1' + index, 0, {}};
}

int find_candidate(const cxxime::CandidatePresentationPage& page, const std::string& text) {
    for (std::size_t i = 0; i < page.items.size(); ++i) {
        if (page.items[i].text == text) return static_cast<int>(i);
    }
    return -1;
}

std::string highlighted_text(const cxxime::CandidatePresentationPage& page) {
    const bool has = page.highlighted >= 0 && page.highlighted < static_cast<int>(page.items.size());
    return has ? page.items[static_cast<std::size_t>(page.highlighted)].text : std::string();
}

NextKeyPlan plan_next_key(const TypedKey& key, const PickingKeys& keys,
                          const cxxime::CandidatePresentationPage& shown,
                          const cxxime::CandidatePresentationPage& now) {
    if (is_letter(key)) {
        const bool other_commit = keys.letters_commit && !shown.items.empty() &&
                                  highlighted_text(shown) != highlighted_text(now);
        return {other_commit ? NextKey::kLeaveText : NextKey::kSend};
    }
    const bool digit = key.code >= '0' && key.code <= '9';
    const bool plain = !with_ctrl_or_alt(key) && (key.modifiers & cxxime::kKeyModifierShift) == 0;
    const bool locks = keys.tab_locks && key.code == VK_TAB && plain;
    if ((edits_or_moves(key.code) && !locks) || (key.code == VK_RETURN && !keys.enter_commits) ||
        (with_ctrl_or_alt(key) && !digit && key.code != VK_SPACE) || same_page(shown, now)) {
        return {};
    }
    int position = -1;
    if (keys.by_position && plain) {
        if (key.code == VK_SPACE) {
            position = shown.highlighted;
        } else if (digit && !keys.digits_translate) {
            position = key.code == '0' ? 9 : static_cast<int>(key.code - '1');
        }
    }
    if (position >= 0 && position < static_cast<int>(shown.items.size())) {
        const int index = find_candidate(now, shown.items[static_cast<std::size_t>(position)].text);
        if (index >= 0) return {NextKey::kPick, static_cast<uint32_t>(index)};
    }
    return {NextKey::kShowPage};
}

void TypedKeys::clear() {
    answered_.clear();
    held_.clear();
    shown_.clear();
    cursor_ = 0;
    converted_prefix_ = 0;
    context_.reset();
    moved_by_mouse_ = false;
}

void TypedKeys::add(const TypedKey& key, const CompositionAnswer& answer) {
    if (!answer.composing) return;
    const bool picked = answer.converted_prefix > converted_prefix_;
    const bool moved = moves_by_character(key) && (answer.cursor != cursor_ || answer.text != shown_);
    if (with_ctrl_or_alt(key) && !picked && !moved) return;
    answered_.push_back(key);
}

void TypedKeys::add_tapped_pick(uint32_t index, const CompositionAnswer& answer) {
    const bool changed = answer.text != shown_ || answer.cursor != cursor_ || answer.converted_prefix != converted_prefix_;
    const std::optional<TypedKey> key = pick_key(index);
    if (changed && key) add(*key, answer);
}

void TypedKeys::follow(const CompositionAnswer& answer) {
    if (!answer.composing) {
        // Letters still held (replay) are the next word's, in the same input box.
        if (held_.empty()) {
            clear();
            return;
        }
        answered_.clear();
        shown_.clear();
        cursor_ = 0;
        converted_prefix_ = 0;
        return;
    }
    if (answer.text.empty()) return;  // unreadable: the last text stays on screen
    if (answer.committed) {
        // A commit that goes on composing (Wubi's fifth key): the keys of the text committed are
        // done, those of the text still open are the last ones.
        const std::size_t open = (std::min)(answered_.size(), answer.text.size());
        answered_.erase(answered_.begin(), answered_.end() - static_cast<std::ptrdiff_t>(open));
    }
    shown_ = answer.text;
    cursor_ = (std::min)(answer.cursor, shown_.size());
    converted_prefix_ = answer.converted_prefix;
}

UnansweredKey TypedKeys::unanswered(const TypedKey& key, bool status_key, bool session_has_word) {
    if (is_letter(key)) {
        held_.push_back(key);
        return session_has_word ? UnansweredKey::kHeld : UnansweredKey::kLeaveText;
    }
    if (status_key || (with_ctrl_or_alt(key) && !moves_by_character(key))) {
        return session_has_word ? UnansweredKey::kPassKey : UnansweredKey::kLeaveTextAndPassKey;
    }
    switch (key.code) {
    case VK_BACK:
        if (!take_back_held() && cursor_ > 0) {
            const bool pair = cursor_ > 1 && IS_LOW_SURROGATE(shown_[cursor_ - 1]);
            const std::size_t units = pair ? 2 : 1;
            cursor_ -= units;
            shown_.erase(cursor_, units);
        }
        return UnansweredKey::kLeaveText;
    case VK_RETURN:  // meant for the word; in the program they would send a message or close a dialog
    case VK_ESCAPE:
        return UnansweredKey::kLeaveText;
    default:
        return UnansweredKey::kLeaveTextAndPassKey;
    }
}

bool TypedKeys::take_back_held() {
    if (held_.empty()) return false;
    held_.pop_back();
    return true;
}

std::wstring TypedKeys::text() const {
    std::wstring letters;
    for (const TypedKey& key : held_) letters += letter_of(key);
    std::wstring text = shown_;
    return text.insert(cursor_, letters);
}

bool TypedKeys::replay(uint64_t session, const Send& send, const std::function<void()>& apply) {
    std::wstring text;
    std::size_t cursor = 0;
    for (const TypedKey& key : answered_) {
        const std::optional<CompositionAnswer> answer = send(key);
        // Another answer than the first time (settings changed with the server's restart): what is
        // on screen would not be what the session has.
        if (!answer || !answer->composing || answer->committed) return false;
        text = answer->text;
        cursor = (std::min)(answer->cursor, text.size());
    }
    // The caret too: Ctrl+Left goes by the page's candidates, which may read other syllables now.
    if (text != shown_ || cursor != cursor_) return false;
    while (!held_.empty()) {
        const TypedKey key = held_.front();
        const std::optional<CompositionAnswer> answer = send(key);
        if (!answer || (!answer->composing && !answer->committed)) return false;
        held_.erase(held_.begin());
        add(key, *answer);
        apply();  // follow() is called with it
    }
    session_ = session;
    moved_by_mouse_ = false;  // its page is shown now, or compared with the next key (plan_next_key)
    return true;
}

}  // namespace cxxime_tsf
