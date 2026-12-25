// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TRANSLATOR_H_
#define CXXIME_TRANSLATOR_H_

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <cxxime/candidate.h>
#include <cxxime/dict.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/pinyin_typo.h>
#include <cxxime/reading_penalty.h>
#include <cxxime/segmentor.h>
#include <cxxime/translation_result.h>

namespace cxxime {

class ShortCodeCache;
class TypoSpellings;
class SpanScorer;
class YueColloquial;
struct QueryTrace;
struct QueryBudget;
struct QueryDeadline;
struct QueryScratch;

// Abstract translator interface
class ITranslator {
public:
    virtual ~ITranslator() = default;
    virtual TranslationResult translate(const TranslationRequest& request) = 0;
    virtual void clear_query_cache() {}
    virtual void set_sentence_composition_enabled(bool enabled) {}
    virtual void set_candidate_learning_enabled(bool enabled) {}
};

// Pinyin translator implementation
class PinyinTranslator : public ITranslator {
public:
    void set_dict(Dict* dict);
    void bind_pinyin(std::shared_ptr<const PinyinResourceSet> resources,
                     PinyinQueryPolicy policy);
    void set_short_cache(const ShortCodeCache* cache) { short_cache_ = cache; }
    // Shuangpin + jianpin (user 2026-12-10, the full-pinyin bridge): a shuangpin input with keys
    // typed alone ("tigsbcw" 提供报文, w alone for wen) is also read as full pinyin, the pairs as
    // their syllables and the single keys as initials ("tigongbaow"), by a full-pinyin translator
    // over `full`. Call after set_dict, bind_pinyin (the scheme's) and set_short_cache.
    void set_shuangpin_bridge(std::shared_ptr<const PinyinResourceSet> full, PinyinQueryPolicy policy);
    // One token of a reading: a pair of keys (its syllables, the first one written) or a key alone
    // (the initial written).
    struct ShuangpinBridgeToken {
        bool single = false;
        bool letter = false;                 // a key alone read as its letter (U盘's u, letter_units.h)
        std::string initial;                 // a key alone: zh, b, a; or its letter: u
        std::vector<std::string> syllables;  // a pair: the syllables it spells
        std::size_t sp_end = 0;              // the token's end in the shuangpin keys
        std::size_t fp_end = 0;              // and in `full`
    };
    struct ShuangpinBridgeReading {
        std::string full;  // the full-pinyin letters ("tigongbaow")
        std::vector<ShuangpinBridgeToken> tokens;
    };
    // The readings the bridge translates `input` by, best first (empty: not bridged).
    // `min_singles`: the fewest keys alone any reading of the keys has (0: they all pair up).
    std::vector<ShuangpinBridgeReading> shuangpin_bridge_readings(const std::string& input,
                                                                  int* min_singles = nullptr) const;
    // Whether a candidate's `syllables` ("ti:gong:bao:wen") match the first `token_count` tokens of
    // `reading` one to one (a pair's syllable; a syllable starting with a single key's initial).
    static bool shuangpin_bridge_spells(const ShuangpinBridgeReading& reading, std::size_t token_count,
                                        const std::string& syllables);

    // Issue #96: the byte of `input` each character's syllable ends at, of a candidate for its first
    // `action.consumed_input_bytes`; `slots`: the codes inside the input. Empty when its syllables do not read
    // the keys one a character (English, emoji, symbols).
    std::vector<uint16_t> character_ends(const std::string& input, const TextSelectionAction& action,
                                         const Candidate& candidate, const SlotAuxConstraint& slots) const;

