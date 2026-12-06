// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Word choice by a user's model plugin (docs/model-plugins.md, experimental), as the engine sees
// it: after the built-in ranking of a first page it asks for the plugin's answer to exactly that
// page, never waiting. A missing answer is noted for the caller (Engine::take_plugin_rank_work),
// who gets it on another thread and has the page composed again (Engine::refresh_continuation).
// The plugin processes are the server's (server/src/plugin_host.h); the engine knows none.
#ifndef CXXIME_PLUGIN_RANK_H_
#define CXXIME_PLUGIN_RANK_H_

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace cxxime {

struct TranslationResult;

struct PluginRankCandidate {
    std::string text;
    bool sentence = false;  // a composed sentence rather than a dictionary word
};

// What a rank plugin is asked about one first page.
struct PluginRankQuery {
    std::string scheme;   // "pinyin", "wubi"
    std::string input;    // the typed code
    std::string pinyin;   // the reading of the first candidate for the whole input ("ni'hao")
    std::string context;  // the text before the caret, cut to plugins.context_chars
    std::vector<PluginRankCandidate> candidates;
};

struct PluginRankAnswer {
    // One per candidate of the query, logits or ln p; an empty one: no opinion. Empty list: no
    // opinion at all.
    std::vector<std::optional<double>> scores;
    bool combine_add = false;  // the manifest's "combine": "add" rather than "replace"
};

class PluginRanker {
public:
    virtual ~PluginRanker() = default;
    // A rank plugin is chosen and may run.
    virtual bool active() const = 0;
    // The answer already in for exactly this query (under the current plugin settings); never
    // waits.
    virtual std::optional<PluginRankAnswer> cached(const PluginRankQuery& query) = 0;
};

// Which candidate goes first, as an index into answer.scores; nothing when the answer scores none
// that may. "replace": the plugin's best. "add": the best of `builtin` (the built-in model's
// scores, one per candidate; -log(rank + 1) when not given for all) plus the log-softmax of the
// plugin's. Only a candidate the plugin scored can win; with `exact` (laya.exact_pinyin_first) any
// true, only those. Ties keep the current order. "add" with the same score for every candidate: nothing.
std::optional<std::size_t> pick_plugin_candidate(const PluginRankAnswer& answer,
                                                 const std::vector<std::optional<double>>& builtin,
                                                 const std::vector<bool>& exact);

// The entries a rank plugin compares: those among the first `limit` that cover the whole `input`
// and are not held in place by the user's manual order.
std::vector<std::size_t> plugin_rank_entries(const TranslationResult& result,
                                             const std::string& input, std::size_t limit);

// Moves entry `from` (one of `compared`) to the first compared slot, makes it the only
// recommended one and marks the recommendation as the plugin's; the others keep their order.
void put_plugin_pick_first(TranslationResult& result, const std::vector<std::size_t>& compared,
                           std::size_t from);

}  // namespace cxxime

#endif  // CXXIME_PLUGIN_RANK_H_
