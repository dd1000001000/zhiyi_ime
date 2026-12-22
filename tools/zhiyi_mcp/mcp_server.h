// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The MCP side of zhiyi-mcp: answers the AI app's JSON-RPC messages with what zhiyi-server says. All
// checks, changes and records are in zhiyi-server; this program never starts it and touches no file.
#ifndef CXXIME_MCP_SERVER_H_
#define CXXIME_MCP_SERVER_H_

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

#include <json.hpp>

#include <cxxime/control_client.h>
#include <cxxime/mcp_control.h>

namespace cxxime {

class McpServer {
public:
    // The server's lists and results keep the order of their members.
    using Json = nlohmann::ordered_json;
    // One message without the line end. Never called twice at the same time.
    using Output = std::function<void(const std::string& line)>;

    McpServer(Output output, std::wstring pipe_name);

    void handle_line(const std::string& line);
    // A line that was too long to read.
    void reject_long_line();

private:
    void send(Json message);
    void send_result(const Json& id, Json result);
    void send_error(const Json& id, int code, const std::string& message);
    void send_tool_error(const Json& id, const char* code, const char* message);

    void initialize(const Json& id, const Json& params);
    void list_tools(const Json& id);
    void call_tool(const Json& id, const Json& params);

    McpAnswer ask(const Json& request, int timeout_ms, Json* answer);
    // Asks zhiyi-server for the open methods. False: no answer, the last list stays.
    bool refresh_tools();
    // The same, and tells the app when the list it was given has changed.
    bool refresh_tools_and_notify();
    void on_snapshot(const ConfigGeneration& generation);

    const Output output_;
    const std::wstring pipe_name_;
    std::mutex mutex_;  // the app's messages and the server's snapshots come on two threads
    std::string client_name_;
    Json tools_ = Json::array();
    bool listed_ = false;     // the app has asked for the list
    bool connected_ = false;  // this zhiyi-server has answered a "tools" request
    std::uint64_t server_epoch_ = 0;
    ControlClient control_;  // last: its thread uses the members above
};

} // namespace cxxime

#endif // CXXIME_MCP_SERVER_H_
