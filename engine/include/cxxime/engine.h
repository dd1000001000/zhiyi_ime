// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_ENGINE_H_
#define CXXIME_ENGINE_H_

#include <optional>
#include <atomic>
#include <chrono>
#include <ctime>
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cxxime/ascii_composer.h>
#include <cxxime/candidate_preference.h>
#include <cxxime/commit_learning.h>
#include <cxxime/composition_presentation.h>
#include <cxxime/config.h>
#include <cxxime/context.h>
#include <cxxime/context_budget.h>
#include <cxxime/dict.h>
#include <cxxime/direct_aux.h>
#include <cxxime/engine_runtime.h>
#include <cxxime/fuzzy_pinyin.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/laya_rerank.h>
#include <cxxime/mixed_align.h>
#include <cxxime/mixed_keys.h>
#include <cxxime/model_provider.h>
#include <cxxime/output_options.h>
#include <cxxime/plugin_rank.h>
#include <cxxime/processor.h>
#include <cxxime/query_budget.h>
#include <cxxime/query_scratch.h>
#include <cxxime/query_trace.h>
#include <cxxime/symbol_processor.h>
#include <cxxime/table_keys.h>
#include <cxxime/table_reverse.h>
#include <cxxime/uv_mode_processor.h>
#include <cxxime/translator.h>

namespace cxxime {

class SymbolTable;
struct EnglishWord;
struct SlotRequest;
struct SymbolCategory;
struct ContinuationWork;
struct LatticeSession;  // engine/src/lattice_session.h
struct LatticeFound;    // engine/src/lattice_page.h
namespace lattice {
struct Reading;
class Lattice;
}
class PagingAdmission;
struct MethodTraits;  // engine/src/method_traits.h

// Which position the user picked (for the experience log): no text.
struct CandidatePick {
    int index = 0;                     // 0-based position in the candidate list
    bool recommended = false;          // the Laya recommendation was picked
    bool had_recommendation = false;   // the list had a recommendation
    bool plugin = false;               // the list's recommendation was a rank or compose plugin's
    // Issue #78 (the profile page): the composition's first choice, and the recommendation its first page
    // showed, whatever page or panel row the pick is on: who set it (kNone: none, or not the first choice),
    // whether that moved it into the first slot, and whether the pick is it.
    RecommendedBy query_by = RecommendedBy::kNone;
    bool query_promoted = false;
    bool query_picked = false;
};

// 混输: the syllables of one word group or one Chinese part, in the method of the engine's runtime.
struct MixedRun {
    std::string keys;                 // as the method's composition holds them (MixedUnit::engine, ' between full-pinyin syllables)
    std::vector<std::uint8_t> tones;  // zhuyin; else empty
    std::string model_text;           // zhuyin_model_text's form; else empty
    std::size_t syllables = 0;
};

// A part of an unbroken run of Chinese in a committed line of 混输.
struct MixedPart {
    std::vector<CandidateEntry> picked;  // the words the user picked, one after another; empty:
    MixedRun run;                        // the keys of words nobody picked, and what they read (syllables joined by ':')
    std::string text, syllables;
};

// Word editing in ordinary pinyin (issue #103): the letters typed and the sentence they stand for, in word groups.
struct WordEditing {
    std::string line;
    MixedSentence sentence;
    std::vector<std::string> typed_bytes;  // original keys per byte, empty for a line already as typed
};

class Engine {
public:
    // Self-contained Pinyin init: owns resources loaded from the supplied paths.
    bool initialize(const std::string& dict_path, const std::string& config_path = "");

    bool initialize(std::shared_ptr<const EngineRuntimeState> runtime);
    bool apply_runtime_state(std::shared_ptr<const EngineRuntimeState> runtime);
    // The dictionaries and settings in use (tools: word lists applied to its dictionary).
    const EngineRuntimeState* runtime_state() const { return runtime_.get(); }

    void finalize();

