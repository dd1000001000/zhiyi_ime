// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "plugin_ranking.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "model_trace.h"

namespace cxxime::plugin {

namespace {

constexpr std::size_t kMaxAnswers = 1024;

}  // namespace

Ranking::Ranking(Host& host, Capability capability) : host_(host), capability_(capability) {}

void Ranking::follow(const Config::PluginsConfig& settings) {
    const std::string wanted = identity_of(settings, capability_);
    std::lock_guard<std::mutex> lock(mutex_);
    follows_ = true;
    wanted_ = wanted;
}

std::string Ranking::identity() const {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (follows_) return wanted_;
    }
    return host_.identity(capability_);
}

bool Ranking::active() const {
    if (!host_.usable(capability_)) return false;
    std::string wanted;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!follows_) return true;
        wanted = wanted_;
    }
    return host_.identity(capability_) == wanted;
}

PluginRankQuery documented_question(const PluginRankQuery& query) {
    PluginRankQuery asked;
    const bool pinyin = query.scheme == "pinyin" || query.scheme == "hant_pinyin" || query.scheme == "zhuyin";
    asked.scheme = query.scheme == kSchemeEnglish ? kSchemeEnglish : pinyin ? "pinyin" : "wubi";  // every table is "wubi"
    asked.input = query.keys;
    asked.pinyin = query.syllables;
    asked.context = query.context;
    asked.after = query.after;
    asked.candidates = query.candidates;
    asked.profile = query.profile;
    return asked;
}

PluginRankQuery Ranking::question(const PluginRankQuery& query) const {
    return capability_ == Capability::kAdvancedRank ? documented_question(query) : query;
}

std::string Ranking::key_of(const PluginRankQuery& query, std::uint64_t epoch,
                            const std::string& identity) {
    std::string key = std::to_string(epoch) + '\x1f' + identity + '\x1f' + query.scheme + '\x1f' + query.input + '\x1f' +
                      query.pinyin + '\x1f' + query.context + '\x1f' + query.after;
    for (const PluginRankCandidate& candidate : query.candidates) {
        key += candidate.sentence ? '\x1e' : '\x1f';
        key += candidate.text;
    }
    return key;
}

std::optional<PluginRankAnswer> Ranking::cached(const PluginRankQuery& query) {
    const std::string key = key_of(question(query), host_.epoch(), identity());
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = answers_.find(key);
    if (found == answers_.end()) return std::nullopt;
    return found->second;
}

std::string Ranking::failure_key(const PluginRankQuery& asked) const {
    PluginRankQuery query = question(asked);
    query.candidates.clear();  // another model's answer may have moved them
    return key_of(query, host_.epoch(), identity());
}

bool Ranking::failed(const PluginRankQuery& query) const {
    const std::string key = failure_key(query);
    std::lock_guard<std::mutex> lock(mutex_);
    return failed_ == key;
}

// A plugin that does not work is news for the page too (plugin_trouble.h).
bool Ranking::ask(const PluginRankQuery& asked) {
    const std::optional<Trouble> before = host_.trouble(capability_);
    const bool answered = ask_plugin(asked);
    const std::optional<Trouble> now = host_.trouble(capability_);
    return answered || (now && (!before || before->outage != now->outage || before->reason != now->reason));
}