    // Issue #64 (pinyin_typo.h): the readings of a full-pinyin input with one change, best first:
    // step 1's (at most kTypoMaxReadings) or the one step 2's gate lets through; empty when the
    // input is the other step's or is not corrected. `budget`: its deadline stops the search (what
    // was found so far counts).
    std::vector<TypoEdit> typo_edits(const std::string& input, TypoStep step, const QueryBudget* budget = nullptr);
    // On by default (the feature has no setting); off for the shuangpin bridge's translator and in
    // tests (then the lists are as before).
    void set_typo_correction_enabled(bool enabled) { typo_correction_ = enabled; }
    // Jyutping's 粵語口語優先 (issue #62 J2): a candidate listed in YueColloquial::shared() scores `boost`
    // (ln units, jyutping.colloquial_boost) higher before the list is ordered; 0: off.
    void set_colloquial_boost(double boost) { colloquial_boost_ = boost; }
    // A word longer than the syllables typed (an extension word: 頭髮花白 for "toufa") is listed only when it
    // goes on by at most `chars` characters (zh_hant.extension_extra_chars, Traditional's pinyin methods);
    // -1: no limit. Learned and pinned words are always listed.
    void set_extension_extra_chars(int chars) {
        extension_extra_chars_ = chars;
        clear_query_cache();
    }
    // Step 2's gate: engine.typo_composer_weight (Config), set by Engine::rebuild_pipeline.
    void set_typo_composer_weight(double weight) { typo_composer_weight_ = weight; }
    // Issue #89, set by Engine::rebuild_pipeline (full pinyin; off for the shuangpin bridge): the
    // last syllable only begun, the first page leaves room for the parts after one or two sentences;
    // `prefix_sentence` (engine.unfinished_prefix_sentence): the sentence of the syllables typed in
    // full follows the whole-input sentences: the first one's characters for them (insert_unfinished_sentence).
    // `long_input_syllables` (engine.long_input_syllables): the same one or two sentences for an input
    // typed in full with at least this many syllables (0: off).
    void set_unfinished_tail_rules(bool on, bool prefix_sentence, int long_input_syllables = 0) {
        unfinished_tail_rules_ = on;
        unfinished_prefix_sentence_ = on && prefix_sentence;
        long_input_syllables_ = long_input_syllables;
    }

    void clear_query_cache() override {
        typo_window_scores_.clear();
        query_cache_.clear();
        aux_cache_.clear();
        aux_pool_cache_.clear();
        if (bridge_) bridge_->clear_query_cache();
    }
    void set_sentence_composition_enabled(bool enabled) override;
    void set_candidate_learning_enabled(bool enabled) override;
    TranslationResult translate(const TranslationRequest& request) override;

    // The plain sentences translate_page composed for a pool's head (PageOptions::aux_plain_out), reused by
    // the calls with a code for the same input (PageOptions::aux_plain_in): the same paths (the first
    // kPlainCompositionPaths, without the model). An aux call composes even when the words fill
    // the page and asks for kAuxMinSentences at least: past the composer's max_sentences, so every
    // aux call (the head's, the full scan's, a code's) gets the same sentences.
    struct AuxPlainComposition {
        bool ran = false;              // the composer was asked (the input composes)
        bool valid = false;            // composed within the deadline: reusable
        std::size_t requested = 0;
        std::vector<Candidate> sentences;
        bool truncated = false;
        bool typed_spans = false;      // sentences over the typed letters went in (compose_typed_spans)
        bool cut = false;              // the page left candidates out (more words or sentences past it)
    };
    // What one translate_page call is for beyond the input and the page; the defaults: an ordinary page.
    struct PageOptions {
        SpanScorer* span_scorer = nullptr;  // the composer's model (pinyin_composer.h); not owned
        const AuxConstraint* aux = nullptr;  // F1: the aux state of the call (translate_aux)
        const AuxPlainComposition* aux_plain_in = nullptr;  // F1: the plain sentences to reuse ...
        AuxPlainComposition* aux_plain_out = nullptr;       // ... and to keep (the aux pool's head)
        bool paging = false;                 // the paging pool's (translate_paging)
        // Issue #96: the aux codes inside the letters (those past them are not looked at); null: none.
        const SlotAuxConstraint* slots = nullptr;
        bool whole_syllables = false;  // TranslationRequest::whole_syllables
    };
    CandidatePage translate_page(const std::string& pinyin, int page_index = 0,
                                 int page_size = 9, QueryTrace* trace = nullptr,
                                 const QueryBudget* budget = nullptr,
                                 QueryScratch* scratch = nullptr,
                                 int candidate_offset = -1,
                                 bool require_runtime_paths = false,
                                 const PageOptions& options = {});