    ProcessResult process_key(const KeyEvent& event);
    ProcessResult process_key(const KeyEvent& event, const OutputOptions& opts,
                              int visible_candidate_count = 0);
    // Issue #98, a Shift or Ctrl let go that shortcuts.select_second_third names: 1 for the second candidate, 2
    // for the third, kNoCandidate when it was held for long or a shortcut was run meanwhile. Nothing: not such a
    // key, or no tap. For the engine and word editing, which has the keys while no composition is here.
    static constexpr int kNoCandidate = -1;
    std::optional<int> tapped_candidate(const KeyEvent& event) const;
    const Context& context() const;
    Context& context();
    // F1 aux codes: the aux letters of the current composition as the user typed them, for the
    // candidate hints (user 2026-12-09: 是(R), 是(r), 时间(MR)): after the lead key, lowercase (the
    // aux state); or the uppercase letters right after the code that translate_literal_letters
    // reads as an aux code ("shiR" -> "R"). Empty when no aux code is in effect (aux codes off,
    // no table for the scheme, an uppercase letter in the middle, more letters than the scheme
    // takes, Wubi, ...).
    std::string typed_aux_code() const;
    // F1 aux codes typed as uppercase letters right after the code ("shiR"): how many bytes at the
    // end of the active input they are. User 2026-12-09: they look like the lead key's letters, the
    // aux suffix of the preedit (accent colour; error colour and the list greyed when nothing
    // matches; derive_composition_presentation's aux_letter_bytes). 0 otherwise, also in the lead
    // key's aux state (its letters are not in the input: CompositionState::aux_suffix).
    std::size_t typed_aux_input_bytes() const;
    // The comments the candidate window shows after `entries` (one per entry): each entry's hint
    // (a fuzzy pinyin reading, ...) with the F1 aux code letters typed (是(R), 是(shi · R)), or the
    // usual code of a single character with advanced.aux_code_show ("gc · zhāng"). The bar's page
    // (the server) and the expanded panel's cells (its spans too) both take them from here.
    std::vector<std::string> shown_hints(const std::vector<CandidateEntry>& entries) const;
    bool select_candidate(int index);
    // PR #88: the composition has nothing to offer but itself: English begun by Shift+letter
    // with nothing typed, while it has no candidates. The client shows it in the document and no candidate
    // window (PreeditPresentationFlag::CompositionOnly).
    bool composition_only() const;
    // Issue #62 Z4: the zhuyin processor types (rebuild_pipeline: the method zhuyin with its layout).
    bool zhuyin_input() const { return zhuyin_; }
    bool jyutping_input() const { return jyutping_; }
    // Issue #69 (dev/design/issue69/contract.md), the expanded candidate panel:
    // Whether the window this session's keys answer draws the panel (the server's window with a
    // visible count; not a program's own candidate list or the client's local window). The
    // session manager sets it before each key and EXPANDED_PANEL; false keeps Down as before.
    void set_expand_supported(bool supported) { expand_supported_ = supported; }
    // Down would open the panel now: Context::expand_allowed, a pinyin / shuangpin / Wubi
    // composition with Chinese candidates (not English completion, symbols, U/V, next words)
    // and candidates after the page shown.
    bool can_expand() const;
    // The page reported to the window includes the optional original-keys page.
    // Keep the translator's own extent unchanged for table auto-commit decisions.
    CandidatePresentationPage presentation_page() const;
    // Up to `count` candidates from global index `offset` on (page offsets, issue #57 order),
    // read from the page shown and PagingState::seq (built first as the first PageDown would).
    // Changes no page state: the page history and the seen sets stay. Fewer at the end.
    std::vector<CandidateEntry> peek_candidates(int offset, int count);
    // Commits the candidate at global index `index` (a row-0 one as select_candidate would)
    // through the usual commit and learning path, and closes the panel. False when out of range.
    bool select_global(int index);
    // The button and the wheel (ExpandedPanelAction): kOpen as Down, kClose as Esc's first
    // press, kStepNext / kStepPrevious as Tab / Shift+Tab inside the panel. False when it changed
    // nothing (a step while closed, kOpen when !can_expand()).
    bool expanded_panel_action(ExpandedPanelAction action, int visible_candidate_count);
    // The panel as the window draws it: the cells from the first grid row on screen, at most
    // kExpandedCandidateCapacity; `expandable` = can_expand() while closed.
    ExpandedCandidateView expanded_candidate_view() const;
    // The panel is open for the composition and page shown (a stale one reads as closed).
    bool expanded_panel_open() const { return expanded_panel_current(); }
    // The trailing text the Laya model gets as context (at most `max_chars` characters). F4: the engine
    // keeps the last 1024 characters (code points; cut back once past 1280), so any role's number fits.
    std::string laya_context(std::size_t max_chars) const;
    // The text the built-in model read before the input to order the page shown, the words already picked in this input
    // included; empty when it read none.
    const std::string& context_read() const { return context_read_; }
    // The text before the caret, read from the input box when a composition starts: it
    // replaces the context remembered from earlier commits.
    void set_text_before_caret(const std::string& text);
    // The text after it, for 高级模型's functions. Forgotten when another text before the caret is set, with the context, and
    // by the caller when the caret may have moved. Commits do not change it.
    void set_text_after_caret(const std::string& text);
    std::string text_after_caret(int max_chars) const;  // its first characters
    // Another input box whose text cannot be read: forget the context of the previous one.
    void clear_laya_context();
    // Text typed outside a composition (a next word picked from the page after a commit, or its
    // translation): it becomes context like a commit.
    void note_committed_text(const std::string& text) { remember_commit(text); }
    // A password or other private input box (kContextPrivate): nothing typed there is kept as
    // the model's context or given to a rank or compose plugin.
    void set_private_input(bool on);
    bool private_input() const { return private_input_; }
    // The one question before keeping anything of what is typed (learned words, counts, records): false in a
    // private box. Learning asks may_learn, which adds the user's switch.
    bool may_record() const { return !private_input_; }
    bool may_learn() const;
    // The user's plugins may be used in this box (plugins_allowed).
    bool may_use_plugins() const;
    // Word choice by a model plugin (plugin_rank.h), for the first pages of pinyin and Wubi and for
    // the completions of an English word being typed (query scheme "english"); used only while the
    // settings choose it (plugins.enable and plugins.rank, model_provider.h), and then INSTEAD of the
    // built-in model: no answer = the translator's own order (English: the dictionary / frequency
    // order, and the built-in English model is not asked either). nullptr (the default) = none. Not
    // owned.
    void set_plugin_ranker(PluginRanker* ranker) { plugin_ranker_ = ranker; }
    // Sentence composition by a model plugin (plugin_rank.h), for the first pages of pinyin whose
    // first candidate is a composed sentence; used only while the settings choose it (plugins.compose),
    // and then INSTEAD of the built-in model (the composer's sentences are its hints, and a plugin
    // that generates may write sentences of its own, checked against the typed pinyin).
    // nullptr (the default) = none. Not owned. A second instance of the same interface: its queries
    // hold sentences only.
    void set_plugin_composer(PluginRanker* composer) { plugin_composer_ = composer; }
    // 高级选词 (word_scores.h; the 0.5B or the user's own model): a second opinion on the words of the first page,
    // averaged with whoever ranks them; English completions too. It never ranks alone: asked only on a page the built-in model or the rank plugin ranks.
    // nullptr (the default) = none. Not owned.
    void set_choice_scorer(PluginRanker* scorer) { choice_scorer_ = scorer; }
    std::shared_ptr<const PluginRankQuery> take_choice_work(std::string* key) { return choice_page_.take_work(key); }
    // What the last first page still needs from the plugin, once, and the composition it is for
    // (continuation_key()); nullptr when nothing.
    std::shared_ptr<const PluginRankQuery> take_plugin_rank_work(std::string* key) {
        return rank_plugin_.take_work(key);
    }
    // The same for the composition plugin's question.
    std::shared_ptr<const PluginRankQuery> take_plugin_compose_work(std::string* key) {
        return compose_plugin_.take_work(key);
    }
    // The model scenarios the engine serves (model_provider.h): word choice and sentence composition,
    // each by its built-in stage and by a plugin's. stage_info / stage_active describe one stage (the
    // plugin's `active` is what the settings, the host and the privacy rule say right now; the
    // built-in's: the scenario's switch, laya.rank / laya.compose, and no plugin chosen for it; the switch holds
    // the plugin too); serving_provider is the one the
    // settings choose: the plugin when plugin_chosen (even while it cannot answer), else the built-in
    // model. Next words (kNext) are served by the server, not here: stage_info and serving_provider
    // answer with the built-in model for it, stage_active false.
    // direct_aux: the page is read with letters of direct aux codes, which the built-in model judges, a plugin chosen or not.
    ModelProviderInfo stage_info(ModelScenario scenario, bool plugin) const;
    bool stage_active(ModelScenario scenario, bool plugin, CompositionScheme scheme = CompositionScheme::kPinyin,
                      bool direct_aux = false) const;
    ModelProviderInfo serving_provider(ModelScenario scenario,
                                       CompositionScheme scheme = CompositionScheme::kPinyin) const;
    // The last candidate pick, once (empty when nothing was picked since the last call).
    std::optional<CandidatePick> take_candidate_pick() {
        auto pick = last_pick_;
        last_pick_.reset();
        return pick;
    }
    // Long pinyin with the continuation model in the background
    // (LayaRerank::set_continuation_in_background): what the last translation of a key still
    // needs from the model, once, and the composition it is for (continuation_key()); nullptr
    // when nothing.
    std::shared_ptr<const ContinuationWork> take_continuation_work(std::string* key) {
        auto work = std::move(continuation_work_);
        continuation_work_.reset();
        if (key) *key = std::move(continuation_work_key_);
        continuation_work_key_.clear();
        return work;
    }
    // The composition the model's sentences are for: its context (the text before the caret and
    // the segments already picked) and the input still to convert. Typing on, deleting or
    // picking part of the input makes another one.
    std::string continuation_key() const;
    // The model's scores for `key` are in: translates the first page again, the model's
    // sentence first, when the composition is still `key`'s and nothing moved on its first page
    // (no other page, no other highlight). True when it did.
    bool refresh_continuation(const std::string& key);
    // Issue #63 (auto_pair.h): how far the caret moves after this key's commit (UTF-16 units;
    // negative: back between a pair just typed, positive: over a closing symbol), once.
    int take_caret_shift() {
        const int shift = caret_shift_;
        caret_shift_ = 0;
        return shift;
    }
    // After COMMIT_TRANSLATION: the candidate whose translation Ctrl+1..9 asked for, once. A
    // global index (page offsets, as select_global): the bar's number on the page shown, or the
    // place in the expanded panel's highlighted row (issue #69); peek_candidates reads it.
    std::optional<int> take_translation_request() {
        auto index = translation_request_;
        translation_request_.reset();
        return index;
    }
    // Voice input (docs/voice-input.md): the voice key asks the server to start or stop
    // recording (kToggle; a composition is committed as typed first), the end of a long press to
    // stop and recognize (kStop), Esc while recording to drop it (kCancel). The server reads the
    // request after each key, once.
    enum class VoiceRequest { kNone, kToggle, kStop, kCancel };
    VoiceRequest take_voice_request() {
        const VoiceRequest request = voice_request_;
        voice_request_ = VoiceRequest::kNone;
        return request;
    }
    // While the server records or turns the recording into text for this session no key reaches
    // the input box: keys are eaten (modifiers alone pass, so the voice key can be a tapped
    // Shift or Ctrl), the voice key asks to stop and Esc to cancel.
    void set_voice_capture(bool capturing) { voice_capture_ = capturing; }
    bool voice_capture() const { return voice_capture_; }
    // The client reads the voice key itself (kClientCapabilityVoiceKey) and sends
    // kVoiceKeyPress / kVoiceKeyRelease / kVoiceKeyCancel; the voice shortcut and toggle_voice
    // taps then do nothing here.
    void set_voice_key_from_client(bool from_client);
    // Types `translation` in place of candidate `index`, a global index as
    // take_translation_request gives it (text confirmed before it stays; input
    // after it is typed on), with the space of engine.auto_space after it when `spaced` (its
    // language writes spaces between words, learning.space_languages) and the input ends there
    // (issue #28). Nothing happens (ACCEPTED)
    // without a translation or such a candidate; COMMITTED otherwise (the expanded panel
    // closes). Teaches nothing: the translation is not a pick of the candidate.
    ProcessResult commit_translation(int index, const std::string& translation,
                                     bool spaced = false);
    // 混输 (mixed_input.h): its line is not a composition of the engine's; these only look words up and learn. Not while
    // the engine composes. They are in engine_mixed.cc.
    // What typing the keys lists after `before`, in its order: words, sentences and the words that read only the beginning
    // (TextSelectionAction::consumed_input_bytes), with their comments. Without the later answers of the models. A
    // first page (`limit` is no more) comes at once. `keys` as typed: syllables is not read.
    std::vector<CandidateEntry> mixed_words(const MixedRun& run, const std::string& before, std::size_t limit);
    // What typing the word in English mode lists after `before`, without the word itself.
    std::vector<CandidateEntry> mixed_english_words(const std::string& word, const std::string& before);
    // The best sentence for the run; what nothing reads stays its keys. After `soon` it
    // reads short parts, which is quick: the key that asks for a sentence waits for it.
    std::string mixed_sentence(const MixedRun& run, const std::string& before, const QueryDeadline& soon = {});
    // The words the model is told with the reading (told_words.h): of the user's own ones at most `own`, then at most
    // `dictionary` of the dictionary's. None in a private box without may_use_plugins.
    std::vector<std::string> mixed_told_words(const MixedReading& reading, std::size_t own, std::size_t dictionary);
    // What committing each run by ordinary typing teaches (commit_learning.h), as one commit: Backspace right after it
    // takes all of it back. Nothing in a private box (may_learn). A part that is no words with these readings teaches
    // nothing.
    void learn_mixed(const std::vector<std::vector<MixedPart>>& runs);
    // What committing `text` for the letters `typed` teaches in English mode.
    void learn_mixed_english(const std::string& typed, const std::string& text);
    // Word editing (word_editing.cc). The first candidate, highlighted, cut into word groups for MixedInput; the
    // composition is set aside until the end, with the count of candidates the window shows of it. nullopt: not offered
    // here, nothing changed.
    std::optional<WordEditing> begin_word_editing(int visible_candidate_count = 0);
    // The letters of a changed group: as ordinary typing reads them, and what nothing reads stays letters. `english`: it
    // was an English word and is one again.
    MixedSentence convert_words(const std::string& keys, const std::string& before, bool english = false);
    // The sentence cut into words anew, with the spaces the commit will have.
    void cut_words(MixedSentence* sentence, const std::string& line);
    // The composition again, unless none is set aside: as it was when the sentence is, else with the sentence as
    // converted parts. `caret_back`: a composition as it was has its caret where it was, not at the end.
    void end_word_editing(const std::string& line, const MixedSentence& sentence, bool caret_back = false,
                          const std::vector<std::string>& typed_bytes = {});
    // As letters, which are as they were or typed anew; without any it is over.
    void end_word_editing(const std::string& letters, const std::vector<std::string>& typed_bytes = {});
    // The Wubi editor moves by actual code groups, never by the number of Han characters.
    bool show_wubi_edit(CompositionPresentation& shown) const;
    bool editing_words() const { return kept_.has_value(); }
    void set_partial_selection_enabled(bool enabled) {
        translation_policy_.allow_partial_selection = enabled;
    }
    std::string get_commit_text();
    std::pair<std::string, CommitSource> take_commit_text_with_source();
    // The last text taken by the take/commit calls here was a custom phrase (or the built-in date
    // and time): the Profile page does not count it (issue #78).
    bool last_commit_phrase() const { return last_commit_phrase_; }
    bool last_commit_word_follower() const { return last_commit_word_follower_; }
    std::pair<std::string, CommitSource> commit_composition_with_source();
    std::string commit_raw_composition();
    void clear();
    void clear_composition();  // Clear composing state without clearing query results.

