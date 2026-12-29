// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Voice input (docs/voice-input.md), one recording at a time for the session whose voice key
// started it:
//
//   idle --voice key--> listening --voice key / stop button / longest length--> recognizing
//        --> done (the client takes the text: VOICE_STATUS) --> idle
//
// While listening and recognizing the session's keys do not reach the input box
// (Engine::set_voice_capture). Esc, the client's VOICE_CANCEL, another session getting the focus
// or the session ending drop it. A recording without speech (the VAD heard nothing) or without
// text shows a message and ends. The model is loaded on first use and unloaded after a while
// unused; recording, loading and recognizing run on threads of their own, never on the IPC
// thread.
//
// voice.model picks the recognizer (voice_files.h). With Qwen3-ASR (qwen_asr.h) the recording so
// far is recognized again while listening, one step at a time on the worker: the next as soon as
// the last is done and 0.5 s more was recorded (about every 0.3 s for a sentence of 10 s), and the
// text goes to the bar (VoiceUi::show_partial); when recording ends the whole recording is
// recognized once more for the text that goes in.
//
// F3 (dev/skin_model_plugin_design/v4/F3_translate_voice_plugins_design.md, 8.8): three seams, so that
// the service runs without a window, a microphone or a model in tests: VoiceUi (the bar), VoiceInput
// (the microphone and its speech detector) and VoiceBackend (what turns a recording into text: the
// built-in model, or a voice plugin). A plugin chosen for voice (plugins.voice) replaces the built-in
// model, never falls back to it. Mode "final" (6.2): nothing leaves Zhiyi while recording; when it ends
// (and someone spoke) the whole recording goes in one request. Mode "stream": the recording goes out while
// it is made, the plugin's text so far shows on the bar (as Qwen3-ASR's does) and stays there, greyed, while
// the final text is awaited; Esc or nobody speaking cancels the session (voice.cancel). Either way the text
// goes in exactly as the built-in model's does (N1: a pause commits at once, a key stop gives an underlined
// composition). The session holds the plugin from the voice key on (plugin::Host::hold): a plugin that
// fails, cannot run or whose settings change stops the recording at once with a message.
//
// "Only my own voice" (issue #118, own_voice.h): with voice.own_voice, the model and a voice sample, VoiceGate mutes
// what others said once recording has ended, and whoever recognizes gets only that sound; a "stream" plugin therefore
// gets it all at the end, and Qwen3-ASR's text while speaking is still of the raw sound. When the gate cannot run, the
// raw recording is recognized as without it. It learns nothing, so it works in private boxes too.
#ifndef CXXIME_SERVER_VOICE_SERVICE_H_
#define CXXIME_SERVER_VOICE_SERVICE_H_

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/own_voice.h>
#include <cxxime/punct_types.h>

#include "plugin_host.h"
#include "voice_recorder.h"
#include "voice_ui.h"

class PopupHost;

// The microphone and its speech detector (VoiceRecorder and Silero VAD in the server).
class VoiceInput {
public:
    virtual ~VoiceInput() = default;
    // On the worker before each recording: the speech detector is there (loaded once).
    virtual bool load_detector(const cxxime::Config& config, std::string* error) = 0;
    // As VoiceRecorder::start; the listener is called from the recording's thread.
    virtual void start(int max_seconds, VoiceRecorder::Listener listener) = 0;
    virtual std::vector<float> stop(bool* heard) = 0;
    virtual std::vector<float> snapshot() = 0;
    virtual bool recording() const = 0;
    // Someone speaks in `samples` (as stop()'s heard). On the worker, while nothing is recorded.
    virtual bool heard(const std::vector<float>& samples) = 0;
};

// "Only my own voice" (issue #118). On the worker only.
class VoiceGate {
public:
    virtual ~VoiceGate() = default;
    // Before a recording: switched on, the model and the sample are there (the sample is read now).
    virtual bool prepare(const cxxime::Config& config) = 0;
    // While the user speaks: the model is loaded.
    virtual void load() = 0;
    // As OwnVoiceGate::run, with the sample and options prepare() read.
    virtual cxxime::voice::GateResult run(const std::vector<float>& samples, const std::function<bool()>& cancelled,
                                          std::vector<float>* gated) = 0;
    // From any thread: what run() works on is not wanted any more (its `cancelled` says so already); never waits.
    virtual void cancel() {}
    // As VoiceBackend::idle.
    virtual void idle(std::chrono::steady_clock::time_point now) = 0;
};

