// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Runs the user's model plugins (plugin_manifest.h) and talks to them: JSON-RPC 2.0, one JSON
// object a line over stdin/stdout. One process per plugin, started on first use, stopped after a
// while without requests, restarted after a crash and given up after several. It runs only a
// plugin that is enabled, chosen for a capability and consented to.
//
// Nothing here waits for a plugin on the caller's thread: a request is queued and its callback
// gets the answer on the host's own thread, however long the plugin takes (only a hung one is
// ended). Per capability one request is with the plugin and at most one waits, the latest. An answer
// that is not valid UTF-8 fails at once and the request is sent again, at most twice.
//
// F3 (dev/skin_model_plugin_design/v4/F3_translate_voice_plugins_design.md): a translate request has an
// absolute deadline from when it is sent and may be abandoned; one that was written is then cancelled
// ("cancel" notification) and kept as a "zombie" until the plugin answers it (it must, -32800 will do).
// A zombie not answered in time, or several timeouts in a row, restart the process: counted apart from
// crashes. The old capabilities are byte for byte as before (never a "cancel", the 60 s watchdog).
// Voice comes in two modes (D12): "final", one voice.recognize with the whole recording; "stream", a
// session (voice.begin, voice.audio packets while the user speaks, voice.partial snapshots back, voice.end
// for the text, voice.cancel when it is not wanted any more).
// plugin_status.json tells Settings how each chosen plugin is doing; no typed text goes into it.
//
// Independent of the sessions: the caller decides what may be sent (never anything from a
// private input box) and whether an answer still applies.
#ifndef CXXIME_SERVER_PLUGIN_HOST_H_
#define CXXIME_SERVER_PLUGIN_HOST_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/plugin_package_digest.h>

#include "plugin_manifest.h"

