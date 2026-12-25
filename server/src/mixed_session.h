// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// One session's 混输: the line (mixed_input.h), what the model is asked for it and what its answers do. Used under the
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
        std::string method = "full";       // full, shuangpin, zhuyin, jyutping
        cxxime::Engine* engine = nullptr;  // in this method, with `resources`
        SharedResourceSnapshot resources;
        bool use_model = false;     // SessionEntry::may_use_model() and uni_options()
        bool model_loaded = false;  // UniQueue::ready(), asked now: never remembered (unloaded after idle_seconds, a crash)
        bool can_refresh = false;   // kClientCapabilityCandidateRefresh; without it nothing may wait for the model
        bool long_text = false;     // kClientCapabilityLongText; without it a line stays short enough for 255 bytes
    };
    // The request to put into the queue now. SessionManager does it at once, still under the session's lock, and keeps
    // the ticket.
    struct Ask {
        std::uint64_t request = 0;  // its number: answered()
        cxxime::uni::Prompt prompt;
        int max_tokens = 0;
        int timeout_ms = 0;
    };
    // The line as the program gets it: the letters (注音: ㄅㄆㄇ), the sentence, or the sentence and new letters.
    struct Shown {
        std::string text;
        std::size_t caret = 0;               // converted: where the focused group begins
        cxxime::MixedView::Span focus = {};  // the focused group; empty: none
    };
    using Outcome = cxxime::MixedInput::Outcome;

    void prepare(const Setup& setup);  // before each key and click; an open line keeps its script, method and runtime
    bool composing() const { return input_.state() != cxxime::MixedInput::State::kEmpty; }
    const cxxime::MixedInput& input() const { return input_; }
    cxxime::Language script() const { return setup_.script; }
    // The character before the line, for the space between Chinese and English at its left edge.
    cxxime::TextEdge left_edge() const { return left_; }
    bool spaced() const { return space_; }  // methods.mixed.space

    // A key-down without Ctrl or Alt. `handled` false: not a key of the line. kCommit: `commit` is what the program gets.
    Outcome key(const cxxime::KeyEvent& event, const cxxime::OutputOptions& opts);
    Outcome pick(int index);  // a click, 0-based on the page shown
    // The words in several rows. After prepare().
    void set_window(bool allowed, int visible) { input_.set_window(allowed, visible); }
    Outcome panel(cxxime::ExpandedPanelAction action);
    Outcome pick_word(int index);  // a click there: of all words
    cxxime::ExpandedCandidateView panel_view() const { return input_.panel_view(); }
    // Space or Enter came while converting: the commit, before `event` is typed (or with no key, when the client asks for
    // the page). A letter does not wait for the model any more: the engine's sentence goes.
    Outcome take_due_commit(const cxxime::KeyEvent* event = nullptr, const cxxime::OutputOptions& opts = {});
    Outcome take_shown();  // the line ends as it stands: a language or script switch, voice; handled false when it is empty
    void clear();          // the line and its requests are dropped
    // `runtime` is the one in use now: with no line open an older one is let go, and its dictionaries with it.
    void release_old(const std::shared_ptr<const cxxime::EngineRuntimeState>& runtime);
    void forget_cleared() { input_.forget_cleared(); }  // a key the line did not get
    // Backspace or Delete held after it emptied the line: its repeats do not go on to the program's text (issue #64).
    bool swallows(const cxxime::KeyEvent& event);

    std::optional<Ask> take_ask();
    bool asking() const;  // an answer is still of use
    // The beginning of the line's prompts (tag, global notes, before, after): once a line, at its first key.
    std::optional<cxxime::uni::Prompt> take_read_ahead();
    // The answer; true: something changed and the client is to be told. May leave a next Ask (the tie-break).
    bool answered(std::uint64_t request, const cxxime::uni::Written& written);

    Shown shown() const;
    cxxime::CandidatePresentationPage page() const;  // the words of the open list, else none
    cxxime::MixedView view(std::uint64_t candidate_revision) const;

