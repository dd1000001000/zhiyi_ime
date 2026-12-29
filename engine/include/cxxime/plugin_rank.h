// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Word choice and sentence composition by a user's model plugin (docs/model-plugins.md,
// off by default), as the engine sees it. A plugin chosen for a scenario REPLACES the built-in model
// for it: the model is not asked about that scenario at all, the page the plugin gets is the
// translator's own (dictionary / frequency order, the composer's sentences without the model), and
// when the plugin has no answer that page stays as it is. The engine asks for the plugin's answer
// to exactly that page, never waiting. A missing answer is noted for the caller
// (Engine::take_plugin_rank_work / take_plugin_compose_work), who gets it on another thread and
// has the page composed again (Engine::refresh_continuation). A word-choice (rank) plugin sees the
// dictionary words that cover the whole input, a composition (compose) plugin the composed
// sentences that do; a page is led by one or the other, so one plugin call serves a page. A rank
// plugin also orders the completions of an English word being typed (scheme "english": the words
// LayaRerank::apply_english would reorder, order_plugin_english); a rank plugin that does not do
// English answers null scores. The
// plugin processes are the server's (server/src/plugin_host.h); the engine knows none.
#ifndef CXXIME_PLUGIN_RANK_H_
#define CXXIME_PLUGIN_RANK_H_

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <cxxime/candidate.h>

