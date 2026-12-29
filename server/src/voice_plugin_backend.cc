// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "voice_plugin_backend.h"

#include <algorithm>
#include <utility>

#include <cxxime/logging.h>

namespace plugin = cxxime::plugin;

namespace {

// The plugin's "no speech" error (protocol.md).
constexpr int kNoSpeechCode = -32010;

}  // namespace

VoiceOutcome PluginFinalBackend::outcome_of(const plugin::VoiceResult& result) {
    VoiceOutcome out;
    switch (result.outcome.status) {
    case plugin::Status::kOk:
        out.text = result.text;
        out.shortened = result.shortened;
        break;
    case plugin::Status::kAbstain:  // null: nothing recognized
        out.text = std::string();
        break;
    case plugin::Status::kSuperseded:  // Esc, the session cancelled: nothing shown
        break;
    case plugin::Status::kLoading:
        out.message = VoiceUi::Message::kPluginLoading;
        break;
    case plugin::Status::kTimeout:
        out.message = VoiceUi::Message::kPluginTimeout;
        break;
    case plugin::Status::kFailed:
        out.message = result.outcome.code == kNoSpeechCode ? VoiceUi::Message::kNoSpeech
                                                           : VoiceUi::Message::kPluginFailed;
        break;
    default:  // kUnavailable
        switch (result.outcome.cause) {
        case plugin::Cause::kProcessFailed:
            out.message = VoiceUi::Message::kPluginFailed;
            break;
        case plugin::Cause::kSettingsChanged:
            out.message = VoiceUi::Message::kPluginSettingsChanged;
            break;
        case plugin::Cause::kHostStopped:  // the server is closing
            break;
        default:
            out.message = VoiceUi::Message::kPluginNotReady;
            break;
        }
        break;
    }
    return out;
}

void PluginFinalBackend::finish(const VoiceSession& session, std::vector<float> samples, VoiceDeadline deadline,
                                std::function<void(VoiceOutcome)> done) {
    plugin::VoiceRecognizeRequest request;
    request.hold = session.hold;
    // "itn" only when the manifest says the plugin understands it.
    const std::optional<bool> itn =
        session.manifest.options.itn ? std::optional<bool>(session.itn) : std::nullopt;
    request.body = plugin::voice_recognize_body(samples.data(), samples.size(), session.language, itn, session.reason);
    std::vector<float>().swap(samples);  // the s16 copy is in the body
    request.ended = deadline.ended;
    request.ready_by = deadline.ready_by;
    request.budget = deadline.budget;
    request.profile = session.profile;
    const std::uint64_t generation = session.generation;
    // Noted before submitting (not under mutex_ while the host is called: the host's thread takes mutex_
    // in `done`), so that cancel() between submitting and noting the ticket is not lost.
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tickets_[generation] = Pending{};
    }
    plugin::Ticket ticket = 0;
    const bool sent = host_ && host_->voice_recognize(
                                   std::move(request),
                                   [this, generation, done](plugin::VoiceResult result) {
                                       {
                                           std::lock_guard<std::mutex> lock(mutex_);
                                           tickets_.erase(generation);
                                       }
                                       done(outcome_of(result));
                                   },
                                   &ticket);
    if (!sent) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            tickets_.erase(generation);
        }
        // Submitting failed (settings just changed, the host stopped): never called back, so at once.
        CXXIME_LOG(L"%s", L"voice: the voice plugin did not take the recording");
        VoiceOutcome out;
        out.message = VoiceUi::Message::kPluginNotReady;
        done(std::move(out));
        return;
    }
    bool cancelled = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = tickets_.find(generation);
        if (it == tickets_.end()) return;  // answered already
        cancelled = it->second.cancelled;
        if (cancelled) {
            tickets_.erase(it);
        } else {
            it->second.ticket = ticket;
        }
    }
    if (cancelled) host_->abandon(ticket);
}

