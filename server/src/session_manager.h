// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_SESSION_MANAGER_H_
#define CXXIME_SESSION_MANAGER_H_

#include <cstddef>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include <cxxime/experience_log.h>
#include <utility>
#include <vector>

#include <cxxime/candidate_presentation.h>
#include <cxxime/config.h>
#include <cxxime/engine.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/model_provider.h>
#include <cxxime/output_composer.h>
#include <cxxime/punct_types.h>
#include <cxxime/symbol_table.h>
#include <cxxime/user_dict.h>

struct SharedResourceSnapshot {
    std::shared_ptr<const cxxime::EngineRuntimeState> runtime;
    std::shared_ptr<const cxxime::PunctMapping> punct_mapping;
};

// Replaceable resources shared across all sessions.
struct SharedResources {
private:
    // Caller holds mutex so the selected runtime cannot change during the operation.
    std::shared_ptr<cxxime::Dict> dict_for_kind_locked(cxxime::UserDictKind kind) const;

    struct PendingRuntime {
        std::shared_ptr<const cxxime::EngineRuntimeState> runtime;
        std::shared_ptr<const cxxime::Config> requested_config;
        std::shared_ptr<const cxxime::PunctMapping> punct_mapping;
        std::uint64_t base_generation = 0;
    };

    std::shared_ptr<const cxxime::EngineRuntimeState> runtime;
    // data/punctuation.json, and the table sessions use: it with Settings' custom punctuation.
    std::shared_ptr<const cxxime::PunctMapping> punct_table;
    std::shared_ptr<const cxxime::PunctMapping> punct_mapping;
    std::string punct_path;   // Stored for reload
    std::string dict_path;    // Stored for dictionary reload
    std::string wubi_dict_path;
    std::string manifest_path;
    std::optional<PendingRuntime> pending_runtime;
    std::uint64_t generation = 0;
    mutable std::mutex mutex;

public:
    bool load(const std::string& dict_path,
        const std::shared_ptr<const cxxime::Config>& config);
    SharedResourceSnapshot snapshot() const;
    std::shared_ptr<cxxime::Dict> dict_for_kind(cxxime::UserDictKind kind) const;
    bool load_punctuation(const std::string& path);
    bool prepare_config(const std::shared_ptr<const cxxime::Config>& next_config);
    bool commit_prepared_config(const std::shared_ptr<const cxxime::Config>& next_config);
    void cancel_prepared_config();
    bool reload_dictionaries();
    cxxime::IPCStatus add_user_entry(cxxime::UserDictKind kind,
        const std::string& text, const std::string& code,
        const std::string& syllables = {});
    cxxime::UserDictQueryResult query_user_entries(const std::string& query,
                                                   cxxime::UserDictKind kind,
                                                   size_t offset, size_t limit);
    cxxime::UserDictQueryResult query_lexicon_entries(
        cxxime::LexiconResource resource, const std::string& query,
        cxxime::UserDictKind kind, size_t offset, size_t limit, bool exact_text = false);
    cxxime::UserDictQueryResult query_disabled_system_entry_status(
        cxxime::UserDictKind kind, const std::vector<std::string>& texts);
    cxxime::IPCStatus delete_user_entries(
        cxxime::UserDictKind kind, const std::vector<cxxime::LexiconEntryKey>& entries);
    cxxime::IPCStatus replace_user_entry(cxxime::UserDictKind kind,
                                         const std::string& old_text,
                                         const std::string& old_code,
                                         const std::string& new_text,
                                         const std::string& new_code,
                                         const std::string& syllables = {});
    cxxime::IPCStatus import_user_dict(cxxime::UserDictKind kind,
                                       const std::string& source_path);
    cxxime::IPCStatus save_user_dict(cxxime::UserDictKind kind);
    cxxime::IPCStatus disable_system_entry(cxxime::UserDictKind kind,
                                           const std::string& text);
    cxxime::IPCStatus restore_system_entry(cxxime::UserDictKind kind,
                                           const std::string& text);
    cxxime::IPCStatus delete_candidate_preferences(
        cxxime::UserDictKind kind, const std::vector<cxxime::LexiconEntryKey>& entries);
    cxxime::IPCStatus clear_candidate_preferences(cxxime::UserDictKind kind);
    cxxime::IPCStatus save_candidate_preferences(cxxime::UserDictKind kind);
    cxxime::CandidateOrderQueryResult query_candidate_order(cxxime::UserDictKind kind,
                                                            const std::string& code,
                                                            std::size_t limit);
    cxxime::IPCStatus replace_candidate_order(
        cxxime::UserDictKind kind, const std::string& code,
        const std::vector<cxxime::ManualCandidateOrderEntry>& entries,
        std::uint64_t expected_version, bool* version_conflict);
    cxxime::IPCStatus clear_candidate_order(cxxime::UserDictKind kind,
                                            const std::string& code,
                                            std::uint64_t expected_version,
                                            bool* version_conflict);
    bool save_candidate_preferences(bool force);
    bool close_english_learning();
};

