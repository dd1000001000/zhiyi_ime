// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "plugin_ranking.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace cxxime::plugin {

namespace {

constexpr std::size_t kMaxAnswers = 1024;

}  // namespace

Ranking::Ranking(Host& host, Capability capability) : host_(host), capability_(capability) {}

void Ranking::follow(const Config::PluginsConfig& settings) {
    const std::string& id = capability_ == Capability::kCompose ? settings.compose : settings.rank;
    const std::string wanted =
        settings.enable && valid_plugin_id(id) ? id + '#' + std::to_string(settings.generation) : std::string();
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

std::string Ranking::key_of(const PluginRankQuery& query, std::uint64_t epoch,
                            const std::string& identity) {
    std::string key = std::to_string(epoch) + '\x1f' + identity + '\x1f' + query.scheme + '\x1f' + query.input + '\x1f' +
                      query.pinyin + '\x1f' + query.context;
    for (const PluginRankCandidate& candidate : query.candidates) {
        key += candidate.sentence ? '\x1e' : '\x1f';
        key += candidate.text;
    }
    return key;
}

std::optional<PluginRankAnswer> Ranking::cached(const PluginRankQuery& query) {
    const std::string key = key_of(query, host_.epoch(), identity());
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = answers_.find(key);
    if (found == answers_.end()) return std::nullopt;
    return found->second;
}

bool Ranking::ask(const PluginRankQuery& query) {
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
    for (const PluginRankCandidate& candidate : query.candidates) {
        request.candidates.push_back({candidate.text, candidate.sentence});
    }
    RankResult result = capability_ == Capability::kCompose ? host_.compose_blocking(std::move(request))
                                                            : host_.rank_blocking(std::move(request));
    PluginRankAnswer answer;
    if (result.status == Status::kOk) {
        const bool any = std::any_of(result.scores.begin(), result.scores.end(),
                                     [](const std::optional<double>& score) { return score.has_value(); });
        if (any) answer.scores = std::move(result.scores);
        for (RankSentence& sentence : result.sentences) {
            answer.sentences.push_back({std::move(sentence.text), sentence.score});
        }
    } else if (result.status != Status::kAbstain) {
        return false;  // not answered: asked again the next time
    }
    if (host_.epoch() != epoch) return false;  // the settings changed meanwhile
    const bool scored = !answer.scores.empty() || !answer.sentences.empty();
    std::lock_guard<std::mutex> lock(mutex_);
    if (answers_.size() >= kMaxAnswers) answers_.clear();
    answers_[key] = std::move(answer);
    return scored;
}

std::optional<std::vector<std::string>> next_words_from_plugin(Host& host, const std::string& context,
                                                              const std::string& lang, std::size_t count,
                                                              double min_probability,
                                                              std::vector<ProposedWord>* pool) {
    if (!host.ready(Capability::kNext)) {
        host.start(Capability::kNext);
        return std::nullopt;
    }
    NextRequest request;
    request.lang = lang;
    request.context = context;
    request.count = static_cast<int>(count);
    request.min_probability = min_probability;
    NextResult result = host.next_blocking(std::move(request));
    if (result.status != Status::kOk) return std::nullopt;
    if (pool) {
        const bool all = std::all_of(result.p.begin(), result.p.end(),
                                     [](const std::optional<double>& p) { return p && *p > 0.0; });
        for (std::size_t i = 0; i < result.words.size(); ++i) {
            pool->push_back({result.words[i], all ? std::log(*result.p[i]) : -std::log(static_cast<double>(i + 1))});
        }
    }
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
