// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "voice_service.h"

#include <windows.h>

#include <algorithm>
#include <optional>
#include <utility>

#include <cxxime/ipc_protocol.h>
#include <cxxime/logging.h>
#include <cxxime/model_provider.h>
#include <cxxime/punctuation.h>
#include <cxxime/voice_recognizer.h>

#include "plugin_trouble.h"
#include "voice_plugin_backend.h"

namespace plugin = cxxime::plugin;
using Clock = std::chrono::steady_clock;
using Message = VoiceUi::Message;

namespace {

// The text waits this long for its client; then the session's keys are freed anyway.
constexpr auto kDoneTimeout = std::chrono::seconds(5);
// F3 (8.5, 9.2): how often a plugin's hold is looked at while its session runs...
constexpr auto kWatchEvery = std::chrono::milliseconds(200);
// ... and with a "stream" plugin, also its text while speaking (8.6: at most every 100 ms on the bar).
constexpr auto kPartialEvery = std::chrono::milliseconds(100);
// F3 (8.5): a plugin may be ready this long after recording ended at the latest...
constexpr auto kReadyAfterEnd = std::chrono::seconds(3);
// ... its answer may take at most this long from then...
constexpr auto kMaxBudget = std::chrono::seconds(180);
// ... and VoiceService gives up on its own this long after the host's latest deadline (a backstop).
constexpr auto kBackstop = std::chrono::seconds(5);

Message message_for(VoiceRecorder::Error error) {
    switch (error) {
    case VoiceRecorder::Error::kNoDevice:
        return Message::kNoMicrophone;
    case VoiceRecorder::Error::kDenied:
        return Message::kMicrophoneDenied;
    default:
        return Message::kMicrophoneFailed;
    }
}

// A broken hold (9.2) as the bar says it; nullopt = nothing shown (the server is closing).
std::optional<Message> message_for(plugin::Cause cause) {
    switch (cause) {
    case plugin::Cause::kProcessFailed:
        return Message::kPluginFailed;
    case plugin::Cause::kSettingsChanged:
        return Message::kPluginSettingsChanged;
    case plugin::Cause::kHostStopped:
        return std::nullopt;
    default:
        return Message::kPluginNotReady;
    }
}

std::wstring wide(const std::string& text) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>((std::max)(0, length)), L'\0');
    if (length > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

// Full-width punctuation the model writes, as typed in English punctuation mode.
const std::pair<const char*, const char*> kAsciiPunctuation[] = {
    {"\xEF\xBC\x8C", ", "},  // ，
    {"\xE3\x80\x82", ". "},  // 。
    {"\xEF\xBC\x9F", "? "},  // ？
    {"\xEF\xBC\x81", "! "},  // ！
    {"\xEF\xBC\x9A", ": "},  // ：
    {"\xEF\xBC\x9B", "; "},  // ；
    {"\xE3\x80\x81", ", "},  // 、
};

}  // namespace

VoiceService::VoiceService(std::unique_ptr<VoiceUi> ui, std::unique_ptr<VoiceInput> input,
                           std::unique_ptr<VoiceBackend> builtin, std::unique_ptr<VoiceGate> gate)
    : ui_(std::move(ui)), input_(std::move(input)), builtin_(std::move(builtin)), gate_(std::move(gate)) {}

VoiceService::~VoiceService() { stop(); }

void VoiceService::set_plugin_host(plugin::Host* host) {
    host_ = host;
    plugin_backend_ = host ? std::make_unique<PluginFinalBackend>(host) : nullptr;
    stream_backend_ = host ? std::make_unique<PluginStreamBackend>(host) : nullptr;
}

void VoiceService::start(Sessions sessions, const std::shared_ptr<const cxxime::Config>& config) {
    sessions_ = std::move(sessions);
    update_config(config);
    // Only ever ends a recording: the bar may be a moment behind, and another one must not begin then.
    ui_->start([this](uint32_t session, cxxime::PopupHit hit) {
        if (hit.target == cxxime::PopupTarget::kStop) finish(session);
    });
    stopping_ = false;
    worker_ = std::thread(&VoiceService::run, this);
}

void VoiceService::stop() {
    Dropped dropped;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!worker_.joinable()) return;
        dropped = drop_locked();
        stopping_ = true;
    }
    // The hold and the plugin's request (the host may be stopped already: then these do nothing).
    if (dropped.hold && host_) host_->release(dropped.hold);
    if (dropped.backend) dropped.backend->cancel(dropped.generation);
    wake_.notify_all();
    worker_.join();
    ui_->stop();
}