struct SessionEntry {
    std::unique_ptr<cxxime::Engine> engine;
    std::chrono::steady_clock::time_point last_activity;
    cxxime::ImeStatus ime_status;
    bool closing = false;
    uint64_t client_capabilities = 0;
    uint64_t candidate_revision = 0;
    // The composition (Engine::continuation_key) whose continuation scores are in: its page is
    // composed again when the client fetches it (REFRESH_CANDIDATES), not before.
    std::string continuation_ready;
    SharedResourceSnapshot resources;
    std::mutex mutex;  // per-session concurrency protection
    // Input collection (second tier of the experience program): the input target reported by
    // the client and the input being typed.
    std::string input_app;
    std::string input_window_title;
    cxxime::InputRecord input;
    std::chrono::steady_clock::time_point input_start;
    bool input_open = false;
    // A custom phrase was on a page of this input (a phone number, an address): the input is
    // not collected.
    bool input_private = false;
    // Next words (联想, docs/next-words.md): the page shown after a commit (empty: none) and its
    // language ("zh", "en"). next_generation counts what may end it (keys, commits): a result
    // computed for an older one is dropped.
    std::vector<std::string> next_words;
    std::string next_lang;
    uint64_t next_generation = 0;
    // The word the arrow keys moved the highlight to (Space types it); -1: no arrow key since the
    // page came in (no highlight).
    int next_highlight = -1;
    // Model plugins (docs/model-plugins.md): the client has reported its input box (SET_CONTEXT)
    // and it is not a private one; a new session gets nothing before that.
    bool context_reported = false;
    bool private_input = false;  // kContextPrivate: kept until the next box that is not
    int plugin_refreshes = 0;    // plugin questions asked again after a refresh, since the key
    // F8 §4.4: a scheme that failed to load is named once in the candidate window: the failure
    // shown in the current composition, and the one whose composition has ended (not again).
    mutable std::string scheme_notice_shown;
    mutable std::string scheme_notice_done;
    // Issue #69, learning mode: the expanded panel's revision whose highlighted row was last
    // given to the translator (asked once a highlight, not again with every request).
    std::uint64_t expanded_gloss_revision = 0;
};

void apply_resource_snapshot(SessionEntry& entry, const SharedResourceSnapshot& resources);

struct ProcessKeyResult {
    cxxime::IPCStatus status = cxxime::IPCStatus::ERR_INVALID_SESSION;
    cxxime::ProcessResult result = cxxime::ProcessResult::REJECTED;
    std::string commit_text;
    bool composing = false;
    std::string preedit;
    size_t preedit_cursor = 0;
    size_t converted_prefix_bytes = 0;
    size_t focused_preedit_start_bytes = 0;
    size_t focused_preedit_end_bytes = 0;
    uint32_t preedit_presentation_flags = 0;
    // Aux codes: the lead key and letters at the end of `preedit` (PreeditPresentationFlag::
    // AuxSuffix), only for a client with kClientCapabilityAuxCode; 0 otherwise.
    size_t aux_suffix_bytes = 0;
    // Issue #64: the keys the highlighted candidate reads as other letters, bytes
    // [start, end) of `preedit` (drawn faded); equal: none.
    size_t corrected_preedit_start_bytes = 0;
    size_t corrected_preedit_end_bytes = 0;
    cxxime::CandidatePresentationPage presentation;
    uint64_t candidate_revision = 0;
    cxxime::ImeStatus ime_status;
    // Next words: `presentation` is the page of words that may follow the last commit, with no
    // composition (SessionEntry::next_words).
    bool predicting = false;
    // The key was used up with no commit (Esc closing the next words).
    bool key_handled = false;
    // The voice key or Esc while recording (Engine::take_voice_request).
    cxxime::Engine::VoiceRequest voice_request = cxxime::Engine::VoiceRequest::kNone;
    // Issue #63: how far the caret moves after commit_text (Engine::take_caret_shift).
    int caret_shift = 0;
};

