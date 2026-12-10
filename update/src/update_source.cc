// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// GitHub and the ModelScope mirror (update_source.h): the hosts, the parallel manifest probe, the
// order of a file's sources and the reading of a download's response.

#include "update_source.h"

#include <atomic>
#include <cctype>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace cxxime {
namespace update {

const char* source_name(Source source) {
    return source == Source::kModelScope ? "ModelScope" : "GitHub";
}

namespace detail {
namespace {

// Plain data with trivial destructors, so a thread still running while the process exits (after
// the static destructors) finds nothing destroyed; probe threads read none of them anyway.
std::mutex g_settings_mutex;
Tuning g_tuning;
std::atomic<int> g_session_first{-1};
std::atomic<int> g_probe_threads{0};

std::string& test_key() {
    static std::string* key = new std::string;  // never destroyed (see above)
    return *key;
}

std::string to_utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    std::string narrow(length, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(),
                        length, nullptr, nullptr);
    return narrow;
}

// An environment variable as a base URL ending in '/'; "" when not set.
std::string base_variable(const wchar_t* name) {
    wchar_t value[512] = {};
    const DWORD length = GetEnvironmentVariableW(name, value, 512);
    if (length == 0 || length >= 512) return {};
    std::string base = to_utf8(value);
    if (base.back() != '/') base.push_back('/');
    return base;
}

std::string trim(std::string text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    size_t start = 0;
    while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start]))) ++start;
    return text.substr(start);
}

bool parse_number(const std::string& text, std::uint64_t* value) {
    if (text.empty() || text.size() > 19) return false;
    std::uint64_t number = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') return false;
        number = number * 10 + static_cast<std::uint64_t>(ch - '0');
    }
    *value = number;
    return true;
}

// What a probe thread and the calling thread share; the thread touches nothing else.
struct ProbeState {
    struct Arrival {
        Source source;
        Status status;
        std::string text;
    };
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<Arrival> arrivals;  // in arrival order
};

}  // namespace

Tuning tuning() {
    std::lock_guard<std::mutex> lock(g_settings_mutex);
    return g_tuning;
}

void set_tuning_for_test(const Tuning& tuning) {
    std::lock_guard<std::mutex> lock(g_settings_mutex);
    g_tuning = tuning;
}

void set_public_key_for_test(const std::string& public_key_base64) {
    std::lock_guard<std::mutex> lock(g_settings_mutex);
    test_key() = public_key_base64;
}

std::string public_key() {
    std::lock_guard<std::mutex> lock(g_settings_mutex);
    return test_key().empty() ? builtin_public_key() : test_key();
}

Bases bases() {
    Bases result;
    const std::string test_github = base_variable(kTestBaseVariable);
    const std::string test_mirror = base_variable(kTestMirrorVariable);
    if (test_github.empty() && test_mirror.empty()) {
        result.github_release_base = kReleaseBase;
        result.github_download_prefix = kDownloadPrefix;
        result.mirror_base = kMirrorBase;
        return result;
    }
    // Development: only the overridden hosts. latest.json's url stays checked against GitHub's
    // prefix when only the mirror is overridden (the same bytes are on both).
    result.github = !test_github.empty();
    result.github_release_base = result.github ? test_github : std::string(kReleaseBase);
    result.github_download_prefix = result.github ? test_github : std::string(kDownloadPrefix);
    result.mirror = !test_mirror.empty();
    result.mirror_base = test_mirror;
    return result;
}

bool parse_content_range(const std::string& header, ContentRange* range) {
    *range = {};
    const std::string text = trim(header);
    if (text.size() < 6) return false;
    for (int i = 0; i < 5; ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) != "bytes"[i]) return false;
    }
    if (text[5] != ' ') return false;
    const std::string rest = trim(text.substr(6));
    const size_t slash = rest.find('/');
    if (slash == std::string::npos) return false;
    ContentRange parsed;
    if (!parse_number(rest.substr(slash + 1), &parsed.total)) return false;
    const std::string spec = rest.substr(0, slash);
    if (spec == "*") {
        parsed.unsatisfied = true;
    } else {
        const size_t dash = spec.find('-');
        if (dash == std::string::npos || !parse_number(spec.substr(0, dash), &parsed.first) ||
            !parse_number(spec.substr(dash + 1), &parsed.last) || parsed.first > parsed.last ||
            parsed.last >= parsed.total) {
            return false;
        }
    }
    parsed.known = true;
    *range = parsed;
    return true;
}

Reply classify_response(unsigned long status, const ContentRange& range, bool has_length,
                        std::uint64_t content_length, bool html, std::uint64_t done,
                        std::uint64_t size) {
    if (status == 404) return Reply::kMissing;
    // Overloaded or rate-limited (an error page of any type): may answer later.
    if ((status >= 500 && status <= 599) || status == 429) return Reply::kBusy;
    if (html) return Reply::kBadSource;  // e.g. a WAF challenge page served with 200
    if (status == 416) {
        // Already whole (defensive: a whole .part is checked without a request).
        if (range.known && range.unsatisfied && range.total == size && done == size) {
            return Reply::kComplete;
        }
        return done == 0 ? Reply::kBadSource : Reply::kAgainFromZero;
    }
    // 206, or 200 with a Content-Range (ModelScope's non-LFS files answer a range request so).
    if (status == 206 || (status == 200 && range.known)) {
        if (!range.known || range.unsatisfied) return Reply::kBadSource;
        if (range.total != size) return Reply::kWrongFile;
        if (has_length && content_length != range.last - range.first + 1) return Reply::kBadSource;
        if (range.first != done) return range.first == 0 ? Reply::kRestart : Reply::kAgainFromZero;
        return Reply::kResume;
    }
    if (status == 200) {  // the whole file
        if (has_length && content_length != size) return Reply::kWrongFile;
        return Reply::kRestart;
    }
    return Reply::kBadSource;
}

