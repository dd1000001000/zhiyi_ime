// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_LEARNING_TRACE_H_
#define CXXIME_LEARNING_TRACE_H_

#include <cstdint>
#include <string>

#include <cxxime/query_trace.h>

namespace cxxime {

// A line of server-trace.jsonl: what became of the learning of a commit (docs/observability.md). Never the
// text, its letters or a number that tells of them, so it is the same for a private box.
inline void trace_learning(const char* result, std::uint32_t session_id = 0) {
    trace_server_event("learning", session_id, (std::string("\"result\":\"") + result + '"').c_str());
}

}  // namespace cxxime

#endif  // CXXIME_LEARNING_TRACE_H_