class ContinuationWorker;
class NextWordsWorker;
namespace cxxime {
class BuiltinNextWords;
struct NextWordsAsk;
class PluginNextWords;
}  // namespace cxxime
namespace cxxime::plugin {
class Host;
class Ranking;
class RankWorker;
}  // namespace cxxime::plugin

class SessionManager {
public:
    using ConfigPatchHandler = std::function<void(const std::string& merge_patch_json)>;
    // How to tell the client showing session `session_id` that its candidates changed; empty
    // when no client shows it (its page then stays as the key left it).
    using RefreshNotifier = std::function<std::function<void()>(uint32_t session_id)>;

    SessionManager();
    ~SessionManager();

    bool initialize(const std::string& dict_path,
                    const std::shared_ptr<const cxxime::Config>& config =
                    std::make_shared<const cxxime::Config>());
    uint32_t create_session(uint64_t client_capabilities = 0);
    void destroy_session(uint32_t id);

    size_t cleanup_idle_sessions(uint32_t timeout_ms);
    bool prepare_config(const std::shared_ptr<const cxxime::Config>& config,
                        unsigned long* error_code = nullptr);
    void cancel_prepared_config();
    bool apply_config(const std::shared_ptr<const cxxime::Config>& config);
    void set_config_patch_handler(ConfigPatchHandler handler);
    cxxime::IPCStatus reload_dictionaries();
    bool reload_punctuation(const std::string& path);

    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> get_ime_status(uint32_t id);
    // F8 GET_SCHEME_NAME: the session's status and the short names (Chinese, English) of the
    // shuangpin scheme loaded (an imported one's own names; empty for none loaded).
    struct SchemeNames {
        cxxime::IPCStatus status = cxxime::IPCStatus::OK;
        cxxime::ImeStatus ime_status;
        std::string chinese, english;
    };
    SchemeNames get_scheme_names(uint32_t id);
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> toggle_chinese(uint32_t id);
    ProcessKeyResult set_chinese_mode(uint32_t id, bool chinese_mode);
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> toggle_shape(uint32_t id);
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> toggle_punct(uint32_t id);
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> switch_input_mode(uint32_t id, cxxime::InputMode mode);
    // English style (true: word completion), shared by all sessions and saved like the style
    // shortcut.
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> set_english_style(uint32_t id, bool value);
    // Pinyin style (full pinyin or shuangpin), shared and saved as above.
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> set_pinyin_style(uint32_t id,
                                                                    cxxime::PinyinStyle style);
    cxxime::IPCStatus sync_ascii_mode(uint32_t id, bool ascii_mode);
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> sync_caps_lock(uint32_t id, bool caps_lock);

