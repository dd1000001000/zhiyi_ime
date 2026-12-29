// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the sessions use of the model plugins (plugin_host.h): the answers of the rank plugin (word
// choice) and of the compose plugin (sentence composition), kept by what was asked, for the
// engines (plugin_rank.h); the thread that gets the missing ones; and the words of a next-words
// plugin. The caller decides what may be asked (SessionManager::external_provider_allowed).
#ifndef CXXIME_SERVER_PLUGIN_RANKING_H_
#define CXXIME_SERVER_PLUGIN_RANKING_H_

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <cxxime/plugin_rank.h>
#include <cxxime/word_scores.h>

#include "plugin_host.h"

namespace cxxime::plugin {

// One instance per capability (kRank, kCompose, or kAdvancedRank: 高级选词 by the user's own model, which also gets the
// text after the caret): each keeps its own answers. A rank instance also
// serves the English completion questions (query scheme "english"): the same call, the answers are
// kept by what was asked like any other.
class Ranking : public PluginRanker {
public:
    explicit Ranking(Host& host, Capability capability = Capability::kRank);

    // A plugin is chosen and may run; once follow() was called, also only while the host is
    // configured the way the settings say (never for the plugin that was chosen before).
    bool active() const override;
    // compose: the chosen plugin writes sentences of its own (its manifest says "generate": true).
    bool generates() const override { return host_.generates(capability_); }
    // 高级选词: no Cantonese, which "rank" does not know (an imported table's page is not asked about at all).
    bool reads(const std::string& scheme) const override { return scheme != "jyutping"; }
    std::optional<PluginRankAnswer> cached(const PluginRankQuery& query) override;
    // The settings the sessions work with now. They reach the sessions before the host
    // (server_app.cc applies them to the sessions first), and in between the host still runs the
    // plugin that was chosen before: until it is configured the same way this Ranking is not
    // active, asks nothing and finds nothing cached under the old plugin. Call it with every
    // settings change, before the sessions use them.
    void follow(const Config::PluginsConfig& settings);
    // Asks the plugin and keeps what it answers ("no opinion" too); waits however long it takes,
    // so never on a key's thread. True when scores or sentences came in, for the settings still in use, or when the
    // plugin has just stopped working.
    bool ask(const PluginRankQuery& query);
    // The plugin failed at this question when it was last asked, whatever the order of the candidates was then. The next
    // key asks again; a page that is only shown anew does not.
    bool failed(const PluginRankQuery& query) const;

private:
    bool ask_plugin(const PluginRankQuery& query);
    // "<plugin id>#<generation>" the answers are for: what the settings given to follow() say, else
    // what the host runs.
    std::string identity() const;
    // The question as the plugin gets it (documented_question for 高级选词).
    PluginRankQuery question(const PluginRankQuery& query) const;
    std::string failure_key(const PluginRankQuery& asked) const;
    static std::string key_of(const PluginRankQuery& query, std::uint64_t epoch,
                              const std::string& identity);

    Host& host_;
    const Capability capability_;
    mutable std::mutex mutex_;
    bool follows_ = false;      // follow() was called
    std::string wanted_;        // the identity the settings choose (empty: none)
    std::unordered_map<std::string, PluginRankAnswer> answers_;  // in memory only
    std::string failed_;  // the last question asked, when it failed
};

// A question of 高级选词 as docs/model-plugins.md writes "rank": the 0.5B has names and units of its own for what was typed.
PluginRankQuery documented_question(const PluginRankQuery& query);

// The words of an answer with their ln p; when one of them has none, the whole list by its order (the protocol: best
// first), word n as 1 / n.
std::vector<ProposedWord> proposed_words(const NextResult& result);

// The question to the next-words plugin of the Models page (`count`, `min_probability`, `profile`: NextRequest).
NextRequest next_request(const std::string& context, const std::string& lang, std::size_t count, double min_probability,
                         bool profile = true);

// The next-words plugin's words after `context`; nothing when it cannot answer: not running yet (it is
// started), or no answer from it. Waits for the answer. nullopt is "no words" for the caller: a chosen
// plugin is never replaced by the built-in model.
// `pool` (高级联想; null: not wanted) gets proposed_words.
std::optional<std::vector<std::string>> next_words_from_plugin(Host& host, const std::string& context,
                                                              const std::string& lang, std::size_t count,
                                                              double min_probability,
                                                              std::vector<ProposedWord>* pool = nullptr, bool profile = true);

// The rank (or compose) questions on their own thread, like ContinuationWorker: the latest of each session,
// once it has been quiet for the delay; reports the session and composition
// (Engine::continuation_key) when an answer came in.
class RankWorker {
public:
    // Asks (blocks); false when there is nothing new to show.
    using Compute = std::function<bool(const PluginRankQuery& query)>;
    using Done = std::function<void(std::uint32_t session_id, const std::string& key)>;

    RankWorker(Compute compute, Done done);
    ~RankWorker();

    // Replaces what is waiting for the session.
    void submit(std::uint32_t session_id, std::string key, std::shared_ptr<const PluginRankQuery> query,
                std::chrono::milliseconds delay);
    // Drops what is waiting for the session, unless it is for the composition `keep`.
    void cancel(std::uint32_t session_id, const std::string& keep = {});
    // Waits for the question being asked, if any (Host::stop ends it); nothing else is asked.
    void stop();

private:
    struct Job {
        std::chrono::steady_clock::time_point due;
        std::string key;
        std::shared_ptr<const PluginRankQuery> query;
    };

    void run();

    Compute compute_;
    Done done_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::map<std::uint32_t, Job> jobs_;
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace cxxime::plugin

#endif  // CXXIME_SERVER_PLUGIN_RANKING_H_
