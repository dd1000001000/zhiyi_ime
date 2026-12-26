// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The keys of the word being typed, kept while its composition is open, so that a word is not lost
// with its server session (the server drops a session when its pipe closes: an answer that took too
// long, a restarted server). Only the decisions; TextService does the requests and the edits
// (_ensure_typed_session, _handle_unanswered_key). In memory only, dropped with the composition.

#ifndef ZHIYI_TSF_TYPED_KEYS_H_
#define ZHIYI_TSF_TYPED_KEYS_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <cxxime/candidate_presentation.h>
#include <cxxime/ipc_protocol.h>

namespace cxxime_tsf {

struct TypedKey {
    uint32_t code = 0;
    uint32_t modifiers = 0;    // cxxime::kKeyModifier*
    cxxime::CaretText caret;   // sent with the key the first time (spaces next to English words)
};

// What a server answer says about the composition.
struct CompositionAnswer {
    bool composing = false;
    bool committed = false;            // it carries text for the document
    std::wstring text;                 // the preedit as typed, without the syllable marks
    std::size_t cursor = 0;            // in `text`
    std::size_t converted_prefix = 0;  // of `text`: the candidates picked so far
};

// What becomes of a key the server did not answer.
enum class UnansweredKey {
    kHeld,                 // a letter: shown, and sent before the next key
    kLeaveText,            // the word ends as plain letters, the key among them
    kLeaveTextAndPassKey,  // the same, and the program gets the key
    kPassKey,              // the program gets the key, the word stays open
};

class TypedKeys {
public:
    // The text before the caret when the word began (SET_CONTEXT), as a new session is told it.
    struct Context {
        std::string text;
        uint32_t flags = 0;
    };

    void clear();
    bool empty() const { return answered_.empty() && held_.empty(); }

    void keep_context(std::string text, uint32_t flags) { context_ = Context{std::move(text), flags}; }
    const std::optional<Context>& context() const { return context_; }

    // A key the server answered: recorded while the word goes on. Not with Ctrl or Alt, which would
    // switch a setting again (Ctrl+Space), unless it picked a candidate or, Ctrl+Left / Ctrl+Right, moved
    // in the word. Before follow().
    void add(const TypedKey& key, const CompositionAnswer& answer);
    // The same for a tapped Shift or Ctrl that picks candidate `index` (issue #98), remembered as its number;
    // nothing when the answer shows that nothing was picked. Before follow().
    void add_tapped_pick(uint32_t index, const CompositionAnswer& answer);
    // The candidates moved in a way no key can repeat (the expanded panel's button and wheel): in a new
    // session it is not known what a key would pick.
    void moved_by_mouse() { moved_by_mouse_ = true; }
    bool was_moved_by_mouse() const { return moved_by_mouse_; }
    // Any answer about the composition (a key, a click on a candidate): the word as it is now.
    void follow(const CompositionAnswer& answer);

    // A key without an answer; a letter joins the word, a Backspace shortens it. `session_has_word`:
    // the server was reached and has every key before this one.
    UnansweredKey unanswered(const TypedKey& key, bool status_key, bool session_has_word);
    // Backspace takes back the last held letter; false when none is held.
    bool take_back_held();

    // The word as plain letters, the held ones included, and the caret in it.
    std::wstring text() const;
    std::size_t cursor() const { return cursor_ + held_.size(); }

    bool in_session(uint64_t session) const { return session_ == session && held_.empty(); }
    // Types the word into a new session. `send` gives nullopt when there was no answer (in time).
    // The answers to the keys answered before are not used: their text is on screen. A held letter
    // is answered now for the first time: `apply` puts that answer, the last one, into the document.
    // False when a key was not answered or the word is no longer the one on screen (a key that picks
    // now picks another part, a part was picked in the expanded panel): it is not in the session.
    using Send = std::function<std::optional<CompositionAnswer>(const TypedKey&)>;
    bool replay(uint64_t session, const Send& send, const std::function<void()>& apply);

private:
    std::vector<TypedKey> answered_;
    std::vector<TypedKey> held_;  // letters only
    std::wstring shown_;          // CompositionAnswer::text of the last answer
    std::size_t cursor_ = 0;
    std::size_t converted_prefix_ = 0;
    std::optional<Context> context_;
    uint64_t session_ = 0;  // which session has the answered keys
    bool moved_by_mouse_ = false;
};

// The next key after a word was typed again. Its new session may list the candidates in another order
// (the lost one learned from the very key that got no answer) or not have turned the page: a key that
// picks must pick what the user saw.
enum class NextKey {
    kSend,       // it does what it would have done
    kPick,       // pick candidate `index` of the new page instead: the one the key meant
    kShowPage,   // not known what it meant: show the new page, the user presses again
    kLeaveText,  // a letter that would commit another candidate: leave the word as letters
};
struct NextKeyPlan {
    NextKey action = NextKey::kSend;
    uint32_t index = 0;
};
// What the keys do in the word's input method.
struct PickingKeys {
    bool by_position = true;       // Space and the digits pick; not zhuyin (tones), not the U/V modes
    bool digits_translate = false; // learning.digits_type_translation: a digit types the translation
    bool letters_commit = false;   // Wubi and other tables: the fifth letter
    bool enter_commits = false;    // the candidates shown (zhuyin), elsewhere the letters typed
    bool tab_locks = false;        // Tab may lock the highlighted candidate (issue #96), a pick
};
// `shown`: the page on screen when the key was pressed, `now`: the new session's.
NextKeyPlan plan_next_key(const TypedKey& key, const PickingKeys& keys,
                          const cxxime::CandidatePresentationPage& shown,
                          const cxxime::CandidatePresentationPage& now);
// The key that picks candidate `index` of the page, for a pick made without one (a click). Beyond the
// ninth there is none: nullopt.
std::optional<TypedKey> pick_key(uint32_t index);
// The candidate `text` on `page`, -1 when it is not there.
int find_candidate(const cxxime::CandidatePresentationPage& page, const std::string& text);
// The highlighted candidate's text, empty without one.
std::string highlighted_text(const cxxime::CandidatePresentationPage& page);

}  // namespace cxxime_tsf

#endif  // ZHIYI_TSF_TYPED_KEYS_H_