namespace cxxime::plugin {

enum class Status {
    kOk,
    kAbstain,      // the plugin answered "no opinion", or in a form that cannot be used
    kSuperseded,   // a later request took its place before it was sent
    kUnavailable,  // not chosen, not consented to, given up, not offered, or the host stopped
    kFailed,       // the plugin answered with an error, crashed or hung, or its answer was not
                   // valid UTF-8 at all three sends (each such answer fails at once; not a crash)
    kTimeout,      // F3: a request with a deadline (translate) was not answered by then (abandoned)
    kLoading,      // F3: a voice request could not be sent before its plugin was ready (phase 2)
};

// F3 (design 5.5, 11.4): why a request of the new capabilities ended kUnavailable (or how), for the
// message the user sees. The old capabilities' callbacks do not get it.
enum class Cause {
    kNone,
    kHostStopped,      // stop()
    kSettingsChanged,  // another plugin chosen, a reload
    kNotOffered,       // the plugin does not offer it (method not found, or not granted)
    kCannotRun,        // not consented to, invalid, disabled, starting failed
    kProcessFailed,    // the process crashed, hung or was restarted
    kPaused,           // translate: paused after several failed pages in a row (5.3)
};

struct Outcome {
    Status status = Status::kUnavailable;
    Cause cause = Cause::kNone;
    int code = 0;  // the plugin's error code when it answered with an error
};

struct NextRequest {
    std::string lang;     // "zh", "en"
    std::string context;  // the host cuts it to context.next (set_context_caps)
    int count = 5;        // 1..10
    double min_probability = 0.0;  // words the plugin gives a smaller "p" are left out
};

struct NextResult {
    Status status = Status::kUnavailable;
    // Best first, at most `count`; may be empty with kOk. The plugin's "words" are a list of objects
    // {"text": ..., "p": 0.31} ("p" optional, a probability; absent = unknown); plain strings are still
    // accepted.
    std::vector<std::string> words;
    std::vector<std::optional<double>> p;  // one per word, what the plugin wrote
};

struct RankCandidate {
    std::string text;
    bool sentence = false;  // "kind": a composed sentence ("compose") rather than a word ("rank")
};

// The rank scheme for the completions of an English word being typed (candidates are all words; no
// "pinyin" field is sent). A plugin that does not do English answers null scores or "no opinion".
constexpr const char kSchemeEnglish[] = "english";

struct RankRequest {
    std::string scheme = "pinyin";  // "pinyin", "wubi", "english" (rank only; compose: always "pinyin")
    std::string input;              // the typed code (english: the typed letters)
    std::string pinyin;             // its full pinyin, when known (not sent for english)
    std::string context;            // the host cuts it to context.rank / context.compose (set_context_caps)
    std::vector<RankCandidate> candidates;
};

// A sentence a compose plugin wrote itself (the "sentences" of its answer); only checked for its shape here,
// the engine checks that it reads as the typed pinyin.
struct RankSentence {
    std::string text;
    double score = 0.0;
};

struct RankResult {
    Status status = Status::kUnavailable;
    // With kOk: one per candidate (logits or ln p); empty entry = no opinion on that one. Empty when the
    // answer had no usable "scores" (a wrong length or a bad element is ignored, not an error).
    std::vector<std::optional<double>> scores;
    // Compose only: the sentences the plugin proposes, at most 16 valid ones in its order. A rank answer's
    // "sentences" are not read. kOk means scores or sentences came in; neither = kAbstain.
    std::vector<RankSentence> sentences;
};

// F3 translate (design 5.2): one page of candidates the language pack has no gloss for.
struct TranslateItem {
    std::string text;    // the candidate, at most 32 code points
    std::string source;  // "zh", "en"
    std::string target;  // en ja ko fr de es ru zh
};

struct TranslateRequest {
    std::string context;  // the host cuts it to context.translate (set_context_caps)
    std::vector<TranslateItem> items;  // 1..100, sent in this order
};

// A part of speech of a gloss: a UD tag (or CLF, ONOM, NONE); p in [0, 1] (a value that is not a
// finite number is 0).
struct PosTag {
    std::string tag;
    double p = 0.0;
};

struct Gloss {
    std::string text;  // folded (fold_plugin_text): no control character, line break or bidi control
    std::vector<PosTag> pos;  // at most 8, the plugin's order
};

struct Translation {
    Gloss gloss;
    std::vector<Gloss> alternatives;  // at most 2
};

struct TranslateResult {
    Outcome outcome;
    // With kOk: one per item, in order; empty = no translation (null, or nothing visible after folding).
    std::vector<std::optional<Translation>> translations;
};

// Names a request of the new capabilities from its submission on (the JSON-RPC id only exists once it is
// sent): abandon() takes it. Never 0.
using Ticket = std::uint64_t;

// F3 voice (9.2): what the host published about the plugin chosen for voice, handed out with a hold so
// that VoiceService picks the mode, the recording limit and the deadlines from the consented manifest
// (never from plugin.json read anew). plugin_id and consent_hash only say where it came from.
struct VoiceManifest {
    std::string plugin_id;
    std::string consent_hash;
    std::string name;
    VoiceOptions options;
};

// A voice session's hold (9.2): kLoading until the plugin's process is ready, kReady, or kBroken (for
// good: the session fails) with `cause` kProcessFailed, kCannotRun or kSettingsChanged.
enum class HoldState { kLoading, kReady, kBroken };
struct HoldStatus {
    HoldState state = HoldState::kBroken;
    Cause cause = Cause::kNone;
};

// F3 voice "final" (6.3, 7.2): the whole recording in one voice.recognize. `body` is everything of the line
// after the host's head {"jsonrpc":"2.0","id":N (voice_recognize_body); it is written as it is, never
// copied into another string on the host's thread.
struct VoiceRecognizeRequest {
    Ticket hold = 0;  // the session's hold (the plugin it was taken for)
    std::string body;
    std::chrono::steady_clock::time_point ended;     // E: recording ended
    std::chrono::steady_clock::time_point ready_by;  // max(P + L, E + 3 s): not sent by then = kLoading
    std::chrono::milliseconds budget{0};             // min(180 s, T + R x D): the deadline is max(E, B) + it
};

// F3 voice "stream" (6.4, 7.3): a session for the hold `hold`. voice.begin goes out as soon as the plugin is
// ready; it must be answered by max(begin_by, "initialize" answered + 2 s) (8.5).
struct VoiceStreamRequest {
    Ticket hold = 0;
    std::string language;     // as the manifest lists it (voice_language_for)
    std::optional<bool> itn;  // sent only when set (the manifest says the plugin understands it)
    int max_seconds = 60;     // min(the user's limit, the manifest's): sent, and the most audio taken
    std::chrono::steady_clock::time_point begin_by;  // P + L: not ready by then = kLoading
};

struct VoiceResult {
    Outcome outcome;
    // With kOk: the text, folded (fold_plugin_text) and cut to 2047 bytes; empty = nothing recognized.
    // kAbstain: the answer was null.
    std::string text;
};

// ,"method":"voice.recognize","params":{...,"pcm":"<base64 of 16 kHz mono s16le>"}} for `count` samples
// in [-1, 1]: the body of VoiceRecognizeRequest. `itn` is sent only when the manifest says the plugin
// understands it; `reason`: "user", "pause" or "max".
std::string voice_recognize_body(const float* samples, std::size_t count, const std::string& language,
                                 std::optional<bool> itn, const std::string& reason);

struct HostOptions {
    std::string plugins_dir;   // <user data>\plugins
    std::string consent_path;  // <local data>\plugin_consent.json
    std::string status_path;   // <local data>\plugin_status.json; empty = not written
    // <local data>\plugin-data: each plugin gets <data_dir>\<id> to write in (initialize's "data_dir",
    // never its own folder, which the consent covers) and its stderr goes to plugin.log there.
    // Empty = no data folder, stderr discarded.
    std::string data_dir;
    std::string client_version;
    // The defaults ship; tests shorten them.
    std::chrono::milliseconds start_timeout{120000};  // from the start to "initialize" answered
    std::chrono::milliseconds call_timeout{60000};    // a request without any answer: hung
    std::chrono::milliseconds idle_timeout{600000};   // without requests: stopped
    std::chrono::milliseconds stop_grace{2000};       // after "shutdown", before it is ended
    std::vector<std::chrono::milliseconds> restart_backoff{
        std::chrono::milliseconds(1000), std::chrono::milliseconds(5000),
        std::chrono::milliseconds(30000)};
    std::chrono::milliseconds crash_window{600000};
    int max_crashes = 3;  // within crash_window: not started again until reloaded
    std::chrono::milliseconds status_interval{2000};  // between writes for the counters alone
    // While a plugin runs, how often the consent file is looked at: consent withdrawn then (Settings,
    // or the file edited) is shown in the status; the plugin itself stops only at the next reload.
    std::chrono::milliseconds consent_interval{2000};
    // F3 (8.7): a request abandoned after it was written (its deadline passed, a newer page) must still be
    // answered (-32800 will do) within this long past max(its deadline, the abandoning); else the process
    // is restarted ("timeout restart"). Timeout restarts are counted apart from crashes: the
    // max_timeout_restarts-th within crash_window disables the plugin until a reload.
    std::chrono::milliseconds zombie_grace{10000};
    int max_timeout_restarts = 5;
    int max_consecutive_timeouts = 3;  // of one capability: the process is restarted (a worker deadlocked)
    // 5.3: translate pauses this long after max_translate_failures failed pages in a row.
    std::chrono::milliseconds translate_pause{60000};
    int max_translate_failures = 3;
    // F3 (decided): a translate deadline shorter than this is raised to it; tests set 0 to use their own.
    std::chrono::milliseconds min_translate_timeout{1000};
    // F3 (8.6): a plugin's notifications (voice.partial, voice.progress) over this many bytes a line are
    // dropped, and so are those past `notification_rate` bytes a second (over 2 s); flooding for
    // `notification_flood` restarts the process (counted as a timeout restart).
    std::size_t max_notification = 16 * 1024;
    std::size_t notification_rate = 64 * 1024;
    std::chrono::milliseconds notification_flood{10000};
    // F3 voice (9.2): a hold not released after its longest session is let go (a backstop): registered +
    // the manifest's max_seconds + load_timeout_ms + hold_extra.
    std::chrono::milliseconds hold_extra{190000};
    // Tests only: a bit per VoiceMode this host runs (1 << kFinal, ...); -1 = voice_mode_supported.
    int voice_modes = -1;
    // Tests only: replaces cxxime::plugin_package_digest (to count or slow down the reading).
    std::function<PackageDigest(const std::filesystem::path& folder, const std::function<bool()>& stop)>
        package_digest;
    std::size_t max_line = 1024 * 1024;
    std::size_t log_cap = 1024 * 1024;

