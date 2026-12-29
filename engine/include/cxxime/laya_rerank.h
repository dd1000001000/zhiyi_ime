// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Laya context reranking: reorders the first page of pinyin candidates with the Laya decision
// model (ONNX, CPU), using the text committed so far as context.
//
// The model is loaded once per process on a background thread and shared by every session;
// until it is ready, or if anything fails, candidates keep the translator's order.
#ifndef CXXIME_LAYA_RERANK_H_
#define CXXIME_LAYA_RERANK_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/query_budget.h>
#include <cxxime/word_scores.h>

namespace cxxime {

struct AuxConstraint;
struct SlotAuxConstraint;
struct Candidate;
struct Config;
struct TranslationResult;
struct CandidateEntry;
struct EnglishWord;
class SpanScorer;
class FuzzyPinyin;
// What a translation's continuation scorer still needs from the model (laya_rerank.cc).
struct ContinuationWork;

// What the built-in model has to do, from the settings alone (the three scenarios are independent,
// engine/include/cxxime/model_provider.h): a scenario a plugin serves needs nothing from the model.
struct LayaNeeds {
    bool words = false;      // laya.rank && no rank plugin chosen: word scoring (pinyin / Wubi), English ranking
    bool sentences = false;  // laya.compose && no compose plugin chosen: sentence scoring in apply, the lattice
                             // SpanScorer, promote_model_sentence, the continuation work
    bool next = false;       // laya.next_words && no next plugin chosen: the next-word decoder
    bool any() const { return words || sentences || next; }
};
// Defined in model_provider.cc (compiled into the x86 build too).
LayaNeeds laya_needs(const Config& config);

// Issue #95, laya.promote_position: puts the word picked by the context (the built-in model's or the rank
// plugin's star), entries[from], at `slot` (the first place it may take: after the user's pinned order), or
// with position 2 right after it, so the engine's own first word (entries[slot], what Space commits) stays
// first; the entries in between shift down one, their order kept. A pick already at `slot` stays first.
// laya.exact_pinyin_first and the like (`spells_exactly`, may be empty): a first word that does not spell the
// input exactly does not stay ahead of a pick that does. A sentence (CandidateOrigin::kComposed) always goes to
// `slot`. Returns the pick's index. Defined in model_provider.cc.
std::size_t place_word_pick(const Config& config, std::vector<CandidateEntry>& entries, std::size_t slot,
                            std::size_t from, const std::function<bool(const Candidate&)>& spells_exactly);

// Issue #62 M: what the model reads of keys that are not Mandarin full pinyin (the model card's "Inputs").
struct LayaTyped {
    enum class Kind {
        kPinyin,    // as always
        kZhuyin,    // the keys are the zhuyin syllables' pinyin: each syllable finished (never read as a prefix),
                    // with its tone; the word choice reads the symbols (`text`)
        kJyutping,  // jyutping syllables: the units jf: / jp: (laya::Unit 'F' / 'P'), ml.jyutping's characters
    };
    Kind kind = Kind::kPinyin;
    // Zhuyin: the tone of each syllable of the input (1-5, 0 none; empty: none typed) and the symbols typed, the
    // syllables joined by spaces ("ㄋㄧˇ ㄏㄠˇ", the training rows' code_text). Quick (速成): the code ("jr").
    std::vector<uint8_t> tones;
    std::string text;
};

// Another model's scores of the words of a page, and its share in the average (average_scores).
struct SecondScores {
    std::function<std::vector<Score>(const std::vector<std::string>& texts)> scores;  // empty: there is none
    double weight = 0.5;
    explicit operator bool() const { return static_cast<bool>(scores); }
    std::vector<Score> operator()(const std::vector<std::string>& texts) const { return scores(texts); }
};

struct LayaApplyOptions {
    // The typed pinyin goes to the model as slots (a unified model reads it); off for Wubi
    // candidates, which the model judges by the context alone.
    bool slots = true;
    // False: the candidates read the keys as different pinyin (the direct aux codes, issue #96). The model then
    // judges them without the typed pinyin, the n-gram as always.
    bool one_reading = true;
    // The model is stopped at this time, and the page then stays as it is (the direct aux codes; off: never).
    QueryDeadline deadline;
    // The composed sentences came from the model's own lattice (span_scorer): its first sentence
    // goes first and is recommended, and the page is not reranked, unless
    // config.laya.continuation_rerank.
    bool lattice_scored = false;
    // config.laya.exact_pinyin_first (Engine::exact_spelling): whether a candidate spells the input
    // exactly. When any compared candidate does, the first slot goes to the model's best among
    // them. Empty: no constraint. Quick (slots off): a character with exactly the code typed; with fewer than
    // two of them the model does nothing.
    std::function<bool(const Candidate&)> spells_exactly;
    // A word goes before the first one compared only when this model scores it higher by more than this
    // (laya.table_margin); 0: no such margin. It counts in this model's score alone, before second_scores: they are on
    // another scale. A first word that only the margin keeps there is not recommended.
    double first_stays_by = 0.0;
    // Set when spells_exactly is not: the same question, for laya.unfinished_penalty.
    std::function<bool(const Candidate&)> finished;
    // When given, receives the model's score (as combined with the prior and the n-gram) of each
    // candidate it compared, by text; left alone when the model did not score them (a rank
    // plugin that adds to them, plugin_rank.h). The tools', and the direct aux codes' (issue #96); null for a page.
    std::vector<std::pair<std::string, double>>* scores = nullptr;
    // Which kinds of candidate the model may judge and move: dictionary words (everything that is not a
    // composed sentence) and composed sentences. Both (the default) is the one pass over the page as it
    // always was; one of them: the page must be led by that kind (the first candidate covering the input),
    // and only the covering candidates of that kind are compared. Neither: the model does not run.
    bool score_words = true;
    bool score_sentences = true;
    // Fuzzy pinyin on (full pinyin, fuzzy_pinyin.h): the model's slots come from the first candidate read as
    // typed, and a candidate read through fuzzy spellings loses kFuzzyChoiceWeight per penalty unit.
    const FuzzyPinyin* fuzzy = nullptr;
    // Zhuyin / jyutping (issue #62 M), Quick: under Traditional the word choice reads typed.text instead of the
    // letters when it is given.
    LayaTyped typed;
    // Issue #78: the model's time is counted for the Profile page (ProfileStats). The engine sets it outside
    // private boxes.
    bool profile = false;
    // 高级选词 (word_scores.h): the 0.5B's score of each of these candidates, averaged with the model's before the
    // penalties; an empty list: none yet. Not asked on a page a composed sentence leads.
    SecondScores second_scores;
    // When given, receives the text before the caret the model read, if it scored the candidates.
    std::string* context_read = nullptr;
};

struct LayaRerankStats {
    bool model_ready = false;
    bool model_failed = false;
    long long calls = 0;
    long long reordered = 0;
    double last_ms = 0.0;
    bool ngram_ready = false;  // laya.ngram loaded with the model
    bool ngram_hant_ready = false;  // laya.ngram_hant loaded (issue #62: while Traditional is ticked or in use)
    bool unloaded = false;     // no scenario uses the model (LayaRerank::configure): it is not loaded
    // The loaded model's name (its ONNX graph's name, zhiyi_feather_1225; else the graph file's name): the
    // provider the profile page (issue #78) counts its picks for. Empty while no model is loaded.
    std::string model_name;
};

class LayaRerank {
public:
    static LayaRerank& instance();