void VoiceService::update_config(const std::shared_ptr<const cxxime::Config>& config) {
    if (!config) return;
    ui_->update_config(config);
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = config;
}

void VoiceService::post(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_.push_back(std::move(task));
    }
    wake_.notify_all();
}

void VoiceService::run() {
    for (;;) {
        std::function<void()> task;
        Dropped expired;
        bool idle = false;
        bool watch = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            // A plugin's session is looked at every 200 ms (its hold, the seconds waited).
            const auto every = !hold_ ? std::chrono::milliseconds(1000)
                               : live_ ? std::chrono::duration_cast<std::chrono::milliseconds>(kPartialEvery)
                                       : std::chrono::duration_cast<std::chrono::milliseconds>(kWatchEvery);
            wake_.wait_for(lock, every, [&] { return stopping_ || !tasks_.empty(); });
            if (stopping_) break;
            if (!tasks_.empty()) {
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
            const auto now = Clock::now();
            if (phase_ == Phase::kDone && now - done_at_ > kDoneTimeout) {
                CXXIME_LOG(L"%s", L"voice: the client did not take the text");
                expired = drop_locked();
            }
            idle = phase_ == Phase::kIdle;
            watch = hold_ != 0 && (phase_ == Phase::kListening || phase_ == Phase::kRecognizing);
        }
        if (expired.owner || expired.hold) let_go(expired);
        if (idle) {
            builtin_->idle(Clock::now());
            if (gate_) gate_->idle(Clock::now());
        }
        if (watch) watch_plugin();
        if (task) task();
    }
    bool heard = false;
    input_->stop(&heard);
}

VoiceService::Dropped VoiceService::drop_locked() {
    Dropped dropped;
    dropped.owner = owner_;
    dropped.hold = hold_;
    dropped.generation = generation_;
    dropped.backend = phase_ == Phase::kIdle ? nullptr : backend_;
    if (owner_ && sessions_.set_capture) sessions_.set_capture(owner_, false);
    phase_ = Phase::kIdle;
    owner_ = 0;
    text_.clear();
    live_text_.clear();
    text_in_box_ = false;
    model_ms_.reset();
    commit_ = false;
    hold_ = 0;
    backend_ = nullptr;
    sent_at_ = {};
    give_up_at_ = Clock::time_point::max();
    shown_seconds_ = -1;
    live_ = false;
    partial_shown_ = false;
    ++generation_;
    if (gate_) gate_->cancel();
    return dropped;
}

void VoiceService::let_go(const Dropped& dropped) {
    // The plugin's request first (abandoned, never waited for), then its hold.
    if (dropped.backend) dropped.backend->cancel(dropped.generation);
    if (dropped.hold && host_) host_->release(dropped.hold);
    // Its recording (if any) ends on the worker; a new one may have begun by then.
    post([this, generation = dropped.generation] {
        bool heard = false;
        if (recorded_ == generation && input_->recording()) input_->stop(&heard);
    });
}

bool VoiceService::finish_locked(uint32_t id, const char* reason) {
    if (owner_ != id || phase_ != Phase::kListening) return false;
    phase_ = Phase::kRecognizing;
    reason_ = reason;
    const uint64_t generation = generation_;
    if (hold_) {
        shown_seconds_ = 0;
        show_plugin_wait_locked();
    } else {
        ui_->show_recognizing({}, -1);
    }
    tasks_.push_back([this, generation] { finish_recording(generation); });
    wake_.notify_all();
    return true;
}

void VoiceService::finish(uint32_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    finish_locked(id, "user");
}

void VoiceService::finish_after_pause(uint64_t generation) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (generation != generation_ || phase_ != Phase::kListening) return;
    // N1: ended by a pause, the text goes in at once (whoever recognizes it).
    if (finish_locked(owner_, "pause")) commit_ = true;
}

