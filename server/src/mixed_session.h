// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// One session's 混输, or the word editing of ordinary pinyin (issue #103, Setup::ordinary): the line (mixed_input.h),
// what the model is asked for it and what its answers do. Used under the
// session's lock. It talks to no queue itself: SessionManager takes its questions (take_ask) to the model.
#ifndef CXXIME_SERVER_MIXED_SESSION_H_
#define CXXIME_SERVER_MIXED_SESSION_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/candidate_presentation.h>
#include <cxxime/config.h>
#include <cxxime/engine.h>
#include <cxxime/english_lexicon.h>
#include <cxxime/key_event.h>
#include <cxxime/mixed_fuzzy.h>
#include <cxxime/mixed_input.h>
#include <cxxime/mixed_view.h>
#include <cxxime/output_options.h>
#include <cxxime/uni_model.h>
#include <cxxime/word_gap.h>
#include <cxxime/zhuyin_input.h>

#include "session_manager.h"
#include "steady_notes.h"

class MixedSession {
public:
    struct Setup {
        cxxime::Language script = cxxime::Language::kHans;
        std::string method = "full";       // full, shuangpin, zhuyin, jyutping; script kEnglish: not used
        cxxime::Engine* engine = nullptr;  // in this method, with `resources`
        SharedResourceSnapshot resources;
        bool use_model = false;     // SessionEntry::may_use_model() and uni_options()
        bool model_loaded = false;  // UniQueue::ready(), asked now: never remembered (unloaded after idle_seconds, a crash)
        const char* no_model = "off";  // use_model false: why, for the trace (model_trace.h)
        std::uint32_t session_id = 0;  // for the trace
        bool own_model = false;     // the user's own model (plugins.convert) writes, not the 0.5B: always behind the engine's
                                    // sentence, for it may take seconds, and asked once, for it gives no probabilities
        bool can_refresh = false;   // kClientCapabilityCandidateRefresh; without it nothing may wait for the model
        bool long_text = false;     // kClientCapabilityLongText; without it a line stays short enough for 255 bytes
        bool reads_code = true;     // the model learned the marks of code (MixedOptions::code)
        bool ordinary = false;      // word editing of ordinary pinyin: no model, the engine reads all letters as Chinese
    };
    // The request to put into the queue now. SessionManager does it at once, still under the session's lock, and keeps
    // the ticket.
    struct Ask {
        std::uint64_t request = 0;  // its number: answered()
        bool own = false;           // for the user's own model, and in its form (mixed_plugin_input)
        cxxime::uni::Prompt prompt;
        int max_tokens = 0;
        int timeout_ms = 0;
    };
    // The line as the program gets it: the letters (注音: ㄅㄆㄇ), the sentence, or the sentence and new letters.
    struct Shown {
        std::string text;
        std::size_t caret = 0;               // converted: where the focused group begins, or the end
        cxxime::MixedView::Span focus = {};  // the focused group; empty: none
    };
    using Outcome = cxxime::MixedInput::Outcome;

    void prepare(const Setup& setup);  // before each key and click; an open line keeps its script, method and runtime
    // The key that switches the script came with a line open: its letters, to be read anew after prepare() for the next
    // script. A sentence is converted again. After read_anew() take_ask().
    struct Letters {
        std::string line;
        std::vector<bool> number_pad;
        bool converted = false;
        std::vector<std::string> typed_bytes;
    };
    Letters take_letters();
    void read_anew(Letters letters);
    // Word editing: the engine's sentence, its last word marked. After prepare().
    void open(cxxime::WordEditing words) {
        input_.open(std::move(words.line), std::move(words.sentence), std::move(words.typed_bytes));
    }
    bool ordinary() const { return setup_.ordinary; }
    // Word editing: a key-down does something to the line, is used up by it, or belongs to ordinary typing.
    enum class WordKey { kOwn, kEaten, kOther };
    WordKey word_key(const cxxime::KeyEvent& event) const;
    bool composing() const { return input_.state() != cxxime::MixedInput::State::kEmpty; }
    const cxxime::MixedInput& input() const { return input_; }
    cxxime::Language script() const { return setup_.script; }
    // The character before the line, for the space between Chinese and English at its left edge.
    cxxime::TextEdge left_edge() const { return left_; }
    bool spaced() const { return space_; }  // methods.mixed.space; word editing: the engine knows

