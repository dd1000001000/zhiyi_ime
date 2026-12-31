// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_SESSION_MANAGER_H_
#define CXXIME_SESSION_MANAGER_H_

#include <atomic>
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
#include <cxxime/profile_stats.h>
#include <utility>
#include <vector>

#include <json.hpp>

#include <cxxime/candidate_presentation.h>
#include <cxxime/config.h>
#include <cxxime/engine.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/mixed_input.h>
#include <cxxime/mixed_view.h>
#include <cxxime/model_provider.h>
#include <cxxime/output_composer.h>
#include <cxxime/punct_types.h>
#include <cxxime/symbol_table.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/table_files.h>
#include <cxxime/user_dict.h>

#include "memory_worker.h"
#include "plugin_trouble.h"
#include "uni_scorer.h"

class MixedSession;  // mixed_session.h
class OwnModel;      // own_model.h
class WordListApplier;  // word_list_service.h

struct SharedResourceSnapshot {
    std::shared_ptr<const cxxime::EngineRuntimeState> runtime;
    // The Chinese language's punctuation table, and English's (issue #62: one table per language).
    std::shared_ptr<const cxxime::PunctMapping> punct_mapping;
    std::shared_ptr<const cxxime::PunctMapping> punct_mapping_en;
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
        std::shared_ptr<const cxxime::PunctMapping> punct_mapping_hant;
        std::shared_ptr<const cxxime::PunctMapping> punct_mapping_en;
        std::uint64_t base_generation = 0;
    };

    std::shared_ptr<const cxxime::EngineRuntimeState> runtime;
    // data/punctuation.json, and the table sessions use: it with Settings' custom punctuation.
    std::shared_ptr<const cxxime::PunctMapping> punct_table;
    std::shared_ptr<const cxxime::PunctMapping> punct_mapping;
    // Issue #62: Traditional's own table (punctuation.h language_punctuation): the default with
    // 「」『』, then the user's Traditional keys (punctuation.zh_hant.keys).
    std::shared_ptr<const cxxime::PunctMapping> punct_mapping_hant;
    // English's (every key itself by default; punctuation.en.keys), for English input only.
    std::shared_ptr<const cxxime::PunctMapping> punct_mapping_en;
    std::string dict_path;    // Stored for dictionary reload
    std::string wubi_dict_path;
    std::string manifest_path;
    std::optional<PendingRuntime> pending_runtime;
    // snapshot_for's runtimes, by "<language>/<method>" (emptied whenever `runtime` is replaced).
    std::map<std::string, std::shared_ptr<const cxxime::EngineRuntimeState>> method_runtimes;
    // Issue #76: the shape-code tables opened so far (Simplified Wubi 86 aside: the runtime's own),
    // by "<language>/<method>"; `table` is null when it could not be opened. Opened again when
    // their source key changes (cxxime::table_source_key); emptied by reload_dictionaries.
    struct TableSlot {
        std::string source_key;
        std::shared_ptr<const cxxime::LoadedTable> table;
    };
    std::map<std::string, TableSlot> tables;
    std::shared_ptr<const cxxime::DictionaryManifest> manifest;  // the loaded one
    // Issue #62 P16: the Traditional pinyin dictionary (hant_pinyin_dict), its 字形 id, and whether
    // opening it failed with this manifest (not tried again until the dictionaries are reloaded).
    std::shared_ptr<cxxime::Dict> hant_dict;
    std::string hant_variant;
    bool hant_failed = false;
    bool hant_release_pending = false;  // reload_mutex_: retry on the next preferences save
    std::mutex hant_load_mutex;  // the dictionary opened once
    // Issue #62 Z4: the manifest zhuyin's tone table was read with (null: not read; hant_load_mutex).
    std::shared_ptr<const cxxime::DictionaryManifest> zhuyin_tones_manifest;
    // Issue #62 Z7: the method whose 字形 the Traditional dictionary has (zhuyin's "auto" is 台灣).
    std::string hant_forms_method = "full";
    // Issue #62 J4: 粵拼's dictionary (jyutping_* in the manifest, user files *_jyutping.tsv) with its
    // spelling table and 字形 id, opened like hant_dict (hant_load_mutex), and whether that failed.
    std::shared_ptr<cxxime::Dict> jyutping_dict;
    std::shared_ptr<const cxxime::PinyinResourceSet> jyutping_resources;
    std::string jyutping_variant;
    bool jyutping_failed = false;
    std::mutex table_load_mutex;  // one table opened (or compiled) at a time
    std::uint64_t generation = 0;
    mutable std::mutex mutex;

