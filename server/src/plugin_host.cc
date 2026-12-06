// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// All the plugins' state belongs to one thread (Impl::run). The other threads only leave things
// for it under mutex_: new settings, requests, and what the processes' reader threads read.

#include "plugin_host.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#include <json.hpp>

#include <cxxime/data_path.h>
#include <cxxime/version.h>

#include "plugin_process.h"
#include "plugin_util.h"

namespace cxxime::plugin {

namespace {

using Clock = std::chrono::steady_clock;
using Json = nlohmann::json;

constexpr int kMethodNotFound = -32601;
constexpr int kMaxNesting = 64;        // of a message's objects and lists
constexpr std::size_t kMaxEvents = 256;  // messages read and not yet handled
constexpr std::size_t kMaxLatencies = 100;
constexpr int kMaxWords = 10;
constexpr std::size_t kMaxWordUnits = 32;  // UTF-16
constexpr std::chrono::milliseconds kStopWait(1500);
constexpr char kNotOffered[] = "the plugin does not offer ";  // a capability it was chosen for

enum class State {
    kIdle,
    kStarting,
    kReady,
    kStopping,    // told to shut down
    kRestarting,  // failed; may be started again after a while
    kDisabled,    // failed too often
    kNeedsConsent,
    kInvalid,  // no usable manifest
};

const char* state_name(State state) {
    switch (state) {
        case State::kIdle: return "idle";
        case State::kStarting: return "starting";
        case State::kReady: return "running";
        case State::kStopping: return "stopping";
        case State::kRestarting: return "restarting";
        case State::kDisabled: return "disabled";
        case State::kNeedsConsent: return "needs_consent";
        case State::kInvalid: return "invalid";
    }
    return "idle";
}

std::size_t index_of(Capability capability) { return static_cast<std::size_t>(capability); }

// The plugin chosen for a capability; empty = none.
std::string chosen_id(const Config::PluginsConfig& settings, std::size_t capability) {
    if (!settings.enable) return {};
    const std::string& id = capability == index_of(Capability::kNext) ? settings.next : settings.rank;
    return valid_plugin_id(id) ? id : std::string();
}

bool same_settings(const Config::PluginsConfig& a, const Config::PluginsConfig& b) {
    return a.enable == b.enable && a.next == b.next && a.rank == b.rank &&
           a.context_chars == b.context_chars && a.generation == b.generation;
}

// The last `chars` code points of `text`.
std::string last_chars(const std::string& text, int chars) {
    if (chars <= 0) return {};
    std::size_t at = text.size();
    while (at > 0 && chars > 0) {
        --at;
        if ((static_cast<unsigned char>(text[at]) & 0xC0) != 0x80) --chars;
    }
    return text.substr(at);
}

// A word a plugin may suggest: at most 32 UTF-16 units, no control characters, not blank.
bool usable_word(const std::string& word) {
    const std::wstring units = wide(word);
    if (units.empty() || units.size() > kMaxWordUnits) return false;
    bool blank = true;
    for (const wchar_t c : units) {
        if (c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x2028 || c == 0x2029) return false;
        if (c != L' ' && c != 0x3000) blank = false;
    }
    return !blank;
}

// {"words": ["...", {"text": "...", "p": 0.2}]}
bool read_words(const Json& result, int count, double min_probability,
                std::vector<std::string>* words) {
    if (!result.is_object()) return false;
    const auto list = result.find("words");
    if (list == result.end() || !list->is_array()) return false;
    std::set<std::string> seen;
    for (const Json& item : *list) {
        if (static_cast<int>(words->size()) >= count) break;
        const Json* text = &item;
        if (item.is_object()) {
            const auto member = item.find("text");
            if (member == item.end()) continue;
            text = &*member;
            const auto p = item.find("p");
            if (p != item.end() &&
                (!p->is_number() || !(p->get<double>() >= min_probability))) {
                continue;
            }
        }
        if (!text->is_string()) continue;
        const std::string& word = text->get_ref<const std::string&>();
        if (usable_word(word) && seen.insert(word).second) words->push_back(word);
    }
    return true;
}

// {"scores": [number or null, ...]}, one per candidate.
bool read_scores(const Json& result, std::size_t candidates,
                 std::vector<std::optional<double>>* scores) {
    if (!result.is_object()) return false;
    const auto list = result.find("scores");
    if (list == result.end() || !list->is_array() || list->size() != candidates) return false;
    std::vector<std::optional<double>> out;
    for (const Json& item : *list) {
        if (item.is_null()) {
            out.emplace_back();
        } else if (item.is_number() && std::isfinite(item.get<double>())) {
            out.emplace_back(item.get<double>());
        } else {
            return false;
        }
    }
    *scores = std::move(out);
    return true;
}

// Before parsing a plugin's line: refuses deep nesting, and writes the NaN and Infinity that
// Python's json prints by default as null (no opinion), which JSON has no other form for.
bool clean_message(const std::string& line, std::string* out) {
    out->clear();
    out->reserve(line.size());
    int depth = 0;
    bool in_string = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (in_string) {
            *out += c;
            if (c == '\\' && i + 1 < line.size()) {
                *out += line[++i];
            } else if (c == '"') {
                in_string = false;
            }
            continue;
        }
        if (c == '{' || c == '[') {
            if (++depth > kMaxNesting) return false;
        } else if (c == '}' || c == ']') {
            --depth;
        } else if (c == '"') {
            in_string = true;
        } else if (c == 'N' && line.compare(i, 3, "NaN") == 0) {
            *out += "null";
            i += 2;
            continue;
        } else if (c == 'I' && line.compare(i, 8, "Infinity") == 0) {
            *out += "null";
            i += 7;
            continue;
        } else if (c == '-' && line.compare(i, 9, "-Infinity") == 0) {
            *out += "null";
            i += 8;
            continue;
        }
        *out += c;
    }
    return true;
}

std::string dump(const Json& json) {
    return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::string seconds_text(std::chrono::milliseconds time) {
    return std::to_string((time.count() + 999) / 1000) + " s";
}

// A queued request. `done` turns the answer into the caller's result.
struct Job {
    Json params;
    std::function<void(Status status, const Json* result, bool combine_add)> done;
};

void finish(Job& job, Status status, const Json* result = nullptr, bool combine_add = false) {
    if (job.done) job.done(status, result, combine_add);
}

void finish(std::optional<Job>& job, Status status) {
    if (!job) return;
    Job taken = std::move(*job);
    job.reset();
    finish(taken, status);
}

struct Flight {
    std::int64_t id = 0;
    std::string plugin;
    Clock::time_point sent;
    Job job;
};

// What a reader thread left for the host's thread.
struct Event {
    enum class Kind { kMessage, kJunk, kTooLong };
    std::string plugin;
    std::uint64_t instance = 0;
    Kind kind = Kind::kMessage;
    Json message;
};

struct Plugin {
    State state = State::kIdle;
    std::string error;  // the last one; fixed text and numbers only, never what a plugin sent
    std::unique_ptr<Process> process;
    std::uint64_t instance = 0;
    bool offers[kCapabilityCount] = {true, true};  // by the manifest last read
    bool granted[kCapabilityCount] = {};           // told in "initialize"
    bool not_offered[kCapabilityCount] = {};       // answered "method not found"
    bool combine_add = false;
    std::int64_t initialize_id = 0;
    Clock::time_point deadline;  // starting, stopping
    Clock::time_point last_activity;
    Clock::time_point last_response;
    Clock::time_point restart_after;
    std::deque<Clock::time_point> failures;
    std::uint64_t calls = 0;
    std::deque<double> latencies;  // ms, the latest
    std::string reported;          // the status entry last published, without its time
    std::int64_t updated = 0;      // when it last changed
};

double percentile(const std::deque<double>& values, double share) {
    if (values.empty()) return 0.0;
    std::vector<double> sorted(values.begin(), values.end());
    std::sort(sorted.begin(), sorted.end());
    const auto rank = static_cast<std::size_t>(std::ceil(share * static_cast<double>(sorted.size())));
    const double value = sorted[(std::max)(rank, std::size_t{1}) - 1];
    return std::round(value * 10.0) / 10.0;
}

}  // namespace

class Host::Impl {
public:
    explicit Impl(HostOptions options) : options_(std::move(options)) {
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    ~Impl() {
        stop();
        if (wake_) CloseHandle(wake_);
    }

    void configure(const Config::PluginsConfig& settings) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ || (configured_ && same_settings(desired_, settings))) return;
        desired_ = settings;
        configured_ = true;
        config_pending_ = true;
        ++epoch_;
        bool any = false;
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            usable_[c] = !chosen_id(desired_, c).empty();
            ready_[c] = false;
            any = any || usable_[c];
        }
        // No thread until a plugin is chosen: most users have none.
        if (!thread_.joinable()) {
            if (!any || !wake_) return;
            thread_ = std::thread([this] { run(); });
        }
        SetEvent(wake_);
    }

    bool selected(Capability capability) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return !stopping_ && !chosen_id(desired_, index_of(capability)).empty();
    }

    bool usable(Capability capability) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return usable_[index_of(capability)];
    }

    bool ready(Capability capability) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return ready_[index_of(capability)];
    }

    void start(Capability capability) {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::size_t c = index_of(capability);
        if (!usable_[c] || ready_[c] || !thread_.joinable()) return;
        start_wanted_[c] = true;
        SetEvent(wake_);
    }

    bool next(NextRequest request, NextDone done) {
        if (!done || request.count <= 0) return false;
        const int count = (std::min)(request.count, kMaxWords);
        const double minimum = request.min_probability;
        Job job;
        job.params = {{"lang", request.lang}, {"count", count}};
        job.done = [done = std::move(done), count, minimum](Status status, const Json* result, bool) {
            NextResult out;
            out.status = status;
            if (status == Status::kOk && (!result || !read_words(*result, count, minimum, &out.words))) {
                out.status = Status::kAbstain;
            }
            done(std::move(out));
        };
        return submit(Capability::kNext, std::move(job), request.context);
    }

    bool rank(RankRequest request, RankDone done) {
        if (!done || request.candidates.empty()) return false;
        const std::size_t size = request.candidates.size();
        Json candidates = Json::array();
        for (RankCandidate& candidate : request.candidates) {
            candidates.push_back({{"text", std::move(candidate.text)},
                                  {"kind", candidate.sentence ? "sentence" : "word"}});
        }
        Job job;
        job.params = {{"scheme", request.scheme},
                      {"input", request.input},
                      {"pinyin", request.pinyin},
                      {"candidates", std::move(candidates)}};
        job.done = [done = std::move(done), size](Status status, const Json* result, bool add) {
            RankResult out;
            out.status = status;
            out.combine_add = add;
            if (status == Status::kOk && (!result || !read_scores(*result, size, &out.scores))) {
                out.status = Status::kAbstain;
            }
            done(std::move(out));
        };
        return submit(Capability::kRank, std::move(job), request.context);
    }

    bool on_host_thread() const { return host_thread_ == GetCurrentThreadId(); }

    std::uint64_t epoch() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return epoch_;
    }

    std::string status_json() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return status_;
    }

    void stop() {
        std::lock_guard<std::mutex> stopping(stop_mutex_);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            for (std::size_t c = 0; c < kCapabilityCount; ++c) usable_[c] = ready_[c] = false;
        }
        if (wake_) SetEvent(wake_);
        if (thread_.joinable() && !on_host_thread()) thread_.join();
    }