    const AsciiComposer& ascii_composer() const { return ascii_composer_; }
    AsciiComposer& ascii_composer() { return ascii_composer_; }

    // Query trace access
    const QueryTrace& last_trace() const { return trace_; }
    bool has_short_cache() const {
        return runtime_ && runtime_->pinyin_dict().has_short_cache();
    }
    void set_trace_enabled(bool enabled) { trace_enabled_ = enabled; }
    void set_trace_session_id(uint32_t id) { trace_.session_id = id; }
    void set_sentence_composition_enabled(bool enabled);
    bool sentence_composition_enabled() const { return sentence_composition_enabled_; }
    void clear_query_cache();
    CandidatePage translate_for_search(const std::string& input, int limit = 10);
    bool record_search_result(const std::string& input, const std::string& result);

    // Query budget (scan limits); deadline is set separately via set_query_deadline_ms().
    void set_query_budget(const QueryBudget& budget) { budget_ = budget; }
    const QueryBudget& query_budget() const { return budget_; }

    // Query deadline protection
    void set_query_deadline_ms(uint32_t deadline_ms) { query_deadline_ms_ = deadline_ms; }
    uint32_t query_deadline_ms() const { return query_deadline_ms_; }

    // Issue #57 §3.2b (engine/src/later_pages.h): what the pages after the first cost, counted (not
    // timed): paging pools built and cut by the deadline (all keys so far, and the last key's; a PageDown
    // whose deadline had passed before it was handled counts a build cut without building it), pools
    // left with more whole-input entries than they hold (capped: Wubi at kPagingPoolMost), and every
    // translator query.
    struct PagingStats {
        int builds = 0;
        int cuts = 0;
        int capped = 0;
        int queries = 0;
        int key_builds = 0;
        int key_cuts = 0;
    };
    const PagingStats& paging_stats() const { return paging_stats_; }
    // The tests' and laya_smoke's look inside (what the pages hold, test hooks): engine_diagnostics.h.
    friend struct EngineDiagnostics;

    // Mode switching
    void switch_mode(InputMode mode);
    InputMode mode() const { return mode_; }

    // English mode style: word completion (true) or letter-by-letter input (false).
    void set_english_word_mode(bool enabled) { english_word_mode_ = enabled; }
    bool english_word_mode() const { return english_word_mode_; }
    // Issue #62: whether the style key (Ctrl+Space, or a tapped key set to it) has another method
    // to go to in Chinese input and in English input. Without one the key is not used: it reaches
    // the program. The server sets it from the ticked methods (both on until then).
    void set_style_key_targets(bool chinese, bool english) {
        chinese_style_choice_ = chinese;
        english_style_choice_ = english;
    }
    // Pinyin style: full pinyin or shuangpin. In pinyin mode the keys typed so
    // far are read again in the new style (the composition shows them as typed).
    void set_pinyin_style(PinyinStyle style);
    PinyinStyle pinyin_style() const { return pinyin_style_; }
    // The spellings the pinyin translator reads the keys with: the shuangpin scheme's in
    // shuangpin style (when installed), else full pinyin's. Null before initialize().
    const PinyinResourceSet* active_pinyin_resources() const;

