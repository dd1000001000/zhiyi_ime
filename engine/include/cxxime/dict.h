// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_DICT_H_
#define CXXIME_DICT_H_

#include <atomic>
#include <chrono>
#include <climits>
#include <cxxime/mapped_file.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <cxxime/candidate.h>
#include <cxxime/short_code_cache.h>
#include <cxxime/user_dict.h>
#include <cxxime/user_data_merge.h>
#include <cxxime/word_list.h>  // ExtensionWord

namespace cxxime {

struct QueryTrace;
struct QueryBudget;
struct QueryDeadline;
struct UserLookupStats;
class CandidatePreference;
struct CandidatePreferenceReceipt;
struct RecentUse;
class DisabledSystemLexicon;
class ExtensionLexicon;
class ListedWords;
class FuzzyPicks;
class TypoSuppressions;
struct ExtensionWord;
class ManualCandidateOrder;
class TableWords;
class UserLexicon;
class WubiPrefixIndex;

struct SpanLookupLimits {
    uint32_t max_range_queries = 128;
    uint32_t max_entry_scans = 2048;
    uint32_t max_results = 256;
    uint32_t max_candidates_per_range = 8;
};

struct SpanLookupStats {
    uint32_t range_queries = 0;
    uint32_t entry_scans = 0;
    uint32_t result_count = 0;
    bool truncated = false;
    bool deadline_exceeded = false;
};

struct UserLookupStats {
    uint32_t scan_count = 0;
    bool truncated = false;
    bool scan_budget_truncated = false;
    bool deadline_exceeded = false;
};

class HantForms;

class Dict {
public:
    explicit Dict(UserDictKind kind);
    ~Dict();
    Dict(const Dict&) = delete;
    Dict& operator=(const Dict&) = delete;

    // Convenience: load main dict (.bin) + open user dict (TSV file)
    bool open(const std::string& dict_path, const std::string& user_dict_path = "");
    bool open_bundle(const std::string& dict_path,
                     const std::string& user_dict_path,
                     const std::string& idx_path,
                     const std::string& topn_path);
    bool open_wubi_dict(const std::string& dict_path,
                        const std::string& prefix_index_path);
    bool open_wubi_bundle(const std::string& dict_path,
                          const std::string& user_dict_path,
                          const std::string& prefix_index_path);
    void close();   // saves user dict before closing
    bool is_open() const;
    UserDictKind kind() const { return kind_; }

    // Low-level
    bool open_dict(const std::string& bin_path);
    void unload_dict();

    // Queries (non-budget versions — for tools/tests, not hot path)
    std::vector<Candidate> lookup(const std::string& code_prefix, int limit = 10, QueryTrace* trace = nullptr);
    std::vector<Candidate> lookup_by_syllables(const std::vector<std::string>& syllables, int limit = 10, QueryTrace* trace = nullptr);
    // Budget-aware versions (hot path — with deadline and scan limits)
    // A Wubi sentence needs exact matches even for a short last group. Exclude longer codes
    // before merging and deduplicating the system, imported and user dictionaries.
    std::vector<Candidate> lookup(const std::string& code_prefix, int limit, const QueryBudget& budget,
                                  QueryTrace* trace = nullptr, bool exact_only = false);
    std::vector<Candidate> lookup_by_syllables(const std::vector<std::string>& syllables, int limit, const QueryBudget& budget, QueryTrace* trace = nullptr);
    // `exact_only`: the words of exactly these syllables, no longer ones (no prefix entry read).
    std::vector<Candidate> lookup_by_ids(const std::vector<uint32_t>& ids, int limit = 10,
                                         QueryTrace* trace = nullptr, const QueryBudget* budget = nullptr,
                                         bool exact_only = false);
    bool lookup_exact_span(const std::vector<uint32_t>& ids,
                           size_t start,
                           size_t end,
                           const SpanLookupLimits& limits,
                           const QueryDeadline& deadline,
                           std::vector<Candidate>& output,
                           SpanLookupStats& stats) const;
    bool has_prefix(const std::vector<uint32_t>& ids, QueryTrace* trace = nullptr) const;
    std::string reverse_lookup(const std::string& text);
    bool add_user_entry(const std::string& text, const std::string& code,
                        const std::string& syllables = {});
    std::vector<UserDictEntryInfo> query_user_entries(const std::string& query,
                                                      size_t offset,
                                                      size_t limit,
                                                      size_t* match_total = nullptr,
                                                      bool exact_text = false) const;
    bool delete_user_entries(const std::vector<LexiconEntryKey>& entries);
    bool replace_user_entry(const std::string& old_text, const std::string& old_code,
                            const std::string& new_text, const std::string& new_code,
                            const std::string& syllables = {});
    bool add_user_entry_and_save(const std::string& text, const std::string& code,
                                 const std::string& syllables = {});
    bool delete_user_entries_and_save(const std::vector<LexiconEntryKey>& entries);
    bool replace_user_entry_and_save(const std::string& old_text, const std::string& old_code,
                                     const std::string& new_text, const std::string& new_code,
                                     const std::string& syllables = {});
    bool import_user_dict(const std::string& source_path);
    bool merge_user_dict_contents(const std::string& imported, UserDataMergeResult* result);

