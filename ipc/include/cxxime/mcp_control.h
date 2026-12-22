// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Requests about settings an AI app sees and changes (kMcpRequest / kMcpResult): zhiyi-mcp asks for the
// open methods and calls one, the Playground page asks for the changes made. Both ways the payload is a
// JSON object. The request has "operation":
//
//   {"operation": "tools", "client": <the app's name>, "connected": true}
//       connected: the first request of this connection (left out later)
//   {"operation": "call", "client": ..., "name": "change_typing", "arguments": {...}}
//   {"operation": "history", "skip": 0, "limit": 5}
#ifndef CXXIME_MCP_CONTROL_H_
#define CXXIME_MCP_CONTROL_H_

#include <string>

namespace cxxime {

enum class McpAnswer {
    kAnswered,
    kNotRunning,  // nothing was sent: no server, or the request is over CONTROL_MAX_PAYLOAD
    kUnknown,     // sent (perhaps in part) and not answered: a call may have changed something
};

// Waits up to CONTROL_TIMEOUT_MS for the server and `answer_timeout_ms` for its answer. A server from
// before these messages does not answer: ask for "tools" with CONTROL_TIMEOUT_MS before a call.
McpAnswer send_mcp_request(const std::string& request_json, std::string* answer_json, int answer_timeout_ms,
                           const std::wstring& pipe_name = L"");

} // namespace cxxime

#endif // CXXIME_MCP_CONTROL_H_
