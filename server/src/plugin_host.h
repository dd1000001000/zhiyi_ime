// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Runs the user's model plugins (plugin_manifest.h) and talks to them: JSON-RPC 2.0, one JSON
// object a line over stdin/stdout. One process per plugin, started on first use, stopped after a
// while without requests, restarted after a crash and given up after several. It runs only a
// plugin that is enabled, chosen for a capability and consented to.
//
// Nothing here waits for a plugin on the caller's thread: a request is queued and its callback
// gets the answer on the host's own thread, however long the plugin takes (only a hung one is
// ended). Per capability one request is with the plugin and at most one waits, the latest.
// plugin_status.json tells Settings how each chosen plugin is doing; no typed text goes into it.
//
// Independent of the sessions: the caller decides what may be sent (never anything from a
// private input box) and whether an answer still applies.
#ifndef CXXIME_SERVER_PLUGIN_HOST_H_
#define CXXIME_SERVER_PLUGIN_HOST_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cxxime/config.h>

#include "plugin_manifest.h"

namespace cxxime::plugin {

enum class Status {
    kOk,
    kAbstain,      // the plugin answered "no opinion", or in a form that cannot be used
    kSuperseded,   // a later request took its place before it was sent
    kUnavailable,  // not chosen, not consented to, given up, not offered, or the host stopped
    kFailed,       // the plugin answered with an error, crashed or hung
};

struct NextRequest {
    std::string lang;     // "zh", "en"
    std::string context;  // the host cuts it to plugins.context_chars
    int count = 5;        // 1..10
    double min_probability = 0.0;  // words the plugin gives a smaller "p" are left out
};

struct NextResult {
    Status status = Status::kUnavailable;
    std::vector<std::string> words;  // best first, at most `count`; may be empty with kOk
};

struct RankCandidate {
    std::string text;
    bool sentence = false;  // "kind": a composed sentence rather than a dictionary word
};

struct RankRequest {
    std::string scheme = "pinyin";  // "pinyin", "wubi"
    std::string input;              // the typed code
    std::string pinyin;             // its full pinyin, when known
    std::string context;            // the host cuts it to plugins.context_chars
    std::vector<RankCandidate> candidates;
};

struct RankResult {
    Status status = Status::kUnavailable;
    // With kOk: one per candidate (logits or ln p); empty entry = no opinion on that one.
    std::vector<std::optional<double>> scores;
    bool combine_add = false;  // the manifest's "combine": "add" rather than "replace"
};

struct HostOptions {
    std::string plugins_dir;   // <user data>\plugins
    std::string consent_path;  // <local data>\plugin_consent.json
    std::string status_path;   // <local data>\plugin_status.json; empty = not written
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
    // A new `generation` ("reload plugins") restarts everything and forgets crashes.
    void configure(const Config::PluginsConfig& settings);

    // Enabled, and a plugin is chosen for the capability.
    bool selected(Capability capability) const;
    // selected, and nothing known stands in the way (consent, manifest, crashes, method).
    bool usable(Capability capability) const;
    // Its process has answered "initialize": a request goes straight to it.
    bool ready(Capability capability) const;
    // Starts the chosen plugin in the background without a request.
    void start(Capability capability);

    // Queues a request. True: `done` is called exactly once, on the host's thread (it must not
    // block for long; it may call next/rank again, not stop). False (not usable, stopped, nothing
    // to ask): `done` is never called.
    bool next(NextRequest request, NextDone done);
    bool rank(RankRequest request, RankDone done);
    // The same, waiting for the answer (for a worker thread of the caller's; stop() ends the
    // wait). Not from a callback.
    NextResult next_blocking(NextRequest request);
    RankResult rank_blocking(RankRequest request);

    // Changes whenever the settings do: part of the key of anything cached from an answer.
    std::uint64_t epoch() const;
    // The text of plugin_status.json:
    // {id: {state, last_error, calls, p50_ms, p95_ms, time}}.
    std::string status_json() const;

    // Ends the plugins and fails what is waiting; returns within a few seconds whatever they do.
    void stop();

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cxxime::plugin

#endif  // CXXIME_SERVER_PLUGIN_HOST_H_