    // F1 (tests): the aux state's list by the full scan the fast path (translate_aux) stands for:
    // translate_page over every candidate (no cap, no budget, no cache), partitioned the same way.
    TranslationResult translate_aux_full_scan(const TranslationRequest& request);
    // F1 (tests): how often the aux state built a plain list pool (dictionary scans), how many of
    // those took the full scan (the head and the homophones could not stand for the list), and how
    // often a call with a code composed the plain sentences again (not taken from the pool).
    struct AuxWork {
        std::uint64_t pool_builds = 0;
        std::uint64_t full_scan_pools = 0;
        std::uint64_t plain_compositions = 0;
    };
    const AuxWork& aux_work() const { return aux_work_; }

private:
    static bool is_indexable_key(const std::string& pinyin);
    struct IndexedFastResult {
        bool hit = false;
        bool complete_index_hit = false;
        std::vector<Candidate> candidates;
    };
    struct QueryCacheVersions {
        uint64_t user_dict = 0;
        uint64_t candidate_preference = 0;
        uint64_t manual_candidate_order = 0;
        uint64_t disabled_system_entry = 0;
        uint64_t fuzzy_picks = 0;  // Dict::fuzzy_picks(): the fuzzy pinyin costs
        bool operator==(const QueryCacheVersions& other) const {
            return user_dict == other.user_dict && candidate_preference == other.candidate_preference &&
                   manual_candidate_order == other.manual_candidate_order &&
                   disabled_system_entry == other.disabled_system_entry && fuzzy_picks == other.fuzzy_picks;
        }
    };
    struct QueryCacheEntry {
        std::string input;
        int page_index = 0;
        int candidate_offset = 0;
        int page_size = 0;
        QueryCacheVersions versions;
        uint64_t sequence = 0;
        CandidatePage page;
    };
    IndexedFastResult lookup_indexed_fast(const std::string& key, int limit,
                                          QueryTrace* trace) const;
    // Shuangpin (shuangpin_source.cc): the fast path, each whole-input path among the first
    // `max_paths` looked up by its key in the letter-keyed stores (complete when one normal path's
    // Top-N list holds `need` of its reading); and the candidates one path found, finished (learned
    // words, only the path's `reading`, the disabled words out, the input code its `letters`).
    IndexedFastResult lookup_shuangpin_paths(const std::string& pinyin, const std::vector<SegmentedPath>& paths,
                                             std::size_t max_paths, int need, bool input_is_syllables,
                                             QueryTrace* trace) const;
    void finish_shuangpin_path(const std::string& reading, const std::string& letters,
                               std::vector<Candidate>& candidates) const;
    // Sentences for an input typed partly by initials ("rangwolaibsmoxing"): the Top-N index
    // looked up span by span over the typed letters. See compose_typed_spans in the source.
    // With `scorer` (prepared on the typed syllables) and `slot_offsets` (the letter offset of
    // each typed syllable, then the input's length), the context model scores every word as
    // in PinyinComposer::compose, and sees every word of a span, not the few most common.
    std::vector<Candidate> compose_typed_spans(const std::string& input, size_t max_results,
                                               const QueryBudget* budget,
                                               SpanScorer* scorer = nullptr,
                                               const std::vector<size_t>* slot_offsets = nullptr,
                                               const SlotAuxConstraint* slots = nullptr) const;
    // Issue #96, the aux codes inside the input (request.slots). translate_with_slots: translate() for them.
    // Full pinyin reads a separator where each stands (with_mark_separators), taken out of the result again,
    // so what is consumed and learned is as without codes; shuangpin keeps the readings that end a syllable
    // there (the full-pinyin bridge a token). No typo correction. A code no character has is the error state (TranslationResult::aux_error).
    TranslationResult translate_with_slots(const TranslationRequest& request);
    // Every character read so, the rare ones too.
    std::vector<Candidate> characters_of(const std::string& syllable) const;
    // Whether every code stands at the end of a syllable that has a character with it.
    bool slots_have_characters(const std::string& input, const SlotAuxConstraint& slots) const;
    // Whether the list for `request` has nothing with its last code. A code may have characters under a reading
    // the lists do not use (zhen as zhe + n: 懦), which slots_have_characters does not tell.
    bool list_misses_slots(const TranslationRequest& request, const TranslationResult& result) const;
    QueryCacheVersions query_cache_versions() const;
    bool lookup_query_cache(const std::string& input, int page_index, int candidate_offset,
                            int page_size, const QueryCacheVersions& versions,
                            CandidatePage& page, QueryTrace* trace);
    void store_query_cache(const std::string& input, int page_index, int candidate_offset,
                           int page_size, const QueryCacheVersions& versions,
                           const CandidatePage& page);
    PinyinSchemeKind pinyin_scheme() const;
    // Full pinyin and jyutping (issue #62 J2): the keys are the syllables' letters, typed in full or as
    // initials (shuangpin's are key pairs). The Mandarin-only steps keep asking for kFullPinyin.
    bool keys_spell_syllables() const { return pinyin_scheme() != PinyinSchemeKind::kShuangpin; }
    // Segmentations the dictionary is looked up with keep letter units only inside letter words
    // (keep_letter_word_readings); jyutping has none.
    // False: stopped at `deadline` (keep_letter_word_readings).
    bool keep_letter_readings(std::vector<SegmentedPath>& paths, const QueryDeadline* deadline = nullptr) const;
    // set_extension_extra_chars: drops the extension words of `pinyin` that go on too far.
    void limit_extension_words(const std::string& pinyin, std::vector<Candidate>& candidates) const;
    void keep_separated_words(const std::string& pinyin, std::vector<Candidate>& candidates) const;
    // Adds the colloquial boost to the listed candidates' scores (`take_back`: takes it off again); the
    // table when one was boosted.
    std::shared_ptr<const YueColloquial> boost_colloquial(std::vector<Candidate>& candidates,
                                                          bool take_back = false) const;
    // F1 auxiliary codes (request.aux, translation_result.h). The aux state: every candidate of
    // the plain list pool (AuxPool: no partial ones), the matching block first (by tier), the tail
    // after; aux_block_size counts the block on the returned page. With letters typed and an input
    // that composes, the pool's head comes from translate_page with the code: the composer's
    // sentences constrained to the code (the block's, with the model) beside the plain ones (the
    // tail's, without the model, taken from the pool).
    TranslationResult translate_aux(const TranslationRequest& request);
    // Issue #57 §3.2b: the paging pool (request.paging, engine/src/later_pages.h). Every candidate the
    // scans find (translate_page with PageOptions::paging: no cap, the exact scans whole, always composed, the
    // learned and manual orders over kPagingPoolMax), then all the parts (32 a reading, none cut over
    // all), shaped as translate() shapes its list; then cut to request.paging whole-input entries.
    // Complete (extent) when no deadline cut it and fewer whole-input entries than request.paging were
    // found. request.paging_effort is not read: full-pinyin consonant abbreviations use the
    // maximum prefix scan effort, other queries use the first page's budget.
    TranslationResult translate_paging(const TranslationRequest& request);
    static constexpr int kPagingPoolMax = 1 << 20;
    // translate(): a long input whose last syllable is still being typed: the sentence of the
    // syllables typed so far, first among the parts (first of all when there is no whole-input
    // candidate; with whole-input ones only with set_unfinished_prefix_sentence, issue #89).
    bool insert_unfinished_sentence(const TranslationRequest& request, std::size_t full_count,
                                    std::vector<CandidateEntry>& merged);
    // With set_unfinished_tail_rules on: the letters after the last syllable typed in full
    // (pinyin_internal::unfinished_tail_letters); 0 otherwise.
    std::size_t unfinished_tail(const std::string& input) const;
    // With set_unfinished_tail_rules on: pinyin_internal::few_sentences; false otherwise.
    bool few_sentences(const std::string& input) const;
    // How many whole-input entries lead before the parts (group_parts_after_leading_wholes): in the
    // later pages' pool (request.paging > 0) all of them for one syllable typed in full (jie: 节 杰 街
    // before the ji of ji'e; user, 2026-12-20), kLeadingFullSpanCandidateCount otherwise.
    std::size_t leading_wholes(const TranslationRequest& request) const;
    // The page of the partitioned `list` (aux_partition by tier) the request asks for.
    TranslationResult aux_page(const TranslationRequest& request, std::vector<const Candidate*>& list,
                               bool complete) const;
    static constexpr std::size_t kAuxMinSentences = 64;
    // The aux state's plain list pool (design §4.4): the list the full scan (translate_aux_full_scan
    // without a code) gives, built one of three ways. The ordinary list's first kAuxPoolHead
    // candidates (no code, no model, the runtime paths: neither the Top-N index nor the query
    // cache) are
    //   - the whole list when nothing was left out (`whole`);
    //   - else, when every reading of the input is one syllable (typed in full, by its initial, by
    //     a fuzzy spelling or completed: "ji", "j", "x") and nothing composed, the head, then every
    //     other word of those readings (the hundreds of homophones of "ji" or "yi"), by score;
    //   - else (two syllables and their sentences, too many readings) the full
    //     scan itself: translate_page for kAuxFullScanPool candidates (`whole`).
    // The code, its scheme, the match mode and the table do not change it: a code letter typed or
    // deleted only partitions it again. Kept by (input, dictionary versions) when complete (no
    // deadline).
    struct AuxPool {
        std::string input;  // with the codes inside it (slots_key)
        QueryCacheVersions versions;
        uint64_t sequence = 0;
        std::vector<Candidate> head;
        std::vector<Candidate> rest;  // none of the head's texts; empty when `whole`
        AuxPlainComposition plain;
        bool whole = false;  // head is the list (a code's list: translate_page for kAuxFullScanPool)
        bool complete = true;
    };
    // The pool of the request's input, from the cache or built (`from_cache` tells which); valid until
    // the next call. Of its budget the deadline only (null: no budget at all).
    const AuxPool* aux_pool(const TranslationRequest& request, QueryTrace* trace, bool* from_cache);
    // The pool's rest (see AuxPool): kCovered when every reading of the input is one syllable and
    // its words are in (head or rest); kUncovered when some reading is not (the pool takes the
    // full scan); kDeadline when the deadline passed.
    enum class AuxRest { kCovered, kUncovered, kDeadline };
    AuxRest add_aux_homophones(const std::string& input, const QueryDeadline& deadline, AuxPool& pool);
    // The head: a few pages; the full scan (translate_aux_full_scan, a pool that falls back on it).
    static constexpr int kAuxPoolHead = 48;
    static constexpr int kAuxFullScanPool = 1024;
    std::vector<AuxPool> aux_pool_cache_;
    AuxPool aux_pool_uncached_;  // an incomplete pool, for the call that built it
    uint64_t aux_pool_sequence_ = 0;
    static constexpr size_t kMaxAuxPoolEntries = 8;
    // The constrained head (translate_page with the code) by (input, code, scheme, mode, table
    // version, dictionary versions): deleting a code letter does not compose again. Only when
    // complete and composed without the model (the model's depends on the context).
    struct AuxCacheEntry {
        std::string input;
        std::string aux;
        AuxScheme scheme = AuxScheme::kComponents;
        AuxMatchMode mode = AuxMatchMode::kLast;
        uint64_t table_version = 0;
        QueryCacheVersions versions;
        uint64_t sequence = 0;
        std::vector<Candidate> head;
    };
    std::vector<AuxCacheEntry> aux_cache_;
    uint64_t aux_cache_sequence_ = 0;
    static constexpr size_t kMaxAuxCacheEntries = 8;
    AuxWork aux_work_;
    Dict* dict_ = nullptr;
    std::shared_ptr<const PinyinResourceSet> pinyin_resources_;
    PinyinQueryPolicy pinyin_query_policy_;
    // Syllabifier options for the enabled fuzzy pinyin groups.
    SyllabifierOptions fuzzy_options() const;
    // Fuzzy pinyin: sets the correct pinyin as the comment of entries [begin, end) that the
    // input reaches only through fuzzy spellings.
    void annotate_fuzzy_matches(const std::string& input, std::vector<CandidateEntry>& entries,
                                int begin, int end) const;
    // Moves the longer words that spell the whole input (西安 for "xian") up to the first page.
    void promote_long_words(const std::string& pinyin, std::vector<Candidate>& sorted,
                            const QueryBudget* budget) const;
    const ShortCodeCache* short_cache_ = nullptr;
    PinyinSegmentor segmentor_;