    static std::string derive_spellings_path(const std::string& dict_path);

private:
    ProcessResult process_key_event(const KeyEvent& event, const OutputOptions& opts,
                                    int visible_candidate_count);
    // Issue #69: a key while the panel is open, or Down that opens it. True when the key was
    // the panel's (*result set); false: the processors take it as before. Called from
    // process_key_event before the processors.
    bool handle_expanded_key(const KeyEvent& event, ProcessResult* result);
    // Issue #98: which candidate of the page the key picks now, as tapped_candidate says; nothing: the key is
    // what it always is.
    std::optional<int> picked_by_key(const KeyEvent& event, const OutputOptions& opts) const;
    // Does what the number of that candidate does. Without such a candidate nothing.
    ProcessResult pick_by_position(int position, const OutputOptions& opts);
    void init_per_session(const Config& config);
    void reset_composition_state();
    void rebuild_pipeline(InputMode mode, bool force = false);
    std::shared_ptr<const PinyinResourceSet> active_pinyin_resources_ptr() const;
    // Pinyin mode reading the keys as shuangpin.
    bool shuangpin_input() const {
        const PinyinResourceSet* resources = active_pinyin_resources();
        return mode_ == InputMode::PINYIN && resources &&
               resources->kind() == PinyinSchemeKind::kShuangpin;
    }
    // What the page frame does differently for the method a composition in `scheme` is typed with
    // (method_traits.h): the page code asks these, never which method is on.
    const MethodTraits& method_traits_for(CompositionScheme scheme) const;
    // Pinyin mode's (full pinyin or shuangpin, as set): for the parts only pinyin pages use.
    const MethodTraits& pinyin_method() const;
    bool symbol_input_enabled(const OutputOptions& opts) const;
    // Issue #76: in a table method typing Chinese, the key is one of the table's code keys (it
    // types the code, before select keys, page keys, symbol input and punctuation).
    bool table_code_key(const KeyEvent& event, const OutputOptions& opts) const;
    // The style key has another method to go to in the language `opts` types.
    bool style_key_has_target(const OutputOptions& opts) const;
    TranslationResult translate_current_composition(const QueryDeadline& deadline);
    // The first page as it can be selected, after ranking and any auxiliary reads.
    TranslationResult translate_first_page(const CompositionState& state, const QueryDeadline& deadline);
    // Shows the composition's first page, or what show_no_list shows when the query failed.
    void list_current_composition(const QueryDeadline& deadline);
    // An empty page for a query that failed: the error state with aux codes; else, out of time, the page says so
    // (TranslationResult::usable).
    void show_no_list(const QueryDeadline& deadline);
    // Issue #62 Z5 (zhuyin, zhuyin_input.h). After a key: the sentence of the syllables composed again
    // (the words picked kept, cut at the breaks), and while the window is open the words at the caret
    // listed and its page shown; when it closes, the whole input's candidates come back.
    void refresh_zhuyin(bool input_changed, const QueryDeadline& deadline);
    // The candidates of `count` syllables from `first`, with `before` (the sentence's text before them) as
    // the model's context and their tones.
    TranslationResult translate_zhuyin_span(std::size_t first, std::size_t count, const std::string& before,
                                            const QueryDeadline& deadline, int paging = 0);
    // The candidates of `state`, which is not the composition: a part of a zhuyin sentence, or of a 混输 line.
    // `tones`, `model_text`: zhuyin's, for translate_composition.
    TranslationResult translate_run(const CompositionState& state, const std::vector<uint8_t>& tones,
                                    const std::string& model_text, const QueryDeadline& deadline, int paging);
    TranslationResult translate_mixed(const MixedRun& run, const std::string& before, int paging);
    // `read` with `before` as all the text the models read, and nothing of its questions left behind.
    void read_mixed(const std::string& before, const std::function<void()>& read);
    std::optional<ConvertedSegment> mixed_segment(const MixedPart& part);
    // Adds what committing the part teaches; false: its words are not read by its keys.
    bool mixed_segments(const MixedPart& part, std::vector<ConvertedSegment>* segments);
    // word_editing.cc
    // The candidate, typed from `begin` on, as groups behind the sentence. False: its text does not tell which letters are
    // whose, nothing is added. `ends`: typed_ends_of a pinyin one.
    bool add_candidate(MixedSentence* sentence, const std::string& line, std::size_t begin, const CandidateEntry& entry,
                       const std::vector<std::uint16_t>& ends);
    bool add_english(MixedSentence* sentence, const std::string& line, std::size_t begin,
                     const TextSelectionAction& action) const;
    bool add_capitals(MixedSentence* sentence, const std::string& line, std::size_t begin, std::size_t end,
                      const std::string& text);
    // The candidate with this text for the letters [begin, end).
    bool add_read(MixedSentence* sentence, const std::string& line, std::size_t begin, std::size_t end,
                  const std::string& text);
    // The syllable the letters spell of the character; "" when none.
    std::string syllable_of(const std::string& character, const std::string& letters) const;
    std::string as_first_typed(std::string letters) const;
    std::vector<std::uint16_t> typed_ends_of(const CandidateEntry& entry, const std::string& input) const;
    std::vector<ConvertedSegment> edited_segments(const std::string& line, const MixedSentence& sentence);
    // The free syllables [first, last) as pieces of the sentence: each the first candidate reading from
    // where the last one ended (`head`: the first one's list when the caller has it already), a syllable
    // nothing reads shown in symbols.
    std::vector<ZhuyinComposition::Piece> compose_zhuyin_run(std::size_t first, std::size_t last, std::string before,
                                                             const QueryDeadline& deadline,
                                                             const TranslationResult* head);
    // word_editing.cc: the sentence as ZhuyinComposition::words, the caret behind the word that has the syllable before it.
    // A word picked is one word; none goes over a break or a word_ends.
    void cut_zhuyin_words();
    // The words at the caret (zhuyin.select_from) or of the marked word, longest first, and the entries the window shows for them.
    void list_zhuyin_picks(const QueryDeadline& deadline);
    TranslationResult translate_composition(const CompositionState& state,
                                            int page_index,
                                            int page_offset,
                                            const QueryDeadline& deadline,
                                            int paging = 0,
                                            uint32_t paging_effort = 0,
                                            bool later_pages = false);
    // engine.candidate_order "lattice": the candidates come from the candidate search, not the translators
    // (engine_lattice.cc, which has the order of the steps). Asked at three places: for the page (translate_composition),
    // the pages after it (translate_later_page) and the letters between capitals (append_literal_letters).
    bool reads_by_lattice(CompositionScheme scheme) const;
    // Zhuyin only where the keys typed are known, not of a line of mixed typing, and not in 逐字式.
    bool reads_by_lattice(const CompositionState& state) const;
    // Zhuyin: the keys typed for each syllable of `state`; empty when not all are known.
    std::vector<std::string> zhuyin_typed_keys(const CompositionState& state) const;
    // Zhuyin, after a key that ended a syllable: when the best reading of the keys before the caret cuts them into other
    // syllables, those take their place (ㄐ ㄣ ㄧ typed for ㄐㄧㄣ).
    void recut_zhuyin();
    lattice::Lattice& lattice_search();  // with the words as they are now
    // The first page; with `paging` or a `page_offset` the list the later pages come from.
    TranslationResult translate_lattice(const CompositionState& state, int page_offset, int paging);
    // Whether the keys read with letters of aux codes among them come first, not as whole syllables: with
    // advanced.aux_direct_first as the user last picked for these keys, else the likelier; without it only before a
    // correction.
    bool code_letters_lead(const std::string& input, const lattice::Reading& plain, const lattice::Reading& coded) const;
    // The same after an aux code: the candidates that have it first, then the others. `typed`: read without it.
    TranslationResult translate_lattice_aux(const CompositionState& state, const AuxConstraint& aux,
                                            const LatticeFound& typed, int page_offset, int paging);
    // The candidates that have the code, then the others, each with what has a fixed place there. `coded`: codes stand
    // inside the input too; `page`: cut to the first page; `chinese`: as for fixed_requests.
    TranslationResult join_aux_lists(const std::string& input, const AuxConstraint& aux, bool coded, bool page,
                                     bool chinese, TranslationResult block, std::vector<CandidateEntry> tail);
    // What has a fixed place on the page of `input`: the user's phrases, the date, and last an English word. `chinese`:
    // the keys are Chinese as typed, so the word stands behind the first candidate.
    std::vector<SlotRequest> fixed_requests(const std::string& input, const MethodTraits& method, bool chinese);
    // `slots`: the codes typed inside the input.
    LatticeFound read_lattice(const std::string& context, const CompositionState& state, const SlotAuxConstraint& slots);
    // Letters between capitals, by the search alone: its readings of all of them.
    TranslationResult read_letters_by_lattice(const std::string& letters, const SlotAuxConstraint& slots);
    void forget_page_work(const CompositionState& state);  // what a page before this one asked models and plugins
    // Everything the keys just read can be, for the later pages, and one of them or as many as asked for.
    std::vector<CandidateEntry> lattice_later_list(const LatticeFound& found, const std::string& input) const;
    TranslationResult lattice_slice(TranslationResult list, int page_offset, int paging) const;
    // Fills Context::paging_state with the pages after `first_page`, of which the window showed `shown` candidates.
    void list_lattice_pages(const TranslationResult& first_page, std::size_t shown, PagingAdmission& admission,
                            TranslationResult list);
    // engine_lattice_models.cc: puts the readings of the whole input in the order of the total score. Whether a model
    // had a say; `scored`: how many first ones of them were compared; `second_scores` gets the advanced model's
    // question, for a plugin or in place of the built-in model.
    std::string pinyin_letters(const lattice::Reading& reading, CompositionScheme scheme, const std::string& input) const;
    bool rank_readings(const CompositionState& state, bool is_page, std::vector<lattice::Reading>& readings,
                       std::size_t* scored, SecondScores* second_scores);
    // How far below the sentence model's best sentence each reading is (ModelScores::sentences); the sentences it writes
    // join `readings`. What it has not read yet becomes continuation_work_.
    std::vector<std::optional<double>> read_sentences(const CompositionState& state, bool is_page,
                                                      std::vector<lattice::Reading>& readings);
    // The star on the models' first (`judged`), and the plugins' say. `found_first`: the search's own first.
    void recommend_first(const CompositionState& state, const std::string& found_first, bool judged,
                         const SecondScores& second_scores, const TranslationRequest& request, TranslationResult& result);
    std::shared_ptr<LatticeSession> lattice_;
    // User 2026-12-08: a pinyin or Wubi input with uppercase letters (Shift+letter while composing).
    // Each uppercase letter is a literal one-letter segment: the list is the first part's (before
    // the first letter), with the whole input converted, letters kept, first; an input starting
    // with a letter offers that letter alone. With aux codes on, uppercase letters at the end right
    // after the code are first an aux code (the aux state's list) and page 1 ends with the literal
    // sentence. Same arguments as translate_composition, which calls it.
    TranslationResult translate_literal_letters(const CompositionState& state, int page_index, int page_offset,
                                                const QueryDeadline& deadline, int paging, uint32_t paging_effort,
                                                bool later_pages);
    // Issue #93 (docs/aux-code.md, advanced.aux_direct): shuangpin with an odd number of keys
    // also reads as the code and one aux letter at the end (vfj = vf + j); issue #96
    // (advanced.aux_direct_sentence): also with one letter, or two, after other syllables (vfjxm).
    // Whether such readings are made for this first page, and the page: the usual one with their best
    // candidates (advanced.aux_direct_slots) right after its first, or the best of them before it (aux_reading_leads).
    // Called by translate_composition.
    bool direct_aux_due(const CompositionState& state) const;
    // Issues #116, #126 (advanced.aux_direct_first): whether `aux`, a word of an aux reading of the keys `input`, goes
    // before `usual`, the usual first candidate. Never before an English word; else as the user last picked for exactly
    // these keys; else, when the keys are whole syllables, so maybe typed plainly, only a word before what is none.
    bool aux_reading_leads(const std::string& input, const Candidate& aux, const CandidateEntry& usual);
    TranslationResult translate_direct_aux(const CompositionState& state, const QueryDeadline& deadline,
                                           uint32_t paging_effort, bool later_pages);
    // Their candidates, best first, never the text `first` (empty: any), each taking all the keys and showing the
    // letters; none when `deadline` cut them. The letter at the end:
    std::vector<CandidateEntry> end_letter_candidates(const CompositionState& state, const std::string& first,
                                                      const QueryDeadline& deadline, uint32_t paging_effort,
                                                      bool later_pages);
    // Each of `readings` (direct_aux.h): all of theirs by the composer's score, then the first of them ordered
    // by the built-in model in one pass. The readings `deadline` leaves no time for are left out, and it stops
    // the model.
    std::vector<CandidateEntry> letter_reading_candidates(const CompositionState& state,
                                                          const std::vector<DirectAuxReading>& readings,
                                                          const std::string& first, const QueryDeadline& deadline);
    void order_letter_candidates(const CompositionState& state, const QueryDeadline& deadline,
                                 std::vector<CandidateEntry>& candidates);
    // The translator's candidates of letters between capitals.
    TranslationResult translate_letters(CompositionScheme scheme, const std::string& letters,
                                        const SlotAuxConstraint& slots, const QueryDeadline& deadline);
    // Appends the literal sentence of `text` to `sentence` (lowercase parts converted by the
    // translator, the first covering candidate each, else as typed; uppercase letters as they are,
    // an English word for engine.auto_space: 用 PPT 做). A part with aux codes in it (issue #96) is never
    // put as typed, which would lose them: kUnread, or kCodeError when no character has one of its codes.
    enum class LiteralRead { kRead, kUnread, kCodeError };
    LiteralRead append_literal_letters(SpacedText& sentence, CompositionScheme scheme, const std::string& text,
                                const SlotAuxConstraint& slots, const QueryDeadline& deadline);
    // Issue #57 §3.2b: the page after the page shown, from Context::paging_state (later_pages.h). Pinyin
    // and Wubi PageDown come here past the deadline too: a page seq holds is shown, a pool to build is
    // counted as cut (so the next PageDown builds it without the deadline).
    TranslationResult translate_later_page(const QueryDeadline& deadline, int visible_count, int target_offset);
    // #145: use actual keys and the number of entries the first row can display.
    std::string original_keys(const CompositionState& state, const TranslationResult& first) const;
    void place_original_keys(int visible_count);
    // A paging pool of `size` whole-input entries (TranslationRequest::paging); false when the deadline
    // (or a test hook) cut it, or it failed. `with_deadline` false: built without the deadline.
    bool build_paging_pool(const QueryDeadline& deadline, bool with_deadline, int size, uint32_t effort,
                           bool later_pages, TranslationResult& pool);
    // The pool's size, effort and whether it is complete (PagingState), from a pool built. Only Wubi's
    // pool `grows`; pinyin's (and F1's) is complete when built.
    void commit_paging_pool(const TranslationResult& pool, int size, uint32_t effort, bool grows);
    // Long pinyin's later pages (C), the F1 aux state, and whether Context::paging_state is for the
    // composition, first page shown and (C) caret, and holds target_offset.
    bool paging_later_segments() const;
    // Whether a plugin that ordered the first page still applies (chosen, usable, allowed in this box).
    bool page_plugin_applied() const;
    // Whether an aux code is in effect, typed either way (the lead key's aux state, or uppercase
    // letters right after the code): the later pages keep its block and its error state.
    bool paging_aux_state() const;
    // What a seq built now would be for (Context::paging_state); `visible_count`: the page shown.
    PagingKey paging_key(int visible_count) const;
    bool paging_state_current(int visible_count, int target_offset) const;
    // Issue #57: the first page's sentence without its last word (a dictionary word of 2 to 4
    // syllables, else its last character), as a part of `input` to pick; none for a sentence of
    // fewer than 3 characters or whose syllables `input` does not spell.
    std::optional<CandidateEntry> sentence_prefix_entry(const std::string& input,
                                                        const CandidateEntry& sentence) const;
    // Issue #89: the last syllable only begun (`tail_letters` after the last syllable typed in full), the
    // page's finished part (the translator's, the first part) taken from the page's first sentence as the
    // model or a plugin left it: its characters for the finished syllables (pinyin_internal::finished_part).
    void align_finished_part(const std::string& input, std::size_t tail_letters, TranslationResult& result) const;
    // Long pinyin's later pages (C) for `input` and the caret: from the pool's entries (`pool`, built with
    // later_pages), after `first_page` (the window showed its first `shown`): arrange_later_pages, then the
    // whole-input entries it set aside that the pool lacks, then the extension words past the first few and the
    // rare characters; each as `admission` admits it (the pages shown seen already). `late` (if given): how many
    // come before the sentences past the first few.
    std::vector<CandidateEntry> arrange_long_pinyin_pages(std::vector<CandidateEntry> pool, const std::string& input,
                                                          std::size_t caret, const TranslationResult& first_page,
                                                          std::size_t shown, PagingAdmission& admission,
                                                          std::size_t* late = nullptr) const;
    // Issue #57 (2026-12-08 sweep): a first page of long pinyin (C) short of a page fills, after the model and the
    // plugins ranked it, with what its later pages would show first (a part such as the first sentence without its
    // last word), before the extension words past the first few and the rare characters (`trailing`: their
    // identities); unchanged when those pages add nothing, or the pool is cut by the deadline.
    void fill_short_long_pinyin_page(const CompositionState& state, const QueryDeadline& deadline,
                                     const std::unordered_set<std::string>& trailing, TranslationResult& result);
    // `lock` (issue #96): the candidate stays in the composition as a converted part, also a whole one.
    bool dispatch_candidate_selection(int index, const QueryDeadline& deadline, bool lock = false);
    void fill_query_recommendation(CandidatePick& pick, const Candidate& chosen) const;
    bool finalize_selection(const CandidateEntry& entry);
    // Commits `entry` (or takes the part it reads) as picking it from a page would; `pick`: what
    // the pick tells the experience log (dispatch_candidate_selection, select_global).
    bool dispatch_entry_selection(const CandidateEntry& entry, const CandidatePick& pick,
                                  const QueryDeadline& deadline, bool lock = false);
    // Its work, without the pick.
    bool select_entry(const CandidateEntry& entry, const QueryDeadline& deadline, bool lock);
    // Issue #69, the expanded panel (engine.cc, next to translate_later_page):
    // style.expand_on_down, the horizontal layout and a window that draws the panel.
    bool expand_allowed() const;
    // The panel is open and still for this composition, caret, page and first page.
    bool expanded_panel_current() const;
    // Closes a panel that is no longer current (expanded_panel_current).
    void drop_stale_expanded_panel();
    // Up to `count` candidates from global index `offset` on (the page shown, then the paging
    // seq); *ended: no more come after them (false when the deadline cut the pool).
    std::vector<CandidateEntry> read_candidates(int offset, int count, bool* ended);
    // Opens the panel with the highlight on row 1's first candidate. False when there would be
    // no row 1 (everything fits in row 0, nothing after the page, or the pool not built in time:
    // the next try builds it).
    bool open_expanded_panel();
    // Reads the panel's cells from row `row`'s first candidate on (kExpandedCandidateCapacity of
    // them) unless it holds them already; the new candidates' spans, the rows and has_more
    // follow.
    void fill_expanded_cells(int row);
    // expanded_move_to_row and expanded_step on the panel; the page's highlight goes with them.
    bool move_expanded_row(int row);
    bool step_expanded_highlight(int step);
    void highlight_page_as_panel();
    // Commits the candidate at global index `index` after the page (as the page it is on).
    bool select_grid_candidate(int index);
    // The candidate at global index `index` (the page shown or a later one), as
    // peek_candidates reads it; none before the page or past the end.
    std::optional<CandidateEntry> candidate_at(int index);
    // Learning mode's number keys (docs/learning-mode.md): a translation target is set;
    // swapped: learning.digits_type_translation (the number types the translation, Ctrl+number
    // picks the candidate).
    bool learning_number_keys() const;
    bool learning_number_keys_swapped() const;
    bool replace_active_input(const ReplaceActiveInputAction& action,
                              const QueryDeadline& deadline);
    // Fuzzy pinyin for a translation in `scheme` (fuzzy_pinyin.h): full pinyin with a group on, else none.
    std::optional<FuzzyPinyin> fuzzy_pinyin(CompositionScheme scheme) const;
    void apply_commit_learning_plan();
    void learn(const CommitLearningPlan& plan);
    // Backspace right after a commit takes back what it taught (Rime's "forget about last
    // commit"); any other key keeps it.
    void revoke_last_commit_learning();
    struct CommitLearningSession {
        // An input pack can be released before the next key. Undo must not hold it open.
        std::vector<std::pair<std::weak_ptr<Dict>, CandidatePreferenceReceipt>> receipts;
        std::string typo_suppression;  // added by the commit (issue #64)
        std::string aux_choice;  // the keys whose first reading the commit changed (issue #126), and before it:
        bool aux_was_first = false;
        bool usual_was_first = false;
        bool armed = false;  // the next key decides: Backspace undoes, anything else keeps
    };
    CommitLearningSession last_learning_;
    // 造词 by typing (table_words.h): the single characters committed one after another from the
    // table in use. A run ends with any other commit or a key the program gets (a word is made of
    // it then), or Backspace / Delete, a new input box, a private box (nothing is made).
    struct TableWordRun {
        Dict* dict = nullptr;  // the table the characters came from
        std::string text;
        int chars = 0;
        std::string pick;      // the character the last commit's learning picked, until it is committed
    };
    TableWordRun table_run_;
    void note_table_pick(const CommitLearningPlan& plan);
    void note_table_commit(const std::string& text);
    void end_table_run(bool make_word);
    static CompositionScheme scheme_for_mode(InputMode mode);

