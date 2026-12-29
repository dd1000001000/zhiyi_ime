// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The update check, the downloads (WinHTTP, the system proxy) from GitHub or the ModelScope
// mirror (update_source.h), and the start of the installer.

#include <cxxime/update.h>

#include <winhttp.h>
#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <vector>

#include "update_source.h"

#include <cxxime/version.h>

#pragma comment(lib, "winhttp.lib")

namespace cxxime {
namespace update {
namespace {

using Clock = std::chrono::steady_clock;
using detail::Bases;
using detail::Reply;
using detail::Tuning;

std::wstring to_wide(const std::string& text) {
    if (text.empty()) return {};
    const int length =
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(),
                        length);
    return wide;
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

struct Internet {
    HINTERNET handle = nullptr;
    Internet() = default;
    explicit Internet(HINTERNET h) : handle(h) {}
    Internet(const Internet&) = delete;
    Internet& operator=(const Internet&) = delete;
    ~Internet() {
        if (handle) WinHttpCloseHandle(handle);
    }
};

// One GET request: https anywhere, http only to this computer (development). Touches no static
// object: probe threads use it after their caller has returned (update_source.h).
class Get {
public:
    // Sends the request (from byte `offset`) and reads the response headers. kInvalid: a URL this
    // program never requests.
    Status open(const std::string& url, std::uint64_t offset, const detail::FetchLimits& limits) {
        const std::wstring wide_url = to_wide(url);
        URL_COMPONENTS parts = {sizeof(parts)};
        parts.dwHostNameLength = static_cast<DWORD>(-1);
        parts.dwUrlPathLength = static_cast<DWORD>(-1);
        parts.dwExtraInfoLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(wide_url.c_str(), 0, 0, &parts)) return Status::kInvalid;
        const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
        const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
        if (!secure && !(parts.nScheme == INTERNET_SCHEME_HTTP &&
                         (host == L"127.0.0.1" || host == L"localhost"))) {
            return Status::kInvalid;
        }
        std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
        path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

        const wchar_t* agent = L"ZhiyiIME-Update/" CXXIME_VERSION_WSTRING;
        session_.handle = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session_.handle) {  // before Windows 8.1
            session_.handle = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (!session_.handle) return Status::kNetwork;
        WinHttpSetTimeouts(session_.handle, limits.resolve_ms, limits.connect_ms, limits.send_ms,
                           limits.receive_ms);
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (!WinHttpSetOption(session_.handle, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols,
                              sizeof(protocols))) {
            protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            WinHttpSetOption(session_.handle, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols,
                             sizeof(protocols));
        }
        connection_.handle = WinHttpConnect(session_.handle, host.c_str(), parts.nPort, 0);
        if (!connection_.handle) return Status::kNetwork;
        request_.handle = WinHttpOpenRequest(connection_.handle, L"GET", path.c_str(), nullptr,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             secure ? WINHTTP_FLAG_SECURE : 0);
        if (!request_.handle) return Status::kNetwork;
        // No cookies (ModelScope sets some), not even across a redirect; never https -> http.
        DWORD feature = WINHTTP_DISABLE_COOKIES;
        WinHttpSetOption(request_.handle, WINHTTP_OPTION_DISABLE_FEATURE, &feature, sizeof(feature));
        DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        WinHttpSetOption(request_.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirects,
                         sizeof(redirects));
        std::wstring headers;
        if (offset > 0) headers = L"Range: bytes=" + std::to_wstring(offset) + L"-\r\n";
        if (!WinHttpSendRequest(request_.handle,
                                headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request_.handle, nullptr)) {
            return Status::kNetwork;
        }
        DWORD size = sizeof(status_code_);
        if (!WinHttpQueryHeaders(request_.handle,
                                 WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status_code_, &size,
                                 WINHTTP_NO_HEADER_INDEX)) {
            return Status::kNetwork;
        }
        return Status::kOk;
    }

    DWORD status_code() const { return status_code_; }

    // A response header ("" when absent).
    std::string header(DWORD query) const {
        wchar_t buffer[512];
        DWORD size = sizeof(buffer);
        if (!WinHttpQueryHeaders(request_.handle, query, WINHTTP_HEADER_NAME_BY_INDEX, buffer,
                                 &size, WINHTTP_NO_HEADER_INDEX)) {
            return {};
        }
        return to_utf8(std::wstring(buffer, size / sizeof(wchar_t)));
    }