void VoiceService::toggle(uint32_t id) {
    std::shared_ptr<const cxxime::Config> config;
    Dropped dropped;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (finish_locked(id, "user")) return;
        if (owner_ == id && phase_ == Phase::kRecognizing) return;
        if (phase_ != Phase::kIdle) {
            dropped = drop_locked();
            ui_->hide();
        }
        config = config_;
    }
    if (dropped.owner || dropped.hold) let_go(dropped);
    // Can it start?
    std::optional<Message> refused;
    const bool by_plugin = config && cxxime::voice_plugin_chosen(*config);
    plugin::Ticket hold = 0;
    plugin::VoiceManifest manifest;
    if (!config || !config->voice_enable) {
        refused = Message::kDisabled;
    } else if (!sessions_.capabilities ||
               (sessions_.capabilities(id) & cxxime::kClientCapabilityVoiceInput) == 0) {
        refused = Message::kRestartProgram;
    } else if (by_plugin) {
        // 10.2 rule 5: a voice plugin hears a password box, or a box not known yet, only when the user allowed it. A
        // plugin chosen for voice replaces the built-in model: never falls back to it.
        if (!sessions_.external_allowed || !sessions_.external_allowed(id)) {
            refused = Message::kPluginPrivate;
        } else if (!host_ || !plugin_backend_ || !stream_backend_ || !(hold = host_->hold(&manifest))) {
            refused = Message::kPluginNotReady;
        } else if (!plugin::voice_language_for(manifest.options, config->voice_language)) {
            refused = Message::kPluginLanguage;  // neither the language set nor "auto" is listed
        }
    } else {
        refused = builtin_->refuse(*config);
    }
    if (refused) {
        if (hold) host_->release(hold);
        const std::wstring trouble = trouble_of(*refused);
        std::lock_guard<std::mutex> lock(mutex_);
        if (phase_ == Phase::kIdle) ui_->show_message(id, *refused, trouble);
        return;
    }
    const bool ordinary_box = !sessions_.ordinary_box || sessions_.ordinary_box(id);
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!sessions_.set_capture || !sessions_.set_capture(id, true)) {
            lock.unlock();
            if (hold) host_->release(hold);
            return;
        }
        phase_ = Phase::kListening;
        owner_ = id;
        text_.clear();
        live_text_.clear();
        text_in_box_ = false;
        commit_ = false;
        reason_ = "user";
        // D12: the manifest's mode, strictly.
        live_ = by_plugin && manifest.options.mode == plugin::VoiceMode::kStream;
        partial_shown_ = false;
        backend_ = !by_plugin ? builtin_.get() : live_ ? stream_backend_.get() : plugin_backend_.get();
        hold_ = hold;
        manifest_ = by_plugin ? manifest : plugin::VoiceManifest{};
        ordinary_box_ = ordinary_box;
        pressed_ = Clock::now();
        give_up_at_ = Clock::time_point::max();
        shown_seconds_ = -1;
        const uint64_t generation = ++generation_;
        ui_->show_listening(id, by_plugin ? wide(manifest.name) : std::wstring());
        tasks_.push_back([this, generation] { begin_recording(generation); });
    }
    wake_.notify_all();
}

void VoiceService::cancel(uint32_t id) {
    Dropped dropped;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!id || owner_ != id || phase_ == Phase::kIdle) return;
        dropped = drop_locked();
        ui_->hide();
    }
    let_go(dropped);
}

void VoiceService::focus_in(uint32_t id) {
    uint32_t owner = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        owner = owner_;
    }
    if (owner && owner != id) cancel(owner);
}

void VoiceService::focus_out(uint32_t id) { cancel(id); }

void VoiceService::session_ended(uint32_t id) { cancel(id); }

uint32_t VoiceService::state(uint32_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (owner_ != id) return cxxime::kVoiceIdle;
    switch (phase_) {
    case Phase::kListening:
        return cxxime::kVoiceListening;
    case Phase::kRecognizing:
        return cxxime::kVoiceRecognizing;
    case Phase::kDone:
        return cxxime::kVoiceDone;
    default:
        return cxxime::kVoiceIdle;
    }
}

void VoiceService::set_text_in_box_locked(bool text_in_box) {
    if (text_in_box_ == text_in_box) return;
    text_in_box_ = text_in_box;
    if (phase_ != Phase::kListening || live_text_.empty()) return;
    ui_->show_partial(text_in_box ? std::wstring() : wide(live_text_));
    partial_shown_ = live_ && !text_in_box;
}

std::size_t VoiceService::room_for(uint32_t id) const {
    const uint64_t client = sessions_.capabilities ? sessions_.capabilities(id) : 0;
    return (client & cxxime::kClientCapabilityLongVoiceText) != 0 ? cxxime::kMaxVoiceTextBytes : cxxime::kVoiceTextCapacity - 1;
}