    // Laya reranking: committed text of this session (context for the model) and the text
    // already confirmed inside the current composition.
    void remember_commit(const std::string& text);
    // Issue #34 (laya.exact_pinyin_first, and shuangpin's two keys): whether a pinyin candidate spells
    // `input` exactly, every syllable in full; empty without pinyin tables.
    std::function<bool(const Candidate&)> exact_spelling(const std::string& input) const;
    // Whether only such a candidate may go first (else the others lose laya.unfinished_penalty).
    bool only_exact_spelling_first(const std::string& input, bool by_lattice = false) const;
    // A rank plugin's say in `result`, the first page of a composition (after the built-in ranking,
    // plugin_rank.h): its cached answer, or the work to get it.
    void rank_with_plugin(const CompositionState& state, TranslationResult& result,
                          const std::function<bool(const Candidate&)>& spells_exactly, const SecondScores& second_scores);
    // A compose plugin's say in `result`, in the same place (the sentences of the page, and the
    // validated sentences the plugin wrote itself, in the order of its scores).
    // `request`: the plugin's own sentences that do not match its aux code (F1) or lack a code inside
    // the input (request.slots, issue #96) are left out.
    void compose_with_plugin(const CompositionState& state, TranslationResult& result,
                             const std::function<bool(const Candidate&)>& spells_exactly,
                             const TranslationRequest& request);
    // What a plugin is asked about the entries `compared` of `result` (plugin_rank.h). `role` (kRank or
    // kCompose) says whose number of characters before the caret it gets (F4: role_chars, exactly that many).
    std::shared_ptr<PluginRankQuery> make_plugin_query(const CompositionState& state,
                                                       const TranslationResult& result,
                                                       const std::vector<std::size_t>& compared,
                                                       ContextRole role) const;
    PluginRanker* plugin_ranker_ = nullptr;
    PluginRanker* plugin_composer_ = nullptr;
    // 高级选词 (engine_choice.cc). The scorer's answer for the words of a page typed as `input`, in the units and
    // under the scheme the LoRA was trained with; none yet: empty, and the question is kept for take_choice_work.
    // An empty function when it is not asked about this page (`result`). `zhuyin`: the symbols typed (LayaTyped::text);
    // `syllables`: the reading of the first candidate for the whole input ("ni'hao").
    SecondScores choice_for_page(const CompositionState& state, const TranslationResult& result, const std::string& zhuyin,
                                 const std::string& syllables);
    SecondScores choice_for_english(const CompositionState& state, const std::string& typed);
    SecondScores second_scores(const CompositionState& state, PluginRankQuery query);
    std::vector<Score> choice_scores(const CompositionState& state, PluginRankQuery query,
                                     const std::vector<std::string>& words);
    // The scheme of a page's question (PluginRankQuery::scheme); "" = not asked.
    std::string choice_scheme(CompositionScheme scheme) const;
    // The page of a 繁體 table the built-in model does not rank (stage_active): the 0.5B alone picks.
    // 高级选词 may be asked in this box, and its model works.
    bool choice_active() const;
    bool choice_ranks_alone(CompositionScheme scheme) const;
    // `spells_exactly`: as rank_with_plugin's; a table's codes are compared here.
    void rank_with_choice(const CompositionState& state, TranslationResult& result, const SecondScores& second_scores,
                          const std::function<bool(const Candidate&)>& spells_exactly = {});
    bool rank_english_with_choice(const CompositionState& state, const std::string& typed, std::vector<EnglishWord>& words);
    // The user's own 高级选词 model ranks where the built-in one would: that one is not there (not downloaded, failed).
    bool choice_replaces_model() const;
    // The user's own words of a page (Dict::is_own_word).
    std::vector<std::string> own_words(CompositionScheme scheme, const TranslationResult& result) const;
    PluginRanker* choice_scorer_ = nullptr;
    bool private_input_ = false;
    // What a plugin's first page leaves for later (the same for the rank and the compose plugin).
    struct PluginPageMemory {
        // The question still to ask, once, and the composition it is for (continuation_key).
        std::shared_ptr<const PluginRankQuery> work;
        std::string work_key;
        // What the plugin put first for `shown_key` as the page showed it, best first (texts: a rank plugin's
        // pick; a compose plugin's sentences), and the sentences a compose plugin wrote that it showed
        // (validated, in no order). A refresh waiting for its answer keeps them.
        std::string shown_key;
        std::vector<std::string> shown;
        RecommendedBy shown_by = RecommendedBy::kPluginRank;  // of a rank plugin's page: whose pick `shown` is
        std::vector<CandidateEntry> generated;

