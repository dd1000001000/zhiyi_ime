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
#include <utility>
#include <vector>

#include <cxxime/ascii_composer.h>
#include <cxxime/candidate_preference.h>
#include <cxxime/commit_learning.h>
#include <cxxime/composition_presentation.h>
#include <cxxime/config.h>
#include <cxxime/context.h>
#include <cxxime/dict.h>
#include <cxxime/engine_runtime.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/output_options.h>
#include <cxxime/plugin_rank.h>
#include <cxxime/processor.h>
#include <cxxime/query_budget.h>
#include <cxxime/query_scratch.h>
#include <cxxime/query_trace.h>
#include <cxxime/symbol_processor.h>
#include <cxxime/uv_mode_processor.h>
#include <cxxime/translator.h>

namespace cxxime {

class SymbolTable;
struct SlotRequest;
struct SymbolCategory;
struct ContinuationWork;

// Which position the user picked (for the experience log): no text.
struct CandidatePick {
    int index = 0;                     // 0-based position in the candidate list
    bool recommended = false;          // the Laya recommendation was picked
    bool had_recommendation = false;   // the list had a recommendation
    bool plugin = false;               // the list's recommendation was a rank plugin's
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
    const Context& context() const;
    Context& context();
    bool select_candidate(int index);
    // The trailing text the Laya model gets as context (at most `max_chars` characters).
    std::string laya_context(std::size_t max_chars) const;
    // The text before the caret, read from the input box when a composition starts: it
    // replaces the context remembered from earlier commits.
    void set_text_before_caret(const std::string& text);
    // Another input box whose text cannot be read: forget the context of the previous one.
    void clear_laya_context();
    // Text typed outside a composition (a next word picked from the page after a commit, or its
    // translation): it becomes context like a commit.
    void note_committed_text(const std::string& text) { remember_commit(text); }
    // A password or other private input box (kContextPrivate): nothing typed there is kept as
    // the model's context or given to a rank plugin.
    void set_private_input(bool on);
    bool private_input() const { return private_input_; }
    // Word choice by a model plugin (plugin_rank.h), for the first pages of pinyin and Wubi;
    // nullptr (the default) = none. Not owned.
    void set_plugin_ranker(PluginRanker* ranker) { plugin_ranker_ = ranker; }
    // What the last first page still needs from the plugin, once, and the composition it is for
    // (continuation_key()); nullptr when nothing.
    std::shared_ptr<const PluginRankQuery> take_plugin_rank_work(std::string* key) {
        auto work = std::move(plugin_work_);
        plugin_work_.reset();
        if (key) *key = std::move(plugin_work_key_);
        plugin_work_key_.clear();
        return work;
    }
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
    // After COMMIT_TRANSLATION: the candidate whose translation Ctrl+1..9 asked for, once.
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
    // Types `translation` in place of candidate `index` (text confirmed before it stays; input
    // after it is typed on), with the space of engine.auto_space after it when `spaced` (its
    // language writes spaces between words, learning.space_languages) and the input ends there
    // (issue #28). Nothing happens (ACCEPTED)
    // without a translation; COMMITTED otherwise. Teaches nothing: the translation is not a
    // pick of the candidate.
    ProcessResult commit_translation(int index, const std::string& translation,
                                     bool spaced = false);
    void set_partial_selection_enabled(bool enabled) {
        translation_policy_.allow_partial_selection = enabled;
    }
    std::string get_commit_text();
    std::pair<std::string, CommitSource> take_commit_text_with_source();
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

    // Mode switching
    void switch_mode(InputMode mode);
    InputMode mode() const { return mode_; }