uint32_t VoiceService::take_status(uint32_t id, std::string* text, Recognizer* recognizer, bool text_in_box) {
    text->clear();
    const std::size_t room = room_for(id);
    Dropped done;
    bool commit = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (owner_ != id || phase_ != Phase::kDone) {
            if (owner_ == id) {
                set_text_in_box_locked(text_in_box && live_text_.size() <= room);
                if (text_in_box) *text = live_text_.substr(0, cxxime::whole_characters(live_text_, room));
            }
            return owner_ != id                      ? cxxime::kVoiceIdle
                   : phase_ == Phase::kListening     ? cxxime::kVoiceListening
                   : phase_ == Phase::kRecognizing   ? cxxime::kVoiceRecognizing
                                                     : cxxime::kVoiceIdle;
        }
        *text = std::move(text_);
        commit = commit_;
        if (recognizer) {
            recognizer->plugin = !manifest_.plugin_id.empty();
            recognizer->id = recognizer->plugin ? manifest_.plugin_id : config_ ? config_->voice_model : std::string();
            recognizer->name = recognizer->plugin ? manifest_.name : std::string();
            recognizer->model_ms = model_ms_;
        }
        done = drop_locked();
    }
    if (done.hold && host_) host_->release(done.hold);
    if (commit && sessions_.capabilities &&
        (sessions_.capabilities(id) & cxxime::kClientCapabilityVoiceKey) != 0) {
        return cxxime::kVoiceDoneCommit;
    }
    return cxxime::kVoiceDone;
}

VoiceSession VoiceService::session_locked() const {
    VoiceSession session;
    session.generation = generation_;
    session.config = config_;
    if (config_) {
        session.language = config_->voice_language;
        session.itn = config_->voice_itn;
        // A plugin is asked for a language its manifest lists (toggle() refused the others before recording).
        if (hold_) session.language = plugin::voice_language_for(manifest_.options, session.language).value_or("auto");
    }
    session.reason = reason_;
    session.hold = hold_;
    session.manifest = manifest_;
    session.profile = ordinary_box_;
    return session;
}

void VoiceService::begin_recording(uint64_t generation) {
    int max_seconds = 60;
    int auto_stop_ms = 0;
    VoiceSession session;
    VoiceBackend* backend = nullptr;
    Clock::time_point begin_by;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_ || phase_ != Phase::kListening) return;
        if (config_) {
            max_seconds = config_->voice_max_seconds;
            // Only pressed to start and to stop: held, the key's release ends it.
            if (config_->voice_key_mode != "hold") auto_stop_ms = config_->voice_auto_stop_ms;
        }
        // 8.5: the smaller of the user's limit and the plugin's.
        if (hold_) max_seconds = (std::min)(max_seconds, manifest_.options.max_seconds);
        session = session_locked();
        backend = backend_;
        begin_by = pressed_ + std::chrono::milliseconds(manifest_.options.load_timeout_ms);
    }
    std::string error;
    if (!session.config || !input_->load_detector(*session.config, &error)) {
        CXXIME_LOG(L"voice: speech detector failed: %S", error.c_str());
        recording_failed(generation, VoiceRecorder::Error::kFailed);
        return;
    }
    gating_ = gate_ && gate_->prepare(*session.config);
    VoiceRecorder::Listener listener;
    const bool streaming = backend->streams(session);
    step_pending_ = false;
    // voice.auto_stop_ms without speech ends it (before any speech, at least kQuietBeforeSpeech:
    // time to begin).
    static constexpr std::chrono::milliseconds kQuietBeforeSpeech{5000};
    // The bar counts the last seconds before the limit (issue #122).
    static constexpr int kTimeLeftFrom = 10;
    // The text while speaking: a step once someone has spoken, the next as soon as the last is
    // done and kStepWindows more windows (0.5 s) were recorded.
    static constexpr int kStepWindows = cxxime::voice::kSampleRate / 2 / static_cast<int>(cxxime::voice::kVadWindow);
    listener.level = [this, generation, auto_stop_ms, streaming, max_seconds, started = Clock::now(),
                      last_speech = Clock::time_point{}, ended = false, windows = 0, stepped = 0, shown_left = kTimeLeftFrom + 1,
                      spoke = false](float level, bool speaking) mutable {
        ui_->add_level(level, speaking);
        spoke = spoke || speaking;
        ++windows;
        const int recorded = static_cast<int>(static_cast<int64_t>(windows) * cxxime::voice::kVadWindow / cxxime::voice::kSampleRate);
        if (max_seconds - recorded < shown_left && max_seconds > recorded) {
            shown_left = max_seconds - recorded;
            ui_->show_time_left(shown_left);
        }
        if (streaming && spoke && windows - stepped >= kStepWindows && !step_pending_.exchange(true)) {
            stepped = windows;
            post([this, generation] { stream_step(generation); });
        }
        if (auto_stop_ms <= 0 || ended) return;
        const auto now = Clock::now();
        if (speaking) last_speech = now;
        const bool heard = last_speech != Clock::time_point{};
        const auto quiet = (std::max)(std::chrono::milliseconds(auto_stop_ms),
                                      heard ? std::chrono::milliseconds(0) : kQuietBeforeSpeech);
        if (now - (heard ? last_speech : started) < quiet) return;
        ended = true;
        finish_after_pause(generation);
    };
    listener.error = [this, generation](VoiceRecorder::Error e) {
        post([this, generation, e] { recording_failed(generation, e); });
    };
    listener.limit = [this, generation] {
        // As the voice key: what was recorded is recognized.
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation == generation_ && phase_ == Phase::kListening) finish_locked(owner_, "max");
    };
    if (backend->live(session)) {
        // F3 "stream": the session opens now (voice.begin once the plugin is ready, by P + L) and every
        // window goes to it; an outcome while recording (an error) ends the recording.
        backend->open(session, begin_by, [this, generation](VoiceOutcome outcome) {
            post([this, generation, outcome = std::move(outcome)]() mutable { complete(generation, std::move(outcome)); });
        });
        // Issue #118: with the gate it only gets what the gate leaves, once recording has ended.
        if (!gating_) {
            listener.audio = [backend, generation](const float* samples, std::size_t count, bool speaking) {
                backend->audio(generation, samples, count, speaking);
            };
        }
    }
    recorded_ = generation;
    input_->start(max_seconds, std::move(listener));
    // The built-in model loads while the user speaks (the first time takes about a second).
    backend->start(session);
    if (gating_) gate_->load();
}