// One recording, as a backend sees it.
struct VoiceSession {
    std::uint64_t generation = 0;
    std::shared_ptr<const cxxime::Config> config;
    std::string language;  // voice.language
    bool itn = true;       // voice.itn
    std::string reason = "user";  // how recording ended: "user", "pause", "max"
    bool gated = false;           // finish() gets another sound than was recorded (VoiceGate)
    // A plugin's session: its hold and the manifest the hold handed out (never plugin.json read anew).
    cxxime::plugin::Ticket hold = 0;
    cxxime::plugin::VoiceManifest manifest;
    bool profile = true;  // the plugin's time counts for the Profile page (not in a private box)
};

// 8.5: E (recording ended), the latest the plugin may be ready by (max(P + L, E + 3 s)) and the budget
// from then (min(180 s, T + R x D)). Unused by the built-in model.
struct VoiceDeadline {
    std::chrono::steady_clock::time_point ended;
    std::chrono::steady_clock::time_point ready_by;
    std::chrono::milliseconds budget{0};
};

// How a recognition ended: a text (not tidied yet; may be empty = nothing recognized), or a message, or
// neither (cancelled: nothing shown).
struct VoiceOutcome {
    std::optional<std::string> text;
    std::optional<VoiceUi::Message> message;
    bool shortened = false;  // `text` is only the beginning
    // Issue #78: the built-in model's time for the text (its loading not included); a plugin's is timed by the
    // plugin host.
    std::optional<std::uint32_t> model_ms;
};

// What turns a recording into text.
class VoiceBackend {
public:
    virtual ~VoiceBackend() = default;
    // Before recording (the caller's thread): why it cannot start; nullopt = it can.
    virtual std::optional<VoiceUi::Message> refuse(const cxxime::Config& config) = 0;
    // On the worker once the microphone runs (the built-in model loads while the user speaks).
    virtual void start(const VoiceSession& session) {}
    // Text while speaking from step() (Qwen3-ASR's way), on the worker.
    virtual bool streams(const VoiceSession& session) { return false; }
    virtual bool step(const VoiceSession& session, const std::vector<float>& samples, std::string* text) {
        return false;
    }
    // On the worker. `done` exactly once, now (the built-in model) or later from another thread (a plugin).
    virtual void finish(const VoiceSession& session, std::vector<float> samples, VoiceDeadline deadline,
                        std::function<void(VoiceOutcome)> done) = 0;
    // The recording `generation` is not wanted any more (Esc, another session); never waits.
    virtual void cancel(std::uint64_t generation) {}
    // F3 "stream" (6.2): the recording goes to the backend while it is made. open() on the worker just before
    // the microphone starts, with `done` for the session's outcome (it may come while recording: an error
    // stops it); audio() from the recorder's thread with each window; partial() the newest text not shown yet;
    // finish() then only ends the session (its `done` is not called).
    virtual bool live(const VoiceSession& session) { return false; }
    virtual void open(const VoiceSession& session, std::chrono::steady_clock::time_point begin_by,
                      std::function<void(VoiceOutcome)> done) {}
    virtual void audio(std::uint64_t generation, const float* samples, std::size_t count, bool speaking) {}
    virtual std::optional<std::string> partial(std::uint64_t generation) { return std::nullopt; }
    // On the worker now and then while nothing is recorded: what was unused long may leave memory.
    virtual void idle(std::chrono::steady_clock::time_point now) {}
};