        void forget_work() {
            work.reset();
            work_key.clear();
        }
        void forget_shown() {
            shown_key.clear();
            shown.clear();
            generated.clear();
        }
        std::shared_ptr<const PluginRankQuery> take_work(std::string* key) {
            auto taken = std::move(work);
            work.reset();
            if (key) *key = std::move(work_key);
            work_key.clear();
            return taken;
        }
    };
    PluginPageMemory rank_plugin_;
    PluginPageMemory compose_plugin_;
    PluginPageMemory choice_page_;
    // The date and time custom phrases are filled with: taken once for an input, so paging
    // through its candidates finds the same texts.
    std::tm phrase_time(const std::string& input);
    // The custom phrases, and the built-in date / time when `builtin_dates` (MethodTraits), for the
    // typed letters, as slot requests.
    std::vector<SlotRequest> phrase_requests(const std::string& input, bool builtin_dates);
    // Issue #119: the user's own long word (My words, or committed engine.own_word_min_uses times) that the keys
    // begin, for the 2nd place of `result`, the first page as ranked. Nothing when it is typed in full.
    std::optional<SlotRequest> own_word_request(const TranslationRequest& request, const TranslationResult& result) const;
    // The user's phrases with exactly this code, each taking `input_bytes` of the input.
    std::vector<SlotRequest> user_phrase_requests(const std::string& code, const std::string& input);
    // Issue #97, phrases whose code ends in the gather key (kGatherCodeMark). Whether the user has one
    // for the typed letters `input`.
    bool has_gather_phrase(const std::string& input) const;
    // The key that reads them (phrase_gather_vk_), and the keys while they show; nothing when the key
    // goes on as usual. `method_key`: the method takes the key itself (the aux gather, a table's code).
    std::optional<ProcessResult> process_phrase_gather_key(const KeyEvent& event, bool method_key);
    // Issue #96, the keys that work on one character of a pinyin input: the lead key with the cursor in the
    // pinyin (that character's aux code), Ctrl+Left and Ctrl+Right (a character back or on). Nothing when the
    // key is another, or the lead key's character is not known.
    std::optional<ProcessResult> process_character_key(const KeyEvent& event);
    // Ctrl+Left / Ctrl+Right, taken from the program while pinyin is being typed only.
    bool moves_by_character(const KeyEvent& event) const;
    // A candidate shown and where the syllable of each of its characters ends.
    struct ShownReading {
        std::string text;
        std::vector<std::uint16_t> ends;  // empty: not known
        bool unfinished = false;          // the last syllable goes on past the letters typed (瓜 for gu)
    };
    ShownReading reading_of(const CandidateEntry& entry) const;
    // The highlighted candidate's, else that of the page's first one that is known and reads up to the byte
    // `reach`; empty when none is.
    ShownReading shown_reading_to(std::size_t reach) const;
    // Its characters but the one whose syllable ends at `end`: those a correction leaves as they are. Not the last
    // one of an unfinished syllable, which only the letters to come tell.
    static std::vector<KeptCharacter> characters_kept(const ShownReading& shown, std::size_t end);
    // The characters at the codes that correct one and may still be any with the code (AuxMark::corrected), for
    // CompositionState::note_corrected: as shown, those `chosen` takes (optional) as it has them.
    std::vector<KeptCharacter> corrected_characters(const CandidateEntry* chosen = nullptr) const;
    // The translator's answer; with the codes inside the input, when no candidate has them all, without the kept
    // characters, then without the corrected ones that no sentence can hold. `request.slots`: what it keeps to.
    TranslationResult translate_with_codes(TranslationRequest& request);
    // Those of a gathered composition in their order (its aux letters belong to the code); none otherwise.
    std::vector<CandidateEntry> gathered_phrase_entries(const CompositionState& state);
    // The page while only they show (ActiveSegment::phrase_gathered).
    TranslationResult translate_gathered_phrases(const CompositionState& state, int page_size, int page_index,
                                                 int page_offset);
    // They lead the F1 aux page of a gathered code, whether or not they match it.
    void lead_with_gathered_phrases(const CompositionState& state, int limit, TranslationResult& result);
    // The gather key of the method in use: shuangpin's aux_gather_key; "/" in the others ("`" while "/"
    // is their lead key).
    uint32_t phrase_gather_vk_ = 0;
    std::vector<SymbolCategory> time_symbol_categories(const std::string& input);
    // Issue #62 P18: text written for Simplified that has no Traditional data of its own (built-in
    // dates, V mode numbers) as the language types it: in Traditional converted, in the user's
    // 字形; in Simplified as it is (the converter is never read then).
    std::string script_text(std::string text) const;
    // A custom phrase the same way, but only when it reads as Simplified: one the user wrote in
    // Traditional (or mixed) stays as written.
    std::string phrase_script_text(std::string text) const;
    // U mode and V mode (uv_mode.h).
    std::optional<char> uv_mode_trigger(const KeyEvent& event, const OutputOptions& opts) const;
    TranslationResult translate_uv_mode(const std::string& input, int page_index, int page_offset);
    const std::vector<CandidateEntry>& uv_mode_entries(const std::string& typed, const std::string& input);
    // Issue #76: a table's temporary pinyin (the lead key with nothing typed, then pinyin; each
    // candidate shows its code in the table). The trigger is the lead key in a table method.
    bool table_pinyin_trigger(const KeyEvent& event, const OutputOptions& opts) const;
    TranslationResult translate_table_pinyin(const std::string& input, int page_index, int page_offset);
    const std::vector<CandidateEntry>& table_pinyin_entries(const std::string& input);
    // The letter words `input` spells in full, each unit typed out (U盘 for "upan", V站 for "vzhan";
    // letter_units.h), the most used first, at most `limit`: pinyin candidates of the whole input.
    // Full pinyin only (U / V mode is a shifted key in shuangpin and Wubi).
    std::vector<CandidateEntry> letter_words_spelled_in_full(const std::string& input, std::size_t limit) const;
    static constexpr std::size_t kUvLetterWords = 3;  // the letter words leading a U / V mode page
    struct WubiEdit {
        TranslationResult original;
        CandidateEntry sentence;
        std::vector<Candidate> options;
        std::vector<int> offsets;
        std::size_t group = 0;
        uint64_t revision = 0;
    };
    std::optional<WubiEdit> wubi_edit_;
    std::optional<ProcessResult> edit_wubi_sentence(const KeyEvent& event);
    void refresh_wubi_edit();
    bool pick_wubi_edit(int index);
    void leave_wubi_edit(bool cancel);
    void restore_wubi_choices(const std::string& input, TranslationResult& result);
    std::vector<WubiWord> wubi_choices_;