    // Looks at the first 2 * config.page_size entries. When at least
    // `config.laya.min_candidates` of them cover the whole input (any length: 显示 / 西安市),
    // moves the model's pick among those to the first of their slots and marks it
    // `recommended`; every other entry keeps its order, and candidates for part of the input
    // (飘 for "piaol") keep their places.
    // `input` is the raw pinyin the translator was queried with; `model_pinyin`, when given,
    // is what the model reads instead (shuangpin keys as full pinyin, "ni'hao"). Returns true
    // if the order changed.
    bool apply(const Config& config, const std::string& context, const std::string& input,
               TranslationResult& result, const std::string& model_pinyin = {},
               const LayaApplyOptions& options = {});

    // Long pinyin, after apply (laya.model_sentences): the continuation head's own sentences that
    // `scorer` (from span_scorer, after the translation) collected, whole rows not split into
    // dictionary words. The best of them by ln P + model_sentence_ngram_weight * ln P_ngram
    // goes first among the candidates for the whole input, recommended, when it beats the first
    // of them, scored the same way, by more than model_sentence_margin; a first candidate the
    // head did not read keeps its place. A decoder-composing model (zhen-feather-1206): the sentences
    // prepare_sentences collected, scored by compose_lm; a first candidate not among them is beaten.
    // `spells_exactly` (laya.exact_pinyin_first; empty = none): a sentence that does not may not
    // displace one that does. True when it moved one.
    bool promote_model_sentence(const Config& config, const std::string& input, TranslationResult& result,
                                SpanScorer& scorer,
                                const std::function<bool(const Candidate&)>& spells_exactly = {});