std::vector<std::pair<Source, std::string>> download_order(const std::string& github_url,
                                                           const std::string& mirror_url,
                                                           bool github_enabled, bool mirror_enabled,
                                                           int session_first, int checked_from) {
    std::vector<std::pair<Source, std::string>> order;
    auto add = [&](Source source) {
        const bool github = source == Source::kGitHub;
        const std::string& url = github ? github_url : mirror_url;
        if ((github ? github_enabled : mirror_enabled) && !url.empty()) order.emplace_back(source, url);
    };
    auto valid = [](int value) {
        return value == static_cast<int>(Source::kGitHub) ||
               value == static_cast<int>(Source::kModelScope);
    };
    const Source first = valid(session_first)  ? static_cast<Source>(session_first)
                         : valid(checked_from) ? static_cast<Source>(checked_from)
                                               : Source::kGitHub;
    add(first);
    add(first == Source::kGitHub ? Source::kModelScope : Source::kGitHub);
    return order;
}

int session_first() { return g_session_first.load(); }

void remember_download_source(Source source) { g_session_first.store(static_cast<int>(source)); }

void forget_download_source_for_test() { g_session_first.store(-1); }

Status merge_failures(const std::vector<Status>& statuses) {
    if (statuses.empty()) return Status::kNetwork;
    for (const Status status : statuses) {
        if (status != statuses.front()) return Status::kNetwork;
    }
    return statuses.front();
}

Decision decide(const std::vector<ProbeAnswer>& answers, std::size_t sources, bool deadline_passed) {
    Decision decision;
    for (size_t i = 0; i < answers.size(); ++i) {
        if (answers[i].status == Status::kOk) {
            decision.done = true;
            decision.status = Status::kOk;
            decision.winner = static_cast<int>(i);
            return decision;
        }
    }
    if (answers.size() < sources && !deadline_passed) return decision;
    std::vector<Status> statuses;
    for (const ProbeAnswer& answer : answers) statuses.push_back(answer.status);
    while (statuses.size() < sources) statuses.push_back(Status::kNetwork);
    decision.done = true;
    decision.status = merge_failures(statuses);
    return decision;
}

ProbeResult probe_signed_manifest(const std::vector<std::pair<Source, std::string>>& json_urls,
                                  const std::function<bool(const std::string& text)>& valid) {
    ProbeResult result;
    if (json_urls.empty()) return result;
    const Tuning settings = tuning();
    const std::string key = public_key();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(settings.probe_deadline_ms);
    FetchLimits limits;
    limits.resolve_ms = settings.probe_resolve_ms;
    limits.connect_ms = settings.probe_connect_ms;
    limits.send_ms = settings.probe_send_ms;
    limits.receive_ms = settings.probe_receive_ms;
    limits.deadline = deadline;

    auto state = std::make_shared<ProbeState>();
    for (const auto& [source, url] : json_urls) {
        ++g_probe_threads;
        try {
            // Everything the thread uses is copied in: the caller may have returned (and the
            // process may be exiting) by the time a slow host answers.
            std::thread([state, source = source, url = url, key, limits] {
                std::string text;
                std::string signature;
                Status status = fetch_small(url, kManifestLimit, &text, limits);
                if (status == Status::kOk) {
                    // Past the caller's limit nobody waits for the answer: no second request.
                    status = std::chrono::steady_clock::now() >= limits.deadline
                                 ? Status::kNetwork
                                 : fetch_small(url + ".sig", kSignatureLimit, &signature, limits);
                }
                if (status == Status::kOk && !verify_signature(text, trim(signature), key)) {
                    status = Status::kInvalid;
                }
                if (status != Status::kOk) text.clear();
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    state->arrivals.push_back({source, status, std::move(text)});
                }
                state->changed.notify_all();
                --g_probe_threads;
            }).detach();
        } catch (...) {
            --g_probe_threads;
            std::lock_guard<std::mutex> lock(state->mutex);
            state->arrivals.push_back({source, Status::kNetwork, {}});
        }
    }

    std::vector<ProbeAnswer> judged;
    std::unique_lock<std::mutex> lock(state->mutex);
    for (;;) {
        while (judged.size() < state->arrivals.size()) {
            ProbeState::Arrival arrival = state->arrivals[judged.size()];
            lock.unlock();
            Status status = arrival.status;
            if (status == Status::kOk && valid && !valid(arrival.text)) status = Status::kInvalid;
            lock.lock();
            judged.push_back({arrival.source, status});
            if (status == Status::kOk) {
                result.status = Status::kOk;
                result.text = std::move(arrival.text);
                result.source = arrival.source;
                return result;
            }
        }
        const Decision decision =
            decide(judged, json_urls.size(), std::chrono::steady_clock::now() >= deadline);
        if (decision.done) {
            result.status = decision.status;
            return result;
        }
        state->changed.wait_until(lock, deadline,
                                  [&] { return state->arrivals.size() > judged.size(); });
    }
}

bool wait_for_probe_threads(int milliseconds) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (g_probe_threads.load() > 0) {
        if (std::chrono::steady_clock::now() >= until) return false;
        Sleep(10);
    }
    return true;
}

}  // namespace detail
}  // namespace update
}  // namespace cxxime
