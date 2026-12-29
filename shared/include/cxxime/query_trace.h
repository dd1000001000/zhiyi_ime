// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_QUERY_TRACE_H_
#define CXXIME_QUERY_TRACE_H_

#include <cstdint>
#include <array>

namespace cxxime {

// Queues a preformatted JSON object for server-trace.jsonl. The caller owns
// sampling and must keep the line free of a trailing newline.
void enqueue_server_trace_json(const char* json, int length);

// A line of server-trace.jsonl for something that happened beside the queries: event, local time and session, then
// `members` ("\"result\":\"learned\""), which hold nothing typed. Not at the level `error`.
void trace_server_event(const char* event, uint32_t session_id, const char* members);

enum class CandidateNavigationOutcome : uint32_t {
    kNone = 0,
    kMovedNext = 1,
    kConfirmedEnd = 2,
    kRetryable = 3,
    kMovedPrevious = 4,
    // No longer produced (issue #57: a later page never goes back to the first); the number
    // stays taken so old traces read the same.
    kSequenceReset = 5,
};

// Lightweight trace structure for query observability.
// All fields are POD types - no heap allocation, can be memcpy'd.
// Use QueryPerformanceCounter for timing (convert to microseconds).
struct QueryTrace {
    uint64_t query_id = 0;
    uint32_t session_id = 0;
    uint64_t revision = 0;
    char raw_input[128] = {};       // Fixed length, avoid std::string
    bool private_box = false;       // From without_typed(): only what does not tell of the code is set
    int page_index = 0;
    int page_size = 0;

    // Path counts
    int syllable_path_count = 0;
    int live_path_count = 0;
    int candidate_count = 0;
    int candidate_known_count = 0;
    uint32_t candidate_extent_state = 0;
    uint32_t candidate_extent_complete = 1;
    CandidateNavigationOutcome navigation_outcome = CandidateNavigationOutcome::kNone;
    uint32_t continuation_effort = 0;
    uint32_t composition_path_count = 0;
    uint32_t composition_repeated_short_path_count = 0;
    uint32_t span_query_count = 0;
    uint32_t span_entry_scan_count = 0;
    uint32_t composition_state_count = 0;
    uint32_t composed_candidate_count = 0;
    bool composition_truncated = false;

    // Scan counts (items checked, not results returned)
    uint32_t exact_scan_count = 0;      // System dict exact code/syllableId range scans
    uint32_t prefix_scan_count = 0;     // System dict prefix range scans
    uint32_t prefix_entry_scan_count = 0;  // System dict prefix entries read by lookup_by_ids (no searches)
    uint32_t user_scan_count = 0;       // User dict related index scans
    uint32_t mixed_scan_count = 0;      // Mixed index items scanned
    uint32_t mixed_bucket_size = 0;     // Mixed index bucket size at lookup time
    bool mixed_cache_hit = false;       // Mixed index contributed candidates

    // Status flags
    bool cache_hit = false;
    bool deadline_exceeded = false;     // Time budget exhausted (not cancelled by new revision)
    bool cancelled = false;             // External cancel signal (revision expired, Escape, etc.)
    bool truncated = false;             // Any truncation occurred (union of the three below)
    bool scan_budget_truncated = false; // Scan budget (max_exact/prefix/user_scan) exceeded
    bool topk_truncated = false;        // TopK collector full, candidates dropped
    bool page_truncated = false;        // Page slicing dropped candidates

    // Timing (microseconds)
    int64_t processor_us = 0;
    int64_t translate_us = 0;
    int64_t lookup_us = 0;
    int64_t composition_us = 0;
    int64_t merge_us = 0;
    int64_t total_us = 0;

    // Per-producer timing (up to 8 producers)
    std::array<int64_t, 8> producer_us = {};

    // Convert to JSON string (uses snprintf, no heap allocation)
    // Returns number of bytes written (excluding null terminator), or 0 on error
    int to_json(char* buf, int buf_size) const;

    // The record of a private input box: times, page size and why it is logged. No code, and none of the
    // counts either (scans, candidates, paths): with the dictionary at hand they tell what was typed.
    QueryTrace without_typed() const;

    // Check if this trace should be logged (slow query, error, sampling, etc.)
    bool should_log() const;

    // Deterministic sampling: returns true with probability 1/rate
    static bool should_sample(uint32_t session_id, uint64_t revision, uint64_t query_id, int rate);

    // Log to async queue (non-blocking, drops if queue full)
    void log() const;
    void log_unchecked() const;

    // Shutdown writer thread (call at process exit)
    static void shutdown();

    // Enable lazy writer startup or request an asynchronous writer stop.
    static void set_enabled(bool enabled);

    // Number of trace entries dropped due to queue pressure
    static uint64_t dropped_count();
};

} // namespace cxxime

#endif // CXXIME_QUERY_TRACE_H_