    bool content_length(std::uint64_t* length) const {
        const std::string text = header(WINHTTP_QUERY_CONTENT_LENGTH);
        if (text.empty() || text.size() > 19) return false;
        std::uint64_t value = 0;
        for (const char ch : text) {
            if (ch < '0' || ch > '9') return false;
            value = value * 10 + static_cast<std::uint64_t>(ch - '0');
        }
        *length = value;
        return true;
    }

    // An HTML page (e.g. a WAF challenge) where a file was asked for. Only text/html: ModelScope
    // guesses other types from the extension (a .md is application/x-genesis-rom).
    bool is_html() const {
        std::string type = header(WINHTTP_QUERY_CONTENT_TYPE);
        for (char& ch : type) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        size_t start = 0;
        while (start < type.size() && type[start] == ' ') ++start;
        return type.compare(start, 9, "text/html") == 0;
    }

    // False on a connection error; *read is 0 at the end. Returns what has arrived (a synchronous
    // WinHttpReadData waits to fill the buffer), so a slow source is measured as it goes.
    bool read(void* buffer, DWORD size, DWORD* read) {
        *read = 0;
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request_.handle, &available)) return false;
        if (available == 0) return true;
        return WinHttpReadData(request_.handle, buffer, (std::min)(size, available), read) != FALSE;
    }

    // The whole body, at most `limit` bytes, before `deadline`.
    Status read_all(size_t limit, std::string* body, Clock::time_point deadline) {
        body->clear();
        char buffer[16 * 1024];
        for (;;) {
            if (Clock::now() >= deadline) return Status::kNetwork;
            DWORD read_size = 0;
            if (!read(buffer, sizeof(buffer), &read_size)) return Status::kNetwork;
            if (read_size == 0) return Status::kOk;
            if (body->size() + read_size > limit) return Status::kInvalid;
            body->append(buffer, read_size);
        }
    }

private:
    Internet session_;
    Internet connection_;
    Internet request_;
    DWORD status_code_ = 0;
};

bool truncate_file(HANDLE file) {
    LARGE_INTEGER start = {};
    return SetFilePointerEx(file, start, nullptr, FILE_BEGIN) && SetEndOfFile(file);
}

// Where a kind of manifest is: GitHub's URL and the path under the mirror's base.
struct ManifestPlace {
    std::string github_url;
    std::string mirror_path;
};

ManifestPlace manifest_place(ManifestKind kind, const Bases& bases) {
    auto release = [&](const char* tag, const std::string& name) {
        return ManifestPlace{bases.github_download_prefix + tag + name,
                             std::string(kMirrorReleasesPath) + tag + name};
    };
    switch (kind) {
    case ManifestKind::kLatest:
        return {bases.github_release_base + "latest.json",
                std::string(kMirrorLatestPath) + "latest.json"};
    case ManifestKind::kTranslator: return release(kTranslatorReleasePath, "translator.json");
    case ManifestKind::kVoice: return release(kVoiceReleasePath, kVoiceManifestFile);
    case ManifestKind::kQwenVoice: return release(kVoiceReleasePath, kQwenVoiceManifestFile);
    case ManifestKind::kOwnVoice: return release(kVoiceReleasePath, kOwnVoiceManifestFile);
    case ManifestKind::kGlossary: return release(kGlossaryReleasePath, "glossary.json");
    case ManifestKind::kUni: return release(kUniReleasePath, kUniManifestFile);
    case ManifestKind::kUniLarge: return release(kUniReleasePath, kUniLargeManifestFile);
    }
    return {};
}

// The sources asked for a manifest.
std::vector<std::pair<Source, std::string>> manifest_urls(ManifestKind kind, const Bases& bases) {
    const ManifestPlace place = manifest_place(kind, bases);
    std::vector<std::pair<Source, std::string>> urls;
    if (bases.github) urls.emplace_back(Source::kGitHub, place.github_url);
    if (bases.mirror) urls.emplace_back(Source::kModelScope, bases.mirror_base + place.mirror_path);
    return urls;
}

}  // namespace