public:
    bool load(const std::string& dict_path,
        const std::shared_ptr<const cxxime::Config>& config);
    SharedResourceSnapshot snapshot() const;
    // Issue #62: the resources for a Chinese method ("full", "shuangpin", "wubi"): the loaded runtime
    // with that method's settings on its flat fields (cxxime::method_config), sharing its
    // dictionaries and tables. Simplified full pinyin's is the loaded runtime itself when the saved
    // style is full pinyin (its flat fields are that method's); another is made the first time it is
    // asked for, outside `mutex`: indexing the words for the candidate search takes a third of a second.
    SharedResourceSnapshot snapshot_for(cxxime::Language chinese, const std::string& method);
    std::shared_ptr<cxxime::Dict> dict_for_kind(cxxime::UserDictKind kind) const;
    // Issue #62: a language's dictionary of that kind: Simplified's as dict_for_kind; Traditional's
    // pinyin one hant_pinyin_dict, its Wubi 86 the table's (table_for); null when not usable.
    std::shared_ptr<cxxime::Dict> dict_for(cxxime::UserDictKind kind, cxxime::Language script);
    // Issue #62 P16: the Traditional pinyin dictionary (pinyin-hant.*, user files *_pinyin_hant.tsv),
    // opened the first time it is asked for while Traditional is ticked (languages.cycle) and its
    // data is there (cxxime::hant_ready), with the 字形 of the loaded settings
    // (languages.zh_hant.variant: another one replaces its HantForms, the dictionary stays). Null
    // otherwise, and Traditional is then not offered.
    // `method` ("full", "shuangpin", "zhuyin"): the 字形 is that method's (cxxime::hant_variant_for;
    // zhuyin's "auto" is 台灣); empty: the method last asked for.
    std::shared_ptr<cxxime::Dict> hant_pinyin_dict(const std::string& method = {});
    // Issue #62 J4: 粵拼's dictionary (jyutping_dict / _idx / _topn / _spellings, user files
    // *_jyutping.tsv), opened like hant_pinyin_dict while 粵拼 is ticked too and its data is in the
    // manifest, with its 字形 (香港 for "auto") and the colloquial table (yue_colloquial). Null
    // otherwise, and 粵拼 is then skipped like a table that cannot be opened.
    std::shared_ptr<cxxime::Dict> jyutping_pinyin_dict();
    // The Traditional pinyin dictionary (or 粵拼's) when it is open now; never opens it.
    std::shared_ptr<cxxime::Dict> open_language_dict(bool jyutping) const;
    // The open table (table_for) with the user file `file_name` ("learning_wubi_hant.tsv",
    // "tables\\cangjie5.order.tsv"), and what of the user that file holds; null dict: none.
    struct OpenTableFile {
        std::shared_ptr<cxxime::Dict> dict;
        cxxime::LexiconResource resource = cxxime::LexiconResource::kUserLexicon;
    };
    OpenTableFile open_table_file(const std::string& file_name) const;
    std::vector<std::shared_ptr<cxxime::Dict>> open_table_dicts() const;
    // Issue #76: a table method other than Simplified Wubi 86, opened the first time it is asked
    // for (an imported table compiled into its cache first when that is missing or stale); null
    // when it cannot be (logged once), and the method is then skipped like Wubi without its
    // dictionary. Simplified Wubi 86: null (the runtime's wubi_dict).
    std::shared_ptr<const cxxime::LoadedTable> table_for(cxxime::Language chinese, const std::string& method);
    bool prepare_config(const std::shared_ptr<const cxxime::Config>& next_config);
    bool commit_prepared_config(const std::shared_ptr<const cxxime::Config>& next_config);
    void cancel_prepared_config();
    bool reload_dictionaries();
    // After the sessions switch away from Traditional. A failed save keeps the dictionaries open.
    bool release_disabled_hant();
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
    // Freezes the picks of every dictionary in use (the runtime's and the opened tables').
    void freeze_candidate_preferences();
    bool close_english_learning();
};

// Only enduring input choices. Caps Lock is physical, temporary English and
// compositions belong to the active editing context, never to this record.
struct RememberedInput {
    cxxime::InputMode input_mode = cxxime::InputMode::PINYIN;
    bool english_words = true;  // English mode style (config english.word_mode)
    // Pinyin style (config engine.input_style with input_mode); kept while in Wubi mode.
    cxxime::PinyinStyle pinyin_style = cxxime::PinyinStyle::kFull;
    // 混输's script (languages.mixed.input_style; one of mixed_scripts): kHans, kHant or kEnglish.
    cxxime::Language mixed_script = cxxime::Language::kHans;
    // Traditional's method (languages.zh_hant.input_style); Simplified's is input_mode and
    // pinyin_style above, with hans_table its table while input_mode is WUBI ("wubi" or
    // "table:<id>", engine.input_style).
    std::string hant_method = "full";
    std::string hans_table = "wubi";
    bool full_shape = false;
    bool chinese_punct = true;
    cxxime::Language language = cxxime::Language::kHans;
    cxxime::Language last_chinese = cxxime::Language::kHans;
    // #150. The methods above remain the ordinary ones while 混输 uses its own. Only the
    // active language and marks are shared with 混输 and need a separate return value.
    struct MixedReturn {
        cxxime::Language language;
        bool full_shape;
        bool chinese_punct;
        bool operator!=(const MixedReturn& rhs) const {
            return language != rhs.language || full_shape != rhs.full_shape || chinese_punct != rhs.chinese_punct;
        }
    };
    std::optional<MixedReturn> mixed_return;
};

struct SessionEntry {
    SessionEntry();
    ~SessionEntry();