    // English mode style: word completion (true) or letter-by-letter input (false).
    void set_english_word_mode(bool enabled) { english_word_mode_ = enabled; }
    bool english_word_mode() const { return english_word_mode_; }
    // Pinyin style: full pinyin, initials only or shuangpin. In pinyin mode the keys typed so
    // far are read again in the new style (the composition shows them as typed).
    void set_pinyin_style(PinyinStyle style);
    PinyinStyle pinyin_style() const { return pinyin_style_; }
    void set_pinyin_initials(bool enabled) {
        set_pinyin_style(enabled ? PinyinStyle::kInitials : PinyinStyle::kFull);
    }
    bool pinyin_initials() const { return pinyin_style_ == PinyinStyle::kInitials; }
    // The spellings the pinyin translator reads the keys with: the shuangpin scheme's in
    // shuangpin style (when installed), else full pinyin's. Null before initialize().
    const PinyinResourceSet* active_pinyin_resources() const;

    static std::string derive_spellings_path(const std::string& dict_path);

private:
    ProcessResult process_key_event(const KeyEvent& event, const OutputOptions& opts,
                                    int visible_candidate_count);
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
    bool symbol_input_enabled(const OutputOptions& opts) const;
    TranslationResult translate_current_composition(const QueryDeadline& deadline);
    TranslationResult translate_composition(const CompositionState& state,
                                            int page_index,
                                            int page_offset,
                                            const QueryDeadline& deadline,
                                            int candidate_limit = 0,
                                            uint32_t continuation_effort = 0);
    TranslationResult translate_after_visible_anchor(const QueryDeadline& deadline,
                                                     int visible_count,
                                                     int target_offset,
                                                     uint32_t continuation_effort,
                                                     bool* sequence_invalidated);
    bool dispatch_candidate_selection(int index, const QueryDeadline& deadline);
    bool finalize_selection(const CandidateEntry& entry);
    bool replace_active_input(const ReplaceActiveInputAction& action,
                              const QueryDeadline& deadline);
    void apply_commit_learning_plan();
    // Backspace right after a commit takes back what it taught (Rime's "forget about last
    // commit"); any other key keeps it.
    void revoke_last_commit_learning();
    struct CommitLearningSession {
        std::vector<std::pair<Dict*, CandidatePreferenceReceipt>> receipts;
        bool armed = false;  // the next key decides: Backspace undoes, anything else keeps
    };
    CommitLearningSession last_learning_;
    static CompositionScheme scheme_for_mode(InputMode mode);