namespace detail {

Status fetch_small(const std::string& url, std::size_t limit, std::string* body,
                   const FetchLimits& limits) {
    Get get;
    const Status status = get.open(url, 0, limits);
    if (status != Status::kOk) return status;
    if (get.status_code() == 404) return Status::kNotFound;
    if (get.status_code() != 200) return Status::kNetwork;
    if (get.is_html()) return Status::kInvalid;
    return get.read_all(limit, body, limits.deadline);
}

}  // namespace detail

CheckResult check_latest(const std::string& current_version) {
    CheckResult result;
    const Bases bases = detail::bases();
    Manifest manifest;
    // latest.json's url is GitHub's on both hosts (the same signed bytes).
    const detail::ProbeResult probe = detail::probe_signed_manifest(
        manifest_urls(ManifestKind::kLatest, bases), [&](const std::string& text) {
            return parse_manifest(text, bases.github_download_prefix, &manifest, bases.mirror_base);
        });
    result.status = probe.status;
    if (probe.status != Status::kOk) return result;
    result.source = probe.source;
    result.manifest = std::move(manifest);
    result.manifest.checked_from = static_cast<int>(probe.source);
    result.newer = is_newer_release(result.manifest.version, current_version);
    return result;
}

namespace {

// One source of a file in one download.
struct Candidate {
    Source source = Source::kGitHub;
    std::string url;
    enum class State { kUsable, kBad, kWrongFile } state = State::kUsable;
    bool connected = false;  // answered once in this download
    bool supplied = false;   // wrote bytes into the .part
    int stalls = 0;          // failed requests in a row without progress
    int reconnects = 0;      // requests again after a failure
    // Its speed, over its own time (requests and the waits between them, cumulative across
    // reconnections: a source that drops every connection after a few KB is slow too).
    double time_ms = 0;
    std::uint64_t bytes = 0;
    std::deque<std::pair<double, std::uint64_t>> samples;  // (time_ms, bytes)

    void sample(int window_ms) {
        samples.emplace_back(time_ms, bytes);
        while (samples.size() > 2 && samples[1].first <= time_ms - window_ms) samples.pop_front();
    }

    bool too_slow(std::uint64_t remaining, const Tuning& tuning) const {
        if (time_ms < tuning.warmup_ms + tuning.slow_window_ms || samples.empty()) return false;
        const double elapsed = time_ms - samples.front().first;
        if (elapsed <= 0) return false;
        const double speed = static_cast<double>(bytes - samples.front().second) * 1000.0 / elapsed;
        if (speed >= static_cast<double>(tuning.slow_bytes_per_second)) return false;
        return speed <= 0 ||
               static_cast<double>(remaining) * 1000.0 / speed > tuning.slow_min_remaining_ms;
    }
};

enum class Outcome {
    kComplete,
    kDropped,    // the request failed or ended early
    kSlow,       // too slow, another source can take over
    kMissing,    // 404
    kBad,        // an HTML page, another status, a malformed answer
    kWrongFile,  // another size than the signed one
    kAgain,      // a range that does not start at the .part's end (the .part is kept)
    kBusy,       // 5xx or 429: the source may answer later
    kCancelled,
    kDisk,
};

// The .part of one file and its download from an ordered list of sources.
class Transfer {
public:
    Transfer(HANDLE file, std::uint64_t size, std::uint64_t done, const Progress& progress,
             const std::atomic<bool>* cancel, const SourceChanged& on_source)
        : file_(file), size_(size), done_(done), progress_(progress), cancel_(cancel),
          on_source_(on_source), tuning_(detail::tuning()), buffer_(256 * 1024) {}

    int last_supplier() const { return last_supplier_; }
    bool truncate() {
        if (!truncate_file(file_)) return false;
        done_ = 0;
        return true;
    }