    // caret: the text around the caret the client read with the key (issue #63, pairing symbols).
    // expand_supported (issue #69): the server's window draws this session's candidates, so Down
    // may open the expanded panel (Engine::set_expand_supported). page_shown: the client shows
    // candidates (its presenter is not NONE); only then do the arrow keys and Space work on the next
    // words (a page the client does not show leaves them to the program).
    ProcessKeyResult process_key(uint32_t id, const cxxime::KeyEvent& event,
                                 uint32_t visible_candidate_count = 0,
                                 const cxxime::CaretText& caret = {},
                                 bool expand_supported = false,
                                 bool page_shown = false);
    cxxime::CandidatePage search_candidates(const std::string& input);
    bool record_search_result(const std::string& input, const std::string& result);
    // global (issue #69, SELECT_GLOBAL_CANDIDATE): `index` is a global index of the expanded
    // panel (Engine::select_global), else the index on the page shown.
    ProcessKeyResult select_candidate(uint32_t id, int index,
                                      uint64_t candidate_revision = 0, bool global = false);
    // Issue #69 EXPANDED_PANEL: the panel's button or the wheel (Engine::expanded_panel_action).
    ProcessKeyResult expanded_panel_action(uint32_t id, cxxime::ExpandedPanelAction action,
                                           uint32_t visible_candidate_count,
                                           bool expand_supported);
    // Issue #69: the session's expanded panel as its window draws it; false: no such session.
    // Learning mode: the cells of the highlighted row carry their translations (the offline
    // model or plugin asked for the missing ones; they arrive later, UiPresentationController::
    // add_glosses), the other rows none.
    bool expanded_candidate_view(uint32_t id, cxxime::ExpandedCandidateView* view);
    ProcessKeyResult commit_composition(uint32_t id);
    ProcessKeyResult clear_composition(uint32_t id);
    ProcessKeyResult focus_in(uint32_t id);
    // The program and window title the client's input goes to (input collection only).
    bool set_input_target(uint32_t id, const std::string& app, const std::string& window_title);
    // SET_CONTEXT: the text before the caret (flags: cxxime::kContextTextRead / kContextNewInputBox /
    // kContextPrivate).
    bool set_context(uint32_t id, const std::string& text, uint32_t flags);
    ProcessKeyResult focus_out(uint32_t id);
    // Voice input: while capturing, the session's keys do not reach the input box
    // (Engine::set_voice_capture). False when there is no such session.
    bool set_voice_capture(uint32_t id, bool capturing);
    // What the session's client can do (kClientCapability*); 0 when there is no such session.
    uint64_t client_capabilities(uint32_t id);
    // F3 (10.2 rule 5): a voice plugin may hear session `id`: its box was reported and is not private.
    bool voice_plugin_allowed(uint32_t id);
    // The punctuation table sessions use (Settings' custom punctuation applied); none without
    // data/punctuation.json.
    std::shared_ptr<const cxxime::PunctMapping> punctuation_table() const;

    // Long pinyin with the continuation model in the background (laya_rerank.h): after a key of
    // a client that can fetch a page without one (kClientCapabilityCandidateRefresh), the paths
    // the model still has to score are computed on a worker; when they are in, the session's
    // composition is the same (Engine::continuation_key) and `notifier` can reach its client,
    // the client is told, and fetches the page (REFRESH_CANDIDATES). Off until started (tests,
    // tools).
    void start_background_continuation(RefreshNotifier notifier);
    void stop_background_continuation();
    // Where the next words (联想) come from: the model (LayaRerank::next_words) unless set here
    // (tests). Set before start_background_continuation.
    using NextWordsSource = std::function<std::vector<std::string>(const std::string& context,
                                                                   const std::string& lang, size_t count)>;
    void set_next_words_source(NextWordsSource source);
    // The same, seeing the whole request (cxxime::NextWordsAsk: also which punctuation the keys type now).
    void set_next_words_ask_source(std::function<std::vector<std::string>(const cxxime::NextWordsAsk& ask)> source);
    // The user's model plugins (plugin_host.h); none by default. A rank (word choice) or compose
    // (sentence composition) plugin's answer arrives like the continuation model's sentences
    // (start_background_continuation); a next-words plugin takes the place of the source above
    // when the settings choose one (it replaces the built-in model for that scenario: nothing falls
    // back to it). None gets anything from a private input box. Set before create_session and start_background_continuation; `host`
    // must outlive this object and be stopped before stop_background_continuation.
    void set_plugin_host(cxxime::plugin::Host* host);
    // Who serves a scenario under the current settings (model_provider.h): the plugin chosen in
    // plugins.rank / compose / next, or the built-in model for an empty id. What a session's engine
    // really uses at a moment also depends on the host's state and the privacy rule
    // (Engine::serving_provider for rank and compose). apply_config also tells the built-in model what
    // it is needed for (LayaRerank::configure): unloaded when every scenario is served by a plugin.
    cxxime::ModelProviderInfo provider_info(cxxime::ModelScenario scenario) const;
    // After the host was configured with new settings (Host::configure, which apply_config does not do):
    // a session whose composition was kept across the change (apply_config) was composed while the newly
    // chosen plugin could not be asked yet. Each such session whose client can fetch a page without a key
    // and may give a plugin its box (not a private one) is told, like a continuation that came in
    // (continuation_done); its REFRESH_CANDIDATES composes the first page again and asks the plugin, whose
    // answer then arrives as usual. No page changes here; nobody is told while no rank or compose plugin is
    // chosen and configured (the built-in model's pages stay as they are).
    void plugins_reconfigured();
    // REFRESH_CANDIDATES: the session's composition and candidates, no key; the first page
    // composed again with the model's sentence first when its scores are in for this very
    // composition. Only here does the page change: a key the client sent before (a space for
    // the page it shows) is handled first, on that page.
    ProcessKeyResult refresh_candidates(uint32_t id);