void VoiceService::stream_step(uint64_t generation) {
    uint32_t owner = 0;
    VoiceSession session;
    VoiceBackend* backend = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_ || phase_ != Phase::kListening || !backend_) {
            step_pending_ = false;
            return;
        }
        owner = owner_;
        session = session_locked();
        backend = backend_;
    }
    std::string text;
    const bool ok = backend->step(session, input_->snapshot(), &text);
    step_pending_ = false;
    if (!ok) return;
    text = tidy(std::move(text), owner);
    std::lock_guard<std::mutex> lock(mutex_);
    if (generation != generation_ || phase_ != Phase::kListening) return;
    live_text_ = std::move(text);
    if (!text_in_box_) ui_->show_partial(wide(live_text_));
}

void VoiceService::recording_failed(uint64_t generation, VoiceRecorder::Error error) {
    Dropped dropped;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_) return;
        const uint32_t owner = owner_;
        dropped = drop_locked();
        ui_->show_message(owner, message_for(error), {});
    }
    bool heard = false;
    input_->stop(&heard);
    let_go(dropped);
}

void VoiceService::end_with(uint64_t generation, Message message) {
    const std::wstring trouble = trouble_of(message);
    Dropped dropped;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_) return;
        const uint32_t owner = owner_;
        dropped = drop_locked();
        ui_->show_message(owner, message, trouble);
    }
    let_go(dropped);
}

void VoiceService::end_silently(uint64_t generation) {
    Dropped dropped;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_) return;
        dropped = drop_locked();
        ui_->hide();
    }
    let_go(dropped);
}

std::wstring VoiceService::trouble_of(Message message) {
    std::shared_ptr<const cxxime::Config> config;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        config = config_;
    }
    const bool broken = message == Message::kPluginNotReady || message == Message::kPluginFailed || message == Message::kPluginTimeout;
    return broken && config ? wide(plugin::trouble_text(host_, plugin::Capability::kVoice, *config)) : std::wstring();
}