    // Downloads until the .part has the file's size, from `order` (the current source as long as
    // it works, then the next usable one). `slow_switch`: a slow source may hand over, once.
    Status run(const std::vector<Candidate*>& order, bool slow_switch) {
        size_t current = 0;
        bool switched_for_speed = !slow_switch;
        auto next_usable = [&](size_t from, bool include_from) -> size_t {
            for (size_t k = include_from ? 0 : 1; k < order.size(); ++k) {
                const size_t i = (from + k) % order.size();
                if (order[i]->state == Candidate::State::kUsable) return i;
            }
            return order.size();
        };
        while (done_ < size_) {
            if (cancelled()) return Status::kCancelled;
            current = next_usable(current, true);
            if (current == order.size()) return failure(order);
            Candidate& source = *order[current];
            const bool can_switch =
                !switched_for_speed && next_usable(current, false) != order.size();
            if (can_switch && source.connected && source.too_slow(size_ - done_, tuning_)) {
                switched_for_speed = true;
                current = next_usable(current, false);
                continue;
            }
            const std::uint64_t before = done_;
            const Outcome outcome = fetch_rest(source, can_switch);
            switch (outcome) {
            case Outcome::kComplete: break;
            case Outcome::kCancelled: return Status::kCancelled;
            case Outcome::kDisk: return Status::kDisk;
            case Outcome::kSlow:
                switched_for_speed = true;
                current = next_usable(current, false);
                break;
            case Outcome::kMissing:
            case Outcome::kBad: source.state = Candidate::State::kBad; break;
            case Outcome::kWrongFile: source.state = Candidate::State::kWrongFile; break;
            case Outcome::kAgain:
            case Outcome::kBusy: {
                // A wrong range or a busy host: the other source when there is one (the .part,
                // perhaps from it, stays); else this one again, a wrong range from byte 0. Both
                // count as requests without progress.
                if (++source.stalls > tuning_.max_stalls) {
                    source.state = Candidate::State::kBad;
                    break;
                }
                const size_t other = next_usable(current, false);
                if (other != order.size()) {
                    current = other;
                    break;
                }
                if (outcome == Outcome::kAgain && !truncate()) return Status::kDisk;
                if (outcome == Outcome::kBusy && !wait_to_retry(source)) return Status::kCancelled;
                break;
            }
            case Outcome::kDropped: {
                // A host never reached in this download is given up at once; a connection dropped
                // midway (common to GitHub from some networks) is resumed on the same host, a few
                // seconds apart, until it brings nothing max_stalls times in a row. While another
                // source is usable, a host asked again max_reconnects times hands over to it; the
                // last usable source is resumed as long as it brings something.
                if (!source.connected) {
                    source.state = Candidate::State::kBad;
                    break;
                }
                source.stalls = done_ > before ? 0 : source.stalls + 1;
                const bool other = next_usable(current, false) != order.size();
                if (source.stalls > tuning_.max_stalls ||
                    (other && ++source.reconnects > tuning_.max_reconnects)) {
                    source.state = Candidate::State::kBad;
                    break;
                }
                if (!wait_to_retry(source)) return Status::kCancelled;
                break;
            }
            }
        }
        return Status::kOk;
    }

private:
    bool cancelled() const { return cancel_ && cancel_->load(); }

    // The wait before asking `source` again: 1..max_stalls+1 units (counted in its time); false
    // when cancelled meanwhile.
    bool wait_to_retry(Candidate& source) {
        const auto started = Clock::now();
        for (int waited = 0; waited < (source.stalls + 1) * tuning_.retry_unit_ms; waited += 10) {
            if (cancelled()) return false;
            Sleep(10);
        }
        source.time_ms += std::chrono::duration<double, std::milli>(Clock::now() - started).count();
        source.sample(tuning_.slow_window_ms);
        return true;
    }

    // Every source failed: kInvalid when they all had another file, else kNetwork.
    static Status failure(const std::vector<Candidate*>& order) {
        for (const Candidate* source : order) {
            if (source->state != Candidate::State::kWrongFile) return Status::kNetwork;
        }
        return Status::kInvalid;
    }

