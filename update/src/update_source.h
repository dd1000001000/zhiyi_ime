// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The two download sources, GitHub and its ModelScope mirror (update.h): which hosts are used, the
// parallel probe of a signed manifest, the order of a file's sources and how a download reads a
// response. Internal to the update library and its tests; not part of update.h.
//
// How a source is chosen (2026-12-09, user decision: automatic, no setting, the same everywhere):
// - A manifest is asked of both sources at once. Each probe thread only fetches <name>.json and
//   <name>.json.sig from its host and checks the signature with a copied key; the calling thread
//   parses. The first valid answer wins at once; a failed or invalid answer waits for the other
//   source. The caller keeps a hard limit on the whole probe (Tuning::probe_deadline_ms) and never
//   waits for a probe thread to end.
// - A file comes from the source the manifest came from (or the source of this session's last
//   finished download), then from the other one.
#ifndef CXXIME_UPDATE_SOURCE_H_
#define CXXIME_UPDATE_SOURCE_H_

#include <cxxime/update.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace cxxime {
namespace update {
namespace detail {

// Timeouts and the download's switching thresholds (tests shorten them).
struct Tuning {
    // Manifests: WinHTTP's per-step timeouts, and the limit of the whole probe (kept by the caller,
    // as WinHTTP's timeouts are per step and per read).
    int probe_resolve_ms = 5000;
    int probe_connect_ms = 5000;
    int probe_send_ms = 10000;
    int probe_receive_ms = 10000;
    int probe_deadline_ms = 25000;
    // Files.
    int download_receive_ms = 15000;
    int retry_unit_ms = 1000;  // the wait after a failed request: 1..6 units
    int max_stalls = 5;        // failed requests in a row without progress: the source is given up
    int max_reconnects = 20;   // requests again to one source for one file: the source is given up
    // A source is too slow when, after warmup_ms of its (cumulative) time, its speed over the last
    // slow_window_ms is below slow_bytes_per_second and the rest would take over
    // slow_min_remaining_ms at that speed: the download switches to the other source (once).
    int warmup_ms = 5000;
    int slow_window_ms = 10000;
    std::uint64_t slow_bytes_per_second = 256 * 1024;
    int slow_min_remaining_ms = 30000;
};
Tuning tuning();
void set_tuning_for_test(const Tuning& tuning);  // Tuning{} restores the defaults

// The key check_* verify with (empty = the built-in key). In-process only: never wire it to an
// environment variable, a setting or a command-line option.
void set_public_key_for_test(const std::string& public_key_base64);
std::string public_key();

// The hosts in use: GitHub and the mirror, or the development overrides (kTestBaseVariable,
// kTestMirrorVariable; when either is set, a source without one is not used).
struct Bases {
    std::string github_release_base;     // latest.json(.sig)
    std::string github_download_prefix;  // <tag>/<file>; latest.json's url is checked against it
    std::string mirror_base;             // "" when the mirror is not used
    bool github = true;
    bool mirror = true;
};
Bases bases();

// Content-Range: "bytes <first>-<last>/<total>" or "bytes */<total>" (unsatisfied).
struct ContentRange {
    bool known = false;
    bool unsatisfied = false;
    std::uint64_t first = 0;
    std::uint64_t last = 0;
    std::uint64_t total = 0;
};
bool parse_content_range(const std::string& header, ContentRange* range);

// What a download does with the response to its request from byte `done` of a file of `size` bytes.
enum class Reply {
    kResume,        // write the body at `done`
    kRestart,       // the body is the file from byte 0: truncate the .part and write it
    kAgainFromZero, // a range from elsewhere than the .part's end: the other source, else this
                    // one again from byte 0 (update_http.cc)
    kComplete,      // the .part is already whole (416 for a whole file): check it
    kWrongFile,     // this source's file is not the signed one (another size): not used again
    kMissing,       // 404: the source does not have it (yet)
    kBusy,          // 5xx or 429: the other source, else this one again a little later
    kBadSource,     // an HTML page, another status, a malformed range: not used again
};
Reply classify_response(unsigned long status, const ContentRange& range, bool has_length,
                        std::uint64_t content_length, bool html, std::uint64_t done,
                        std::uint64_t size);

// The order of a file's sources: the source of this session's last finished download, else the
// source its manifest came from, else GitHub; then the other. Disabled sources and empty URLs are
// left out.
std::vector<std::pair<Source, std::string>> download_order(const std::string& github_url,
                                                           const std::string& mirror_url,
                                                           bool github_enabled, bool mirror_enabled,
                                                           int session_first, int checked_from);
int session_first();  // -1: none yet
void remember_download_source(Source source);
void forget_download_source_for_test();

// The probe's decision from the answers so far (in arrival order; status after the signature and
// the parse): the first kOk wins; without one, it is decided when every source answered or the
// deadline passed (missing answers count as kNetwork), the status merged by merge_failures.
struct ProbeAnswer {
    Source source = Source::kGitHub;
    Status status = Status::kNetwork;
};
struct Decision {
    bool done = false;
    Status status = Status::kNetwork;
    int winner = -1;  // index into the answers
};
Decision decide(const std::vector<ProbeAnswer>& answers, std::size_t sources, bool deadline_passed);
// All the same: that status; else kNetwork (e.g. a bad signature on one host and no connection to
// the other is more likely the network than the release).
Status merge_failures(const std::vector<Status>& statuses);

struct ProbeResult {
    Status status = Status::kNetwork;
    std::string text;  // the winning manifest
    Source source = Source::kGitHub;
};
// Asks every source in `json_urls` for <url> and <url>.sig at once (one detached thread each);
// `valid` (run on the calling thread only) parses a signature-checked manifest.
ProbeResult probe_signed_manifest(const std::vector<std::pair<Source, std::string>>& json_urls,
                                  const std::function<bool(const std::string& text)>& valid);
// Waits at most `milliseconds` until no probe thread runs (tests); true when none does.
bool wait_for_probe_threads(int milliseconds);

// update_http.cc: one GET of a small file for a probe thread; reads stop at `deadline`.
struct FetchLimits {
    int resolve_ms = 5000;
    int connect_ms = 5000;
    int send_ms = 10000;
    int receive_ms = 10000;
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max();
};
Status fetch_small(const std::string& url, std::size_t limit, std::string* body,
                   const FetchLimits& limits);
inline constexpr std::size_t kManifestLimit = 256 * 1024;
inline constexpr std::size_t kSignatureLimit = 4 * 1024;

}  // namespace detail
}  // namespace update
}  // namespace cxxime

#endif  // CXXIME_UPDATE_SOURCE_H_