    std::string phrase_time_input_;
    std::tm phrase_time_{};
    bool last_commit_word_follower_ = false;
    bool last_commit_phrase_ = false;  // last_commit_phrase()
    std::string laya_context(const CompositionState& state) const;
    std::string text_before(const CompositionState& state, std::size_t max_chars) const;  // its last characters
    std::string continuation_key(const CompositionState& state) const;
    std::string text_after_caret_;
    std::string laya_history_;  // the model's context: the input box's text, or earlier commits
    bool laya_history_read_ = false;  // read from the input box (not only remembered commits)
    std::chrono::steady_clock::time_point laya_history_time_{};  // last read or commit
    // laya_history_, or nothing once remembered commits are older than laya.context_memory_seconds.
    const std::string& live_laya_history() const;
    // The English word typed in full, mixed into the first pinyin page at `*slot` (from 1;
    // config.english.mixed_in_chinese, position_in_pinyin); false when there is none.
    // `valid_pinyin`: a Chinese candidate reads the whole input, the word comes after it; else it leads the page.
    bool english_candidate(const std::string& input, bool valid_pinyin, CandidateEntry* entry, int* slot) const;
    // The place (from 1) of an English word `word` that the user picked for these letters before; 0: never, or
    // forgotten. First when picked twice or more and lately more than every Chinese candidate of the whole input
    // (in `page` and `set_aside`, and the learned words of a later page), else second (SlotRequest::learned_slot).
    int picked_english_slot(const std::string& input, const CandidateEntry& word,
                            const std::vector<CandidateEntry>& page,
                            const std::vector<CandidateEntry>& set_aside) const;
    // The highest weight of the learned Chinese words that `input` types, whatever page they are on.
    double learned_words_recent_use(const std::string& input, const std::string& except_text) const;
    // #59 emoji follow pinyin words, #135 user entries follow whole words in any table.
    // Only the former count towards the half-page cap. A null state is an auxiliary list.
    void add_followers(int limit, TranslationResult& result, const CompositionState* state, int block = 0,
                       std::vector<SlotRequest>* requests = nullptr) const;
    std::function<std::vector<CandidateEntry>(const CandidateEntry&)> followers_of(
        std::unordered_set<std::string>& taken, const CompositionState* state, int budget, bool* deferred,
        std::vector<CandidateEntry>* first = nullptr, std::vector<SlotRequest>* requests = nullptr) const;
    // The followers of a pinyin paging seq just built (Context::paging_state): its own taken out and laid
    // out again over its entries, the pages from seq_base on, the followers the pages shown left first.
    void lay_out_paging_followers(int visible_count, int page_size, int budget);
    // English (ASCII) mode word completion (config.english.completion_in_ascii): letters build
    // a word, candidates = the typed text + completions, two pages at least; 1-9 (0 the tenth)
    // select, Space commits the highlighted candidate plus a space, Enter commits the typed text.
    std::optional<ProcessResult> process_english_key(const KeyEvent& event, const OutputOptions& opts);
    // Whether typed English words get candidates now: the style "words", half width, a word list.
    bool completes_english(const OutputOptions& opts) const;
    // Issue #120: English begun by Shift+letter in Chinese mode (Context::shift_english) has the
    // candidates of English mode while only letters are typed; its keys go to process_english_key then.
    void offer_shift_english(const OutputOptions& opts);
    void refresh_english_candidates();
    // A rank plugin's say over the completions of an English word being typed (the words the built-in
    // model would reorder, LayaRerank::apply_english): reorders `words` by the cached answer (scored
    // ones first by score, the others after them in their order) and returns whose pick is first (picked_by);
    // without an answer it notes the question for the refresh path (take_plugin_rank_work) and returns kNone.
    // Asks nothing in a private box or when the stage is not usable. Only called when the plugin is chosen.
    RecommendedBy rank_english_with_plugin(const CompositionState& state, const std::string& typed,
                                           std::vector<EnglishWord>& words);
    // The page of english_entries_ starting at `offset`.
    TranslationResult english_page(int offset, int page_index) const;
    // Turns the page a candidate move or a page key asked for.
    void follow_english_navigation();
    // Commits candidate `index` of the page, as a number key does.
    ProcessResult pick_english(int index);
    ProcessResult commit_english(std::string text);
    // Self-learning (EnglishLearning): `committed` is the word committed for `typed`.
    void learn_english_commit(const std::string& typed, const std::string& committed);
    std::vector<CandidateEntry> english_entries_;  // the whole list; a page of it is shown
    std::vector<std::string> english_corrections_shown_;  // corrections in english_entries_
    bool english_composing_ = false;
    bool english_word_mode_ = true;
    bool chinese_style_choice_ = true;  // set_style_key_targets
    bool english_style_choice_ = true;
    bool expand_supported_ = false;  // issue #69: set_expand_supported
    PinyinStyle pinyin_style_ = PinyinStyle::kFull;
    KeyboardShortcut english_style_shortcut_;
    KeyboardShortcut ascii_toggle_shortcut_;
    KeyboardShortcut punct_toggle_shortcut_;
    KeyboardShortcut shape_toggle_shortcut_;
    KeyboardShortcut voice_input_shortcut_;
    VoiceRequest voice_request_ = VoiceRequest::kNone;
    bool voice_capture_ = false;
    bool voice_key_from_client_ = false;
    // The voice key outside recording: commits a composition as typed, asks for recording.
    ProcessResult request_voice_input();
    // " " after an English-mode word committed with a number, the mouse or Enter
    // (engine.auto_space, English among learning.space_languages), else "" (issue #28). Always ""
    // for Shift+letter's English in Chinese mode.
    std::string english_auto_space() const;
    // The method's mixed_space (Config::mixed_spaced) between an English word and its neighbours in
    // Chinese input (word_gap.h): the switch, not in English mode.
    bool words_spaced() const;