    // One request to `source` from done_ to the end (or until it fails or turns slow).
    Outcome fetch_rest(Candidate& source, bool slow_switch) {
        const auto started = Clock::now();
        const double base = source.time_ms;
        auto account = [&] {
            source.time_ms =
                base + std::chrono::duration<double, std::milli>(Clock::now() - started).count();
            source.sample(tuning_.slow_window_ms);
        };
        detail::FetchLimits limits;
        limits.resolve_ms = 15000;
        limits.connect_ms = 15000;
        limits.send_ms = 30000;
        limits.receive_ms = tuning_.download_receive_ms;
        if (cancelled()) return Outcome::kCancelled;
        Get get;
        const Status status = get.open(source.url, done_, limits);
        account();
        if (status == Status::kInvalid) return Outcome::kBad;
        if (status != Status::kOk) return Outcome::kDropped;
        source.connected = true;
        detail::ContentRange range;
        detail::parse_content_range(get.header(WINHTTP_QUERY_CONTENT_RANGE), &range);
        std::uint64_t length = 0;
        const bool has_length = get.content_length(&length);
        switch (detail::classify_response(get.status_code(), range, has_length, length,
                                          get.is_html(), done_, size_)) {
        case Reply::kComplete: return Outcome::kComplete;
        case Reply::kMissing: return Outcome::kMissing;
        case Reply::kBadSource: return Outcome::kBad;
        case Reply::kWrongFile: return Outcome::kWrongFile;
        case Reply::kAgainFromZero: return Outcome::kAgain;  // run() decides; the .part stays
        case Reply::kBusy: return Outcome::kBusy;
        case Reply::kRestart:
            if (!truncate()) return Outcome::kDisk;
            break;
        case Reply::kResume: break;
        }
        if (announced_ != static_cast<int>(source.source)) {
            announced_ = static_cast<int>(source.source);
            if (on_source_) on_source_(source.source);
        }
        LARGE_INTEGER end = {};
        end.QuadPart = static_cast<LONGLONG>(done_);
        if (!SetFilePointerEx(file_, end, nullptr, FILE_BEGIN)) return Outcome::kDisk;

        auto last_report = Clock::now();
        if (progress_) progress_(done_, size_);
        for (;;) {
            if (cancelled()) return Outcome::kCancelled;
            DWORD read = 0;
            const bool ok = get.read(buffer_.data(), static_cast<DWORD>(buffer_.size()), &read);
            account();
            if (!ok) return Outcome::kDropped;  // the .part stays: resumed
            if (read == 0) break;
            if (done_ + read > size_) {  // more than the signed size: not this file
                if (!truncate()) return Outcome::kDisk;
                return Outcome::kWrongFile;
            }
            DWORD written = 0;
            if (!WriteFile(file_, buffer_.data(), read, &written, nullptr) || written != read) {
                return Outcome::kDisk;
            }
            done_ += read;
            source.bytes += read;
            source.supplied = true;
            last_supplier_ = static_cast<int>(source.source);
            const auto now = Clock::now();
            if (progress_ && now - last_report >= std::chrono::milliseconds(100)) {
                progress_(done_, size_);
                last_report = now;
            }
            if (slow_switch && done_ < size_ && source.too_slow(size_ - done_, tuning_)) {
                return Outcome::kSlow;
            }
        }
        if (progress_) progress_(done_, size_);
        return done_ == size_ ? Outcome::kComplete : Outcome::kDropped;
    }

