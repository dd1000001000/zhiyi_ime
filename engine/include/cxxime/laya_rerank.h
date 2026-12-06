// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Laya context reranking: reorders the first page of pinyin candidates with the Laya decision
// model (ONNX, CPU), using the text committed so far as context.
//
// The model is loaded once per process on a background thread and shared by every session;
// until it is ready, or if anything fails, candidates keep the translator's order.
#ifndef CXXIME_LAYA_RERANK_H_
#define CXXIME_LAYA_RERANK_H_

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace cxxime {

struct Candidate;
struct Config;
struct TranslationResult;
struct EnglishWord;
class SpanScorer;
// What a translation's continuation scorer still needs from the model (laya_rerank.cc).
struct ContinuationWork;

struct LayaApplyOptions {
    // The typed pinyin goes to the model as slots (a unified model reads it); off for Wubi
    // candidates, which the model judges by the context alone.
    bool slots = true;
    // The composed sentences came from the model's own lattice (span_scorer): its first sentence
    // goes first and is recommended, and the page is not reranked, unless
    // config.laya.continuation_rerank.
    bool lattice_scored = false;
    // config.laya.exact_pinyin_first: which entries of the result (as passed in) spell the input
    // exactly. When any compared candidate does, the first slot goes to the model's best among
    // them. Empty: no constraint.
    std::vector<bool> exact;
    // When given, receives the model's score (as combined with the prior and the n-gram) of each
    // candidate it compared, by text; left alone when the model did not score them (a rank
    // plugin that adds to them, plugin_rank.h).
    std::vector<std::pair<std::string, double>>* scores = nullptr;
};

struct LayaRerankStats {
    bool model_ready = false;
    bool model_failed = false;
    long long calls = 0;
    long long reordered = 0;
    double last_ms = 0.0;
    bool ngram_ready = false;  // laya.ngram loaded with the model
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
    // head did not read keeps its place. `spells_exactly` (laya.exact_pinyin_first; empty =
    // none): a sentence that does not may not displace one that does. True when it moved one.
    bool promote_model_sentence(const Config& config, const std::string& input, TranslationResult& result,
                                SpanScorer& scorer,
                                const std::function<bool(const Candidate&)>& spells_exactly = {});

    // Long pinyin: a scorer for the composer's lattice (pinyin_composer.h) reading `context`,
    // for one translation. nullptr when config.laya.continuation is off, the model is not
    // loaded, or it has no continuation head.
    std::unique_ptr<SpanScorer> span_scorer(const Config& config, const std::string& context);

    // In the background (the server): a key never waits for the continuation model. The
    // scorer reads its scores from a cache only and notes the syllable paths it lacks; the
    // caller takes them (take_continuation_work), computes them on another thread
    // (compute_continuation) and translates again, now with the model's sentences. Off (tools,
    // tests), the scorer asks the model itself, within the translation.
    void set_continuation_in_background(bool on);
    // What `scorer` (from span_scorer) still needs; nullptr when nothing.
    std::shared_ptr<const ContinuationWork> take_continuation_work(SpanScorer& scorer);
    // Computes `work` into the cache (blocks for the model calls). False when the model is not
    // ready or has no continuation head.
    bool compute_continuation(const Config& config, const ContinuationWork& work);

    // English word mode: moves the model's pick among the completions of `typed` (dictionary
    // order: exact match first, then by frequency) to the front; the pick maximizes
    // log P_laya + config.laya.english_freq_weight * log P_freq. The others keep their order.
    // Returns true when the model ran (words.front() is then its pick).
    bool apply_english(const Config& config, const std::string& context, const std::string& typed,
                       std::vector<EnglishWord>& words);

    // Tools: called with what the model would compare (context, input, candidate texts in
    // order) before it runs; returning false skips the model (the order stays). Not for the IME.
    using CaptureFn = std::function<bool(const std::string& context, const std::string& input,
                                         const std::vector<std::string>& texts)>;
    void set_capture(CaptureFn capture);

    // Next words (联想, config.laya.next_words): after a commit, the words most likely to follow
    // `context` in `lang` ("zh" in Chinese mode, with the word n-gram; "en" in English mode), at most
    // k, best first, those below config.laya.next_min_probability left out (laya/next_words.h).
    // Blocks for the model: call it off the key path. Empty when the model has no next-word
    // decoder, is not loaded yet, or does not write `lang`.
    std::vector<std::string> next_words(const Config& config, const std::string& context, const std::string& lang,
                                        size_t k);
    bool has_next_words() const;  // the loaded model has the decoder
    // Starts loading the model in the background (no-op when already loaded or loading).
    void preload(const Config& config);

    LayaRerankStats stats() const;

private:
    LayaRerank() = default;
};

}  // namespace cxxime

#endif  // CXXIME_LAYA_RERANK_H_