    std::uint32_t id = 0;
    // A digest of the pipe client's application, separate from optional input collection.
    std::string app_key;
    struct TemporaryInput {
        RememberedInput visible;
        // Only a program's conversion-mode request in a non-private field
        // retains the original defaults for the first user preference.
        std::optional<RememberedInput> before_conversion;
        uint64_t generation = 0;
    };
    std::optional<TemporaryInput> temporary_input;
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
    std::string next_provider;  // issue #78: who the next words are asked of (model_provider_key)
    uint64_t next_generation = 0;
    // The page made again after it was shown (a late answer of 高级联想's plugin): in its place at the client's next
    // REFRESH_CANDIDATES, so that a digit typed before that picks from the page the client shows.
    std::vector<std::string> next_words_again;
    uint64_t next_again_generation = 0;
    // Space types the highlighted word. Tab also picks the first word with no highlight (-1).
    int next_highlight = -1;
    uint32_t next_visible_count = 0;  // last measured count for this page, including during key repeats
    uint32_t next_edge_key = 0;  // #144: VK_LEFT or VK_RIGHT pressed once past that end of the page
    // Model plugins (docs/model-plugins.md): the client has reported its input box (SET_CONTEXT)
    // and it is not a private one; a new session gets nothing before that.
    bool context_reported = false;
    bool private_input = false;  // kContextPrivate: kept until the next box that is not
    // Where counts and records of what is typed go: nullptr in a private box, which leaves none. Everything
    // that keeps something of a session's typing gets its store here (Engine::may_learn for learned words).
    cxxime::ProfileStats* profile() const {
        return private_input ? nullptr : &cxxime::ProfileStats::instance();
    }
    cxxime::ExperienceLog* experience() const {
        return private_input ? nullptr : &cxxime::ExperienceLog::instance();
    }
    // What is typed here may go to a model of 高级模型 (uni_queue.h): only in a box the client has reported and that is
    // not private. The one question for all of them.
    bool may_use_model() const { return context_reported && !private_input; }
    // The same for the user's plugins, his own models in 高级模型's place among them: his switch opens the other boxes.
    bool may_use_plugins(const cxxime::Config& config) const { return cxxime::plugins_allowed(config, may_use_model()); }
    MemoryWorker* memory() const { return may_use_model() ? &MemoryWorker::instance() : nullptr; }  // 自动记忆
    // 混输's line, beside the engine's own composition (at most one of the two composes), and its requests in the queue.
    std::unique_ptr<MixedSession> mixed;
    UniQueue::Ticket mixed_ticket = 0;  // or OwnModel's
    UniQueue::Ticket mixed_read_ahead = 0;
    // The session composes: the engine, or a line of 混输 is open.
    bool composing() const;
    // What `mixed` holds: a line of 混输, or the sentence of ordinary pinyin whose words are edited (issue #103). The
    // composition of that one is set aside in the engine (Engine::begin_word_editing).
    bool mixed_line() const;
    bool word_editing() const;
    // Up is held down: its repeats begin no word editing and do not open the letters of a word.
    bool up_held = false;
    uint32_t mixed_key_held = 0;  // 1.9.5 clients send no key-repeat flag
    int plugin_refreshes = 0;    // plugin questions asked again after a refresh, since the key
    // F8 §4.4: a scheme that failed to load is named once in the candidate window: the failure
    // shown in the current composition, and the one whose composition has ended (not again).
    mutable std::string scheme_notice_shown;
    mutable std::string scheme_notice_done;
    // And so is a plugin that does not work (plugin_trouble.h).
    cxxime::plugin::Notices* plugin_notices = nullptr;
    mutable cxxime::plugin::Notices::Told plugin_told;
    // Issue #69, learning mode: the expanded panel's revision and candidate revision whose highlighted
    // row was last given to the translator (asked once a highlight, not again with every request).
    std::pair<std::uint64_t, std::uint64_t> expanded_gloss_revision;
    // Learning mode: the text before the caret and the words whose translations were looked up last
    // (forget_expired_for).
    mutable std::string gloss_page;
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
    cxxime::KeyRanges corrected_keys;  // issue #64: bytes of `preedit`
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
    // The client reads commit and preedit up to 1023 bytes (kClientCapabilityLongText).
    bool long_text = false;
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
struct NextRequest;
class Ranking;
class RankWorker;
}  // namespace cxxime::plugin

// How SessionManager reaches 高级模型 for 混输: UniQueue::instance(), or a test's fake.
struct MixedModel {
    std::function<bool(const cxxime::Config& config)> installed;  // uni::mixed_ready
    std::function<bool()> ready;                                   // loaded, asked each time
    std::function<UniQueue::Ticket(const UniQueue::Options& options, UniQueue::Priority priority, cxxime::uni::Lora lora,
                                   cxxime::uni::Prompt prompt, int max_tokens, int timeout_ms,
                                   std::function<void(cxxime::uni::Written)> done)>
        write;
    std::function<void(UniQueue::Ticket ticket)> cancel;
    std::function<bool(const cxxime::Config& config)> reads_code;  // uni::mixed_reads_code; empty: it does
};

class SessionManager {
public:
    using ConfigPatchHandler = std::function<void(const std::string& merge_patch_json)>;
    // Issue #62: called after the language or a method was switched (the method's config patch
    // already handed to the ConfigPatchHandler), so the settings window can follow it.
    using InputSwitchHandler = std::function<void()>;
    // How to tell the client showing session `session_id` that its candidates changed; empty
    // when no client shows it (its page then stays as the key left it).
    using RefreshNotifier = std::function<std::function<void()>(uint32_t session_id)>;

    SessionManager();
    ~SessionManager();

    bool initialize(const std::string& dict_path,
                    const std::shared_ptr<const cxxime::Config>& config =
                    std::make_shared<const cxxime::Config>());
    uint32_t create_session(uint64_t client_capabilities = 0, std::string app_key = {});
    bool app_memory_enabled() const { return app_memory_.load(); }
    void bind_application(uint32_t id, const std::string& key);
    bool clear_app_languages();
    void destroy_session(uint32_t id);

