// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "own_model.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

namespace {

namespace plugin = cxxime::plugin;
namespace uni = cxxime::uni;
using cxxime::AdvancedFunction;

constexpr OwnModel::Ticket kOwn = OwnModel::Ticket(1) << 63;

uni::Status status_of(plugin::Status status) {
    switch (status) {
        case plugin::Status::kOk: return uni::Status::kOk;
        case plugin::Status::kTimeout: return uni::Status::kTimeout;
        case plugin::Status::kSuperseded: return uni::Status::kCancelled;
        case plugin::Status::kUnavailable: return uni::Status::kUnavailable;
        case plugin::Status::kLoading: return uni::Status::kLoading;
        case plugin::Status::kAbstain:
        case plugin::Status::kFailed: break;
    }
    return uni::Status::kFailed;
}

uni::Written written(const plugin::TextResult& result) {
    uni::Written out;
    out.status = status_of(result.outcome.status);
    out.ended = out.status == uni::Status::kOk;
    if (out.ended) out.text = result.text;
    return out;
}

// `scheme` and `script` of "convert"; false for a tag 混输 does not use.
bool scheme_of(const std::string& tag, plugin::ConvertRequest* request) {
    const bool hant = tag == uni::kTagHantPinyin || tag == uni::kTagZhuyin || tag == uni::kTagJyutping;
    request->script = hant ? "hant" : "hans";
    if (tag == uni::kTagEnglish) {
        request->scheme = "english";
    } else if (tag == uni::kTagJyutping) {
        request->scheme = "jyutping";
    } else {
        request->scheme = "pinyin";
        return hant || tag == uni::kTagPinyin;
    }
    return true;
}

std::vector<std::string> notes_of(const uni::Prompt& prompt) {
    std::vector<std::string> notes = prompt.pinned;
    notes.insert(notes.end(), prompt.recalled.begin(), prompt.recalled.end());
    return notes;
}

std::chrono::milliseconds time_limit(const cxxime::Config& config) {
    return std::chrono::milliseconds(config.uni.own_model.timeout_ms);
}

}  // namespace

plugin::Capability capability_of(AdvancedFunction function) {
    switch (function) {
        case AdvancedFunction::kConvert: return plugin::Capability::kConvert;
        case AdvancedFunction::kCorrect: return plugin::Capability::kCorrect;
        case AdvancedFunction::kRemember: return plugin::Capability::kRemember;
        case AdvancedFunction::kRank: return plugin::Capability::kAdvancedRank;
        case AdvancedFunction::kNext: break;
    }
    return plugin::Capability::kAdvancedNext;
}

struct OwnModel::Shared {
    struct Question {
        plugin::Ticket sent = 0;          // the host's
        std::function<void()> cancelled;  // calls `done`
    };

    std::mutex mutex;  // never held during a callback or a call of the host
    std::condition_variable wake;
    bool stopping = false;
    Ticket last = 0;
    std::map<Ticket, Question> waiting;
    std::deque<std::function<void()>> ready;  // for the thread
    std::thread thread;                       // from the first question on

    // The question is over, `call` tells its caller. False when it was over already.
    bool finish(Ticket ticket, std::function<void()> call) {
        std::lock_guard<std::mutex> lock(mutex);
        if (waiting.erase(ticket) == 0) return false;
        ready.push_back(std::move(call));
        wake.notify_one();
        return true;
    }

    void run() {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            wake.wait(lock, [this] { return stopping || !ready.empty(); });
            if (ready.empty()) return;
            const std::function<void()> call = std::move(ready.front());
            ready.pop_front();
            lock.unlock();
            call();
            lock.lock();
        }
    }
};

OwnModel::OwnModel(plugin::Host& host) : host_(host), shared_(std::make_shared<Shared>()) {}
OwnModel::~OwnModel() { stop(); }

template <typename Result, typename Done, typename Send>
OwnModel::Ticket OwnModel::ask(Done done, Send send) {
    Ticket ticket = 0;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        if (!done || shared_->stopping) return 0;
        ticket = kOwn | ++shared_->last;
        Result cancelled;
        cancelled.status = uni::Status::kCancelled;
        shared_->waiting[ticket].cancelled = [done, cancelled] { done(cancelled); };
        if (!shared_->thread.joinable()) shared_->thread = std::thread([shared = shared_.get()] { shared->run(); });
    }
    const auto answered = [shared = shared_, ticket, done](Result result) {
        shared->finish(ticket, [done, result = std::move(result)] { done(result); });
    };
    plugin::Ticket sent = 0;
    const bool accepted = send(answered, &sent);
    std::lock_guard<std::mutex> lock(shared_->mutex);
    if (!accepted) {
        // stop() may have answered it meanwhile: then the caller is told by that.
        return shared_->waiting.erase(ticket) != 0 ? 0 : ticket;
    }
    const auto question = shared_->waiting.find(ticket);
    if (question != shared_->waiting.end()) question->second.sent = sent;
    return ticket;
}