    // The user's folders (data_path.h) and this version.
    static HostOptions for_user();
};

class Host {
public:
    using NextDone = std::function<void(NextResult)>;
    using RankDone = std::function<void(RankResult)>;

    explicit Host(HostOptions options);
    ~Host();

    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;

    // The "plugins" settings, at start and on every change; does nothing when they are the same.
    // A new `generation` ("reload plugins") restarts everything and forgets crashes. True when the
    // settings were taken (they differ from the last ones): what the plugins answer may change.
    bool configure(const Config::PluginsConfig& settings);
    // F4: the most characters before the caret each capability's plugin gets (context.next / rank / compose;
    // a backstop: the callers cut already). Not part of configure: a changed number takes effect at the next
    // request without restarting anything, a new epoch or the plugins losing "ready". Until called: the
    // defaults of Config::ContextConfig.
    void set_context_caps(const Config::ContextConfig& caps);

    // Enabled, and a plugin is chosen for the capability.
    bool selected(Capability capability) const;
    // Which plugin serves the capability as the host is configured now, with the settings' generation
    // ("<id>#<generation>"); empty when none. Changes with every reload and switch.
    std::string identity(Capability capability) const;
    // The manifest's name of the plugin serving the capability, as last published; empty when none or
    // not read yet (issue #78: the profile page keeps it).
    std::string plugin_name(Capability capability) const;
    // selected, and nothing known stands in the way (consent, manifest, crashes, method).
    bool usable(Capability capability) const;
    // Its process has answered "initialize": a request goes straight to it.
    bool ready(Capability capability) const;
    // Starts the chosen plugin in the background without a request.
    void start(Capability capability);
    // The plugin chosen for `capability` writes sentences itself: its manifest says "generate": true.
    // Only kCompose can; false until the manifest has been read (the plugin has been looked at once).
    bool generates(Capability capability) const;