    size_t cleanup_idle_sessions(uint32_t timeout_ms);
    bool prepare_config(const std::shared_ptr<const cxxime::Config>& config,
                        unsigned long* error_code = nullptr);
    void cancel_prepared_config();
    bool apply_config(const std::shared_ptr<const cxxime::Config>& config);
    void set_config_patch_handler(ConfigPatchHandler handler);
    void set_input_switch_handler(InputSwitchHandler handler);
    // The monitor retries ERR_ENGINE_PROCESS_FAILED after an active composition ends.
    cxxime::IPCStatus reload_dictionaries(bool defer_composition = false);

    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> get_ime_status(uint32_t id);
    // F8 GET_SCHEME_NAME: the session's status and the short names (Chinese, English) of the
    // shuangpin scheme loaded (an imported one's own names; empty for none loaded).
    struct SchemeNames {
        cxxime::IPCStatus status = cxxime::IPCStatus::OK;
        cxxime::ImeStatus ime_status;
        std::string chinese, english;
    };
    SchemeNames get_scheme_names(uint32_t id);
    // TOGGLE_CHINESE (the language bar's button): the next ticked language.
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> toggle_chinese(uint32_t id, uint64_t switch_flags = 0);
    // Chinese (the last Chinese language typed) or English.
    ProcessKeyResult set_chinese_mode(uint32_t id, bool chinese_mode);
    // Issue #62 SET_LANGUAGE: a language, or the next ticked one. A language not ticked (or
    // Traditional without its data) changes nothing.
    ProcessKeyResult set_language(uint32_t id, cxxime::LanguageCommand language, uint64_t switch_flags = 0);
    // IMM does not cache the configuration. Unrelated combinations continue through process_key.
    std::optional<ProcessKeyResult> try_legacy_mixed_key(uint32_t id, const cxxime::KeyEvent& key,
                                                         bool repeat, uint64_t switch_flags);
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> toggle_shape(uint32_t id, uint64_t switch_flags = 0);
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> toggle_punct(uint32_t id, uint64_t switch_flags = 0);
    // `committed` (here, set_pinyin_style and set_traditional_method): when another method is chosen while something is typed, that goes in
    // as typed, as when the language changes; it gets the text. Null, or a client without kClientCapabilityMethodCommit:
    // the engine keeps what it can of the letters.
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> switch_input_mode(uint32_t id, cxxime::InputMode mode,
                                                                     ProcessKeyResult* committed = nullptr, uint64_t switch_flags = 0);
    // English style (true: word completion), saved in the active scope like the style
    // shortcut.
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> set_english_style(uint32_t id, bool value, uint64_t switch_flags = 0);
    // Pinyin style (full pinyin or shuangpin), saved as above.
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> set_pinyin_style(uint32_t id,
                                                                    cxxime::PinyinStyle style,
                                                                    ProcessKeyResult* committed = nullptr, uint64_t switch_flags = 0);
    // Issue #62 Z7: Traditional's method ("full", "shuangpin", "zhuyin", "jyutping"; from the
    // taskbar menu), saved in the active scope; one not ticked or not usable
    // gives way to the first ticked one. In Traditional set_pinyin_style comes here too.
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> set_traditional_method(uint32_t id,
                                                                          const std::string& method,
                                                                          ProcessKeyResult* committed = nullptr, uint64_t switch_flags = 0);
    std::pair<cxxime::IPCStatus, cxxime::ImeStatus> sync_caps_lock(uint32_t id, bool caps_lock);