    HANDLE file_;
    std::uint64_t size_;
    std::uint64_t done_;
    const Progress& progress_;
    const std::atomic<bool>* cancel_;
    const SourceChanged& on_source_;
    Tuning tuning_;
    std::vector<char> buffer_;
    int announced_ = -1;
    int last_supplier_ = -1;
};

// Downloads a file from `urls` (in order; update.h, download_installer) into `part_path`
// (resuming what is there), checks size and SHA-256 and renames it to `final_path`.
Status download_checked(const std::vector<std::pair<Source, std::string>>& urls,
                        std::uint64_t size, const std::string& sha256,
                        const std::wstring& part_path, const std::wstring& final_path,
                        const Progress& progress, const std::atomic<bool>* cancel,
                        const SourceChanged& on_source) {
    if (urls.empty()) return Status::kNetwork;
    const std::wstring directory = part_path.substr(0, part_path.find_last_of(L'\\'));
    HANDLE file = CreateFileW(part_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return Status::kDisk;
    struct Closer {
        HANDLE file;
        ~Closer() {
            if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        }
    } closer{file};

    LARGE_INTEGER existing = {};
    GetFileSizeEx(file, &existing);
    std::uint64_t done = static_cast<std::uint64_t>(existing.QuadPart);
    if (done > size) {
        if (!truncate_file(file)) return Status::kDisk;
        done = 0;
    }
    ULARGE_INTEGER free_bytes = {};
    if (GetDiskFreeSpaceExW(directory.c_str(), &free_bytes, nullptr, nullptr) &&
        free_bytes.QuadPart < size - done) {
        return Status::kDisk;
    }
    const bool earlier_bytes = done > 0;  // from an earlier run, from either source

    std::vector<Candidate> candidates;
    for (const auto& [source, url] : urls) {
        Candidate candidate;
        candidate.source = source;
        candidate.url = url;
        candidates.push_back(std::move(candidate));
    }
    std::vector<Candidate*> order;
    for (Candidate& candidate : candidates) order.push_back(&candidate);
    Transfer transfer(file, size, done, progress, cancel, on_source);
    Status status = transfer.run(order, true);
    if (status != Status::kOk) return status;

    auto finish = [&]() -> Status {
        CloseHandle(file);
        closer.file = INVALID_HANDLE_VALUE;
        if (!MoveFileExW(part_path.c_str(), final_path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            return Status::kDisk;
        }
        if (transfer.last_supplier() >= 0) {
            detail::remember_download_source(static_cast<Source>(transfer.last_supplier()));
        }
        return Status::kOk;
    };
    auto discard = [&]() {
        CloseHandle(file);
        closer.file = INVALID_HANDLE_VALUE;
        DeleteFileW(part_path.c_str());
    };
    std::string hash;
    if (sha256_file(file, &hash) && hash == sha256) return finish();

    // The SHA-256 does not match: once more from byte 0, from one source only, so that one bad
    // source cannot spoil the file again by a mix. A source that sent none of it first; when both
    // did (or the .part had bytes from before) it cannot be told which one was bad: GitHub, where
    // the files are published first (a stale mirror file is the usual case).
    int suppliers = 0;
    for (const Candidate& candidate : candidates) suppliers += candidate.supplied ? 1 : 0;
    Candidate* again = nullptr;
    for (Candidate& candidate : candidates) {
        if (candidate.state != Candidate::State::kUsable) continue;
        if (suppliers >= 2 || earlier_bytes) {
            if (!again || candidate.source == Source::kGitHub) again = &candidate;
        } else if (!candidate.supplied && !again) {
            again = &candidate;
        }
    }
    // No other source left (e.g. GitHub unreachable): the one that sent it, once more.
    for (Candidate& candidate : candidates) {
        if (!again && candidate.state == Candidate::State::kUsable) again = &candidate;
    }
    if (!again) {
        discard();
        return Status::kInvalid;
    }
    if (!transfer.truncate()) return Status::kDisk;
    again->stalls = 0;
    again->reconnects = 0;
    status = transfer.run({again}, false);
    if (status != Status::kOk) return status;
    if (sha256_file(file, &hash) && hash == sha256) return finish();
    discard();
    return Status::kInvalid;
}

// A file's sources, in the order it is downloaded from them (update_source.h).
std::vector<std::pair<Source, std::string>> file_sources(const std::string& url,
                                                         const std::string& mirror_url,
                                                         int checked_from) {
    const Bases bases = detail::bases();
    return detail::download_order(url, mirror_url, bases.github, bases.mirror,
                                  detail::session_first(), checked_from);
}

}  // namespace

Status download_installer(const Manifest& manifest, const std::wstring& directory,
                          const Progress& progress, const std::atomic<bool>* cancel,
                          std::wstring* path, const SourceChanged& on_source) {
    const std::wstring name = to_wide(manifest.file);
    const std::wstring final_path = directory + L"\\" + name;
    clean_downloads(directory, name);

    // Downloaded before (e.g. the installation was cancelled at the UAC prompt).
    std::string hash;
    if (sha256_file(final_path, &hash)) {
        if (hash == manifest.sha256) {
            if (progress) progress(manifest.size, manifest.size);
            *path = final_path;
            return Status::kOk;
        }
        DeleteFileW(final_path.c_str());
    }
    const Status status =
        download_checked(file_sources(manifest.url, manifest.mirror_url, manifest.checked_from),
                         manifest.size, manifest.sha256, final_path + L".part", final_path,
                         progress, cancel, on_source);
    if (status == Status::kOk) *path = final_path;
    return status;
}

GlossaryCheckResult check_glossaries() {
    GlossaryCheckResult result;
    const Bases bases = detail::bases();
    std::vector<GlossaryPack> packs;
    const detail::ProbeResult probe = detail::probe_signed_manifest(
        manifest_urls(ManifestKind::kGlossary, bases), [&](const std::string& text) {
            return parse_glossary_manifest(text, bases.github_download_prefix, &packs,
                                           bases.mirror_base);
        });
    result.status = probe.status;
    if (probe.status != Status::kOk) return result;
    result.source = probe.source;
    result.packs = std::move(packs);
    for (GlossaryPack& pack : result.packs) pack.checked_from = static_cast<int>(probe.source);
    return result;
}

Status download_glossary(const GlossaryPack& pack, const std::wstring& path,
                         const Progress& progress, const std::atomic<bool>* cancel,
                         const SourceChanged& on_source) {
    const std::wstring directory = path.substr(0, path.find_last_of(L'\\'));
    CreateDirectoryW(directory.c_str(), nullptr);
    return download_checked(file_sources(pack.url, pack.mirror_url, pack.checked_from), pack.size,
                            pack.sha256, path + L".part", path, progress, cancel, on_source);
}

TranslatorCheckResult check_translator() {
    TranslatorCheckResult result;
    const Bases bases = detail::bases();
    TranslatorManifest manifest;
    const detail::ProbeResult probe = detail::probe_signed_manifest(
        manifest_urls(ManifestKind::kTranslator, bases), [&](const std::string& text) {
            return parse_translator_manifest(text, bases.github_download_prefix, &manifest,
                                             bases.mirror_base);
        });
    result.status = probe.status;
    if (probe.status != Status::kOk) return result;
    result.source = probe.source;
    result.manifest = std::move(manifest);
    result.manifest.model.checked_from = static_cast<int>(probe.source);
    result.manifest.runtime.checked_from = static_cast<int>(probe.source);
    return result;
}

VoiceCheckResult check_voice(VoicePart part) {
    VoiceCheckResult result;
    const Bases bases = detail::bases();
    VoiceManifest manifest;
    const detail::ProbeResult probe = detail::probe_signed_manifest(
        manifest_urls(part == VoicePart::kOwnVoice ? ManifestKind::kOwnVoice
                      : part == VoicePart::kQwen   ? ManifestKind::kQwenVoice
                                                   : ManifestKind::kVoice,
                      bases),
        [&](const std::string& text) {
            return parse_voice_manifest(text, bases.github_download_prefix, &manifest, part,
                                        bases.mirror_base);
        });
    result.status = probe.status;
    if (probe.status != Status::kOk) return result;
    result.source = probe.source;
    result.manifest = std::move(manifest);
    for (TranslatorFile& file : result.manifest.files) {
        file.checked_from = static_cast<int>(probe.source);
    }
    return result;
}

UniCheckResult check_uni(bool large) {
    UniCheckResult result;
    const Bases bases = detail::bases();
    UniManifest manifest;
    const detail::ProbeResult probe = detail::probe_signed_manifest(
        manifest_urls(large ? ManifestKind::kUniLarge : ManifestKind::kUni, bases), [&](const std::string& text) {
            return parse_uni_manifest(text, bases.github_download_prefix, &manifest, bases.mirror_base, large);
        });
    result.status = probe.status;
    if (probe.status != Status::kOk) return result;
    result.source = probe.source;
    result.manifest = std::move(manifest);
    const int source = static_cast<int>(probe.source);
    result.manifest.runtime.checked_from = source;
    result.manifest.base.checked_from = source;
    for (UniLora& lora : result.manifest.loras) lora.file.checked_from = source;
    for (TranslatorFile& file : result.manifest.licenses) file.checked_from = source;
    return result;
}

Status download_translator_file(const TranslatorFile& file, const std::wstring& path,
                                const Progress& progress, const std::atomic<bool>* cancel,
                                const SourceChanged& on_source) {
    const std::wstring directory = path.substr(0, path.find_last_of(L'\\'));
    CreateDirectoryW(directory.c_str(), nullptr);
    return download_checked(file_sources(file.url, file.mirror_url, file.checked_from), file.size,
                            file.sha256, path + L".part", path, progress, cancel, on_source);
}

SourceCheck check_source(Source source, ManifestKind kind) {
    SourceCheck check;
    const Bases bases = detail::bases();
    const ManifestPlace place = manifest_place(kind, bases);
    const bool github = source == Source::kGitHub;
    if (!(github ? bases.github : bases.mirror)) return check;  // not used (development overrides)
    check.url = github ? place.github_url : bases.mirror_base + place.mirror_path;
    std::string version;
    auto valid = [&](const std::string& text) {
        const std::string& prefix = bases.github_download_prefix;
        switch (kind) {
        case ManifestKind::kLatest: {
            Manifest manifest;
            if (!parse_manifest(text, prefix, &manifest, bases.mirror_base)) return false;
            version = manifest.version;
            return true;
        }
        case ManifestKind::kTranslator: {
            TranslatorManifest manifest;
            if (!parse_translator_manifest(text, prefix, &manifest, bases.mirror_base)) return false;
            version = std::to_string(manifest.version);
            if (!manifest.name.empty()) version += " (" + manifest.name + ")";
            if (!manifest.min_app_mac.empty()) version += " min_app_mac " + manifest.min_app_mac;
            return true;
        }
        case ManifestKind::kVoice:
        case ManifestKind::kQwenVoice:
        case ManifestKind::kOwnVoice: {
            VoiceManifest manifest;
            const VoicePart part = kind == ManifestKind::kOwnVoice    ? VoicePart::kOwnVoice
                                   : kind == ManifestKind::kQwenVoice ? VoicePart::kQwen
                                                                      : VoicePart::kSenseVoice;
            if (!parse_voice_manifest(text, prefix, &manifest, part, bases.mirror_base)) {
                return false;
            }
            version = std::to_string(manifest.version);
            if (!manifest.min_app_mac.empty()) version += " min_app_mac " + manifest.min_app_mac;
            return true;
        }
        case ManifestKind::kGlossary: {
            std::vector<GlossaryPack> packs;
            if (!parse_glossary_manifest(text, prefix, &packs, bases.mirror_base)) return false;
            version.clear();
            for (const GlossaryPack& pack : packs) {
                if (!version.empty()) version += " ";
                version += pack.id + " v" + std::to_string(pack.version);
                if (!pack.min_app_mac.empty()) version += " (min_app_mac " + pack.min_app_mac + ")";
            }
            return true;
        }
        case ManifestKind::kUni:
        case ManifestKind::kUniLarge: {
            UniManifest manifest;
            if (!parse_uni_manifest(text, prefix, &manifest, bases.mirror_base, kind == ManifestKind::kUniLarge)) return false;
            version = std::to_string(manifest.version);
            for (const UniLora& lora : manifest.loras) version += " " + lora.id;
            if (!manifest.min_app_mac.empty()) version += " min_app_mac " + manifest.min_app_mac;
            return true;
        }
        }
        return false;
    };
    const auto started = Clock::now();
    const detail::ProbeResult probe = detail::probe_signed_manifest({{source, check.url}}, valid);
    check.milliseconds = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count());
    check.status = probe.status;
    if (probe.status == Status::kOk) check.version = version;
    return check;
}

bool launch_installer(const std::wstring& path, const std::string& sha256, HWND owner,
                      DWORD* error) {
    *error = ERROR_SUCCESS;
    // Held without write or delete sharing until the installer has started, so the file that
    // starts is the file checked here.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return false;
    }
    std::string hash;
    if (!sha256_file(file, &hash) || hash != sha256) {
        CloseHandle(file);
        *error = ERROR_INVALID_DATA;
        return false;
    }
    SHELLEXECUTEINFOW info = {sizeof(info)};
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.hwnd = owner;
    info.lpVerb = L"runas";
    info.lpFile = path.c_str();
    info.lpParameters = L"/UPDATE";
    info.nShow = SW_SHOWNORMAL;
    const bool started = ShellExecuteExW(&info) != FALSE;
    if (!started) *error = GetLastError();
    CloseHandle(file);
    return started;
}

}  // namespace update
}  // namespace cxxime