    // Laya reranking: committed text of this session (context for the model) and the text
    // already confirmed inside the current composition.
    void remember_commit(const std::string& text);
    // A rank plugin's say in `result` (after the built-in ranking, plugin_rank.h): on the first
    // page of a composition its cached answer, or the work to get it; on the longer queries of
    // the following pages, the choice the first page showed. `builtin`: the built-in model's
    // scores by text.
    void rank_with_plugin(const CompositionState& state, bool first_page, TranslationResult& result,
                          const std::function<bool(const Candidate&)>& spells_exactly,
                          const std::vector<std::pair<std::string, double>>& builtin);
    PluginRanker* plugin_ranker_ = nullptr;
    bool private_input_ = false;
    std::shared_ptr<const PluginRankQuery> plugin_work_;
    std::string plugin_work_key_;
    // The plugin's choice on the first page shown, for the following pages (continuation key
    // and text).
    std::string plugin_shown_key_;
    std::string plugin_shown_text_;
    // The date and time custom phrases are filled with: taken once for an input, so paging
    // through its candidates finds the same texts.
    std::tm phrase_time(const std::string& input);
    // The custom phrases and built-in date / time (pinyin only) for the typed letters, as slot
    // requests.
    std::vector<SlotRequest> phrase_requests(const std::string& input, bool pinyin);
    std::vector<SymbolCategory> time_symbol_categories(const std::string& input);
    // U mode and V mode (uv_mode.h).
    std::optional<char> uv_mode_trigger(const KeyEvent& event, const OutputOptions& opts) const;
    TranslationResult translate_uv_mode(const std::string& input, int page_index, int page_offset,
                                        int candidate_limit);
    const std::vector<CandidateEntry>& uv_mode_entries(const std::string& input);
    std::string phrase_time_input_;
    std::tm phrase_time_{};
    bool phrase_committed_ = false;  // the commit is a custom phrase: not the model's context
    std::string laya_context(const CompositionState& state) const;
    std::string continuation_key(const CompositionState& state) const;
    std::string laya_history_;  // the model's context: the input box's text, or earlier commits
    bool laya_history_read_ = false;  // read from the input box (not only remembered commits)
    std::chrono::steady_clock::time_point laya_history_time_{};  // last read or commit
    // laya_history_, or nothing once remembered commits are older than laya.context_memory_seconds.
    const std::string& live_laya_history() const;
    // The English word typed in full, mixed into the first pinyin page at `*slot` (from 1;
    // config.english.mixed_in_chinese, position_in_pinyin); false when there is none.
    bool english_candidate(const std::string& input, const TranslationResult& result,
                           CandidateEntry* entry, int* slot) const;
    // Emoji after the words of the first pinyin page they stand for (config.emoji_candidates);
    // `limit` candidates are kept.
    void add_emoji_candidates(int limit, TranslationResult& result) const;
    // English (ASCII) mode word completion (config.english.completion_in_ascii): letters build
    // a word, candidates = the typed text + completions, two pages at least; 1-9 (0 the tenth)
    // select, Space commits the highlighted candidate plus a space, Enter commits the typed text.
    std::optional<ProcessResult> process_english_key(const KeyEvent& event, const OutputOptions& opts);
    void refresh_english_candidates();
    // The page of english_entries_ starting at `offset`.
    TranslationResult english_page(int offset, int page_index) const;
    // Turns the page a candidate move or a page key asked for.
    void follow_english_navigation();
    ProcessResult commit_english(std::string text);
    // Self-learning (EnglishLearning): `committed` is the word committed for `typed`.
    void learn_english_commit(const std::string& typed, const std::string& committed);
    std::vector<CandidateEntry> english_entries_;  // the whole list; a page of it is shown
    std::vector<std::string> english_corrections_shown_;  // corrections in english_entries_
    bool english_composing_ = false;
    bool english_word_mode_ = true;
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
    // (engine.auto_space, English among learning.space_languages), else "" (issue #28).
    std::string english_auto_space() const;

    std::shared_ptr<const EngineRuntimeState> runtime_;

    std::unique_ptr<IProcessor> processor_;
    std::unique_ptr<ITranslator> translator_;

    Context context_;
    AsciiComposer ascii_composer_;
    SymbolProcessor symbol_processor_;
    UvModeProcessor uv_processor_;
    // The last U / V mode query: its candidates, all pages.
    std::string uv_input_;
    std::vector<CandidateEntry> uv_entries_;

    // Input mode
    InputMode mode_ = InputMode::PINYIN;
    TranslationPolicy translation_policy_;
    uint32_t handled_shortcut_key_ = 0;
    std::optional<CandidatePick> last_pick_;
    std::optional<int> translation_request_;
    // Set while a swapped Ctrl+number (learning.digits_type_translation) is handled as the
    // number, so that it picks the candidate instead of asking for its translation.
    bool picking_by_ctrl_digit_ = false;
    std::shared_ptr<const ContinuationWork> continuation_work_;
    std::string continuation_work_key_;

    // Query trace (explicit ownership, not thread_local - see TraceContext constraints)
    QueryTrace trace_;
    bool trace_enabled_ = true;
    static std::atomic<uint64_t> next_query_id_;

    // Query budget (scan limits only); deadline is per-query via QueryDeadline.
    QueryBudget budget_;
    uint32_t query_deadline_ms_ = 30;  // default 30ms deadline
    bool sentence_composition_enabled_ = true;

    // Per-engine reusable scratch buffer for translate() queries
    QueryScratch scratch_;

    // Punctuation handling
    bool handle_punctuation(const KeyEvent& event, Context& context, const OutputOptions& opts);
    bool handle_full_shape(const KeyEvent& event, Context& context, const OutputOptions& opts);
    void commit_with_punctuation(Context& context, const std::string& output);
    ProcessResult type_into_composition(char ch, bool literal, const OutputOptions& opts);
};

} // namespace cxxime

#endif // CXXIME_ENGINE_H_