bool VoiceService::keep_own_voice(uint64_t generation, std::vector<float>* samples, bool* gated) {
    using cxxime::voice::GateResult;
    const auto cancelled = [this, generation] {
        std::lock_guard<std::mutex> lock(mutex_);
        return stopping_ || generation != generation_;
    };
    std::vector<float> own;
    const GateResult result = gate_->run(*samples, cancelled, &own);
    if (result == GateResult::kCancelled) return false;
    // Muted sound still makes a model write a word or two, so whether anyone speaks is asked again.
    if (result == GateResult::kNotFound || (result == GateResult::kOk && !input_->heard(own))) {
        end_with(generation, Message::kOwnVoiceNotFound);
        return false;
    }
    *gated = result == GateResult::kOk;
    if (*gated) *samples = std::move(own);
    return true;
}

void VoiceService::finish_recording(uint64_t generation) {
    bool heard = false;
    std::vector<float> samples = input_->stop(&heard);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_ || phase_ != Phase::kRecognizing || !backend_) return;
    }
    // Nobody spoke, or it ended before the microphone was started: nothing is recognized, and nothing leaves Zhiyi.
    if (!heard || samples.empty()) {
        end_with(generation, Message::kNoSpeech);
        return;
    }
    bool gated = false;
    if (gating_ && !keep_own_voice(generation, &samples, &gated)) return;
    // The gate's time is not the plugin's.
    const auto ended = Clock::now();
    VoiceSession session;
    VoiceBackend* backend = nullptr;
    VoiceDeadline deadline;
    deadline.ended = ended;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_ || phase_ != Phase::kRecognizing || !backend_) return;
        session = session_locked();
        session.gated = gated;
        backend = backend_;
        if (hold_) {
            // 8.5: ready by max(P + L, E + 3 s) (waiting for it is not part of the budget); the budget
            // min(180 s, T + R x D) from when it is sent.
            const plugin::VoiceOptions& options = manifest_.options;
            deadline.ready_by = (std::max)(pressed_ + std::chrono::milliseconds(options.load_timeout_ms),
                                           ended + std::chrono::duration_cast<Clock::duration>(kReadyAfterEnd));
            const double seconds = samples.size() / static_cast<double>(cxxime::voice::kSampleRate);
            // A "stream" plugin's rtf is for what is left at the end; with the gate it gets everything only now.
            const double rtf = gating_ && live_ ? (std::max)(options.rtf, 1.0) : options.rtf;
            const auto budget = std::chrono::milliseconds(options.timeout_ms) +
                                std::chrono::milliseconds(static_cast<long long>(rtf * seconds * 1000.0));
            deadline.budget = (std::min)(std::chrono::duration_cast<std::chrono::milliseconds>(kMaxBudget), budget);
            // Its backstop: the worst case without knowing when it was ready (the host's deadline comes first).
            give_up_at_ = deadline.ready_by + deadline.budget + kBackstop;
            sent_at_ = ended;
        }
    }
    // What a "stream" plugin did not get while recording.
    if (gating_ && backend->live(session)) {
        for (std::size_t at = 0; at < samples.size(); at += cxxime::voice::kVadWindow) {
            backend->audio(generation, samples.data() + at,
                           (std::min)(samples.size() - at, static_cast<std::size_t>(cxxime::voice::kVadWindow)), true);
        }
    }
    // Returns at once with a plugin (the host calls back); the built-in model recognizes now.
    backend->finish(session, std::move(samples), deadline, [this, generation](VoiceOutcome outcome) {
        post([this, generation, outcome = std::move(outcome)]() mutable { complete(generation, std::move(outcome)); });
    });
}

void VoiceService::complete(uint64_t generation, VoiceOutcome outcome) {
    uint32_t owner = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_) return;
        // A "stream" session may end while recording (voice.begin failed, not ready in time): the recording
        // stops with the message. A text only ever comes after recording ended.
        const bool while_listening = phase_ == Phase::kListening && live_ && !outcome.text;
        if (phase_ != Phase::kRecognizing && !while_listening) return;
        owner = owner_;
    }
    if (outcome.message) {
        end_with(generation, *outcome.message);
        return;
    }
    if (!outcome.text) {  // cancelled, or the server is closing
        end_silently(generation);
        return;
    }
    std::string text = tidy(std::move(*outcome.text), owner);
    if (const std::size_t fits = cxxime::whole_characters(text, room_for(owner)); fits < text.size()) {
        text.resize(fits);
        outcome.shortened = true;
    }
    if (text.empty()) {
        end_with(generation, Message::kNoText);
        return;
    }
    plugin::Ticket hold = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_) return;
        // N1: only the text and the phase; commit_ was decided when recording ended.
        phase_ = Phase::kDone;
        text_ = std::move(text);
        model_ms_ = outcome.model_ms;
        done_at_ = Clock::now();
        // The plugin is not needed any more.
        hold = hold_;
        hold_ = 0;
        give_up_at_ = Clock::time_point::max();
        if (outcome.shortened) {
            ui_->show_message(owner, Message::kShortened, {});
        } else {
            ui_->hide();
        }
    }
    if (hold && host_) host_->release(hold);
}