    // caret: the text around the caret the client read with the key (issue #63, pairing symbols).
    // expand_supported (issue #69): the server's window draws this session's candidates, so Down
    // may open the expanded panel (Engine::set_expand_supported). page_shown: the client shows
    // candidates (its presenter is not NONE); only then do the arrows, Space and Tab work on the next
    // words (a page the client does not show leaves them to the program). typed_may_be_logged:
    // kKeyTypedMayBeLogged; without it the diagnostic log gets no code. estimated_visible_count
    // distinguishes the one-item fallback during a redraw from a measured one-item page.
    ProcessKeyResult process_key(uint32_t id, const cxxime::KeyEvent& event,
                                 uint32_t visible_candidate_count = 0,
                                 const cxxime::CaretText& caret = {},
                                 bool expand_supported = false,
                                 bool page_shown = false,
                                 bool typed_may_be_logged = false,
                                 bool estimated_visible_count = false, uint64_t switch_flags = 0);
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
    // SET_TEXT_AFTER_CARET, right after SET_CONTEXT: for 高级模型's functions. Dropped where may_use_model() is false.
    bool set_text_after_caret(uint32_t id, const std::string& text);
    // A shortcut the client runs itself was pressed: the Shift or Ctrl held with it is no tapped one.
    void note_shortcut(uint32_t id);
    // 混输's line as the session's window draws it (closed: none is open); false: no such session.
    bool mixed_view(uint32_t id, cxxime::MixedView* view);
    // 改错 (correction_service.h): SessionEntry::may_use_model(), whether Traditional is typed, and the text after the
    // caret (SET_TEXT_AFTER_CARET). False: no such session.
    bool correction_session(uint32_t id, bool* may_use_model, bool* traditional, std::string* after);
    // 改错: the global notes of 记忆 and those found for a piece of text go into its prompt, whose tag is set.
    void add_notes_for_text(const std::string& text, cxxime::uni::Prompt* prompt);
    // And the user's own words that sound like a part of it (told_words.h).
    void add_words_for_text(const std::string& text, cxxime::uni::Prompt* prompt);
    // The user added this word himself (his dictionaries, 造词 of 五笔, the enabled word lists).
    bool is_user_word(const std::string& text);
    ProcessKeyResult focus_out(uint32_t id);
    // Voice input: while capturing, the session's keys do not reach the input box
    // (Engine::set_voice_capture). False when there is no such session.
    bool set_voice_capture(uint32_t id, bool capturing);
    // What the session's client can do (kClientCapability*); 0 when there is no such session.
    uint64_t client_capabilities(uint32_t id);
    // F3 (10.2 rule 5): a voice plugin may hear session `id` (SessionEntry::may_use_plugins).
    bool voice_plugin_allowed(uint32_t id);
    // The box of session `id` was reported and is not private.
    bool ordinary_box(uint32_t id);
    // Issue #78: voice text handed to session `id` (VOICE_STATUS), counted for the Profile page
    // unless its box is private, for `provider` (ProfileStats::provider_key; a plugin's `name` noted), with
    // the built-in model's recognition time `model_ms` when given.
    void count_voice_commit(uint32_t id, const std::string& text, const std::string& provider = {},
                            const std::string& name = {}, std::optional<std::uint32_t> model_ms = std::nullopt);
    // The punctuation table session `id` uses (Settings' custom punctuation applied; Traditional's
    // own in Traditional, issue #62), the Simplified one when there is no such session; none
    // without data/punctuation.json. In English (typing_english): voice_english_punctuation.
    std::shared_ptr<const cxxime::PunctMapping> punctuation_table(uint32_t id);
    // Whether English is the language typed now (issue #62: English's punctuation table).
    bool typing_english(uint32_t id = 0);
    // The language typed now; in 混输 its script, never kMixed.
    cxxime::Language typing_language();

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
    // Tests: another model for 混输. Set before create_session.
    void set_mixed_model(MixedModel model);
    // The user's own model for 混输 (plugins.convert); none by default. Asked in place of the one above when the settings
    // choose it. Set before create_session; `own` must outlive this object, or be stopped before it goes.
    void set_own_model(OwnModel* own) { own_model_ = own; }
    // The user's model plugins (plugin_host.h); none by default. A rank (word choice) or compose
    // (sentence composition) plugin's answer arrives like the continuation model's sentences
    // (start_background_continuation); a next-words plugin takes the place of the source above
    // when the settings choose one (it replaces the built-in model for that scenario: nothing falls
    // back to it). None gets anything from a private input box. Set before create_session and start_background_continuation; `host`
    // must outlive this object and be stopped before stop_background_continuation.
    void set_plugin_host(cxxime::plugin::Host* host);
    // 高级选词 and 高级联想 (uni_scorer.h): where the 0.5B's scores come from; none by default. It is not asked for the one
    // that has a plugin (plugins.advanced_rank / advanced_next, of set_plugin_host's host). A page is shown in the
    // present order first and again when the scores are in (as a rank plugin's answer); next words wait for them a
    // moment (playground.uni.predict.wait_ms). The hooks of 记忆 that `model` leaves empty ask MemoryStore. Set before
    // start_background_continuation.
    void set_score_model(ScoreModel model, const std::shared_ptr<const cxxime::Config>& config);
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
    // *skipped_count: lines that cannot be used. *failed: the files that could not be merged.
    void merge_user_data(const std::map<std::string, std::string>& files,
                         std::size_t* imported_count, std::size_t* skipped_count,
                         std::vector<std::string>* failed = nullptr);
    bool freeze_and_save_candidate_preferences();
    // Issue #62: whether the dictionary of a Traditional pinyin or 粵拼 user file (user_pinyin_hant.tsv,
    // learning_jyutping.tsv, ...) or of a table's (learning_wubi_hant.tsv, tables\cangjie5.user.tsv)
    // is open now (merge_user_data then merges into it).
    bool user_file_dictionary_open(const std::string& file_name);
    // Issue #62: the open Traditional pinyin and 粵拼 dictionaries and tables write what they hold to their user
    // files (a backup reads those files).
    bool save_language_user_data();
    bool close_english_learning();
    // The language, punctuation and width (input_state.json in the user data folder): written
    // when switched since the last call (the save worker calls it every second and at exit),
    // read when the server starts. Each language's method is in the settings (persist_*).
    bool save_input_state();
    // For a backup: input_state.json as it would be written now, and a backup's taken over as a
    // switch is (save_input_state then writes it). A language not ticked here gives way as at start.
    // False: not such a file. *changed: it was another state.
    std::string input_state_json();
    bool import_input_state(const std::string& contents, bool* changed);
    // The settings file still holds "initial_state" from an older version (its values went into
    // input_state.json when that did not exist yet): remove it.
    void drop_legacy_initial_state();
    // The word lists changed (word_list_service.h): they reach the dictionaries a little later, a long one after seconds.
    void apply_word_lists(bool rebuild = true, bool refresh = false);
    void wait_for_word_lists();  // until then (tests)
    // The dictionary the sessions use now (word lists are applied to it).
    std::shared_ptr<cxxime::Dict> dictionary(cxxime::UserDictKind kind) const {
        return shared_.dict_for_kind(kind);
    }
    // Issue #62: a language's (SharedResources::dict_for).
    std::shared_ptr<cxxime::Dict> dictionary(cxxime::UserDictKind kind, cxxime::Language script) {
        return shared_.dict_for(kind, script);
    }

private:
    struct GlobalVisibleState : RememberedInput {
        uint64_t generation = 0;  // invalidate a pending language change on clear or scope change
        bool caps_lock = false;