    // Queues a request. True: `done` is called exactly once, on the host's thread (it must not
    // block for long; it may call next/rank/compose again, not stop). False (not usable, stopped,
    // nothing to ask): `done` is never called. rank asks for the scores of word candidates,
    // compose for those of whole-sentence candidates (the same request; compose's answer may also
    // hold sentences of the plugin's own). `candidates` may be empty only for compose of a plugin
    // that generates.
    bool next(NextRequest request, NextDone done);
    bool rank(RankRequest request, RankDone done);
    bool compose(RankRequest request, RankDone done);
    // The same, waiting for the answer (for a worker thread of the caller's; stop() ends the
    // wait). Not from a callback.
    NextResult next_blocking(NextRequest request);
    RankResult rank_blocking(RankRequest request);
    RankResult compose_blocking(RankRequest request);

    // F3 translate (design 5.5): queued like the others, but the deadline is `timeout` (at most 30 s;
    // 0 = the manifest's translate.timeout_ms) from the moment the request is handed to the plugin
    // (waiting for it to load does not count), and it may be abandoned. True: `done` is called exactly once on the host's thread, with
    // kTimeout past the deadline (the plugin gets "cancel"), kSuperseded when abandoned or replaced by a
    // newer page. False (not usable, stopped, no items): `done` is never called, the caller treats it as
    // kUnavailable at once. `ticket` (optional) receives the request's ticket.
    bool translate(TranslateRequest request, std::chrono::milliseconds timeout,
                   std::function<void(TranslateResult)> done, Ticket* ticket = nullptr);
    // The request is no longer wanted: taken away if not sent yet (nothing reaches the plugin), else
    // the plugin gets "cancel". `done` (kSuperseded) runs on the host's thread soon after; a ticket
    // whose request has ended already is ignored. Never waits; may be called with the caller's locks held.
    void abandon(Ticket ticket);