bool Ranking::ask_plugin(const PluginRankQuery& asked) {
    const PluginRankQuery query = question(asked);
    const std::uint64_t epoch = host_.epoch();
    const std::string identity = this->identity();
    const std::string key = key_of(query, epoch, identity);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = answers_.find(key);
        if (found != answers_.end()) return !found->second.scores.empty() || !found->second.sentences.empty();
    }
    // The host still runs another plugin than the settings choose (see follow): it is not asked.
    if (!active()) return false;
    RankRequest request;
    request.scheme = query.scheme;
    request.input = query.input;
    request.pinyin = query.pinyin;
    request.context = query.context;
    request.profile = query.profile;
    for (const PluginRankCandidate& candidate : query.candidates) {
        request.candidates.push_back({candidate.text, candidate.sentence});
    }
    if (capability_ == Capability::kAdvancedRank) {
        request.after = query.after;
        request.plugin = identity;
    }
    const auto sent = std::chrono::steady_clock::now();
    RankResult result = capability_ == Capability::kCompose ? host_.compose_blocking(std::move(request))
                                                            : host_.rank_blocking(std::move(request), capability_);
    if (capability_ == Capability::kAdvancedRank && result.status != Status::kOk) {
        trace_model_unused("choice", unused_reason(result.status), sent);
    }
    const bool failed = result.status == Status::kFailed || result.status == Status::kTimeout;
    const std::string failure = failed ? failure_key(asked) : std::string();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        failed_ = failure;
    }
    PluginRankAnswer answer;
    if (result.status == Status::kOk) {
        const bool any = std::any_of(result.scores.begin(), result.scores.end(),
                                     [](const std::optional<double>& score) { return score.has_value(); });
        if (any) answer.scores = std::move(result.scores);
        for (RankSentence& sentence : result.sentences) {
            answer.sentences.push_back({std::move(sentence.text), sentence.score});
        }
    } else if (result.status != Status::kAbstain) {
        return false;  // not answered: the next key asks again
    }
    if (host_.epoch() != epoch) return false;  // the settings changed meanwhile
    const bool scored = !answer.scores.empty() || !answer.sentences.empty();
    std::lock_guard<std::mutex> lock(mutex_);
    if (answers_.size() >= kMaxAnswers) answers_.clear();
    answers_[key] = std::move(answer);
    return scored;
}

std::vector<ProposedWord> proposed_words(const NextResult& result) {
    const bool all = std::all_of(result.p.begin(), result.p.end(),
                                 [](const std::optional<double>& p) { return p && *p > 0.0; });
    std::vector<ProposedWord> words;
    for (std::size_t i = 0; i < result.words.size(); ++i) {
        words.push_back({result.words[i], all ? std::log(*result.p[i]) : -std::log(static_cast<double>(i + 1))});
    }
    return words;
}

NextRequest next_request(const std::string& context, const std::string& lang, std::size_t count, double min_probability,
                         bool profile) {
    NextRequest request;
    request.lang = lang;
    request.context = context;
    request.count = static_cast<int>(count);
    request.min_probability = min_probability;
    request.profile = profile;
    return request;
}

std::optional<std::vector<std::string>> next_words_from_plugin(Host& host, const std::string& context,
                                                              const std::string& lang, std::size_t count,
                                                              double min_probability,
                                                              std::vector<ProposedWord>* pool, bool profile) {
    if (!host.ready(Capability::kNext)) {
        host.start(Capability::kNext);
        return std::nullopt;
    }
    NextResult result = host.next_blocking(next_request(context, lang, count, min_probability, profile));
    if (result.status != Status::kOk) return std::nullopt;
    if (pool) *pool = proposed_words(result);
    return std::move(result.words);
}

RankWorker::RankWorker(Compute compute, Done done)
    : compute_(std::move(compute)), done_(std::move(done)) {
    thread_ = std::thread([this] { run(); });
}

RankWorker::~RankWorker() { stop(); }

void RankWorker::submit(std::uint32_t session_id, std::string key,
                        std::shared_ptr<const PluginRankQuery> query, std::chrono::milliseconds delay) {
    if (!query) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;
        jobs_[session_id] = Job{std::chrono::steady_clock::now() + (std::max)(delay, std::chrono::milliseconds(0)),
                                std::move(key), std::move(query)};
    }
    wake_.notify_one();
}

void RankWorker::cancel(std::uint32_t session_id, const std::string& keep) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = jobs_.find(session_id);
    if (found != jobs_.end() && (keep.empty() || found->second.key != keep)) jobs_.erase(found);
}

void RankWorker::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        jobs_.clear();
    }
    wake_.notify_one();
    if (thread_.joinable()) thread_.join();
}

void RankWorker::run() {
    for (;;) {
        std::uint32_t session_id = 0;
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            for (;;) {
                wake_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
                if (stopping_) return;
                auto due = jobs_.begin();
                for (auto it = jobs_.begin(); it != jobs_.end(); ++it) {
                    if (it->second.due < due->second.due) due = it;
                }
                if (due->second.due <= std::chrono::steady_clock::now()) {
                    session_id = due->first;
                    job = std::move(due->second);
                    jobs_.erase(due);
                    break;
                }
                // Until it is due, or a submit, cancel or stop changes what waits (the time is
                // copied: a cancel may remove the job meanwhile).
                const auto when = due->second.due;
                wake_.wait_until(lock, when);
            }
        }
        if (!compute_(*job.query)) continue;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
        }
        done_(session_id, job.key);
    }
}

}  // namespace cxxime::plugin