    // A key-down without Ctrl or Alt. `handled` false: not a key of the line. kCommit: `commit` is what the program gets.
    Outcome key(const cxxime::KeyEvent& event, const cxxime::OutputOptions& opts);
    Outcome pick(int index);  // a click, 0-based on the page shown
    // The words in several rows. After prepare().
    void set_window(bool allowed, int visible, bool side_by_side) { input_.set_window(allowed, visible, side_by_side); }
    Outcome panel(cxxime::ExpandedPanelAction action);
    Outcome pick_word(int index);  // a click there: of all words
    cxxime::ExpandedCandidateView panel_view() const { return input_.panel_view(); }
    // Space or Enter came while converting: the commit, before `event` is typed (or with no key, when the client asks for
    // the page). A letter does not wait for the model any more: the engine's sentence goes.
    Outcome take_due_commit(const cxxime::KeyEvent* event = nullptr, const cxxime::OutputOptions& opts = {});
    Outcome take_shown();  // the line ends as it stands: a language or script switch, voice; handled false when it is empty
    // What a commit teaches: its unbroken runs of Chinese (Engine::learn_mixed).
    std::vector<std::vector<cxxime::MixedPart>> learned(const Outcome& outcome) const;
    // 英文: its words, each with the letters typed for it (Engine::learn_mixed_english).
    std::vector<std::pair<std::string, std::string>> learned_english(const Outcome& outcome) const;
    void clear();          // the line and its requests are dropped
    // `runtime` is the one in use now: with no line open an older one is let go, and its dictionaries with it.
    void release_old(const std::shared_ptr<const cxxime::EngineRuntimeState>& runtime);
    void forget_cleared() { input_.forget_cleared(); }  // a key the line did not get
    // Backspace or Delete held after it emptied the line: its repeats do not go on to the program's text (issue #64).
    bool swallows(const cxxime::KeyEvent& event);

    std::optional<Ask> take_ask();
    bool asking() const;  // an answer is still of use
    // The beginning of the line's prompts (tag, global notes, before, after): at its first key, and at the end of a word
    // when the tag is another one by then.
    std::optional<cxxime::uni::Prompt> take_read_ahead();
    // The answer; true: something changed and the client is to be told. May leave a next Ask (the tie-break).
    bool answered(std::uint64_t request, const cxxime::uni::Written& written);
    // The last answer was the user's own model's and did not fit the keys: OwnModel::answer_unused. Once.
    bool take_unfit() { return std::exchange(unfit_, false); }

    Shown shown() const;
    cxxime::CandidatePresentationPage page() const;  // the words of the open list, else none
    cxxime::MixedView view(std::uint64_t candidate_revision) const;

private:
    using Clock = std::chrono::steady_clock;
    struct LineKey {
        cxxime::MixedInput::Key key = cxxime::MixedInput::Key::kText;
        std::string text;
        bool starts = false;
        char original_key = 0;  // punctuation already changed by the layout
    };
    // What is to be converted: the keys behind the kept groups, or the letters that were corrected.
    struct Task {
        cxxime::MixedSentence sentence;                 // what is there, with the old words of corrected letters
        std::vector<cxxime::MixedInput::Letters> parts;  // still to do, the first in front
    };
    struct Part {
        std::size_t begin = 0, end = 0;       // bytes of the line
        cxxime::MixedSentence front, behind;  // they stay
        std::vector<cxxime::MixedGroup> was;  // the words before the letters were corrected; none: a first conversion
        std::string after;                    // corrected: the text behind it
        bool last = false;                    // of its task
    };
    // The keys of a part, read.
    struct Rest {
        cxxime::MixedReading reading;     // bytes of the whole line
        std::vector<std::size_t> doubts;  // chunks that could be read the other way, closest first, for read_rest
    };
    // Chinese typed at one go, as ordinary typing holds it.
    struct Typed {
        cxxime::MixedRun run;           // no keys: there is none
        std::vector<std::size_t> ends;  // where in the line each of run.keys ends
        std::size_t begin = 0;          // in the line
        bool more = false;              // more Chinese follows it
    };
    // A conversion on its way to the model.
    struct Work {
        std::uint64_t request = 0;
        std::uint64_t generation = 0;
        bool own = false;                   // Setup::own_model when it was begun
        bool due = true;                    // to be asked (take_ask)
        bool late = false;                  // own, or the model was not loaded: the engine's sentence stands there meanwhile
        Clock::time_point deadline;
        Task task;
        Part part;                          // the first of its parts
        cxxime::uni::Prompt prompt;
        Rest rest;                          // as asked now
        std::vector<std::size_t> doubts;    // of the first reading: tried one after another, each against the best so far
        std::size_t next_doubt = 0;
        std::vector<std::size_t> flipped, best_flipped;
        Clock::time_point asked;            // the first time
        bool asked_again = false, asked_standard = false;
        std::optional<cxxime::MixedSentence> best;
        double best_ln_p = 0;
        const char* unused = "failed";      // no `best`: why (model_trace.h)
    };