        bool chinese() const { return language != cxxime::Language::kEnglish; }
        bool chinese_is_mixed() const { return language == cxxime::Language::kMixed; }
        // The Chinese language typed now, or in English the one to go back to; 混输's script, never kMixed. Its 英文 has
        // the dictionary and the punctuation table of 简体, which it does not use.
        cxxime::Language chinese_language() const {
            if (chinese_is_mixed()) {
                return mixed_script == cxxime::Language::kHant ? cxxime::Language::kHant : cxxime::Language::kHans;
            }
            return chinese() ? language : last_chinese;
        }
        // What is typed now: in 混输 its script.
        cxxime::Language typed_language() const { return language == cxxime::Language::kMixed ? mixed_script : language; }
        bool mixed_english() const {
            return language == cxxime::Language::kMixed && mixed_script == cxxime::Language::kEnglish;
        }
    };

    cxxime::Engine* get_engine(uint32_t id);

    // Helper: two-phase lock lookup. Returns nullptr if session not found.
    std::shared_ptr<SessionEntry> lookup_session(uint32_t id);

    void reset_global_state(const SharedResourceSnapshot& resources);
    // The state from and to input_state.json.
    static void read_input_state(const nlohmann::json& j, GlobalVisibleState& state);
    static std::string write_input_state(const GlobalVisibleState& state);
    GlobalVisibleState snapshot_global_state();
    void commit_global_state(GlobalVisibleState next);
    GlobalVisibleState session_state(const SessionEntry& entry);
    GlobalVisibleState begin_switch(SessionEntry& entry, bool remember);
    struct InputFallbacks {
        bool changed = false;
        bool language_key = false;
        bool style_key = false;
        bool english_key = false;
    };
    InputFallbacks apply_fallbacks(GlobalVisibleState& state, const cxxime::EngineRuntimeState* runtime,
                                   bool first, bool align_styles);
    enum class Selection { kNone, kLanguage, kMode, kPinyin, kTraditional, kEnglish, kConversion };
    void commit_session_state(SessionEntry& entry, const GlobalVisibleState& before,
                              const GlobalVisibleState& after, bool remember = true, Selection selected = Selection::kNone);
    void configure_app_memory(bool enabled);
    void align_session_to_global(SessionEntry& entry);

    // engine.input_style from the shared input mode and pinyin style (the older
    // engine.input_mode and engine.pinyin_initials are removed).
    void persist_input_style();
    void persist_english_word_mode(bool enabled);
    void persist_hant_input_style();
    void persist_mixed_script();
    // Issue #78: the Profile page's typing counts of a commit of `entry` (profile_stats.h), typed
    // in `typed` (the language and method before the key). `method`: the method's own name when
    // null (an engine commit: custom phrases are not counted), else next / translate / voice.
    // Nothing from private boxes.
    // Issue #78: the profile key of who serves `scenario`: the chosen plugin ("plugin:<id>", its name
    // noted), else the built-in model ("builtin:<model>"; "" while none is loaded).
    std::string model_provider_key(const cxxime::Config& config, cxxime::ModelScenario scenario);
    // ... of who translates: the translate plugin, else the built-in translator ("builtin:translator").
    std::string translator_provider_key(const cxxime::Config& config);
    // A pick's recommendation, counted for the model that set it (a rule's for none). Not in private boxes.
    void count_model_pick(const SessionEntry& entry, const std::optional<cxxime::CandidatePick>& pick);
    void count_typing(const SessionEntry& entry, const GlobalVisibleState& typed, const char* method,
                      const std::string& text);
    // Calls the InputSwitchHandler (after the persist_* of a method switch).
    void tell_input_switched();
    // The languages the switch keys go round (Traditional only with its data, never 混输).
    std::vector<cxxime::Language> switch_languages(const cxxime::EngineRuntimeState* runtime);
    static cxxime::Language return_language(const GlobalVisibleState& state,
                                            const std::vector<cxxime::Language>& usable);
    static bool align_language(GlobalVisibleState& state, const std::vector<cxxime::Language>& usable,
                               bool allow_mixed, bool first = false);
    // The state's language becomes `to` when `to` is among `usable`; false: no change.
    static bool switch_language(GlobalVisibleState& state, cxxime::Language to,
                                const std::vector<cxxime::Language>& usable);
    // SET_CHINESE_MODE has no user gesture. SET_LANGUAGE carries flags (zero for older clients).
    ProcessKeyResult change_language(uint32_t id, cxxime::LanguageCommand command,
                                     std::optional<uint64_t> switch_flags, bool restore_chinese = false, bool repeat = false,
                                     uint32_t raw_key = 0);
    // The style key in Chinese mode: the next of the Chinese language's ticked methods
    // (languages.zh_hans.methods, in list order; by default full pinyin -> Wubi -> shuangpin),
    // skipping Wubi without its dictionary, shuangpin without its spelling table and a table that
    // cannot be opened. One method left: no change.
    void cycle_input_style(const cxxime::EngineRuntimeState* runtime, GlobalVisibleState& state);
    // The ticked methods of a Chinese language that can be typed with, in list order (none: full).
    std::vector<std::string> usable_methods(const cxxime::EngineRuntimeState* runtime,
                                            cxxime::Language chinese);
    // The scripts 混输 can have (cxxime::mixed_scripts), and whether it can be used at all (mixed_ready_): asked again
    // when settings are applied and a session gets the focus.
    std::vector<cxxime::Language> usable_mixed_scripts(const cxxime::EngineRuntimeState* runtime);
    void update_mixed_ready();
    // The method of the state's Chinese language: "full", "shuangpin", "wubi", "table:<id>", and in
    // Traditional "zhuyin" or "jyutping" (issue #62). In 混输 the method of its script (methods.mixed in the runtime's
    // settings); set_chinese_method then changes nothing.
    std::string chinese_method(const cxxime::EngineRuntimeState* runtime, const GlobalVisibleState& state);
    static void set_chinese_method(GlobalVisibleState& state, const std::string& method);