class VoiceService {
public:
    // What the service needs of the sessions.
    struct Sessions {
        std::function<bool(uint32_t id, bool capturing)> set_capture;
        std::function<uint64_t(uint32_t id)> capabilities;
        // What the session's punctuation types (else the text's punctuation is made ASCII).
        struct Punctuation {
            bool chinese = true;      // Chinese punctuation on
            bool full_shape = false;
            std::shared_ptr<const cxxime::PunctMapping> table;  // with the custom punctuation
            // Issue #62: English is typed; `table` is then English's for voice (voice_english_punctuation).
            bool english = false;
        };
        std::function<Punctuation(uint32_t id)> punctuation;
        // F3 (10.2 rule 5): a voice plugin may hear session `id`: its box is an ordinary one, or the user allowed
        // the others too (plugins_allowed). Missing = never (a voice plugin is then refused with kPluginPrivate).
        std::function<bool(uint32_t id)> external_allowed;
        // Its box is known and not private. Missing = it is.
        std::function<bool(uint32_t id)> ordinary_box;
    };

    // The server's: the bar, a popup of `popups`, the microphone and the built-in model (voice_builtin.cc).
    explicit VoiceService(PopupHost& popups);
    // Tests: any of them (only the gate may be null: there is none).
    VoiceService(std::unique_ptr<VoiceUi> ui, std::unique_ptr<VoiceInput> input,
                 std::unique_ptr<VoiceBackend> builtin, std::unique_ptr<VoiceGate> gate = nullptr);
    ~VoiceService();

    void start(Sessions sessions, const std::shared_ptr<const cxxime::Config>& config);
    void stop();
    void update_config(const std::shared_ptr<const cxxime::Config>& config);
    // F3: the host of the user's plugins (before start; it must outlive the service or be stopped first,
    // ServerApp::finalize). Null: a plugin chosen for voice is "not ready".
    void set_plugin_host(cxxime::plugin::Host* host);

    // The voice key of session `id`: starts recording, or ends it.
    void toggle(uint32_t id);
    // The end of a long press of the voice key: session `id`'s recording ends and is recognized.
    void finish(uint32_t id);
    // Esc while recording, or the client's VOICE_CANCEL.
    void cancel(uint32_t id);
    void focus_in(uint32_t id);   // another session's recording is dropped
    void focus_out(uint32_t id);  // this session's is
    void session_ended(uint32_t id);

    // kVoice* (ipc_protocol.h) for session `id`.
    uint32_t state(uint32_t id);
    // Who recognized a text (issue #78): a plugin (its id and name) or the built-in model (id: voice.model).
    struct Recognizer {
        bool plugin = false;
        std::string id;
        std::string name;
        std::optional<std::uint32_t> model_ms;  // VoiceOutcome::model_ms
    };
    // VOICE_STATUS: as state(), and when done the text, once (the session's keys are then free), and who
    // recognized it when `recognizer` is given. text_in_box (kVoiceStatusTextInBox, issue #117): the client
    // shows the text while speaking in the input box: it is given here, and the bar does not show it. More text than the
    // client can take (room_for) is cut; the bar then shows how the text while speaking goes on.
    uint32_t take_status(uint32_t id, std::string* text, Recognizer* recognizer = nullptr, bool text_in_box = false);

private:
    enum class Phase { kIdle, kListening, kRecognizing, kDone };

    // What drop_locked took from the session; let go of outside mutex_ (the plugin host has its own lock).
    struct Dropped {
        uint32_t owner = 0;
        cxxime::plugin::Ticket hold = 0;
        std::uint64_t generation = 0;  // the recording dropped (its backend's request is abandoned)
        VoiceBackend* backend = nullptr;
    };