private:
    using Clock = std::chrono::steady_clock;
    struct LineKey {
        cxxime::MixedInput::Key key = cxxime::MixedInput::Key::kText;
        std::string text;
        bool starts = false;
    };
    // The keys behind the kept groups, read.
    struct Rest {
        cxxime::MixedReading reading;       // bytes of the whole line, units and chunks counted on from the kept part
        std::vector<std::size_t> doubts;    // chunks that could be read the other way, closest first, for read_rest
        std::size_t first_unit = 0;         // units before it
    };
    // A conversion on its way to the model.
    struct Work {
        std::uint64_t request = 0;
        std::uint64_t generation = 0;
        bool due = true;                    // to be asked (take_ask)
        bool late = false;                  // the model was not loaded: the engine's sentence stands there meanwhile
        Clock::time_point deadline;
        std::vector<cxxime::MixedGroup> kept;
        cxxime::uni::Prompt prompt;
        Rest rest;                          // as asked now
        std::vector<std::size_t> doubts;    // of the first reading: tried one after another, each against the best so far
        std::size_t next_doubt = 0;
        std::vector<std::size_t> flipped, best_flipped;
        Clock::time_point asked;            // the first time
        bool asked_again = false, asked_standard = false;
        std::optional<cxxime::MixedSentence> best;
        double best_ln_p = 0;
    };

    std::optional<LineKey> line_key(const cxxime::KeyEvent& event, const cxxime::OutputOptions& opts) const;
    Outcome picked(Outcome outcome);
    void after_input(cxxime::MixedInput::Do what);
    void convert();
    cxxime::MemoryScheme note_scheme() const;
    void prepare_notes() const;
    void add_notes(const cxxime::MixedReading& all, cxxime::uni::Prompt* prompt);
    bool ask_again(Work& work);
    bool ask_next_doubt(Work& work);
    bool ask_standard(Work& work);
    bool notes_can_be_dropped(const Work& work) const;
    bool ask_without_notes(Work& work, int waited_ms);
    void finish(Work work);
    void use_engine_sentence(cxxime::MixedInput::Notice notice);
    void open_list();
    Rest read_rest(const std::vector<cxxime::MixedGroup>& kept, const std::vector<std::size_t>& flipped) const;
    cxxime::MixedReading whole(const std::vector<cxxime::MixedGroup>& kept, const Rest& rest) const;
    cxxime::uni::Prompt prompt_around() const;  // tag, before, after
    std::optional<cxxime::MixedSentence> sentence_of(const Work& work, const cxxime::uni::Written& written) const;
    cxxime::MixedSentence engine_sentence(const std::vector<cxxime::MixedGroup>& kept, const Rest& rest) const;
    std::optional<cxxime::MixedSentence> aligned(const std::vector<cxxime::MixedGroup>& kept, const Rest& rest,
                                                 const cxxime::MixedWritten& written, int max_marks) const;
    std::vector<cxxime::MixedUnit> units_of(const cxxime::MixedGroup& group) const;
    cxxime::MixedRun run_of(const std::vector<cxxime::MixedUnit>& units, std::size_t begin, std::size_t end) const;
    std::string before_caret() const;
    std::string joined(std::size_t groups) const;  // the text of the first groups as shown
    cxxime::MixedView::Span span_of(std::size_t group) const;  // in the text shown
    const cxxime::Config& config() const { return setup_.resources.runtime->config(); }

    Setup setup_;
    std::shared_ptr<const cxxime::EnglishLexicon> english_;
    std::shared_ptr<const cxxime::ZhuyinTones> tones_;
    const cxxime::ZhuyinLayout* layout_ = nullptr;  // 注音
    cxxime::MixedScheme scheme_ = cxxime::MixedScheme::kPinyin;
    std::unique_ptr<cxxime::MixedKeyReader> reader_;
    std::unique_ptr<cxxime::MixedFuzzy> fuzzy_;        // 模糊音 is on, 全拼 or 双拼
    std::shared_ptr<const cxxime::WordCounts> words_;  // of the script
    bool space_ = true;

    cxxime::MixedInput input_;
    cxxime::TextEdge left_;
    std::uint32_t swallowed_key_ = 0;
    bool read_ahead_due_ = false;
    SteadyNotes notes_;  // of this line's prompts
    // With so much text before the caret the model did not answer in time when found notes stood before it.
    std::size_t too_long_for_notes_ = std::numeric_limits<std::size_t>::max();
    std::uint64_t last_request_ = 0;
    std::optional<Work> work_;
};

#endif  // CXXIME_SERVER_MIXED_SESSION_H_