    cxxime::IPCStatus add_user_entry(cxxime::UserDictKind kind, const std::string& text,
                                     const std::string& code,
                                     const std::string& syllables = {});
    cxxime::UserDictQueryResult query_user_entries(const std::string& query,
                                                   cxxime::UserDictKind kind,
                                                   size_t offset, size_t limit);
    cxxime::UserDictQueryResult query_lexicon_entries(
        cxxime::LexiconResource resource, const std::string& query,
        cxxime::UserDictKind kind, size_t offset, size_t limit, bool exact_text = false);
    cxxime::UserDictQueryResult query_disabled_system_entry_status(
        cxxime::UserDictKind kind, const std::vector<std::string>& texts);
    cxxime::IPCStatus delete_user_entries(
        cxxime::UserDictKind kind, const std::vector<cxxime::LexiconEntryKey>& entries);
    cxxime::IPCStatus replace_user_entry(cxxime::UserDictKind kind,
                                         const std::string& old_text, const std::string& old_code,
                                         const std::string& new_text, const std::string& new_code,
                                         const std::string& syllables = {});
    cxxime::IPCStatus import_user_dict(cxxime::UserDictKind kind,
                                       const std::string& source_path);
    cxxime::IPCStatus save_user_dict(cxxime::UserDictKind kind);
    cxxime::IPCStatus disable_system_entry(cxxime::UserDictKind kind,
                                           const std::string& text);
    cxxime::IPCStatus restore_system_entry(cxxime::UserDictKind kind,
                                           const std::string& text);
    cxxime::IPCStatus delete_candidate_preferences(
        cxxime::UserDictKind kind, const std::vector<cxxime::LexiconEntryKey>& entries);
    cxxime::IPCStatus clear_candidate_preferences(cxxime::UserDictKind kind);
    cxxime::IPCStatus save_candidate_preferences(cxxime::UserDictKind kind);
    cxxime::CandidateOrderQueryResult query_candidate_order(cxxime::UserDictKind kind,
                                                            const std::string& code,
                                                            std::size_t limit);
    cxxime::IPCStatus replace_candidate_order(
        cxxime::UserDictKind kind, const std::string& code,
        const std::vector<cxxime::ManualCandidateOrderEntry>& entries,
        std::uint64_t expected_version, bool* version_conflict);
    cxxime::IPCStatus clear_candidate_order(cxxime::UserDictKind kind,
                                            const std::string& code,
                                            std::uint64_t expected_version,
                                            bool* version_conflict);
    bool save_candidate_preferences(bool force);
    bool snapshot_user_data(const std::vector<std::string>& file_names,
                            std::map<std::string, std::string>* files);
    // Whether every file holds valid contents for its name (nothing is changed).
    bool validate_user_data(const std::map<std::string, std::string>& files) const;
    void merge_user_data(const std::map<std::string, std::string>& files,
                         std::size_t* imported_count, std::size_t* skipped_count);
    bool freeze_and_save_candidate_preferences();
    bool close_english_learning();
    // Chinese/English, punctuation and width (input_state.json in the user data folder): written
    // when switched since the last call (the save worker calls it every second and at exit),
    // read when the server starts.
    bool save_input_state();
    // The settings file still holds "initial_state" from an older version (its values went into
    // input_state.json when that did not exist yet): remove it.
    void drop_legacy_initial_state();
    // The dictionary the sessions use now (word lists are applied to it).
    std::shared_ptr<cxxime::Dict> dictionary(cxxime::UserDictKind kind) const {
        return shared_.dict_for_kind(kind);
    }

private:
    struct GlobalVisibleState {
        bool caps_lock = false;
        cxxime::InputMode input_mode = cxxime::InputMode::PINYIN;
        bool english_words = true;  // English mode style (config english.word_mode)
        // Pinyin style (config engine.input_style with input_mode); kept while in Wubi mode.
        cxxime::PinyinStyle pinyin_style = cxxime::PinyinStyle::kFull;
        // Chinese/English, full/half width and Chinese/English punctuation are shared by every
        // program too (issue #23) and saved (save_input_state); a new install starts in Chinese
        // with Chinese punctuation and half width.
        bool chinese_mode = true;  // the switched language; Caps Lock and temporary ASCII aside
        bool full_shape = false;
        bool chinese_punct = true;
    };

