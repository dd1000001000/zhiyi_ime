// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 混输: the line being typed, what each key does to it and what is shown. A state machine only: no Windows, IPC, model,
// clock or dictionary in it. Its owner (zhiyi-server's MixedSession) converts, lists words and commits when it is told to.
#ifndef CXXIME_MIXED_INPUT_H_
#define CXXIME_MIXED_INPUT_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/expanded_panel.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/mixed_align.h>

namespace cxxime {

class MixedInput {
public:
    enum class State { kEmpty, kLetters, kConverting, kConverted, kList };
    enum class Key { kText, kNumberPad, kSpace, kTab, kShiftTab, kEnter, kShiftEnter, kBackspace, kShiftBackspace, kDelete,
                     kEscape, kLeft, kRight, kHome, kEnd, kUp, kDown, kPageUp, kPageDown };
    enum class Notice { kNone, kLoading, kNotUsed };  // 高级模型加载中 / 这次没用高级模型
    enum class Do { kNothing, kConvert, kRewrite, kOpenList, kCommit };
    struct Outcome {
        bool handled = false;  // false: the key is the program's, nothing changed
        Do what = Do::kNothing;
        std::string commit;     // kCommit: the text
        bool as_typed = false;  // the letters, not a sentence
        std::vector<CandidateEntry> picked;  // kCommit of a sentence: to learn
    };

    explicit MixedInput(std::size_t max_keys = 256, bool space = true, int page_size = 9);

    // `text`: one character (UTF-8) for kText / kNumberPad. `starts`: it may begin a line (a letter or a digit; zhuyin: a
    // symbol key too).
    Outcome key(Key key, std::string_view text = {}, bool starts = false);
    Outcome pick(int index);  // a click, 0-based on the page shown

    // The words in several rows (issue #69's panel, expanded_panel.h). `allowed`: the horizontal layout, the setting and
    // a window that draws it; `visible`: how many words of the page the window shows, 0 when that is not
    // known (the last count stays).
    void set_window(bool allowed, int visible);
    Outcome panel(ExpandedPanelAction action);  // its button and the wheel
    Outcome pick_word(int index);  // a click in it: of all words
    ExpandedCandidateView panel_view() const;

    State state() const { return state_; }
    // Changes with the line, a pick, Tab, Esc, Backspace, a commit; not with the caret, the focus, the list opened or
    // closed, or commit_waits.
    std::uint64_t generation() const { return generation_; }
    const std::string& line() const { return line_; }  // every key typed
    const std::vector<bool>& number_pad() const { return number_pad_; }  // the bytes of the line from the number pad
    std::size_t caret() const;  // byte of the line; converted: the focused group's begin
    std::size_t tail() const;   // where the letters after a kept sentence begin; line().size() when none
    const std::vector<MixedGroup>& groups() const { return groups_; }  // the sentence (kConverted, kList, and before a tail)
    const MixedReading& reading() const { return reading_; }  // of that sentence
    int focus() const;  // the group ← → stand on; -1 none
    Notice notice() const { return notice_; }

    // The answers of the owner; false (nothing changes) when `generation` is not the present one.
    // kConverting -> kConverted, or a late / rewritten one. While the list is open it is kept, and put in when the list
    // closes without a pick. There is no "failed": the owner then gives the engine's sentence.
    bool converted(std::uint64_t generation, MixedSentence sentence, Notice notice);
    void list(std::vector<CandidateEntry> words);  // after kOpenList; empty: the list does not open
    const std::vector<CandidateEntry>& words() const { return words_; }
    int page() const;
    int highlighted() const;  // of the page; the open panel's highlight is in panel_view()
    // Groups up to and with the last changed one: they are given to the model as `written`. 0: whole conversion.
    std::size_t kept_groups() const;
    bool commit_waits() const;  // Space or Enter came while converting
    // It did and the sentence is in: kCommit, the line is empty after it; else handled = false.
    Outcome take_due_commit();
    void clear_changed();          // changed_ms over
    void set_full(bool full);      // the model can read no more: text keys are eaten
    std::string shown_text() const;  // for the program: the line, or the sentence and the tail
    std::string take_shown();  // shown_text(), the line is empty after it: a language or method switch, voice
    void clear(bool keep_for_restore);
    void forget_cleared();  // a key went to the program: Shift+Backspace no longer brings the line back

private:
    static constexpr std::size_t kNoTail = static_cast<std::size_t>(-1);

    Outcome letters_key(Key key, std::string_view text);
    Outcome converted_key(Key key, std::string_view text);
    Outcome list_key(Key key, std::string_view text);
    std::optional<Outcome> panel_key(Key key, std::string_view text);  // none: the key leaves the list
    Outcome type(std::string_view text, bool number_pad);
    Outcome erase(std::size_t begin, std::size_t end);
    void back_to_letters();  // the whole line, or behind a kept sentence what was typed after it
    Outcome commit(std::string text, bool as_typed);
    Outcome pick_entry(std::size_t entry);
    void close_list();
    void drop_words();
    bool open_panel(ExpandedPanelState& panel) const;  // false: the words after the page need no second row, or it is off
    void hold_words(ExpandedPanelState& panel, int row) const;
    void move_panel_to_row(int row);
    void step_panel(int step);
    void highlight_as_panel();
    void take_rewritten(MixedSentence sentence);
    std::size_t next_group(std::size_t from, bool forward) const;  // the next that is no symbol; none: groups_.size()
    std::size_t first_letter() const { return tail_ == kNoTail ? 0 : tail_; }
    void changed_line() { ++generation_; }

    std::size_t max_keys_;
    bool space_;
    std::size_t page_size_;

    State state_ = State::kEmpty;
    std::uint64_t generation_ = 0;
    std::string line_;
    std::vector<bool> number_pad_;
    std::size_t caret_ = 0;
    bool full_ = false;
    std::string cleared_line_;  // by Esc: Shift+Backspace brings it back
    std::vector<bool> cleared_number_pad_;

    std::vector<MixedGroup> groups_;
    MixedReading reading_;
    std::size_t tail_ = kNoTail;
    std::size_t focus_ = 0;  // groups_.size(): none
    Notice notice_ = Notice::kNone;
    bool commit_waits_ = false;
    bool rewriting_ = false;  // the groups behind the last picked one are asked for again

    std::vector<CandidateEntry> words_;
    std::size_t highlighted_ = 0;  // of all words; while the panel is open the row's, on the page it was opened over
    bool panel_allowed_ = false;
    int visible_words_ = 0;  // of the open list's page; 0: not known yet
    ExpandedPanelState panel_;
    std::optional<MixedSentence> rewritten_;  // came while the list was open
};

}  // namespace cxxime

#endif  // CXXIME_MIXED_INPUT_H_
