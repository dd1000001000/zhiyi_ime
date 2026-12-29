// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Lines of server-trace.jsonl: why an answer of 高级模型, or of the plugin in its place, was not used
// (docs/observability.md lists the reasons). Never what was typed, what the model wrote or how long it is, so the
// line is the same for a private box.
#ifndef CXXIME_SERVER_MODEL_TRACE_H_
#define CXXIME_SERVER_MODEL_TRACE_H_

#include <chrono>
#include <cstdint>
#include <string>

#include <cxxime/query_trace.h>
#include <cxxime/uni_model.h>

#include "plugin_host.h"

using TraceClock = std::chrono::steady_clock;

// `function`: "convert" (混输), "choice" (高级选词), "next" (高级联想). `asked`: when; none: it was not asked.
inline void trace_model_unused(const char* function, const char* reason, TraceClock::time_point asked = {},
                               std::uint32_t session_id = 0) {
    const auto took = asked == TraceClock::time_point{} ? TraceClock::duration{} : TraceClock::now() - asked;
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(took).count();
    const std::string members = std::string("\"function\":\"") + function + "\",\"reason\":\"" + reason +
                                "\",\"ms\":" + std::to_string(ms);
    cxxime::trace_server_event("model", session_id, members.c_str());
}

// Of an answer that did not come.
inline const char* unused_reason(cxxime::uni::Status status) {
    using cxxime::uni::Status;
    switch (status) {
        case Status::kCancelled: return "cancelled";
        case Status::kTimeout: return "timeout";
        case Status::kLoading: return "loading";
        case Status::kUnavailable: return "unavailable";
        case Status::kOk:
        case Status::kFailed: break;
    }
    return "failed";
}

inline const char* unused_reason(cxxime::plugin::Status status) {
    using cxxime::plugin::Status;
    switch (status) {
        case Status::kAbstain: return "empty";
        case Status::kSuperseded: return "cancelled";
        case Status::kTimeout: return "timeout";
        case Status::kLoading: return "loading";
        case Status::kUnavailable: return "unavailable";
        case Status::kOk:
        case Status::kFailed: break;
    }
    return "failed";
}

#endif  // CXXIME_SERVER_MODEL_TRACE_H_