    // User dictionary persistence
    bool load_user_dict(const std::string& path);
    bool save_user_dict();
    bool load_candidate_preferences(const std::string& path);
    // With the fuzzy pinyin picks (fuzzy_picks()) and the typo suppressions (typo_suppressions())
    // when they changed.
    bool save_candidate_preferences();
    bool merge_candidate_preference_contents(const std::string& imported,
                                             UserDataMergeResult* result);
    bool save_candidate_preferences_if_due(std::chrono::milliseconds delay);
    void freeze_candidate_preferences();
    bool record_candidate_preference(const Candidate& candidate, const std::string& code,
                                     CandidatePreferenceReceipt* receipt = nullptr);
    // Takes back a record (Backspace right after the commit).
    bool revoke_candidate_preference(const CandidatePreferenceReceipt& receipt);
    // How much `candidate` was picked for `code` lately (candidate_preference.h).
    RecentUse recent_use(const Candidate& candidate, const std::string& code) const;
    // add_unlisted = false: a learned word whose recorded reading neither the dictionary nor
    // the user lexicon has is left out instead of shown as a weak candidate.
    void apply_candidate_preferences(const std::string& code, CandidateSource source,
                                     std::vector<Candidate>& candidates, int limit,
                                     bool add_unlisted = true) const;
    std::vector<UserDictEntryInfo> query_candidate_preferences(
        const std::string& query, size_t offset, size_t limit,
        size_t* match_total = nullptr) const;
    bool delete_candidate_preferences(const std::vector<LexiconEntryKey>& entries);
    bool clear_candidate_preferences();
    bool delete_candidate_preferences_and_save(const std::vector<LexiconEntryKey>& entries);
    bool clear_candidate_preferences_and_save();
    bool clear_candidate_preferences_for_code_and_save(const std::string& code);
    size_t candidate_preference_count() const;
    // Pinyin: every learned word but the picked English ones, a word once for each way it was typed: its syllables (the
    // letters typed when the file has none), how much that was lately (RecentUse), whether it is a sentence. `visit` runs under the lock of the learned words: it may not call
    // this dictionary.
    using VisitLearned =
        std::function<void(const std::string& text, const std::string& syllables, double weight, bool sentence)>;
    void visit_learned(const VisitLearned& visit) const;
    uint64_t candidate_preference_version() const;
    // Fuzzy pinyin: the user's picks per fuzzy group (fuzzy_pinyin.h), kept with the learning above.
    FuzzyPicks& fuzzy_picks() const { return *fuzzy_picks_; }
    // Issue #64: the inputs not to correct again (typo_suppressions.h), kept with the learning above.
    TypoSuppressions& typo_suppressions() const { return *typo_suppressions_; }
    // Issue #62: the Traditional dictionary keeps its fuzzy pinyin picks and typo suppressions in
    // the Simplified one's (learning_fuzzy.txt, learning_typo.txt: one for every script). Before
    // the dictionary is used.
    void share_fuzzy_and_typo_learning(const Dict& simplified);
    // Issue #62 P16: the Traditional dictionary's 字形 (hant_forms.h): every word it gives (its
    // Top-N index's too) gets the region's weight and forms, and is marked traditional. Set once
    // after opening, and again when the user picks another 字形; null for any other dictionary.
    // Safe while other threads query.
    void set_hant_forms(std::shared_ptr<const HantForms> forms);
    std::shared_ptr<const HantForms> hant_forms() const;
    bool load_manual_candidate_order(const std::string& path);
    bool merge_manual_candidate_order_contents(const std::string& imported,
                                               UserDataMergeResult* result);
    void apply_manual_candidate_order(const std::string& code, CandidateSource source,
                                      std::vector<Candidate>& candidates, int limit,
                                      std::string_view candidate_input_code = {}) const;
    std::vector<ManualCandidateOrderEntry> manual_candidate_order(
        const std::string& code) const;
    bool replace_manual_candidate_order_and_save(
        const std::string& code, const std::vector<ManualCandidateOrderEntry>& entries);
    bool replace_manual_candidate_order_if_version(
        const std::string& code, const std::vector<ManualCandidateOrderEntry>& entries,
        uint64_t expected_version, bool* version_conflict);
    bool has_manual_candidate_order(const std::string& input_code,
                                    const std::string& text,
                                    const std::string& candidate_code,
                                    const std::string& syllables) const;
    bool has_candidate_preference(const std::string& text, const std::string& code) const;
    bool can_resolve_manual_candidate(const ManualCandidateOrderEntry& entry,
                                      CandidateSource source) const;
    uint64_t manual_candidate_order_version() const;
    bool load_disabled_system_entries(const std::string& path);
    bool merge_disabled_system_contents(const std::string& imported,
                                        UserDataMergeResult* result);
    bool save_disabled_system_entries();
    bool disable_system_entry(const std::string& text);
    bool restore_system_entry(const std::string& text);
    bool disable_system_entry_and_save(const std::string& text);
    bool restore_system_entry_and_save(const std::string& text);
    bool is_system_entry_disabled(const std::string& text) const;
    void filter_disabled_system_candidates(std::vector<Candidate>& candidates) const;
    std::vector<UserDictEntryInfo> query_disabled_system_entries(
        const std::string& query, size_t offset, size_t limit,
        size_t* match_total = nullptr) const;
    size_t disabled_system_entry_count() const;
    uint64_t disabled_system_entry_version() const;

