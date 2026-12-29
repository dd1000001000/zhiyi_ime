// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// One page of next words with 高级联想: the present source proposes words, the 0.5B scores them in the time the page may
// wait, and the two are averaged (cxxime/word_scores.h). The page is made once: late, it is the source's own. The user's
// own model in the 0.5B's place proposes words itself, and a late answer of it makes the page again (NextWordsOfTwo).
#ifndef CXXIME_SERVER_NEXT_WORDS_SCORED_H_
#define CXXIME_SERVER_NEXT_WORDS_SCORED_H_

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "model_providers.h"
#include "uni_scorer.h"

// On the worker's thread; blocks. `second`: the question without its words; null: the source alone. *source_ms: the
// time of the source alone (the Profile page counts it, not the wait).
std::vector<std::string> scored_next_words(const std::vector<cxxime::NextWordsProvider*>& chain, cxxime::NextWordsAsk ask,
                                           UniScorer& scorer, const cxxime::PluginRankQuery* second,
                                           UniScorer::Clock::time_point until, long long* source_ms);

// The words of the present source and of the user's own model, both asked at once. The host's thread brings the answers
// of plugins, so the object is shared.
class NextWordsOfTwo : public std::enable_shared_from_this<NextWordsOfTwo> {
public:
    // On the host's thread: words came after wait() had returned, page() is another one now.
    using Later = std::function<void(const std::shared_ptr<NextWordsOfTwo>& two)>;

    // `ask.config` is `config`.
    NextWordsOfTwo(std::shared_ptr<const cxxime::Config> config, cxxime::NextWordsAsk ask, Later later);
    // Once, on the worker's thread. `builtin`: the present source, asked on the spot; null: it is the plugin of 联想. A
    // plugin that does not run yet is started and has no words this time. *source_ms: the time `builtin` took.
    void start(cxxime::plugin::Host& host, const cxxime::plugin::NextRequest& own, cxxime::NextWordsProvider* builtin,
               long long* source_ms);
    // The page once both have answered, at the latest `until`.
    std::vector<std::string> wait(UniScorer::Clock::time_point until);
    // From what has come so far. The two are merged when each has two words or more; else the page of the one with more,
    // and behind it a single word of the other.
    std::vector<std::string> page() const;

private:
    struct Side {
        bool answered = false;
        std::vector<std::string> words;          // its own page
        std::vector<cxxime::ProposedWord> pool;  // all it proposes
        const char* unused = nullptr;            // answered, but without words: why (model_trace.h)
    };
    void ask_plugin(cxxime::plugin::Host& host, cxxime::plugin::NextRequest request, cxxime::plugin::Capability capability,
                    Side NextWordsOfTwo::*side);
    void answered(Side NextWordsOfTwo::*side, std::vector<std::string> words, std::vector<cxxime::ProposedWord> pool,
                  const char* unused);
    std::vector<std::string> page_locked() const;

    const std::shared_ptr<const cxxime::Config> config_;
    const cxxime::NextWordsAsk ask_;
    const Later later_;
    const UniScorer::Clock::time_point asked_ = UniScorer::Clock::now();
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    Side source_;
    Side own_;
    bool waited_ = false;
};

#endif  // CXXIME_SERVER_NEXT_WORDS_SCORED_H_