private:
    bool submit(Capability capability, Job job, const std::string& context) {
        const std::size_t c = index_of(capability);
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ || !usable_[c] || !thread_.joinable()) return false;
        job.params["context"] = last_chars(context, desired_.context_chars);
        if (submitted_[c]) dropped_.push_back(std::move(*submitted_[c]));
        submitted_[c] = std::move(job);
        SetEvent(wake_);
        return true;
    }

    // Reader threads.
    void post(Event event) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ || (event.kind == Event::Kind::kMessage && events_.size() >= kMaxEvents)) return;
        events_.push_back(std::move(event));
        SetEvent(wake_);
    }

    // Everything below runs on the host's thread.

    std::string id_for(std::size_t capability) const { return chosen_id(settings_, capability); }

    bool chosen(const std::string& id) const {
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (id_for(c) == id) return true;
        }
        return false;
    }

    void run() {
        host_thread_ = GetCurrentThreadId();
        for (;;) {
            wait();
            // The rest of what an exited program wrote comes before its exit.
            std::vector<std::string> exited;
            for (auto& [id, plugin] : plugins_) {
                if (plugin.process && plugin.process->exited()) {
                    plugin.process->drain();
                    exited.push_back(id);
                }
            }
            bool stopping = false;
            std::optional<Config::PluginsConfig> config;
            std::optional<Job> submitted[kCapabilityCount];
            std::vector<Job> dropped;
            std::deque<Event> events;
            bool wanted[kCapabilityCount] = {};
            {
                std::lock_guard<std::mutex> lock(mutex_);
                stopping = stopping_;
                if (config_pending_) config = desired_;
                config_pending_ = false;
                for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                    submitted[c] = std::move(submitted_[c]);
                    submitted_[c].reset();
                    wanted[c] = start_wanted_[c];
                    start_wanted_[c] = false;
                }
                dropped.swap(dropped_);
                events.swap(events_);
            }
            for (Job& job : dropped) finish(job, Status::kSuperseded);
            if (stopping) {
                for (auto& job : submitted) finish(job, Status::kUnavailable);
                shut_down();
                return;
            }
            if (config) apply(*config);
            for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                if (!submitted[c]) continue;
                finish(queued_[c], Status::kSuperseded);
                queued_[c] = std::move(submitted[c]);
            }
            for (Event& event : events) handle(event);
            for (const std::string& id : exited) handle_exit(id);
            check_timers();
            for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                if (wanted[c]) start_for(c);
                dispatch(c);
            }
            publish(false);
        }
    }

    // Until something arrives, a program exits or a timer is due.
    void wait() {
        std::vector<HANDLE> handles{wake_};
        Clock::time_point due = Clock::time_point::max();
        for (const auto& [id, plugin] : plugins_) {
            if (plugin.process && handles.size() < MAXIMUM_WAIT_OBJECTS) {
                handles.push_back(plugin.process->handle());
            }
            if (plugin.state == State::kStarting || plugin.state == State::kStopping) {
                due = (std::min)(due, plugin.deadline);
            } else if (plugin.state == State::kReady) {
                due = (std::min)(due, ready_deadline(id, plugin));
            }
        }
        if (write_later_) due = (std::min)(due, written_at_ + options_.status_interval);
        DWORD timeout = INFINITE;
        if (due != Clock::time_point::max()) {
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(due - Clock::now()).count();
            timeout = static_cast<DWORD>((std::max)(left, decltype(left){0}));
        }
        WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, timeout);
    }

    // A running plugin's next timer: the watchdog while it has requests, else the idle stop.
    Clock::time_point ready_deadline(const std::string& id, const Plugin& plugin) const {
        Clock::time_point oldest = Clock::time_point::max();
        for (const auto& flight : flight_) {
            if (flight && flight->plugin == id) oldest = (std::min)(oldest, flight->sent);
        }
        if (oldest == Clock::time_point::max()) return plugin.last_activity + options_.idle_timeout;
        // Any answer shows it is not hung: the request behind it gets its time again.
        return (std::max)(oldest, plugin.last_response) + options_.call_timeout;
    }

    void apply(const Config::PluginsConfig& settings) {
        const bool reload = applied_ && settings.generation != settings_.generation;
        settings_ = settings;
        applied_ = true;
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (flight_[c] && flight_[c]->plugin != id_for(c)) fail_flight(c, Status::kUnavailable);
        }
        for (auto& [id, plugin] : plugins_) {
            if (reload) {
                stop_gracefully(id, plugin);
                plugin.error.clear();
                plugin.failures.clear();
                plugin.calls = 0;
                plugin.latencies.clear();
                for (std::size_t c = 0; c < kCapabilityCount; ++c) plugin.not_offered[c] = false;
                if (!plugin.process) plugin.state = State::kIdle;
            } else if (!chosen(id)) {
                stop_gracefully(id, plugin);
            }
        }
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            const std::string id = id_for(c);
            if (id.empty()) continue;
            Plugin& plugin = plugins_[id];
            if (!plugin.process) {
                evaluate(id, plugin);
                continue;
            }
            // Running with other capabilities than it should have: told anew at its next start.
            for (std::size_t other = 0; other < kCapabilityCount; ++other) {
                const bool wanted = id_for(other) == id && plugin.offers[other] &&
                                    !plugin.not_offered[other];
                if (wanted != plugin.granted[other]) stop_gracefully(id, plugin);
            }
        }
    }

    // A plugin that is not running: whether it could be started.
    void evaluate(const std::string& id, Plugin& plugin) {
        if (plugin.state != State::kIdle && plugin.state != State::kNeedsConsent &&
            plugin.state != State::kInvalid) {
            return;
        }
        Manifest manifest;
        std::string program;
        check(id, plugin, &manifest, &program);
    }

    // Reads the manifest and the consent anew; false (and the state why) when it may not run.
    bool check(const std::string& id, Plugin& plugin, Manifest* manifest, std::string* program) {
        std::string error;
        if (!load_manifest(options_.plugins_dir, id, manifest, &error)) {
            plugin.state = State::kInvalid;
            plugin.error = error;
            return false;
        }
        if (!consent_granted(options_.consent_path, *manifest, program)) {
            plugin.state = State::kNeedsConsent;
            plugin.error.clear();
            return false;
        }
        if (plugin.state == State::kNeedsConsent || plugin.state == State::kInvalid ||
            plugin.error.rfind(kNotOffered, 0) == 0) {
            plugin.error.clear();
        }
        plugin.state = State::kIdle;
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            const Capability capability = static_cast<Capability>(c);
            plugin.offers[c] = manifest->offers(capability);
            if (id_for(c) == id && !plugin.offers[c]) {
                plugin.error = std::string(kNotOffered) + capability_name(capability);
            }
        }
        return true;
    }

    void start_plugin(const std::string& id, Plugin& plugin) {
        Manifest manifest;
        std::string program;
        if (!check(id, plugin, &manifest, &program)) return;
        bool any = false;
        Json capabilities = Json::array();
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            plugin.granted[c] = id_for(c) == id && plugin.offers[c] && !plugin.not_offered[c];
            if (plugin.granted[c]) capabilities.push_back(capability_name(static_cast<Capability>(c)));
            any = any || plugin.granted[c];
        }
        if (!any) return;

        ProcessSpec spec;
        spec.program = wide(program);
        spec.command_line = wide(command_line(program, manifest.command));
        spec.folder = wide(manifest.folder);
        spec.env = {{L"PYTHONUTF8", L"1"}, {L"PYTHONUNBUFFERED", L"1"}};
        for (const auto& [name, value] : manifest.env) spec.env.emplace_back(wide(name), wide(value));
        spec.log_path = spec.folder + L"\\plugin.log";
        spec.max_line = options_.max_line;
        spec.log_cap = options_.log_cap;

        const std::uint64_t instance = ++instances_;
        auto junk_told = std::make_shared<bool>(false);  // the reader thread's own
        auto on_line = [this, id, instance, junk_told](std::string line) {
            std::string cleaned;
            Json message = clean_message(line, &cleaned) ? Json::parse(cleaned, nullptr, false) : Json();
            if (!message.is_object()) {
                if (!*junk_told) post({id, instance, Event::Kind::kJunk, {}});
                *junk_told = true;
                return;
            }
            // Only answers are expected; a plugin's notifications are ignored.
            if (!message.contains("method") && message.contains("id")) {
                post({id, instance, Event::Kind::kMessage, std::move(message)});
            }
        };
        auto on_fault = [this, id, instance] { post({id, instance, Event::Kind::kTooLong, {}}); };

        unsigned long code = 0;
        plugin.instance = instance;
        plugin.process = Process::start(spec, std::move(on_line), std::move(on_fault), &code);
        if (!plugin.process) {
            failed(id, plugin, "cannot start the program (error " + std::to_string(code) + ")");
            return;
        }
        const auto now = Clock::now();
        plugin.combine_add = manifest.combine_add;
        plugin.state = State::kStarting;
        plugin.deadline = now + options_.start_timeout;
        plugin.last_activity = plugin.last_response = now;
        plugin.initialize_id = ++requests_;
        plugin.process->write(dump({{"jsonrpc", "2.0"},
                                    {"id", plugin.initialize_id},
                                    {"method", "initialize"},
                                    {"params",
                                     {{"protocol", kProtocolVersion},
                                      {"client", {{"name", "zhiyi"}, {"version", options_.client_version}}},
                                      {"capabilities", capabilities}}}}));
    }

    void fail_flight(std::size_t capability, Status status) {
        if (!flight_[capability]) return;
        Flight flight = std::move(*flight_[capability]);
        flight_[capability].reset();
        finish(flight.job, status);
    }

    void fail_flights(const std::string& id, Status status) {
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (flight_[c] && flight_[c]->plugin == id) fail_flight(c, status);
        }
    }

    void stop_gracefully(const std::string& id, Plugin& plugin) {
        if (plugin.process && (plugin.state == State::kStarting || plugin.state == State::kReady)) {
            plugin.process->write(dump({{"jsonrpc", "2.0"}, {"method", "shutdown"}}));
            plugin.process->close_input();
            plugin.state = State::kStopping;
            plugin.deadline = Clock::now() + options_.stop_grace;
        }
        fail_flights(id, Status::kUnavailable);
    }

    void stopped(const std::string& id, Plugin& plugin) {
        plugin.process.reset();
        plugin.state = State::kIdle;
        if (chosen(id)) evaluate(id, plugin);
    }

    // A crash, a hang or a broken protocol: ended, and not started again at once.
    void failed(const std::string& id, Plugin& plugin, const std::string& reason) {
        plugin.process.reset();
        const auto now = Clock::now();
        plugin.failures.push_back(now);
        while (!plugin.failures.empty() && now - plugin.failures.front() > options_.crash_window) {
            plugin.failures.pop_front();
        }
        const std::size_t count = plugin.failures.size();
        if (count >= static_cast<std::size_t>((std::max)(options_.max_crashes, 1))) {
            plugin.state = State::kDisabled;
            plugin.error = reason + "; stopped after " + std::to_string(count) +
                           " failures, reload to try again";
        } else {
            plugin.state = State::kRestarting;
            plugin.error = reason;
            std::chrono::milliseconds backoff(0);
            if (!options_.restart_backoff.empty()) {
                backoff = options_.restart_backoff[(std::min)(count, options_.restart_backoff.size()) - 1];
            }
            plugin.restart_after = now + backoff;
        }
        fail_flights(id, Status::kFailed);
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (id_for(c) == id) finish(queued_[c], Status::kUnavailable);
        }
    }

    void handle(Event& event) {
        const auto it = plugins_.find(event.plugin);
        if (it == plugins_.end()) return;
        const std::string& id = it->first;
        Plugin& plugin = it->second;
        if (!plugin.process || plugin.instance != event.instance) return;  // an earlier process's
        if (event.kind == Event::Kind::kJunk) {
            plugin.error = "stdout had a line that is not a message (logs belong on stderr)";
            return;
        }
        if (event.kind == Event::Kind::kTooLong) {
            if (plugin.state == State::kStopping) {
                stopped(id, plugin);
            } else {
                failed(id, plugin, "an output line over " + std::to_string(options_.max_line) + " bytes");
            }
            return;
        }
        if (plugin.state == State::kStopping) return;
        const auto message_id = event.message.find("id");
        if (message_id == event.message.end() || !message_id->is_number_integer()) return;
        const std::int64_t answered = message_id->get<std::int64_t>();
        const auto now = Clock::now();
        if (plugin.state == State::kStarting) {
            if (answered != plugin.initialize_id) return;
            const auto result = event.message.find("result");
            if (result == event.message.end() || !result->is_object() ||
                result->value("protocol", Json()) != kProtocolVersion) {
                failed(id, plugin, "\"initialize\" was not answered with protocol 0");
                return;
            }
            plugin.state = State::kReady;
            plugin.last_activity = plugin.last_response = now;
            return;
        }
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            if (flight_[c] && flight_[c]->plugin == id && flight_[c]->id == answered) {
                plugin.last_response = now;
                answer(c, plugin, event.message);
                return;
            }
        }
        // A stale or unknown id: ignored.
    }

    void answer(std::size_t c, Plugin& plugin, const Json& message) {
        Flight flight = std::move(*flight_[c]);
        flight_[c].reset();
        const auto now = Clock::now();
        plugin.last_activity = now;
        ++plugin.calls;
        plugin.latencies.push_back(std::chrono::duration<double, std::milli>(now - flight.sent).count());
        if (plugin.latencies.size() > kMaxLatencies) plugin.latencies.pop_front();

        const char* method = capability_name(static_cast<Capability>(c));
        const auto error = message.find("error");
        if (error != message.end() && !error->is_null()) {
            // Only the code: the message may quote what was typed.
            int code = 0;
            if (error->is_object()) {
                const auto member = error->find("code");
                if (member != error->end() && member->is_number_integer()) code = member->get<int>();
            }
            if (code == kMethodNotFound) {
                plugin.not_offered[c] = true;
                plugin.error = std::string(method) + ": method not found";
                finish(flight.job, Status::kUnavailable);
            } else {
                plugin.error = std::string(method) + ": error " + std::to_string(code);
                finish(flight.job, Status::kFailed);
            }
            return;
        }
        const auto result = message.find("result");
        if (result == message.end() || result->is_null()) {
            finish(flight.job, Status::kAbstain, nullptr, plugin.combine_add);
        } else {
            finish(flight.job, Status::kOk, &*result, plugin.combine_add);
        }
    }

    void handle_exit(const std::string& id) {
        Plugin& plugin = plugins_[id];
        if (!plugin.process || !plugin.process->exited()) return;
        if (plugin.state == State::kStopping) {
            stopped(id, plugin);
        } else {
            failed(id, plugin,
                   "the program exited (code " + std::to_string(plugin.process->exit_code()) + ")");
        }
    }

    void check_timers() {
        const auto now = Clock::now();
        for (auto& [id, plugin] : plugins_) {
            if (plugin.state == State::kStarting && now >= plugin.deadline) {
                failed(id, plugin, "did not start within " + seconds_text(options_.start_timeout));
            } else if (plugin.state == State::kStopping && now >= plugin.deadline) {
                stopped(id, plugin);
            } else if (plugin.state == State::kReady && now >= ready_deadline(id, plugin)) {
                bool busy = false;
                bool wanted = false;
                for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                    busy = busy || (flight_[c] && flight_[c]->plugin == id);
                    wanted = wanted || (queued_[c] && id_for(c) == id);
                }
                if (busy) {
                    failed(id, plugin, "no answer within " + seconds_text(options_.call_timeout));
                } else if (!wanted) {
                    stop_gracefully(id, plugin);  // idle
                }
            }
        }
    }

    void start_for(std::size_t c) {
        const std::string id = id_for(c);
        if (id.empty()) return;
        Plugin& plugin = plugins_[id];
        if (plugin.state == State::kRestarting && Clock::now() >= plugin.restart_after) {
            plugin.state = State::kIdle;
        }
        if (plugin.state == State::kIdle && !plugin.process) start_plugin(id, plugin);
    }

    void dispatch(std::size_t c) {
        if (!queued_[c] || flight_[c]) return;
        const std::string id = id_for(c);
        if (id.empty()) return finish(queued_[c], Status::kUnavailable);
        Plugin& plugin = plugins_[id];
        if (plugin.not_offered[c]) return finish(queued_[c], Status::kUnavailable);
        if (plugin.state == State::kIdle || plugin.state == State::kRestarting) {
            start_for(c);
            // Still not on its way: it may not run, or it is too soon after a failure.
            if (plugin.state != State::kStarting) finish(queued_[c], Status::kUnavailable);
            return;
        }
        if (plugin.state == State::kStarting || plugin.state == State::kStopping) return;
        if (plugin.state != State::kReady) return finish(queued_[c], Status::kUnavailable);
        if (!plugin.granted[c]) {
            if (!plugin.offers[c]) return finish(queued_[c], Status::kUnavailable);
            return stop_gracefully(id, plugin);  // started again, with this capability
        }
        Flight flight;
        flight.id = ++requests_;
        flight.plugin = id;
        flight.sent = Clock::now();
        flight.job = std::move(*queued_[c]);
        queued_[c].reset();
        plugin.process->write(dump({{"jsonrpc", "2.0"},
                                    {"id", flight.id},
                                    {"method", capability_name(static_cast<Capability>(c))},
                                    {"params", flight.job.params}}));
        flight.job.params = Json();  // sent: the typed text is not kept
        plugin.last_activity = flight.sent;
        flight_[c] = std::move(flight);
    }

    // The flags for the callers, the status text and its file.
    void publish(bool final) {
        bool usable[kCapabilityCount] = {};
        bool ready[kCapabilityCount] = {};
        Json status = Json::object();
        std::string key;  // what is written at once; the counters alone only now and then
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            const std::string id = id_for(c);
            if (id.empty()) continue;
            Plugin& plugin = plugins_[id];
            usable[c] = plugin.state != State::kDisabled && plugin.state != State::kNeedsConsent &&
                        plugin.state != State::kInvalid && plugin.offers[c] && !plugin.not_offered[c];
            ready[c] = plugin.state == State::kReady && plugin.granted[c] && !plugin.not_offered[c];
            Json entry = {{"state", state_name(plugin.state)},
                          {"last_error", plugin.error},
                          {"calls", plugin.calls},
                          {"p50_ms", percentile(plugin.latencies, 0.5)},
                          {"p95_ms", percentile(plugin.latencies, 0.95)}};
            const std::string text = dump(entry);
            if (text != plugin.reported) {
                plugin.reported = text;
                plugin.updated = static_cast<std::int64_t>(std::time(nullptr));
            }
            entry["time"] = plugin.updated;
            status[id] = std::move(entry);
            key += id + '\n' + state_name(plugin.state) + '\n' + plugin.error + '\n';
        }
        const std::string text = dump(status);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            status_ = text;
            // New settings not applied yet have their own flags (configure).
            if (!config_pending_ && !stopping_) {
                for (std::size_t c = 0; c < kCapabilityCount; ++c) {
                    usable_[c] = usable[c];
                    ready_[c] = ready[c];
                }
            }
        }
        write_later_ = false;
        if (options_.status_path.empty() || text == written_ || (written_.empty() && status.empty())) {
            return;
        }
        const auto now = Clock::now();
        if (!final && key == written_key_ && now - written_at_ < options_.status_interval) {
            write_later_ = true;
            return;
        }
        written_at_ = now;
        if (replace_file(wide(options_.status_path), text + "\n")) {
            written_ = text;
            written_key_ = key;
        } else {
            write_later_ = true;  // Settings may be reading it: again in a while
        }
    }

    void shut_down() {
        for (std::size_t c = 0; c < kCapabilityCount; ++c) {
            finish(queued_[c], Status::kUnavailable);
            fail_flight(c, Status::kUnavailable);
        }
        std::vector<HANDLE> handles;
        for (auto& [id, plugin] : plugins_) {
            if (!plugin.process) continue;
            stop_gracefully(id, plugin);
            if (handles.size() < MAXIMUM_WAIT_OBJECTS) handles.push_back(plugin.process->handle());
        }
        // A little time to leave by themselves; then ended with their processes (the job).
        if (!handles.empty()) {
            const auto wait = (std::min)(options_.stop_grace, kStopWait);
            WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), TRUE,
                                   static_cast<DWORD>(wait.count()));
        }
        for (auto& [id, plugin] : plugins_) {
            plugin.process.reset();
            if (plugin.state == State::kStarting || plugin.state == State::kReady ||
                plugin.state == State::kStopping || plugin.state == State::kRestarting) {
                plugin.state = State::kIdle;
            }
        }
        publish(true);
    }

    const HostOptions options_;
    HANDLE wake_ = nullptr;
    std::mutex stop_mutex_;
    std::thread thread_;
    std::atomic<DWORD> host_thread_{0};

    mutable std::mutex mutex_;  // the members up to the next comment
    bool stopping_ = false;
    bool configured_ = false;
    bool config_pending_ = false;
    Config::PluginsConfig desired_;
    std::optional<Job> submitted_[kCapabilityCount];
    std::vector<Job> dropped_;  // replaced before the host's thread saw them
    bool start_wanted_[kCapabilityCount] = {};
    std::deque<Event> events_;
    bool usable_[kCapabilityCount] = {};
    bool ready_[kCapabilityCount] = {};
    std::string status_ = "{}";
    std::uint64_t epoch_ = 0;

    // The host's thread only.
    Config::PluginsConfig settings_;
    bool applied_ = false;
    std::map<std::string, Plugin> plugins_;  // kept once seen: a disabled one stays disabled
    std::optional<Job> queued_[kCapabilityCount];
    std::optional<Flight> flight_[kCapabilityCount];
    std::int64_t requests_ = 0;
    std::uint64_t instances_ = 0;
    std::string written_;
    std::string written_key_;
    Clock::time_point written_at_;
    bool write_later_ = false;
};