    // F3 voice (9.2). hold: at the voice key, before recording; keeps the chosen voice plugin running (not
    // stopped as idle, started and restarted while held, at normal priority) and hands out the published
    // VoiceManifest. 0 = voice cannot be used now (not usable, settings not applied yet, stopped).
    // release: the session ended (any ticket; 0 and unknown ones are ignored). hold_state: never waits.
    Ticket hold(VoiceManifest* snapshot);
    void release(Ticket hold);
    HoldStatus hold_state(Ticket hold) const;
    // F3 voice "final": one recognition for the session `request.hold`. True: `done` is called exactly once
    // on the host's thread (kOk / kAbstain with the text, kFailed with the plugin's code, kTimeout past the
    // deadline, kLoading when the plugin was not ready by request.ready_by, kSuperseded when abandoned,
    // kUnavailable with a cause). False: never called (the caller treats it as kUnavailable). Never sent
    // again (8.7 rule 7). `ticket` receives the request's ticket (for abandon).
    bool voice_recognize(VoiceRecognizeRequest request, std::function<void(VoiceResult)> done,
                         Ticket* ticket = nullptr);
    // When the plugin last said "voice.progress" for request `ticket` (display only); nullopt = never. A
    // stream session's ticket: its voice.progress {"session"}.
    std::optional<std::chrono::steady_clock::time_point> voice_progress(Ticket ticket) const;

    // F3 voice "stream" (6.4, 7.3, 8.5). voice_stream_begin: a session for `request.hold`, whose plugin's
    // manifest says "stream" (else false: a "final" plugin is never asked to stream, nor a "stream" one to
    // recognize). True: `done` is called exactly once on the host's thread: kOk / kAbstain with voice.end's
    // text (null takes the session's last voice.partial; none = kAbstain), kFailed with the plugin's code
    // (voice.begin's or voice.end's error, a crash: kProcessFailed), kTimeout (begin past its deadline, or end
    // past max(ended, begin answered) + budget), kLoading (not ready by begin_by; nothing was sent),
    // kSuperseded (abandon(session), a newer session), kUnavailable with a cause. It may come before
    // voice_stream_end (an error ends the session while the user speaks). `session` receives its ticket.
    bool voice_stream_begin(VoiceStreamRequest request, std::function<void(VoiceResult)> done,
                            Ticket* session = nullptr);
    // The next `count` samples ([-1, 1], 16 kHz) of the session, one voice.audio packet; `speaking`: the
    // speech detector's verdict on its last window. Any thread, never waits; ignored after the session ended,
    // was abandoned or voice_stream_end. Kept by the host until the plugin reads them (at most 4 packets
    // queued for its pipe at a time, so voice.cancel never waits behind a backlog).
    void voice_stream_audio(Ticket session, const float* samples, std::size_t count, bool speaking);
    // Recording ended at `ended` ("user", "pause", "max"): the rest of the audio, then voice.end (only after
    // voice.begin was answered); its deadline is max(ended, begin answered) + budget.
    void voice_stream_end(Ticket session, std::chrono::steady_clock::time_point ended, std::chrono::milliseconds budget,
                          const std::string& reason);
    // The session's newest voice.partial (folded, cut to 2047 bytes) not handed out yet; nullopt = nothing new,
    // or the session ended (a partial of another session is never handed out).
    std::optional<std::string> voice_partial(Ticket session) const;

    // Changes whenever the settings do: part of the key of anything cached from an answer.
    std::uint64_t epoch() const;
    // The text of plugin_status.json:
    // {id: {state, last_error, calls, p50_ms, p95_ms, time}}, and "consent_withdrawn": true while a
    // plugin whose consent was withdrawn still runs (it stops at the next reload; not started again).
    std::string status_json() const;

    // Ends the plugins and fails what is waiting; returns within a few seconds whatever they do.
    void stop();

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cxxime::plugin

#endif  // CXXIME_SERVER_PLUGIN_HOST_H_