    // 混输 (mixed_session.h); all of them under the session's lock.
    // The key-down goes to 混输: its line is open, or it is the language typed and the engine composes nothing.
    bool mixed_takes_key(const SessionEntry& s, const cxxime::KeyEvent& event);
    void prepare_mixed(SessionEntry& s, bool ordinary = false);  // `ordinary`: MixedSession::Setup::ordinary
    // Whether the words of a group may open over several rows, and how many of them the window shows (0: not known).
    void set_mixed_window(SessionEntry& s, bool expand_supported, uint32_t visible);
    // The text the program gets for a commit of the line: counted, learned, and the context of what follows.
    std::string commit_mixed(SessionEntry& s, const cxxime::MixedInput::Outcome& outcome,
                             const cxxime::OutputOptions& opts, bool count);
    // The line ends as it stands: another language or script, voice input.
    std::string end_mixed_line(SessionEntry& s, const cxxime::OutputOptions& opts);
    void drop_mixed_line(SessionEntry& s);
    // After a key or a pick: the commit (behind `committed_before`), the model's questions, the next words.
    ProcessKeyResult mixed_answer(uint32_t id, SessionEntry& s, const cxxime::MixedInput::Outcome& outcome,
                                  std::string committed_before, const cxxime::OutputOptions& opts);
    // Word editing in ordinary pinyin (issue #103), under the session's lock too. It has only the keys of
    // MixedSession::word_key; for any other the engine gets the composition back first, and the key then is typed as
    // ever. So every commit is the engine's.
    // Up on the first candidate; false: not offered here, nothing changed.
    bool begin_word_editing(SessionEntry& s, const cxxime::KeyEvent& event, uint32_t visible);
    // The engine has the composition again: as the sentence, its caret at the end or where it was, or as letters.
    enum class WordsBack { kSentence, kCaretBack, kLetters };
    static void leave_word_editing(SessionEntry& s, WordsBack how);
    // Before a key-down is looked at: whether it was one that word editing does not have.
    static bool leave_word_editing_for(SessionEntry& s, const cxxime::KeyEvent& event);
    // The sentence (word editing's, 注音's) ends as it stands: another language or method, voice input. Counted as
    // ordinary typing.
    std::string commit_words(SessionEntry& s, const cxxime::OutputOptions& opts);
    // Another language or method follows: what is being typed goes in, a sentence as shown, letters as typed.
    void commit_as_typed(SessionEntry& s, ProcessKeyResult& result);
    // The same when `to` has another method that can be used, for a client that takes the text (switch_input_mode).
    void commit_before_method(SessionEntry& s, const GlobalVisibleState& to, ProcessKeyResult* committed);
    // After a key, a click or an action of the panel (`key` 0): the line stays, or the engine has it again.
    ProcessKeyResult word_editing_answer(uint32_t id, SessionEntry& s, uint32_t key);
    void ask_mixed_model(uint32_t id, SessionEntry& s);
    void mixed_done(uint32_t id, std::uint64_t request, const cxxime::uni::Written& written);
    // A request without an answer: the model is loaded, and has read `prompt` when the question comes.
    void read_ahead(SessionEntry& s, const UniQueue::Options& options, cxxime::uni::Prompt prompt, int timeout_ms);
    // 混输 came on, or a session in it got the focus.
    void load_mixed_model(SessionEntry& s);
    void cancel_request(UniQueue::Ticket& ticket);  // of either model