    // Long pinyin: a scorer for the composer's lattice (pinyin_composer.h) reading `context`,
    // for one translation. nullptr when config.laya.continuation is off, the model is not
    // loaded, or it has no continuation head. `erhua_key`: the key that types the erhua 儿 in the
    // pinyin scheme in use (PinyinResourceSet::erhua_key: r, a shuangpin scheme's r initial key; 0:
    // none), for the slots of a 儿 (laya/slots.h, F8 §6.5). `typed` (issue #62 M): zhuyin's tones, jyutping's units;
    // only a decoder-composing model reads them (nullptr for the others).
    std::unique_ptr<SpanScorer> span_scorer(const Config& config, const std::string& context, char erhua_key = 'r',
                                            const LayaTyped& typed = {});

    // A model that composes by its decoder (zhen-feather-1206; scorer.lattice() is false): after the translation,
    // the syllable paths of the candidates for the whole input (page order, at most laya.continuation_paths, the
    // first also with its last syllable as a prefix) and, per path, the decoder's sentences (compose_lm): from the
    // cache, else noted for the background (take_continuation_work) or, not in the background, written now; the
    // same way the page's candidates covering the input that a path did not write, scored on it on the same scale
    // (DecoderComposer::score_texts). promote_model_sentence then reads them. `model_pinyin` as in apply. False when `scorer` is not such a scorer.
    // `fuzzy` (fuzzy pinyin on, else null): the candidates read through fuzzy spellings are no paths; the input's
    // syllables as typed are, and once more as a set reading: each syllable with fuzzy readings a set slot
    // (laya::Unit::syllables) that may write any of them, its sentences losing kFuzzySentenceWeight per unit of
    // the readings they take.
    // `aux` (issue #96; null: none): the aux code typed after the input, kLast only: the decoder writes
    // a last character with that code. `slots` (issue #96; null: none): the codes typed inside the input, each on
    // the character the page's candidate of the path has there (Candidate::typed_ends). Sentences cached without the code serve when all of them keep to it.
    bool prepare_sentences(const Config& config, const std::string& input, const std::string& model_pinyin,
                           const TranslationResult& result, SpanScorer& scorer, const FuzzyPinyin* fuzzy = nullptr,
                           const AuxConstraint* aux = nullptr, const SlotAuxConstraint* slots = nullptr);

    // In the background (the server): a key never waits for the continuation model. The
    // scorer reads its scores from a cache only and notes the syllable paths it lacks; the
    // caller takes them (take_continuation_work), computes them on another thread
    // (compute_continuation) and translates again, now with the model's sentences. Off (tools,
    // tests), the scorer asks the model itself, within the translation.
    void set_continuation_in_background(bool on);
    // What `scorer` (from span_scorer) still needs; nullptr when nothing.
    std::shared_ptr<const ContinuationWork> take_continuation_work(SpanScorer& scorer);
    // Computes `work` into the cache (blocks for the model calls). False when the model is not
    // ready or has no continuation head, or when `stale` (may be empty) said the work went stale: it is
    // asked before each syllable path and, for a decoder-composing model, between its search and its
    // language model; the paths finished before stay cached, a half-finished one is not.
    // `profile` (issue #78): a finished job that ran the model counts its time for the Profile page's
    // 组句 speed (not for a private box's work, nor one found all cached).
    bool compute_continuation(const Config& config, const ContinuationWork& work,
                              const std::function<bool()>& stale = {}, bool profile = false);

    // English word mode: moves the model's pick among the completions of `typed` (dictionary
    // order: exact match first, then by frequency) to the front; the pick maximizes
    // log P_laya + config.laya.english_freq_weight * log P_freq. The others keep their order.
    // Returns true when the model ran (words.front() is then its pick). `profile`, `second_scores`, `context_read`:
    // as in LayaApplyOptions.
    bool apply_english(const Config& config, const std::string& context, const std::string& typed,
                       std::vector<EnglishWord>& words, bool profile = false, const SecondScores& second_scores = {},
                       std::string* context_read = nullptr);