    // Short-code cache fast path
    const ShortCodeCache& short_cache() const { return short_cache_; }
    bool has_short_cache() const { return short_cache_.is_loaded(); }
    CandidateStoreView candidate_store() const;
    bool has_wubi_prefix_index() const;
    // A code table's code keys and longest code, from its prefix index (v1 / Wubi 86: a-z and 4;
    // also when no index is loaded).
    std::string_view alphabet() const;
    int max_code_length() const;

    // User word lists (word_list.h): the words of the enabled lists, queried beside the system
    // dictionary and ranked as its words of the same frequency (pinyin: codes are syllables;
    // Wubi: codes). Safe while other threads query: they get the new words once all is made of them, which takes
    // seconds for a long list. False when `give_up` was set meanwhile: the words are the old ones then.
    bool set_extension(std::vector<ExtensionWord> words, const std::atomic<bool>* give_up = nullptr);
    std::shared_ptr<const ExtensionLexicon> extension() const;
    // The learned words that only disabled lists have: they stay hidden.
    void set_withheld(std::unordered_set<std::string> words);
    bool is_withheld(const std::string& text) const;
    // The Chinese words of the enabled lists that are the user's own (listed_words.h). One for all dictionaries.
    void set_listed_words(std::shared_ptr<const ListedWords> words);
    std::shared_ptr<const ListedWords> listed_words() const;  // null: none
    // 造词 (table_words.h): a table's own words, queried with the word lists above (Wubi codes).
    void set_own_words(std::vector<ExtensionWord> words);
    // The words file of a table dictionary (zhiyi-server sets it when it opens the table); null
    // for any other dictionary.
    void set_table_words(std::shared_ptr<TableWords> words);
    std::shared_ptr<TableWords> table_words() const;
    // The short-input fast path's share of the extension (as the Top-N index answers `key`).
    std::vector<Candidate> lookup_extension_key(const std::string& key, int limit,
                                                int min_score = INT_MIN) const;
    // The system dictionary has this word with this code (pinyin: syllables "a:li" or the
    // compact code; Wubi: the code).
    bool contains_system_entry(const std::string& text, const std::string& code) const;

