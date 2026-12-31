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
    // kCorrecting: ↑, the caret is in the letters above the sentence.
    enum class State { kEmpty, kLetters, kConverting, kConverted, kList, kCorrecting };
    enum class Key { kText, kNumberPad, kSpace, kTab, kShiftTab, kEnter, kShiftEnter, kBackspace, kShiftBackspace, kDelete,
                     kEscape, kLeft, kRight, kHome, kEnd, kUp, kDown, kPageUp, kPageDown };
    enum class Notice { kNone, kLoading, kNotUsed, kStarting };  // 等高级模型答复 / 这次没用高级模型 / 插件还在启动
    // kMoreWords: the key goes past the words listed so far; nothing happened yet. add_words(), then the same key again.
    // kNoWait: a letter for behind the sentence came while corrected ones wait for the model; nothing happened yet.
    // converted() with the engine's words, then the same key again.
    enum class Do { kNothing, kConvert, kRewrite, kOpenList, kMoreWords, kNoWait, kCommit };
    struct Outcome {
        bool handled = false;  // false: the key is the program's, nothing changed
        Do what = Do::kNothing;
        std::string commit;     // kCommit: the text
        bool as_typed = false;  // the letters, not a sentence
        bool cut = false;       // a word was picked: the groups are cut anew (cut())
        MixedSentence sentence;  // kCommit of a sentence: it and its line, to learn from
        std::string line;
        std::vector<std::string> typed_bytes;
    };
    // The words of the open group, or of what is left of it when its beginning was picked (rest()).
    struct List {
        std::vector<CandidateEntry> words;
        std::vector<std::size_t> ends;  // where in the line each ends: a word may read the beginning only
        std::size_t begin = 0;          // where they begin: what is typed before that (3dian) stays
        std::size_t end = 0;            // where a word finishes the group; what is typed after that stays
        std::size_t marked = 0;
        bool more = false;              // there may be more: kMoreWords
        std::string original;           // #145: original keys of [begin, group.end), empty for pure English
    };

    struct Letters {  // bytes of the line
        std::size_t begin = 0, end = 0;
    };

    // `space_parts`: a typed space parts words; 注音: it is a tone.
    explicit MixedInput(std::size_t max_keys = 256, bool space = true, int page_size = 9, bool space_parts = true);

    // `text`: one character (UTF-8) for kText / kNumberPad. `starts`: it may begin a line (a letter or a digit; zhuyin: a
    // symbol key too).
    Outcome key(Key key, std::string_view text = {}, bool starts = false, char original_key = 0);
    Outcome pick(int index);  // a click, 0-based on the page shown

    // The words in several rows (issue #69's panel, expanded_panel.h). `allowed`: the horizontal layout, the setting and
    // a window that draws it; `visible`: how many words of the page the window shows, 0 when that is not
    // known (the last count stays); `side_by_side`: the horizontal layout.
    void set_window(bool allowed, int visible, bool side_by_side);
    Outcome panel(ExpandedPanelAction action);  // its button and the wheel
    Outcome pick_word(int index);  // a click in it: of all words
    ExpandedCandidateView panel_view() const;

    State state() const { return state_; }
    // Changes with the line, a pick, Tab, Esc, Backspace, a commit; not with the caret, the focus, the list opened or
    // closed, or commit_waits.
    std::uint64_t generation() const { return generation_; }
    const std::string& line() const { return line_; }  // every key typed
    const std::vector<bool>& number_pad() const { return number_pad_; }  // the bytes of the line from the number pad
    std::size_t caret() const;  // byte of the line; converted: the focused group's begin, or the end; correcting: in the letters
    std::size_t tail() const;   // where the letters after a kept sentence begin; line().size() when none
    const std::vector<MixedGroup>& groups() const { return groups_; }  // the sentence (kConverted, kList, and before a tail)
    const MixedReading& reading() const { return reading_; }  // of that sentence
    int focus() const;  // the group ← → stand on; -1: behind the sentence, as after Tab
    Notice notice() const { return notice_; }
    // From ↑ until the changed letters are converted (kCorrecting, then kConverting) the sentence stands as it was, and
    // groups() and reading() are places of the line before ↑.
    bool correcting() const { return correction_.has_value(); }
    Letters letters_of(std::size_t group) const;  // now
    // The sentence as places of the present line, without the groups that have no letters left. `changed`: the letters are
    // others, what is there still has to be converted (it has no pieces and no units).
    MixedSentence corrected() const;

    // The answers of the owner; false (nothing changes) when `generation` is not the present one.
    // kConverting -> kConverted, or a late / rewritten one. While the list is open it is kept, and put in when the list
    // closes without a pick. There is no "failed": the owner then gives the engine's sentence.
    bool converted(std::uint64_t generation, MixedSentence sentence, Notice notice);
    void list(List list);  // after kOpenList; without words it does not open
    void add_words(std::vector<CandidateEntry> words, std::vector<std::size_t> ends);  // after kMoreWords: the rest of them
    void cut(std::vector<MixedGroup> groups);  // after Outcome::cut: the same sentence in other groups
    const List& list() const { return list_; }
    const std::vector<CandidateEntry>& words() const { return list_.words; }
    int page() const;
    std::size_t page_words() const;  // of the page shown, including a short first page
    std::size_t page_begin() const { return pages_.back(); }  // its first word
    int highlighted() const;  // of the page; the open panel's highlight is in panel_view()
    // A group may be picked piece by piece (北, then 经). Meanwhile its text is what was picked and what stood, or was typed,
    // for the rest. Where that rest begins in the line, and in the group's text; without pieces the group's begin and 0.
    std::size_t rest() const;
    std::size_t rest_in_text() const;
    // The sentence up to the last picked word: it is given to the model as `written`. Empty: whole conversion.
    std::vector<MixedGroup> kept() const;
    bool commit_waits() const;  // Space or Enter came while converting
    // It did and the sentence is in: kCommit, the line is empty after it; else handled = false.
    Outcome take_due_commit();
    void clear_changed();          // changed_ms over
    void set_full(bool full);      // the model can read no more: text keys are eaten
    std::string shown_text() const;  // for the program: the line, or the sentence and the tail
    Outcome take_shown();  // kCommit of shown_text(), the line is empty after it: a language or method switch, voice
    void take_line(std::string line, std::vector<bool> number_pad, std::vector<std::string> typed_bytes = {});
    void open(std::string line, MixedSentence sentence, std::vector<std::string> typed_bytes = {});
    const std::vector<std::string>& typed_bytes() const { return typed_bytes_; }
    std::string original(std::size_t begin, std::size_t end) const;
    void clear(bool keep_for_restore);
    void forget_cleared();  // a key went to the program: Shift+Backspace no longer brings the line back

