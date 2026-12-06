// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the sessions use of the model plugins (plugin_host.h): the rank plugin's answers, kept by
// what was asked, for the engines (plugin_rank.h); the thread that gets the missing ones; and the
// words of a next-words plugin. The caller decides what may be asked: nothing from a private
// input box ever comes here.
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

#include "plugin_host.h"

namespace cxxime::plugin {

class Ranking : public PluginRanker {
public:
    explicit Ranking(Host& host);

    bool active() const override;
    std::optional<PluginRankAnswer> cached(const PluginRankQuery& query) override;
    // Asks the plugin and keeps what it answers ("no opinion" too); waits however long it takes,
    // so never on a key's thread. True when scores came in, for the settings still in use.
    bool ask(const PluginRankQuery& query);

private:
    static std::string key_of(const PluginRankQuery& query, std::uint64_t epoch);

    Host& host_;
    std::mutex mutex_;
    std::unordered_map<std::string, PluginRankAnswer> answers_;  // in memory only
};

// The next-words plugin's words after `context`; nothing when the built-in model's are to be used
// instead: no plugin chosen, not running yet (it is started), or no answer from it. Waits for the
// answer.
std::optional<std::vector<std::string>> next_words_from_plugin(Host& host, const std::string& context,
                                                              const std::string& lang, std::size_t count,
                                                              double min_probability);

// The rank questions on their own thread, like ContinuationWorker: the latest of each session,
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