    cxxime::Engine* get_engine(uint32_t id);

    // Helper: two-phase lock lookup. Returns nullptr if session not found.
    std::shared_ptr<SessionEntry> lookup_session(uint32_t id);

    void reset_global_state(const SharedResourceSnapshot& resources);
    GlobalVisibleState snapshot_global_state();
    void commit_global_state(GlobalVisibleState next);
    void align_session_to_global(SessionEntry& entry);

    // engine.input_style from the shared input mode and pinyin style (the older
    // engine.input_mode and engine.pinyin_initials are removed).
    void persist_input_style();
    void persist_english_word_mode(bool enabled);
    // The style key in Chinese mode: full pinyin -> Wubi -> shuangpin -> full pinyin,
    // skipping Wubi without its dictionary and shuangpin without its spelling table.
    static void cycle_input_style(const cxxime::EngineRuntimeState* runtime,
                                  GlobalVisibleState& state);

    // After a key or a pick: the composition's continuation work to the worker, if any.
    void schedule_continuation(uint32_t id, SessionEntry& entry);
    void continuation_done(uint32_t id, const std::string& key);
    // After a translation: the rank plugin's and the compose plugin's questions, each to its own
    // worker, if any (true when either was submitted); one waiting for an earlier composition is
    // dropped.
    bool schedule_plugin_rank(uint32_t id, SessionEntry& entry);
    // The session's engine gets the rank and compose plugins only when they may be given what is
    // typed.
    void update_plugin_access(SessionEntry& entry);
    // The one rule for anything that sends the text of the user's box out of the process (a plugin of
    // any scenario): only a client that can fetch a page without a key (else it would show one thing
    // and commit another), once it has said its input box is not private. The built-in model never
    // asks this: it runs in process, and a private box just gives it no context. A scenario a plugin
    // serves gets nothing in a private box (no built-in model takes its place).
    static bool external_provider_allowed(const SessionEntry& entry);
    // Next words: after a word was committed in `lang`, asks for the words that may follow
    // (clients with kClientCapabilityNextWords, a model with the decoder, laya.next_words on).
    // In a private box only `committed`, the word just committed, is the context: nothing of
    // the box is kept, and no plugin is asked.
    void schedule_next_words(uint32_t id, SessionEntry& entry, const std::string& lang,
                             const std::string& committed);
    void next_words_done(uint32_t id, uint64_t generation, std::vector<std::string> words);
    // Types next word `index` (or its translation) from the page shown; the next page follows.
    ProcessKeyResult commit_next_word(uint32_t id, SessionEntry& entry, size_t index, bool translation,
                                      const cxxime::OutputOptions& opts);

    cxxime::plugin::Host* plugin_host_ = nullptr;
    // Before sessions_: engines use them.
    std::unique_ptr<cxxime::plugin::Ranking> plugin_ranking_;
    std::unique_ptr<cxxime::plugin::Ranking> plugin_composing_;
    SharedResources shared_;
    std::unordered_map<uint32_t, std::shared_ptr<SessionEntry>> sessions_;
    GlobalVisibleState global_state_;
    bool input_state_dirty_ = false;  // under state_mutex_: switched since save_input_state
    uint32_t next_id_ = 1;
    std::mutex mutex_;
    std::mutex state_mutex_;
    std::mutex reload_mutex_;
    ConfigPatchHandler config_patch_handler_;
    std::mutex continuation_mutex_;
    std::unique_ptr<ContinuationWorker> continuation_worker_;
    std::unique_ptr<NextWordsWorker> next_words_worker_;  // under continuation_mutex_
    std::unique_ptr<cxxime::plugin::RankWorker> plugin_worker_;  // under continuation_mutex_
    std::unique_ptr<cxxime::plugin::RankWorker> plugin_compose_worker_;  // under continuation_mutex_
    RefreshNotifier refresh_notifier_;
    // Next words (联想): the two providers of model_providers.h. The built-in one holds the test
    // source; the worker takes copies of both when it starts.
    std::unique_ptr<cxxime::BuiltinNextWords> next_words_builtin_;  // under continuation_mutex_
    std::unique_ptr<cxxime::PluginNextWords> next_words_plugin_;
};

#endif // CXXIME_SESSION_MANAGER_H_
