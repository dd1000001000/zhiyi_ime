// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/mcp_control.h>

#include <utility>

#include <windows.h>

#include <cxxime/control_client.h>

namespace cxxime {

McpAnswer send_mcp_request(const std::string& request_json, std::string* answer_json, int answer_timeout_ms,
                           const std::wstring& pipe_name) {
    if (request_json.size() > CONTROL_MAX_PAYLOAD) return McpAnswer::kNotRunning;
    ControlMessage answer;
    unsigned long error = ERROR_SUCCESS;
    if (send_control_request(ControlMessageType::kMcpRequest, request_json, ControlMessageType::kMcpResult, &answer,
                             &error, CONTROL_TIMEOUT_MS, pipe_name, answer_timeout_ms)) {
        *answer_json = std::move(answer.payload);
        return McpAnswer::kAnswered;
    }
    // What connecting to the pipe reports; after that it is ERROR_TIMEOUT or a broken pipe.
    const bool not_connected = error == ERROR_FILE_NOT_FOUND || error == ERROR_SEM_TIMEOUT ||
                               error == ERROR_PIPE_BUSY || error == ERROR_ACCESS_DENIED;
    return not_connected ? McpAnswer::kNotRunning : McpAnswer::kUnknown;
}

} // namespace cxxime