    // After a key or a pick: the composition's continuation work to the worker, if any.
    void schedule_continuation(uint32_t id, SessionEntry& entry);
    void continuation_done(uint32_t id, const std::string& key);
    // After a translation: the rank plugin's and the compose plugin's questions, each to its own
    // worker, if any (true when either was submitted); one waiting for an earlier composition is
    // dropped. `refresh`: no key was pressed, so a question that has failed is not asked again.
    bool schedule_plugin_rank(uint32_t id, SessionEntry& entry, bool refresh = false);
    // At the start of a composition: why the 0.5B is not asked about its pages (model_trace.h).
    void trace_choice_not_asked(const SessionEntry& entry);
    // The same for 高级选词's question; schedule_plugin_rank calls it.
    bool schedule_choice(uint32_t id, SessionEntry& entry, bool refresh);
    // 记忆 for 高级选词 and 高级联想 (ScoreModel's hooks). Not on a key's thread: the first call reads a dictionary.
    void add_notes(cxxime::uni::Lora lora, const cxxime::PluginRankQuery& asked, cxxime::FoundMemories* notes);
    std::vector<std::string> words_of_notes(const cxxime::PluginRankQuery& asked, const std::vector<std::string>& notes);
    // The dictionary that reads notes for this kind of question, held while it is used; null: none.
    struct NoteDict {
        std::shared_ptr<const cxxime::EngineRuntimeState> runtime;
        std::shared_ptr<cxxime::Dict> own;  // Traditional's or Jyutping's; else the runtime's
        const cxxime::Dict* get() const { return own ? own.get() : runtime ? &runtime->pinyin_dict() : nullptr; }
    };
    NoteDict note_dict(const std::string& scheme);
    // The session's engine gets the rank and compose plugins only when they may be given what is
    // typed.
    void update_plugin_access(SessionEntry& entry);
    // The one rule for anything that sends the text of the user's box out of the process (a plugin of
    // any scenario): only a client that can fetch a page without a key (else it would show one thing
    // and commit another), where the settings of now let plugins be used (SessionEntry::may_use_plugins). The
    // built-in model never asks this: it runs in process, and a private box just gives it no context. A scenario a
    // plugin serves gets nothing where it is not allowed (no built-in model takes its place).
    bool external_provider_allowed(const SessionEntry& entry) const;
    // The same for the 0.5B (高级选词, 高级联想), which is never asked in a private box.
    static bool advanced_model_allowed(const SessionEntry& entry);
    // Next words: after a word was committed in `lang`, asks for the words that may follow
    // (clients with kClientCapabilityNextWords, a model with the decoder, laya.next_words on).
    // In a private box only `committed`, the word just committed, is the context: nothing of
    // the box is kept.
    void schedule_next_words(uint32_t id, SessionEntry& entry, const std::string& lang,
                             const std::string& committed);
    // Who does 高级选词 under these settings: the 0.5B (choice_scorer_, which knows its own switches) or the user's own model
    // (choice_ranking_); null: nobody, also when that plugin ranks the page already as the one of 选词.
    cxxime::PluginRanker* choice_ranker(const cxxime::Config& config);
    // 高级联想's question after `committed`, without its words; null when it is not asked here (switches, private box).
    std::shared_ptr<cxxime::PluginRankQuery> next_words_question(SessionEntry& entry, const cxxime::Config& config,
                                                                 const std::string& committed);
    // The same to the user's own model.
    std::shared_ptr<const cxxime::plugin::NextRequest> own_next_question(SessionEntry& entry, const cxxime::Config& config,
                                                                         const std::string& committed);
    // At the start of a composition: 高级联想 reads the text before it, so that the page after the commit is in time.
    void read_ahead_for_next_words(uint32_t id, SessionEntry& entry);
    void next_words_done(uint32_t id, uint64_t generation, std::vector<std::string> words);
    // Types next word `index` (or its translation) from the page shown; the next page follows.
    ProcessKeyResult commit_next_word(uint32_t id, SessionEntry& entry, size_t index, bool translation,
                                      const cxxime::OutputOptions& opts);

    cxxime::plugin::Host* plugin_host_ = nullptr;
    std::unique_ptr<cxxime::plugin::Notices> plugin_notices_;
    // Before sessions_: engines use them.
    std::unique_ptr<cxxime::plugin::Ranking> plugin_ranking_;
    std::unique_ptr<cxxime::plugin::Ranking> plugin_composing_;
    std::unique_ptr<cxxime::plugin::Ranking> choice_ranking_;  // 高级选词 by the user's own model
    UniScorer choice_scorer_{cxxime::uni::Lora::kChoice};
    UniScorer predict_scorer_{cxxime::uni::Lora::kPredict};
    SharedResources shared_;
    std::unordered_map<uint32_t, std::shared_ptr<SessionEntry>> sessions_;
    GlobalVisibleState global_state_;
    std::atomic<bool> app_memory_{false};
    std::map<std::string, RememberedInput> app_languages_;  // state_mutex_, never part of a backup
    bool app_languages_loaded_ = false;
    bool app_languages_writable_ = true;
    bool app_languages_dirty_ = false;
    bool input_state_dirty_ = false;  // under state_mutex_: switched since save_input_state
    uint32_t next_id_ = 1;
    std::mutex mutex_;
    std::mutex state_mutex_;
    std::mutex save_mutex_;  // save_input_state: one file write at a time
    std::mutex reload_mutex_;
    ConfigPatchHandler config_patch_handler_;
    InputSwitchHandler input_switch_handler_;
    std::mutex continuation_mutex_;
    std::unique_ptr<ContinuationWorker> continuation_worker_;
    std::unique_ptr<NextWordsWorker> next_words_worker_;  // under continuation_mutex_
    std::unique_ptr<cxxime::plugin::RankWorker> plugin_worker_;  // under continuation_mutex_
    std::unique_ptr<cxxime::plugin::RankWorker> plugin_compose_worker_;  // under continuation_mutex_
    std::unique_ptr<cxxime::plugin::RankWorker> choice_worker_;          // under continuation_mutex_
    std::unique_ptr<cxxime::plugin::RankWorker> read_ahead_worker_;      // under continuation_mutex_
    RefreshNotifier refresh_notifier_;
    // Next words (联想): the two providers of model_providers.h. The built-in one holds the test
    // source; the worker takes copies of both when it starts.
    std::unique_ptr<cxxime::BuiltinNextWords> next_words_builtin_;  // under continuation_mutex_
    std::unique_ptr<cxxime::PluginNextWords> next_words_plugin_;
    MixedModel mixed_model_;
    void refresh_word_lists();
    std::unique_ptr<WordListApplier> word_lists_;
    OwnModel* own_model_ = nullptr;
    std::atomic<bool> mixed_ready_{false};
    std::atomic<bool> mixed_reads_code_{true};
};

#endif // CXXIME_SESSION_MANAGER_H_