    std::vector<QueryCacheEntry> query_cache_;
    uint64_t query_cache_sequence_ = 0;
    bool sentence_composition_enabled_ = true;
    bool candidate_learning_enabled_ = false;
    static constexpr size_t kMaxQueryCacheEntries = 64;

    // translate() without the shuangpin bridge and its reading gate.
    TranslationResult translate_scheme(const TranslationRequest& request);
    // Shuangpin (shuangpin_source.cc): translate(); the scheme's own list from its first candidate
    // (a paging pool as asked), through the reading gate; the gate itself, which drops the entries
    // whose reading the keys typed cannot spell and returns how many of the first `head` it dropped.
    // `slots_error` (translate_with_slots): the scheme reads no character for a code inside the input, the
    // error state unless a reading of the bridge has one.
    TranslationResult translate_shuangpin(const TranslationRequest& request, bool slots_error = false);
    TranslationResult shuangpin_scheme_list(const TranslationRequest& request);
    std::size_t keep_spellable_readings(const std::string& input, std::vector<CandidateEntry>& entries,
                                        std::size_t head = 0) const;
    // The shuangpin bridge (set_shuangpin_bridge): the full-pinyin translator and the initials each
    // key stands for alone.
    std::unique_ptr<PinyinTranslator> bridge_;
    std::map<char, std::vector<std::string>> bridge_key_initials_;
    // Set on the bridge's translator during one call: the reading's token ends in its letters;
    // translate_page reads the whole letters by those syllables only.
    std::vector<std::size_t> required_bounds_;
    // The scheme's list and the readings' lists merged (false: the input is not bridged).
    bool bridge_translate(const TranslationRequest& request, bool slots_error, TranslationResult& result);
    // Issue #64 step 1: the list as typed with the typo readings' candidates added (false: the input
    // reads as typed or is not corrected).
    bool typo_translate(const TranslationRequest& request, TranslationResult& result);
    // Issue #64 step 2: after the list as typed (`result`, left as it is), the correction for the
    // 2nd place of a first page, as a slot request (TranslationResult::slot_requests).
    void add_typo_correction(const TranslationRequest& request, TranslationResult& result);
    // A change's letters translated for both steps (no scratch, trace or model: pinyin_typo.cc).
    TranslationResult translate_typo_letters(const TranslationRequest& request, const std::string& letters);
    bool typo_correction_ = true;
    double colloquial_boost_ = 0.0;
    int extension_extra_chars_ = -1;
    double typo_composer_weight_ = kTypoComposerWeight;
    bool unfinished_tail_rules_ = false;
    bool unfinished_prefix_sentence_ = false;
    int long_input_syllables_ = 0;
    // The composer's score of a window's letters (none: they do not read as whole syllables), kept
    // across keys (at most kMaxTypoWindowScores; emptied when full or the dictionary data changes).
    std::unordered_map<std::string, std::optional<double>> typo_window_scores_;
    QueryCacheVersions typo_window_versions_;
    // What the spelling table reads at a few letters, kept across keys (pinyin_typo.cc).
    std::shared_ptr<TypoSpellings> typo_spellings_;
};

} // namespace cxxime

#endif // CXXIME_TRANSLATOR_H_