namespace cxxime {

struct Config;
struct TranslationResult;

struct PluginRankCandidate {
    std::string text;
    bool sentence = false;  // a composed sentence (compose) rather than a dictionary word (rank)
};

// What a rank or compose plugin is asked about one first page.
struct PluginRankQuery {
    std::string scheme;   // "pinyin", "wubi", "english" (rank only: the completions of an English word being typed)
    std::string input;    // the typed code (english: the typed letters, as typed)
    std::string pinyin;   // the reading of the first candidate for the whole input ("ni'hao"); empty for english
    std::string context;  // the text before the caret, cut to the role's number (context.rank / compose)
    std::string after;    // the text after the caret, already cut: for 高级模型 only
    std::vector<PluginRankCandidate> candidates;  // english: the completions, all words
    std::vector<std::string> user_words;  // the user's own words the 0.5B is told, a plugin never
    // 高级选词 only, whose `scheme`, `input` and `pinyin` are written as the 0.5B learned them: the same as every plugin
    // gets it, the typed code and the reading ("ni'hao"). For the user's own model in the 0.5B's place.
    std::string keys;
    std::string syllables;
    bool profile = true;  // the plugin's time counts for the Profile page (not in a private box)
};

constexpr std::size_t kPluginMaxSentences = 16;        // sentences compared / proposed per page
constexpr std::size_t kPluginMaxProposalChars = 64;    // characters of a sentence a plugin writes

// A sentence a compose plugin wrote itself (the "generate" mode, docs/model-plugins.md).
struct PluginSentence {
    std::string text;
    double score = 0.0;  // on the scale of the answer's scores (sum of ln p; higher is better)
};

struct PluginRankAnswer {
    // One per candidate of the query, logits or ln p; an empty one: no opinion. Empty list: no
    // opinion on the candidates given (a compose plugin may still have written sentences).
    std::vector<std::optional<double>> scores;
    // Compose only: sentences the plugin proposes (at most kPluginMaxSentences, best first,
    // syntactically checked by the host). The engine validates each against the typed pinyin
    // (plugin_sentences.h) and never shows one that does not read as it.
    std::vector<PluginSentence> sentences;
};

class PluginRanker {
public:
    virtual ~PluginRanker() = default;
    // A plugin is chosen for this capability and may run.
    virtual bool active() const = 0;
    // Compose: the chosen plugin's manifest says "generate": true, so it is also asked when the
    // composer made a single sentence, and may answer with sentences of its own.
    virtual bool generates() const { return false; }
    // 高级选词: whether its model learned this scheme (PluginRankQuery::scheme).
    virtual bool reads(const std::string& /*scheme*/) const { return true; }
    // 高级选词: full pinyin is cut for it where the dictionary's words are, and playground.uni.choice.weight is its share
    // beside the built-in model (uni_files.h kUniCanWordUnits). False: an older LoRA, or a plugin, which gets the keys
    // anyway: choice.other_weight.
    virtual bool word_units() const { return false; }
    // The answer already in for exactly this query (under the current plugin settings); never
    // waits.
    virtual std::optional<PluginRankAnswer> cached(const PluginRankQuery& query) = 0;
};

// All of the candidates best first, as indices into `values` (a plugin's scores; null: unscored).
// Scored ones come before unscored ones (which keep their order); with `exact`
// (laya.exact_pinyin_first) any true, the exact ones (scored, then unscored) come ahead of every
// non-exact one. Ties keep the current order. Empty (no opinion) when none is scored. A NaN score is
// no opinion, like null (here and in every order below): it never wins and never sits in a sort.
std::vector<std::size_t> order_plugin_scores(const std::vector<std::optional<double>>& values,
                                             const std::vector<bool>& exact);

// Which candidate goes first, as an index into answer.scores: the first of order_plugin_scores, when
// the plugin scored it; nothing otherwise (with `exact` any true, only an exact one may win).
std::optional<std::size_t> pick_plugin_candidate(const PluginRankAnswer& answer,
                                                 const std::vector<bool>& exact);

// The entries a rank plugin compares: the dictionary words (not composed sentences) among the
// first `limit` that cover the whole `input` and are not held in place by the user's manual order.
std::vector<std::size_t> plugin_rank_entries(const TranslationResult& result,
                                             const std::string& input, std::size_t limit);

// The entries a compose plugin compares: the composed sentences that cover the whole `input` and
// are not held in place by the user's manual order, in page order; the first kPluginMaxSentences
// distinct texts of at most 256 UTF-16 units (the others stay where they are).
std::vector<std::size_t> plugin_compose_entries(const TranslationResult& result,
                                                const std::string& input);

// English completion (query scheme "english", rank only): the order of `candidates` completions as
// indices into answer.scores, best first. ALL scored candidates, stably by score descending, in front;
// the unscored (null) ones after them in their original order. Empty (no opinion: the caller keeps
// the dictionary / frequency order) when the answer's scores are not one per candidate or none is a
// number. Unlike a pinyin pick nothing is held back by "exact" spellings.
std::vector<std::size_t> order_plugin_english(const PluginRankAnswer& answer, std::size_t candidates);

// The first entry that covers the whole `input` and is not held in place by the user's manual
// order (a word or a sentence), or result.entries.size() when there is none. A compose plugin acts
// when it is a sentence, a rank plugin when it is a word.
std::size_t plugin_lead_entry(const TranslationResult& result, const std::string& input);

// Hints and proposals together (compose, generate mode). Index space: [0, hints) the page's own
// sentences, [hints, hints + proposal_scores.size()) the validated proposals. Best first by score
// (stable: hints before proposals on a tie, proposals in the plugin's order); unscored hints (null,
// or `hint_scores` empty) after all scored ones, in their order; `exact` (size hints + proposals,
// or empty): exact ones (scored, then unscored) ahead of every non-exact one. Empty = no opinion
// (no proposal and no hint scored).
std::vector<std::size_t> order_plugin_sentences(const std::vector<std::optional<double>>& hint_scores,
                                                std::size_t hints,
                                                const std::vector<double>& proposal_scores,
                                                const std::vector<bool>& exact);

// Whose pick the word `pick` is, for the profile page: the plugin's when it scored that word itself, else 高级选词's
// (kRule: the page counts no such model). `plugin_scores`: the plugin's own, before the averaging; empty: none.
RecommendedBy picked_by(const std::vector<std::optional<double>>& plugin_scores, std::size_t pick);

// Which of `compared` come first when the entries whose text is in `texts` go first, in that
// order, and the others follow in their order: a permutation as put_plugin_order takes it. The
// identity when no entry's text is named.
std::vector<std::size_t> plugin_order_by_texts(const TranslationResult& result,
                                               const std::vector<std::size_t>& compared,
                                               const std::vector<std::string>& texts);

// Puts the entries of `compared` (indices into result.entries, ascending) in `order` (positions in
// `compared`, a permutation, best first) without changing the slots they occupy: entry k of the
// new order goes to slot compared[k]. The entry in the first slot becomes the only recommended
// one, marked as the plugin's (`by`: kPluginRank or kPluginCompose; promoted when it was not first).
// Nothing happens when `order` is not a permutation.
void put_plugin_order(TranslationResult& result, const std::vector<std::size_t>& compared,
                      const std::vector<std::size_t>& order, RecommendedBy by);

// Moves entry `from` (one of `compared`) to the first compared slot, or to the one after it with
// laya.promote_position 2 (place_word_pick, laya_rerank.h: the same rule as the built-in model's), makes it
// the only recommended one and marks whose recommendation it is (`by`, picked_by; promoted when `from` was not
// the first slot); the others keep their order.
void put_plugin_pick_first(const Config& config, TranslationResult& result, const std::vector<std::size_t>& compared,
                           std::size_t from, RecommendedBy by,
                           const std::function<bool(const Candidate&)>& spells_exactly);

}  // namespace cxxime

#endif  // CXXIME_PLUGIN_RANK_H_