    // Tools: called with what the model would compare (context, input, candidate texts in
    // order) before it runs; returning false skips the model (the order stays). Not for the IME.
    using CaptureFn = std::function<bool(const std::string& context, const std::string& input,
                                         const std::vector<std::string>& texts)>;
    void set_capture(CaptureFn capture);

    // Next words (联想, config.laya.next_words): after a commit, the words most likely to follow
    // `context` in `lang` ("zh" in Chinese mode, with the word n-gram; "en" in English mode), at most
    // k, best first, those below min(config.laya.next_min_probability, next_relative_probability x the
    // list's best) left out (laya/next_words.h).
    // Chinese: one list of config.laya.next_min_chars..next_max_chars characters (min 1: the decoder's
    // any mode, single characters and words ranked together). The model's punctuation marks join the list (a model
    // that writes them), at most config.laya.next_marks_per_page on a page of config.page_size: full-width with
    // `chinese_punctuation` (Chinese punctuation on), half-width otherwise (laya/next_words.h MarkStyle).
    // Blocks for the model: call it off the key path. Empty when the model has no next-word
    // decoder, is not loaded yet, or does not write `lang`.
    // `pool` (高级联想, word_scores.h; null: not wanted) gets all the words the list was made from, the model's
    // ln p of each, and the marks; the model then searches for `propose` words when that is more than the list needs.
    std::vector<std::string> next_words(const Config& config, const std::string& context, const std::string& lang,
                                        size_t k, bool chinese_punctuation = false,
                                        std::vector<ProposedWord>* pool = nullptr, int propose = 0);
    bool has_next_words() const;  // the loaded model has the decoder

    // The two below are for the candidate search (engine/src/engine_lattice.cc), which adds the scores up itself: they
    // only score, nothing is marked or moved.
    //
    // The word choice: ln P of each of `texts`. The model is shown the letters typed when `syllables` ("ni:hao") says
    // how `input` reads, else only the context. Empty: the model is not loaded yet, or there is nothing to
    // go on. Whether the model may choose words here is the caller's to ask (Engine::stage_active). `context_read` gets the text before the caret it read.
    std::vector<double> word_scores(const Config& config, const std::string& context, const std::string& input,
                                    const std::string& syllables, const std::vector<std::string>& texts, bool profile,
                                    std::string* context_read);
    // The sentence model: for each path, ln P of the sentences it writes for it and of path.texts, of which those it
    // cannot write are left out. A path it has not read yet is empty and goes to `work` (compute_continuation), or, not
    // in the background, is read now.
    struct SentencePath {
        std::vector<std::string> syllables;
        std::string letters;  // typed, the slips put right
        std::vector<std::string> texts;
        std::vector<std::uint8_t> tones;  // zhuyin: 1-5 by syllable, 0 none
    };
    struct PathSentence {
        std::string text;
        double ln_p;
        bool written;  // by the model itself
    };
    std::vector<std::vector<PathSentence>> sentence_scores(const Config& config, const std::string& context,
                                                           const std::vector<SentencePath>& paths,
                                                           std::shared_ptr<const ContinuationWork>* work);
    // The word n-gram of these settings as a full path; empty: none.
    static std::string ngram_file(const Config& config);
    // Starts loading the model in the background (no-op when already loaded or loading, or when no
    // scenario needs it: laya_needs(config).any()).
    void preload(const Config& config);
    // The settings changed (SessionManager::apply_config; tools, tests): when a scenario needs the
    // model, clears `unloaded` and starts the background load (= preload); otherwise unloads it
    // (weights, n-gram, next-word decoder, all caches; a loader in flight is abandoned) and keeps it
    // unloaded until a configure() with needs. Never blocks on the model: a session still holding the
    // old model finishes with it, the memory goes when the last one lets go. Until the model is ready
    // every call sees "no model" = the translator's order.
    void configure(const Config& config);

    LayaRerankStats stats() const;

private:
    LayaRerank() = default;
};

}  // namespace cxxime

#endif  // CXXIME_LAYA_RERANK_H_