void PluginFinalBackend::cancel(std::uint64_t generation) {
    plugin::Ticket ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = tickets_.find(generation);
        if (it == tickets_.end()) return;
        if (!it->second.ticket) {  // being submitted: abandoned by finish() once it has the ticket
            it->second.cancelled = true;
            return;
        }
        ticket = it->second.ticket;
        tickets_.erase(it);
    }
    if (host_) host_->abandon(ticket);  // never waits
}

// ---- "stream" ----

void PluginStreamBackend::open(const VoiceSession& session, std::chrono::steady_clock::time_point begin_by,
                               std::function<void(VoiceOutcome)> done) {
    const std::uint64_t generation = session.generation;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        session_ = Session{};
        session_->generation = generation;
        session_->pending.reserve(kPacket);
    }
    plugin::VoiceStreamRequest request;
    request.hold = session.hold;
    request.language = session.language;
    if (session.manifest.options.itn) request.itn = session.itn;
    int max_seconds = session.config ? session.config->voice_max_seconds : 60;
    max_seconds = (std::min)(max_seconds, session.manifest.options.max_seconds);
    request.max_seconds = max_seconds;
    request.begin_by = begin_by;
    request.profile = session.profile;
    plugin::Ticket ticket = 0;
    const bool sent = host_ && host_->voice_stream_begin(
                                   std::move(request),
                                   [done](plugin::VoiceResult result) {
                                       done(PluginFinalBackend::outcome_of(result));
                                   },
                                   &ticket);
    bool cancelled = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool ours = session_ && session_->generation == generation;
        cancelled = ours && session_->cancelled;
        if (ours && sent && !cancelled) {
            session_->ticket = ticket;
        } else if (ours) {
            session_.reset();
        }
    }
    if (!sent) {
        // Never called back: at once (settings just changed, the host stopped).
        CXXIME_LOG(L"%s", L"voice: the voice plugin did not take the session");
        VoiceOutcome out;
        out.message = VoiceUi::Message::kPluginNotReady;
        done(std::move(out));
        return;
    }
    if (cancelled) host_->abandon(ticket);
}

void PluginStreamBackend::audio(std::uint64_t generation, const float* samples, std::size_t count, bool speaking) {
    std::vector<float> packet;
    plugin::Ticket ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!session_ || session_->generation != generation || !session_->ticket || session_->ended) return;
        session_->pending.insert(session_->pending.end(), samples, samples + count);
        session_->speaking = speaking;
        if (session_->pending.size() < kPacket) return;
        packet.swap(session_->pending);
        session_->pending.reserve(kPacket);
        ticket = session_->ticket;
    }
    // Calls from the recorder's one thread: the packets keep their order.
    host_->voice_stream_audio(ticket, packet.data(), packet.size(), speaking);
}

std::optional<std::string> PluginStreamBackend::partial(std::uint64_t generation) {
    plugin::Ticket ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!session_ || session_->generation != generation || !session_->ticket) return std::nullopt;
        ticket = session_->ticket;
    }
    return host_->voice_partial(ticket);
}

void PluginStreamBackend::finish(const VoiceSession& session, std::vector<float>, VoiceDeadline deadline,
                                 std::function<void(VoiceOutcome)>) {
    // The outcome goes to open()'s `done`; here the rest of the audio, then voice.end.
    std::vector<float> rest;
    plugin::Ticket ticket = 0;
    bool speaking = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!session_ || session_->generation != session.generation || !session_->ticket || session_->ended) return;
        session_->ended = true;
        rest.swap(session_->pending);
        speaking = session_->speaking;
        ticket = session_->ticket;
    }
    if (!rest.empty()) host_->voice_stream_audio(ticket, rest.data(), rest.size(), speaking);
    host_->voice_stream_end(ticket, deadline.ended, deadline.budget, session.reason);
}

void PluginStreamBackend::cancel(std::uint64_t generation) {
    plugin::Ticket ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!session_ || session_->generation != generation) return;
        if (!session_->ticket) {  // being opened: abandoned by open() once it has the ticket
            session_->cancelled = true;
            return;
        }
        ticket = session_->ticket;
        session_.reset();
    }
    if (host_) host_->abandon(ticket);  // voice.cancel when the plugin heard of it; never waits
}