HostOptions HostOptions::for_user() {
    HostOptions options;
    options.plugins_dir = user_data_path("plugins");
    options.consent_path = local_data_path("plugin_consent.json");
    options.status_path = local_data_path("plugin_status.json");
    options.client_version = CXXIME_VERSION_STRING;
    return options;
}

Host::Host(HostOptions options) : impl_(std::make_unique<Impl>(std::move(options))) {}
Host::~Host() = default;

void Host::configure(const Config::PluginsConfig& settings) { impl_->configure(settings); }
bool Host::selected(Capability capability) const { return impl_->selected(capability); }
bool Host::usable(Capability capability) const { return impl_->usable(capability); }
bool Host::ready(Capability capability) const { return impl_->ready(capability); }
void Host::start(Capability capability) { impl_->start(capability); }

bool Host::next(NextRequest request, NextDone done) {
    return impl_->next(std::move(request), std::move(done));
}

bool Host::rank(RankRequest request, RankDone done) {
    return impl_->rank(std::move(request), std::move(done));
}

namespace {

// Waits for the answer `send` asks for.
template <typename Result, typename Send>
Result wait_for_answer(Send send) {
    struct Waiter {
        std::mutex mutex;
        std::condition_variable wake;
        std::optional<Result> result;
    };
    auto waiter = std::make_shared<Waiter>();
    const bool sent = send([waiter](Result result) {
        std::lock_guard<std::mutex> lock(waiter->mutex);
        waiter->result = std::move(result);
        waiter->wake.notify_all();
    });
    if (!sent) return Result{};  // kUnavailable
    std::unique_lock<std::mutex> lock(waiter->mutex);
    waiter->wake.wait(lock, [&] { return waiter->result.has_value(); });
    return std::move(*waiter->result);
}

}  // namespace

NextResult Host::next_blocking(NextRequest request) {
    if (impl_->on_host_thread()) return {};  // it would wait for itself
    return wait_for_answer<NextResult>([&](NextDone done) {
        return impl_->next(std::move(request), std::move(done));
    });
}

RankResult Host::rank_blocking(RankRequest request) {
    if (impl_->on_host_thread()) return {};
    return wait_for_answer<RankResult>([&](RankDone done) {
        return impl_->rank(std::move(request), std::move(done));
    });
}

std::uint64_t Host::epoch() const { return impl_->epoch(); }
std::string Host::status_json() const { return impl_->status_json(); }
void Host::stop() { impl_->stop(); }

}  // namespace cxxime::plugin