private:
    static constexpr std::size_t kNoTail = static_cast<std::size_t>(-1);
    struct Step {
        CandidateEntry word;
        std::size_t begin = 0, end = 0;  // bytes of the line
    };

    Outcome letters_key(Key key, std::string_view text);
    Outcome converted_key(Key key, std::string_view text);
    Outcome list_key(Key key, std::string_view text);
    Outcome correcting_key(Key key, std::string_view text);
    std::optional<Outcome> panel_key(Key key, std::string_view text);  // none: the key leaves the list
    Outcome type(std::string_view text, bool number_pad);
    Outcome erase(std::size_t begin, std::size_t end);
    void correct();  // ↑
    void go_over(Letters letter, bool forward);
    bool same_letters(std::size_t group) const;  // as before ↑
    std::size_t corrected_place() const;         // where the first change is
    void back_to_letters();  // the whole line, or behind a kept sentence what was typed after it
    Outcome commit(std::string text, bool as_typed);
    Outcome pick_entry(std::size_t entry);
    Outcome take_step(Step step, bool last);
    Outcome step_back();
    Outcome finish_group();
    Outcome settle();  // the list closes: what was picked of the group and what is shown for the rest
    std::string rest_text() const;
    void show_steps();
    void mark(std::size_t entry);
    void place_original(std::size_t shown);
    std::size_t panel_entry(const ExpandedPanelState& panel, std::size_t index) const;
    void close_list();
    void drop_words();
    bool open_panel(ExpandedPanelState& panel) const;  // false: the words after the page need no second row, or it is off
    void hold_words(ExpandedPanelState& panel, int row) const;
    void move_panel_to_row(int row);
    void step_panel(int step);
    void highlight_as_panel();
    void take_rewritten(MixedSentence sentence);
    std::size_t next_group(std::size_t from, bool forward) const;  // the next that is no symbol; none: groups_.size()
    void replace_groups(std::vector<MixedGroup> groups);  // the focus stays at its place
    void stand_at(std::size_t place);  // the focus on the group there, or behind it when nothing is left to pick there
    std::size_t kept_end() const;      // behind the last group with a picked word
    std::size_t first_letter() const { return tail_ == kNoTail ? 0 : tail_; }
    void changed_line() { ++generation_; }

    std::size_t max_keys_;
    bool space_;
    std::size_t page_size_;
    bool space_parts_;

    State state_ = State::kEmpty;
    std::uint64_t generation_ = 0;
    std::string line_;
    std::vector<bool> number_pad_;
    // Usually empty: each byte is itself. For folded case, auxiliary keys and converted
    // punctuation, the original keys at each byte of the line used for alignment.
    std::vector<std::string> typed_bytes_, cleared_typed_bytes_;
    char original_key_ = 0;
    std::size_t caret_ = 0;
    bool full_ = false;
    std::string cleared_line_;  // by Esc: Shift+Backspace brings it back
    std::vector<bool> cleared_number_pad_;

    std::vector<MixedGroup> groups_;
    MixedReading reading_;
    std::size_t tail_ = kNoTail;
    std::size_t focus_ = 0;  // groups_.size(): behind them
    Notice notice_ = Notice::kNone;
    bool commit_waits_ = false;
    bool rewriting_ = false;  // the groups behind the last picked one are asked for again

    struct Correction {
        std::string line;  // these three as before ↑
        std::vector<bool> number_pad;
        std::size_t focus = 0;
        std::vector<Letters> letters;  // of each group now
        std::vector<std::string> typed_bytes;
    };
    std::optional<Correction> correction_;  // focus_: the group whose letters the caret is in

    List list_;
    std::size_t original_at_ = kNoTail;
    std::vector<Step> steps_;  // the pieces picked of the open group
    MixedGroup whole_;         // that group before the first of them
    bool mark_moved_ = false;  // by the user, since the list came
    std::vector<std::size_t> pages_{0};  // the first word of each page up to the one shown: a page ends where the window did
    std::size_t highlighted_ = 0;  // of all words; while the panel is open the row's, on the page it was opened over
    bool panel_allowed_ = false, side_by_side_ = false;
    int visible_words_ = 0;  // of the open list's page; 0: not known yet
    ExpandedPanelState panel_;
    std::optional<MixedSentence> rewritten_;  // came while the list was open
};

// A text put in as it stands: never learned.
CandidateEntry plain_entry(const std::string& text);

}  // namespace cxxime

#endif  // CXXIME_MIXED_INPUT_H_
