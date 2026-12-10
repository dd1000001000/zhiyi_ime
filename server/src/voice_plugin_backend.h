// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// F3 voice, mode "final" (design 6.2, 8.8): the whole recording goes to the voice plugin in one
// voice.recognize request when recording ends; nothing leaves Zhiyi while recording. finish() only
// encodes and submits, and returns at once; the host calls back on its thread and the result is handed
// to VoiceService's `done` (which posts it to the voice worker). The host's outcome becomes a bar
// message by the table of 11.4.
#ifndef CXXIME_SERVER_VOICE_PLUGIN_BACKEND_H_
#define CXXIME_SERVER_VOICE_PLUGIN_BACKEND_H_

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "plugin_host.h"
#include "voice_service.h"

class PluginFinalBackend : public VoiceBackend {
public:
    explicit PluginFinalBackend(cxxime::plugin::Host* host) : host_(host) {}

    // VoiceService checks the hold itself; nothing more here.
    std::optional<VoiceUi::Message> refuse(const cxxime::Config&) override { return std::nullopt; }
    void finish(const VoiceSession& session, std::vector<float> samples, VoiceDeadline deadline,
                std::function<void(VoiceOutcome)> done) override;
    void cancel(std::uint64_t generation) override;

    // The host's answer as VoiceService takes it (11.4); exposed for tests.
    static VoiceOutcome outcome_of(const cxxime::plugin::VoiceResult& result);

private:
    cxxime::plugin::Host* host_;
    std::mutex mutex_;
    struct Pending {
        cxxime::plugin::Ticket ticket = 0;  // 0 while being submitted
        bool cancelled = false;             // cancel() came while being submitted
    };
    std::map<std::uint64_t, Pending> tickets_;  // generation -> its request
};

// F3 voice, mode "stream" (design 6.2, 6.4, 7.3, 8.1): the session opens at the voice key (voice.begin once the
// plugin is ready), the recording goes out while it is made in packets of three VAD windows (96 ms), the
// plugin's text so far is read by partial() for the bar, and when recording ends the rest goes out with
// voice.end, whose answer is the text. The session's outcome may come while recording (voice.begin failed, the
// plugin was not ready in time): VoiceService then stops the recording. finish() only ends the session.
class PluginStreamBackend : public VoiceBackend {
public:
    explicit PluginStreamBackend(cxxime::plugin::Host* host) : host_(host) {}

    std::optional<VoiceUi::Message> refuse(const cxxime::Config&) override { return std::nullopt; }
    bool live(const VoiceSession&) override { return true; }
    void open(const VoiceSession& session, std::chrono::steady_clock::time_point begin_by,
              std::function<void(VoiceOutcome)> done) override;
    void audio(std::uint64_t generation, const float* samples, std::size_t count, bool speaking) override;
    std::optional<std::string> partial(std::uint64_t generation) override;
    void finish(const VoiceSession& session, std::vector<float> samples, VoiceDeadline deadline,
                std::function<void(VoiceOutcome)> done) override;
    void cancel(std::uint64_t generation) override;

    // The samples of one voice.audio packet: three windows of 512.
    static constexpr std::size_t kPacket = 3 * 512;

private:
    cxxime::plugin::Host* host_;
    std::mutex mutex_;
    struct Session {
        std::uint64_t generation = 0;
        cxxime::plugin::Ticket ticket = 0;  // 0 while being opened
        bool cancelled = false;             // cancel() came while being opened
        bool ended = false;                 // voice_stream_end was called: no more audio
        std::vector<float> pending;         // samples not yet a whole packet
        bool speaking = false;              // the detector's verdict on the last window
    };
    std::optional<Session> session_;
};

#endif  // CXXIME_SERVER_VOICE_PLUGIN_BACKEND_H_