    std::optional<LineKey> line_key(const cxxime::KeyEvent& event, const cxxime::OutputOptions& opts) const;
    void begin_line();
    Outcome after_input(Outcome outcome);
    void convert();
    void drop_work();  // the line went on without the answer
    void trace_unused(const char* reason, Clock::time_point asked = {}) const;
    cxxime::MemoryScheme note_scheme() const;
    void prepare_notes() const;
    void add_notes(const cxxime::MixedReading& all, cxxime::uni::Prompt* prompt);
    bool ask_again(Work& work);
    bool ask_next_doubt(Work& work);
    bool ask_standard(Work& work);
    bool notes_can_be_dropped(const Work& work) const;
    bool ask_without_notes(Work& work, int waited_ms);
    void finish(Work work, cxxime::MixedInput::Notice not_used);
    Task task() const;
    Part first_part(const Task& task) const;
    std::optional<Work> work_on(Task task);  // its first part; none: the model cannot be asked for it
    void use_engine_sentence(Task task, cxxime::MixedInput::Notice notice);
    void use_sentence(cxxime::MixedSentence sentence, cxxime::MixedInput::Notice notice);
    void open_list();
    std::vector<std::string> spellings(const cxxime::MixedGroup& group) const;  // word editing: of an English word
    void add_words();
    // The words of `typed` and where each ends in the line; `more`: there are `limit` of them.
    void read_words(const Typed& typed, std::size_t limit, cxxime::MixedInput::List* list) const;
    cxxime::MixedReading read(const std::string& keys, const std::vector<bool>& number_pad = {},
                              const std::vector<std::size_t>& flipped = {}) const;
    cxxime::MixedReading read_keys(std::size_t begin, std::size_t end, const std::vector<std::size_t>& flipped) const;
    Rest read_rest(const Part& part, const std::vector<std::size_t>& flipped) const;
    cxxime::MixedReading asked(const Part& part, const Rest& rest) const;  // what the model reads
    // 英文 when what the model reads holds no Chinese, whatever the rest of the line is: so it was trained.
    const char* tag(bool chinese) const;
    void set_input(const cxxime::MixedReading& asked, bool own, cxxime::uni::Prompt* prompt) const;  // tag and input
    cxxime::uni::Prompt prompt_around() const;  // before, after
    std::optional<cxxime::MixedSentence> sentence_of(const Work& work, const cxxime::uni::Written& written) const;
    // Whether a space stands before units[i], written `text`, behind `left`, where no model wrote one.
    bool space_between(const std::string& left, const std::string& text, const std::vector<cxxime::MixedUnit>& units,
                       std::size_t i) const;
    // `*text`: what the engine wrote for the part.
    cxxime::MixedSentence engine_sentence(const Part& part, const Rest& rest, std::string* text) const;
    std::optional<cxxime::MixedSentence> aligned(const Part& part, const Rest& rest, const cxxime::MixedWritten& written,
                                                 const cxxime::MixedMarks& marks) const;
    cxxime::MixedSentence converted_words(const Part& part) const;  // word editing: by the engine alone
    cxxime::MixedSentence placed(const Part& part, cxxime::MixedSentence sentence) const;  // between front and behind
    cxxime::MixedWords words() const { return {words_, config().candidate_learning}; }
    void cut(cxxime::MixedSentence* sentence, const std::string& line) const;  // into groups anew
    // The units of the line's bytes [begin, end), of `reading` when it has them.
    std::vector<cxxime::MixedUnit> units_of(const cxxime::MixedReading& reading, const std::string& line, std::size_t begin,
                                            std::size_t end) const;
    // The first Chinese in them; 英文: the first word.
    Typed typed(const cxxime::MixedReading& reading, const std::string& line, std::size_t begin, std::size_t end) const;
    cxxime::MixedRun run_of(const std::vector<cxxime::MixedUnit>& units, std::size_t begin, std::size_t end) const;
    std::string before_caret() const;            // for the engine
    std::string before_caret_for_model() const;  // as much as the user lets his own model have
    std::string joined(std::size_t groups) const;  // the text of the first groups as shown
    cxxime::MixedView::Span span_of(std::size_t group) const;  // in the text shown
    std::string shown_keys(std::vector<std::size_t>* map) const;  // the line; where each of its bytes is in that
    const cxxime::Config& config() const { return setup_.resources.runtime->config(); }

    Setup setup_;
    std::shared_ptr<const cxxime::EnglishLexicon> english_;
    std::shared_ptr<const cxxime::ZhuyinTones> tones_;
    const cxxime::ZhuyinLayout* layout_ = nullptr;  // 注音
    cxxime::MixedScheme scheme_ = cxxime::MixedScheme::kPinyin;
    std::unique_ptr<cxxime::MixedKeyReader> reader_;   // none for word editing: the engine reads its letters
    std::unique_ptr<cxxime::MixedFuzzy> fuzzy_;        // 模糊音 is on, 全拼 or 双拼
    std::shared_ptr<const cxxime::WordCounts> words_;  // of the script
    bool space_ = true;

    cxxime::MixedInput input_;
    cxxime::TextEdge left_;
    std::uint32_t swallowed_key_ = 0;
    bool read_ahead_due_ = false;
    std::string read_ahead_tag_;
    SteadyNotes notes_;  // of this line's prompts
    mutable std::string text_start_;  // steady_text.h
    // With so much text before the caret the model did not answer in time when found notes stood before it.
    std::size_t too_long_for_notes_ = std::numeric_limits<std::size_t>::max();
    std::uint64_t last_request_ = 0;
    std::optional<Work> work_;
    bool unfit_ = false;
};

#endif  // CXXIME_SERVER_MIXED_SESSION_H_