    // User dictionary version for cache invalidation (the extension's changes included)
    uint64_t user_dict_version() const;
    bool has_user_entry(const std::string& text) const;
    // The user added this word: to the user dictionary, a word list (asked of the pinyin dictionary: a word may be deleted
    // there only) or a table's own words.
    bool added_by_user(const std::string& text) const;
    bool is_listed_word(const std::string& text) const;  // one of listed_words, and not deleted
    // What 高级模型 is told of the user's words. `word`, a candidate, is one when it is one of listed_words; or when the
    // user added it or the program learned it as new, and the system dictionary does not hold it, under whatever reading
    // or code (index_texts). Two characters or more; no composed sentence, but a short learned one is a word: a name
    // picked character by character.
    bool is_own_word(const Candidate& word) const;
    // The system dictionary's texts, for is_own_word: once, about 80 ms and 11 MB for pinyin, so only while 高级模型 is on
    // (EngineRuntimeState::create). Without them a word held under another reading or code counts as the user's.
    void index_texts();
    // Pinyin: all of them with this reading, the user's most used first (`learned`: those the program learned too).
    std::vector<Candidate> own_words_read_as(const std::vector<std::string>& syllables, bool learned) const;
    // Pinyin: every word added by the user, and with `learned` what was learned, but not the word lists (listed_words):
    // its text and its reading ("ju:shen", or "jushen" when only the letters are known). Not yet asked whether it is an own
    // word (is_own_word). `visit` runs under the locks of the user's data: it may not call this dictionary.
    using VisitWord = std::function<void(std::string_view text, std::string_view reading)>;
    void visit_user_words(bool learned, const VisitWord& visit) const;
    // Issue #119, pinyin: a word of `min_characters` or more that the user added (My words, the user dictionary), or with
    // `learned` committed `min_uses` times or more, among those that `begun` takes; the last committed one. Its reading
    // begins with one of `first_letters`. `begun` runs under the locks of the user's data, as `visit` above.
    using BegunWord = std::function<bool(std::string_view text, std::string_view syllables)>;
    std::optional<Candidate> begun_own_word(std::size_t min_characters, int min_uses, bool learned,
                                            std::string_view first_letters, const BegunWord& begun) const;
    // Pinyin: the highest weight (RecentUse) of a learned word that `reads` takes, 0 for none; `first_letters` and
    // `reads` as above.
    double highest_recent_use(std::string_view first_letters, const BegunWord& reads) const;

    // The system's words by their syllables, one syllable after another: those that begin with the ones so far.
    struct WordRange {
        std::size_t first = 0, last = 0;  // of id_index_
        std::uint32_t syllables = 0;
        bool empty() const { return first == last; }
    };
    WordRange all_words() const { return {0, id_index_.size(), 0}; }
    WordRange narrowed(const WordRange& range, std::uint32_t syllable) const;
    double frequency_of(const WordRange& range) const;             // of the words that end there, together
    double total_frequency() const { return total_frequency_; }    // of all the system's words
    // The system dictionary's texts of this frequency or more, whatever their readings.
    std::unordered_set<std::string_view> texts_used(int least) const;
    std::vector<Candidate> words_of(const WordRange& range) const;  // these words, as shown; no disabled ones
    size_t user_entry_count() const;

    // Internal indexed user dictionary query methods
    std::vector<Candidate> lookup_user_exact(const std::string& code, int limit,
        const QueryBudget& budget, QueryTrace* trace, UserLookupStats* stats) const;
    std::vector<Candidate> lookup_user_prefix(const std::string& prefix, int limit,
        const QueryBudget& budget, QueryTrace* trace, UserLookupStats* stats) const;
    std::vector<Candidate> lookup_user_indexed(const std::string& key, int limit,
        const QueryBudget& budget, QueryTrace* trace, UserLookupStats* stats) const;