    std::shared_ptr<const EngineRuntimeState> runtime_;

    std::unique_ptr<IProcessor> processor_;
    std::unique_ptr<ITranslator> translator_;

    Context context_;
    struct KeptComposition {
        Context context;
        std::string line, text;  // as word editing began
    };
    std::optional<KeptComposition> kept_;  // while words are edited
    std::shared_ptr<const WordCounts> word_counts_;
    AsciiComposer ascii_composer_;
    SymbolProcessor symbol_processor_;
    UvModeProcessor uv_processor_;
    // The last U / V mode query: its candidates, all pages.
    bool uv_complete_english_ = false;
    std::string uv_input_;
    std::vector<CandidateEntry> uv_entries_;
    // Temporary pinyin (issue #76): full pinyin on the pinyin dictionary, no sentences, nothing
    // learned (rebuild_pipeline, in a table method with the lead key on); the table's codes by text;
    // the last query's candidates, all pages.
    std::unique_ptr<PinyinTranslator> lookup_translator_;
    TableReverse table_reverse_;
    std::string table_pinyin_input_;
    std::vector<CandidateEntry> table_pinyin_entries_;

    // Input mode
    InputMode mode_ = InputMode::PINYIN;
    TableKeys table_keys_;  // the table method's keys (rebuild_pipeline), used in InputMode::WUBI
    bool zhuyin_ = false;   // the zhuyin processor (rebuild_pipeline)
    bool jyutping_ = false;  // pinyin mode reads jyutping (issue #62 J2, rebuild_pipeline)
    // Z5: the window's entries for ZhuyinComposition::picks (same order); whether the context's list is
    // their page, and from which pick; the tones and the symbols (the model's, issue #62 M) translate_run
    // gives translate_composition.
    std::vector<CandidateEntry> zhuyin_pick_entries_;
    bool zhuyin_picks_shown_ = false;
    std::size_t zhuyin_shown_first_ = 0;
    const std::vector<uint8_t>* zhuyin_span_tones_ = nullptr;
    const std::string* zhuyin_span_text_ = nullptr;
    const std::vector<std::string>* zhuyin_span_keys_ = nullptr;  // null: not known
    TranslationPolicy translation_policy_;
    uint32_t handled_shortcut_key_ = 0;
    // Backspace or Delete whose press emptied the composition (issue #64): until the key is
    // released, its auto-repeat is swallowed, so holding it never deletes the program's text.
    uint32_t swallow_repeat_key_ = 0;
    std::optional<CandidatePick> last_pick_;
    std::optional<int> translation_request_;
    // Issue #69: the expanded panel's highlighted cell after the page, kept while the key that
    // closed the panel goes on, so a symbol key commits it before the symbol
    // (commit_with_punctuation) as it commits the bar's highlight. Cleared after every key.
    std::optional<CandidateEntry> expanded_choice_;
    int caret_shift_ = 0;  // take_caret_shift
    // Set while a swapped Ctrl+number (learning.digits_type_translation) is handled as the
    // number, so that it picks the candidate instead of asking for its translation.
    bool picking_by_ctrl_digit_ = false;
    std::shared_ptr<const ContinuationWork> continuation_work_;
    std::string continuation_work_key_;

    // Query trace (explicit ownership, not thread_local - see TraceContext constraints)
    QueryTrace trace_;
    PagingStats paging_stats_;
    int paging_cut_builds_ = 0;
    // translate_literal_letters is translating a part of the input (no long-pinyin page fill there).
    bool literal_letters_part_ = false;
    DirectAuxReader direct_aux_reader_;  // rebuild_pipeline, shuangpin
    // Issue #93: translate_direct_aux is translating one of its two readings (no direct reading
    // in them); direct_aux_pass_: the aux reading, ranked by the built-in model only, no plugin
    // (their state is the usual reading's) and no continuation work.
    bool direct_aux_inner_ = false;
    bool direct_aux_pass_ = false;
    std::string context_read_;  // context_read()
    // Issue #116: the direct aux candidates last found, whether the first of them goes before the usual first, and the
    // page's continuation_key.
    struct DirectAuxCandidates {
        std::string key;
        std::vector<CandidateEntry> entries;
        bool lead = false;
    };
    DirectAuxCandidates direct_aux_shown_;
    bool refreshing_page_ = false;  // refresh_continuation is making the page of the last key again
    bool paging_deadline_passed_ = false;
    bool trace_enabled_ = true;
    static std::atomic<uint64_t> next_query_id_;

    // Query budget (scan limits only); deadline is per-query via QueryDeadline.
    QueryBudget budget_;
    // User 2026-12-09: the 30 ms deadline only cut pages short (empty or partial pages on a busy
    // machine) and bought nothing; 500 ms stays only as a safety net against a key that hangs.
    uint32_t query_deadline_ms_ = 500;
    bool sentence_composition_enabled_ = true;

    // Per-engine reusable scratch buffer for translate() queries
    QueryScratch scratch_;

    // Punctuation handling
    bool handle_punctuation(const KeyEvent& event, Context& context, const OutputOptions& opts);
    bool handle_full_shape(const KeyEvent& event, Context& context, const OutputOptions& opts);
    void commit_with_punctuation(Context& context, const std::string& output);
    ProcessResult type_into_composition(char ch, bool literal, const OutputOptions& opts);
    // Issue #63: commit_with_punctuation with the pair of `value`, or stepping over the closer after
    // the caret (auto_pair.h). False when there is nothing to pair: nothing is done.
    bool commit_auto_pair(Context& context, const std::string& value, const std::string& entry_close,
                          const OutputOptions& opts);
    // The same for a printable key, by what it types now (its punctuation's alternation kept).
    bool commit_key_auto_pair(Context& context, char ch, const OutputOptions& opts);
    // A symbol key that would go to the program (English punctuation, nothing composed): typed by
    // the IME only to pair it or step over a closer.
    bool type_english_auto_pair(const KeyEvent& event, const OutputOptions& opts);
};

} // namespace cxxime

#endif // CXXIME_ENGINE_H_