OwnModel::Ticket OwnModel::convert(const cxxime::Config& config, const uni::Prompt& prompt, WriteDone done) {
    plugin::ConvertRequest request;
    if (!scheme_of(prompt.tag, &request)) return 0;
    request.plugin = plugin::identity_of(config.plugins, plugin::Capability::kConvert);
    request.input = prompt.input;
    request.context = prompt.before + prompt.written;
    request.after = prompt.after;
    request.words = prompt.words;
    request.notes = notes_of(prompt);
    return ask<uni::Written>(std::move(done), [&](auto answered, plugin::Ticket* sent) {
        return host_.convert(
            std::move(request), time_limit(config),
            [answered](plugin::TextResult result) { answered(written(result)); }, sent);
    });
}

OwnModel::Ticket OwnModel::correct(const cxxime::Config& config, const uni::Prompt& prompt, WriteDone done) {
    plugin::CorrectRequest request;
    request.plugin = plugin::identity_of(config.plugins, plugin::Capability::kCorrect);
    request.script = prompt.tag == uni::kTagCorrectHant || prompt.tag == uni::kTagTidyHant ? "hant" : "hans";
    request.text = prompt.input;
    request.context = prompt.before;
    request.after = prompt.after;
    request.words = prompt.words;
    request.notes = notes_of(prompt);
    return ask<uni::Written>(std::move(done), [&](auto answered, plugin::Ticket* sent) {
        return host_.correct(
            std::move(request), time_limit(config),
            [answered, piece = prompt.input](plugin::TextResult result) {
                if (result.outcome.status == plugin::Status::kAbstain) {
                    result.outcome.status = plugin::Status::kOk;
                    result.text = piece;
                }
                answered(written(result));
            },
            sent);
    });
}

OwnModel::Ticket OwnModel::remember(const cxxime::Config& config, const std::string& text,
                                    const std::vector<plugin::ShownNote>& notes, RememberDone done) {
    plugin::RememberRequest request;
    request.plugin = plugin::identity_of(config.plugins, plugin::Capability::kRemember);
    request.text = text;
    request.notes = notes;
    return ask<Remembered>(std::move(done), [&](auto answered, plugin::Ticket* sent) {
        return host_.remember(
            std::move(request), time_limit(config),
            [answered](plugin::RememberResult result) {
                const bool nothing = result.outcome.status == plugin::Status::kAbstain;
                Remembered out;
                out.status = nothing ? uni::Status::kOk : status_of(result.outcome.status);
                out.edits = std::move(result.edits);
                answered(std::move(out));
            },
            sent);
    });
}

void OwnModel::cancel(Ticket ticket) {
    plugin::Ticket sent = 0;
    std::function<void()> cancelled;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        const auto question = shared_->waiting.find(ticket);
        if (question == shared_->waiting.end()) return;
        sent = question->second.sent;
        cancelled = question->second.cancelled;
    }
    if (shared_->finish(ticket, std::move(cancelled))) host_.abandon(sent);
}

void OwnModel::start(const cxxime::Config& config, AdvancedFunction function) {
    const plugin::Capability capability = capability_of(function);
    if (host_.identity(capability) == plugin::identity_of(config.plugins, capability)) host_.start(capability);
}

bool OwnModel::ready(const cxxime::Config& config, AdvancedFunction function) const {
    const plugin::Capability capability = capability_of(function);
    return host_.ready(capability) && host_.identity(capability) == plugin::identity_of(config.plugins, capability);
}

void OwnModel::answer_unused(const cxxime::Config& config, AdvancedFunction function) {
    const plugin::Capability capability = capability_of(function);
    host_.answer_unused(capability, plugin::identity_of(config.plugins, capability));
}

void OwnModel::stop() {
    std::vector<plugin::Ticket> sent;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->stopping = true;
        for (auto& [ticket, question] : shared_->waiting) {
            sent.push_back(question.sent);
            shared_->ready.push_back(std::move(question.cancelled));
        }
        shared_->waiting.clear();
        shared_->wake.notify_one();
    }
    for (const plugin::Ticket ticket : sent) host_.abandon(ticket);
    if (shared_->thread.joinable()) shared_->thread.join();
}