    void post(std::function<void()> task);
    void run();
    // Drops the recording of the owner and frees its keys (mutex_ held); what to let go of afterwards.
    Dropped drop_locked();
    // The recording `generation` ends and nothing is shown any more.
    void end_silently(uint64_t generation);
    // Outside mutex_: the hold released, the backend's request abandoned, the microphone stopped.
    void let_go(const Dropped& dropped);
    // Recording of session `id` ends and is recognized (mutex_ held); false when it is not
    // recording. `reason`: "user", "pause" or "max" (sent to a voice plugin).
    bool finish_locked(uint32_t id, const char* reason);
    // A pause of voice.auto_stop_ms ended recording `generation`: recognized, and the text goes
    // in at once.
    void finish_after_pause(uint64_t generation);
    void begin_recording(uint64_t generation);
    void finish_recording(uint64_t generation);
    // Issue #118: the recording without what others said. False when the session has ended (the user's voice was not
    // in it, or it was cancelled). *gated: `samples` was changed.
    bool keep_own_voice(uint64_t generation, std::vector<float>* samples, bool* gated);
    void recording_failed(uint64_t generation, VoiceRecorder::Error error);
    // The text while speaking, on the worker (a backend that streams).
    void stream_step(uint64_t generation);
    // On the worker: what the backend's recognition of `generation` ended with (a "stream" session may end
    // while recording: then only with a message or nothing).
    void complete(uint64_t generation, VoiceOutcome outcome);
    // Ends the session `generation` with `message` (on the worker).
    void end_with(uint64_t generation, VoiceUi::Message message);
    // On the worker, every 200 ms of a plugin's session (100 ms for "stream"): its hold, the seconds waited,
    // the backstop, and a "stream" plugin's text while speaking.
    void watch_plugin();
    void show_plugin_partial(uint64_t generation);
    // That the plugin recognizes, and shown_seconds_ (mutex_ held).
    void show_plugin_wait_locked();
    // The client of the owner shows the text while speaking, or no longer does: the bar's text goes or
    // comes back (mutex_ held).
    void set_text_in_box_locked(bool text_in_box);
    // The longest text the client of session `id` takes, in bytes: an older DLL still loaded in a running program takes
    // less (kClientCapabilityLongVoiceText).
    std::size_t room_for(uint32_t id) const;
    std::string tidy(std::string text, uint32_t owner);
    // For a message about a plugin that does not work: what is wrong with it; "" else. Not with mutex_ held.
    std::wstring trouble_of(VoiceUi::Message message);
    VoiceSession session_locked() const;

    Sessions sessions_;
    std::unique_ptr<VoiceUi> ui_;
    std::unique_ptr<VoiceInput> input_;
    std::unique_ptr<VoiceBackend> builtin_;
    std::unique_ptr<VoiceGate> gate_;
    std::unique_ptr<VoiceBackend> plugin_backend_;
    std::unique_ptr<VoiceBackend> stream_backend_;  // F3 "stream" plugins
    cxxime::plugin::Host* host_ = nullptr;

    std::mutex mutex_;
    Phase phase_ = Phase::kIdle;
    uint32_t owner_ = 0;
    uint64_t generation_ = 0;
    std::string text_;
    std::optional<std::uint32_t> model_ms_;  // text_'s (VoiceOutcome::model_ms)
    std::string live_text_;     // the text so far while speaking
    bool text_in_box_ = false;  // the client shows live_text_ (else the bar does)
    bool commit_ = false;  // the text goes in at once (ended by a pause)
    std::string reason_ = "user";  // how recording ended ("user", "pause", "max")
    std::chrono::steady_clock::time_point done_at_{};
    std::shared_ptr<const cxxime::Config> config_;
    // The session's backend (built-in or plugin) and, for a plugin, its hold and manifest.
    VoiceBackend* backend_ = nullptr;
    cxxime::plugin::Ticket hold_ = 0;
    cxxime::plugin::VoiceManifest manifest_;
    bool ordinary_box_ = true;  // when the voice key was pressed
    std::chrono::steady_clock::time_point pressed_{};    // P
    std::chrono::steady_clock::time_point sent_at_{};    // the plugin's recognition was asked for
    std::chrono::steady_clock::time_point give_up_at_ = std::chrono::steady_clock::time_point::max();  // backstop (8.5)
    int shown_seconds_ = -1;
    bool live_ = false;           // F3 "stream": the backend gets the recording while it is made
    bool partial_shown_ = false;  // a text of the plugin's is on the bar (kept while recognizing)

    // The worker's own.
    std::thread worker_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> tasks_;
    bool stopping_ = false;
    uint64_t recorded_ = 0;  // the generation the microphone was started for last
    bool gating_ = false;  // this recording goes through gate_
    // The text while speaking: a step is queued or running (set by the recorder's thread).
    std::atomic<bool> step_pending_{false};
};

#endif  // CXXIME_SERVER_VOICE_SERVICE_H_