    // Syllable ID mapping (for pinyin integer-ID lookup path)
    uint32_t syllable_to_id(const std::string& syllable) const;
    bool has_syllabary() const { return !syllable_to_id_.empty(); }

    // Test helper: create a binary dict file from entries
    static bool create_test_dict(const std::string& path,
                                 const std::vector<std::tuple<std::string, std::string, int>>& entries);

private:
    bool load_id_index(const std::string& dict_bin_path);
    bool load_id_index_file(const std::string& idx_path);
    bool open_dict_with_aux(const std::string& bin_path,
                            const std::string& idx_path,
                            const std::string& topn_path,
                            bool derive_aux_paths,
                            bool use_wubi_prefix_index = false);
    void build_syllabary();
    void build_id_index();
    void unload_id_index();
    void fill_system_candidate(uint32_t entry_index, Candidate& candidate,
                               int frequency_boost) const;
    // A system word's text (standard forms) is `text` as shown: the same, or in the 字形's forms.
    bool shown_text_is(std::string_view stored, std::string_view text) const;
    bool system_holds(const Candidate& candidate, CandidateSource source) const;
    bool system_has_text(std::string_view text) const;  // false without index_texts
    bool made_by_user(const std::string& text) const;   // 造词 (set_own_words)
    bool preference_candidate_available(const Candidate& candidate,
                                        CandidateSource source) const;
    bool resolve_manual_candidate(const ManualCandidateOrderEntry& entry,
                                  CandidateSource source, Candidate* candidate) const;

    const UserDictKind kind_;
    MappedFile dict_file_;              // the whole .dict.bin, mapped read-only
    const char* dict_data_ = nullptr;
    size_t dict_data_size_ = 0;
    const CandidateStoreEntry* dict_entries_ = nullptr;
    const char* dict_strings_ = nullptr;
    uint32_t dict_entry_count_ = 0;
    uint32_t dict_string_size_ = 0;
    uint64_t dict_fingerprint_ = 0;
    double total_frequency_ = 0.0;

    // Short-code cache
    ShortCodeCache short_cache_;
    std::unique_ptr<WubiPrefixIndex> wubi_prefix_index_;

    // Integer ID index (.dict.idx, heap-allocated)
    MappedFile idx_file_;
    const char* idx_data_ = nullptr;
    size_t idx_data_size_ = 0;

    // Integer ID index (librime-style syllable ID lookup)
    std::vector<std::string> syllabary_;
    std::unordered_map<std::string, uint32_t> syllable_to_id_;
    struct IdEntry { const uint32_t* ids; uint32_t count; uint32_t index; };
    std::vector<IdEntry> id_index_;
    std::vector<std::vector<uint32_t>> runtime_ids_;  // backing for build_id_index

    std::unique_ptr<UserLexicon> user_lexicon_;
    std::unique_ptr<CandidatePreference> candidate_preference_;
    std::unique_ptr<ManualCandidateOrder> manual_candidate_order_;
    std::unique_ptr<DisabledSystemLexicon> disabled_system_lexicon_;
    // Shared with the Traditional dictionary (share_fuzzy_and_typo_learning).
    std::shared_ptr<FuzzyPicks> fuzzy_picks_;
    std::shared_ptr<TypoSuppressions> typo_suppressions_;
    std::shared_ptr<const HantForms> hant_forms_;  // std::atomic_load / atomic_store

    // Read with std::atomic_load, replaced with std::atomic_store (set_extension).
    std::shared_ptr<const ExtensionLexicon> extension_;
    std::shared_ptr<const ExtensionLexicon> own_words_;  // a table's (set_own_words): small, made again for every new one
    std::shared_ptr<const std::unordered_set<std::string>> withheld_;
    std::shared_ptr<const ListedWords> listed_words_;
    std::shared_ptr<const std::vector<std::size_t>> text_hashes_;  // sorted; index_texts
    std::atomic<uint64_t> extension_generation_{0};
    std::shared_ptr<TableWords> table_words_;  // std::atomic_load / atomic_store
};

} // namespace cxxime

#endif // CXXIME_DICT_H_