void VoiceService::watch_plugin() {
    uint64_t generation = 0;
    plugin::Ticket hold = 0;
    Phase phase = Phase::kIdle;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        generation = generation_;
        hold = hold_;
        phase = phase_;
    }
    if (!hold || !host_) return;
    const auto now = Clock::now();
    if (phase == Phase::kListening) {
        // 8.5: a plugin that failed, cannot run or whose settings changed stops the recording at once.
        const plugin::HoldStatus status = host_->hold_state(hold);
        if (status.state != plugin::HoldState::kBroken) {
            show_plugin_partial(generation);
            return;
        }
        CXXIME_LOG(L"voice: the voice plugin's hold broke (cause %d)", static_cast<int>(status.cause));
        const std::optional<Message> message = message_for(status.cause);
        if (message) {
            end_with(generation, *message);
        } else {
            end_silently(generation);
        }
        return;
    }
    if (phase != Phase::kRecognizing) return;
    // The seconds waited, once a second; the backstop past the host's latest deadline.
    bool give_up = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_ || phase_ != Phase::kRecognizing) return;
        give_up = now >= give_up_at_;
        const int waited = sent_at_ == Clock::time_point{} ? 0
                               : static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - sent_at_).count());
        if (!give_up && waited != shown_seconds_) {
            shown_seconds_ = waited;
            show_plugin_wait_locked();
        }
    }
    if (give_up) {
        CXXIME_LOG(L"%s", L"voice: no result from the voice plugin past its deadline");
        end_with(generation, Message::kPluginTimeout);
    }
}

void VoiceService::show_plugin_wait_locked() {
    if (live_ && partial_shown_) {
        ui_->show_recognizing_keeping_text(wide(manifest_.name), shown_seconds_);  // 8.1: the last text stays
    } else {
        ui_->show_recognizing(wide(manifest_.name), shown_seconds_);
    }
}

void VoiceService::show_plugin_partial(uint64_t generation) {
    VoiceBackend* backend = nullptr;
    uint32_t owner = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_ || phase_ != Phase::kListening || !live_ || !backend_) return;
        backend = backend_;
        owner = owner_;
    }
    // 7.3: a snapshot of the whole sentence so far; it replaces what the bar showed.
    std::optional<std::string> text = backend->partial(generation);
    if (!text) return;
    std::string so_far = tidy(std::move(*text), owner);
    std::lock_guard<std::mutex> lock(mutex_);
    if (generation != generation_ || phase_ != Phase::kListening) return;
    live_text_ = std::move(so_far);
    if (text_in_box_) return;  // the plugin's name stays on the bar
    if (live_text_.empty() && !partial_shown_) return;  // the plugin's name stays until it says something
    partial_shown_ = !live_text_.empty();
    ui_->show_partial(wide(live_text_));
}

std::string VoiceService::tidy(std::string text, uint32_t owner) {
    const Sessions::Punctuation punctuation =
        sessions_.punctuation ? sessions_.punctuation(owner) : Sessions::Punctuation{};
    if ((punctuation.chinese || punctuation.english) && punctuation.table) {
        // Each mark as its key types it, Settings' custom punctuation included (issue #43); in
        // English by English's table (issue #62).
        text = cxxime::voice_punctuation(text, *punctuation.table, punctuation.full_shape);
    } else if (!punctuation.chinese || punctuation.english) {
        for (const auto& [full, ascii] : kAsciiPunctuation) {
            for (std::size_t at = text.find(full); at != std::string::npos; at = text.find(full, at)) {
                text.replace(at, std::char_traits<char>::length(full), ascii);
            }
        }
        // No double spaces, none at the end.
        for (std::size_t at = text.find("  "); at != std::string::npos; at = text.find("  ", at)) {
            text.erase(at, 1);
        }
        while (!text.empty() && text.back() == ' ') text.pop_back();
    }
    return text;
}
