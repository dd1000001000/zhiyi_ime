// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "mcp_server.h"

#include <utility>

#include <cxxime/control_protocol.h>
#include <cxxime/version.h>

namespace cxxime {
namespace {

using Json = McpServer::Json;

constexpr char kLatestProtocol[] = "2025-11-25";
constexpr char kOlderProtocol[] = "2025-06-18";

constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;

constexpr int kMaxDepth = 32;
constexpr std::size_t kMaxClientNameBytes = 1000;

constexpr char kInstructions[] =
    "Zhiyi (知意输入法) is an input method (IME) for Windows: Chinese, English and more. Use these tools when "
    "the user wants to see or change its settings: font size, layout, skins, Shuangpin, fuzzy pinyin, Wubi, "
    "emoji, keys, voice input, translation, plugins, startup. Privacy settings can be seen, but only the user "
    "changes them. Start with list_settings. The user decides which tools are open, in Zhiyi Settings > 实验室 "
    "(Playground). If a tool is missing, or there are none, tell the user to open it there and do not edit "
    "Zhiyi's files instead. After opening one, the user may have to reconnect this server.";

constexpr char kNotRunning[] =
    "Zhiyi is not running. Ask the user to switch to the Zhiyi input method (知意输入法), then try again. If "
    "Zhiyi was updated just now, the user should restart the computer.";
constexpr char kUnknownResult[] =
    "Zhiyi did not answer. The change may have been made: look at list_changes or list_settings first, do not "
    "simply try again.";
constexpr char kTooMany[] = "The request is over 64 KB. Send fewer changes at a time.";

std::string string_member(const Json& object, const char* name) {
    const auto it = object.find(name);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

Json object_member(const Json& object, const char* name) {
    const auto it = object.find(name);
    return it != object.end() && it->is_object() ? *it : Json::object();
}

std::string cut_utf8(std::string text, std::size_t max_bytes) {
    if (text.size() <= max_bytes) return text;
    while (max_bytes > 0 && (static_cast<unsigned char>(text[max_bytes]) & 0xC0) == 0x80) --max_bytes;
    text.resize(max_bytes);
    return text;
}

Json tool_result(const std::string& text) {
    // Not nested braces: a list of one object would be taken for the object.
    Json content = Json::array();
    content.push_back({{"type", "text"}, {"text", text}});
    Json result = Json::object();
    result["content"] = std::move(content);
    return result;
}

Json tool_error(const Json& error) {
    Json result = tool_result(error.dump());
    result["isError"] = true;
    return result;
}

} // namespace

McpServer::McpServer(Output output, std::wstring pipe_name)
    : output_(std::move(output)), pipe_name_(std::move(pipe_name)) {}

void McpServer::handle_line(const std::string& line) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool too_deep = false;
    const auto check_depth = [&too_deep](int depth, Json::parse_event_t, Json&) {
        if (depth > kMaxDepth) too_deep = true;
        return depth <= kMaxDepth;
    };
    const Json message = Json::parse(line, check_depth, false);
    if (message.is_discarded()) return send_error(nullptr, kParseError, "Parse error");
    if (!message.is_object()) return send_error(nullptr, kInvalidRequest, "Invalid request");

    const auto id_member = message.find("id");
    const bool has_id = id_member != message.end();
    const bool good_id = has_id && (id_member->is_string() || id_member->is_number_integer());
    const Json id = good_id ? *id_member : Json(nullptr);
    if (!message.contains("method") && (message.contains("result") || message.contains("error"))) return;
    const std::string method = string_member(message, "method");
    if (string_member(message, "jsonrpc") != "2.0" || method.empty() || has_id != good_id || too_deep) {
        return send_error(id, kInvalidRequest, "Invalid request");
    }
    if (!has_id) return;  // a notification: none needs anything done

    const Json params = object_member(message, "params");
    if (method == "initialize") return initialize(id, params);
    if (method == "ping") return send_result(id, Json::object());
    if (method == "tools/list") return list_tools(id);
    if (method == "tools/call") return call_tool(id, params);
    send_error(id, kMethodNotFound, "Method not found");
}

void McpServer::reject_long_line() {
    std::lock_guard<std::mutex> lock(mutex_);
    send_error(nullptr, kInvalidRequest, "The message is too long");
}

void McpServer::send(Json message) {
    output_(message.dump());
}

void McpServer::send_result(const Json& id, Json result) {
    send({{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}});
}

void McpServer::send_error(const Json& id, int code, const std::string& message) {
    send({{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}});
}

void McpServer::initialize(const Json& id, const Json& params) {
    client_name_ = cut_utf8(string_member(object_member(params, "clientInfo"), "name"), kMaxClientNameBytes);
    const std::string asked = string_member(params, "protocolVersion");
    send_result(id, {{"protocolVersion", asked == kOlderProtocol ? kOlderProtocol : kLatestProtocol},
                     {"capabilities", {{"tools", {{"listChanged", true}}}}},
                     {"serverInfo", {{"name", "zhiyi"}, {"title", "Zhiyi (知意输入法)"}, {"version", CXXIME_VERSION_STRING}}},
                     {"instructions", kInstructions}});
    // Only now: the requests carry the app's name.
    if (!control_.is_running()) {
        control_.start([this](ConfigGeneration generation, const std::string&) { on_snapshot(generation); },
                       pipe_name_);
    }
}

void McpServer::list_tools(const Json& id) {
    refresh_tools();
    listed_ = true;
    send_result(id, {{"tools", tools_}});
}

void McpServer::send_tool_error(const Json& id, const char* code, const char* message) {
    send_result(id, tool_error({{"code", code}, {"message", message}}));
}

void McpServer::call_tool(const Json& id, const Json& params) {
    const std::string name = string_member(params, "name");
    if (name.empty() || (params.contains("arguments") && !params["arguments"].is_object())) {
        return send_error(id, kInvalidParams, "Invalid params");
    }
    const Json request = {{"operation", "call"},
                          {"client", client_name_},
                          {"name", name},
                          {"arguments", object_member(params, "arguments")}};
    if (request.dump().size() > CONTROL_MAX_PAYLOAD) return send_tool_error(id, "too_many", kTooMany);

    // A server from before these messages does not answer them: find out with a short wait.
    if (!connected_ && !refresh_tools_and_notify()) return send_tool_error(id, "not_running", kNotRunning);
    Json answer;
    const McpAnswer state = ask(request, CONTROL_SAVE_TIMEOUT_MS, &answer);
    if (state == McpAnswer::kNotRunning) {
        connected_ = false;
        return send_tool_error(id, "not_running", kNotRunning);
    }
    if (state == McpAnswer::kUnknown) return send_tool_error(id, "unknown_result", kUnknownResult);
    if (answer.contains("result")) return send_result(id, tool_result(answer["result"].dump()));
    const Json error = object_member(answer, "error");
    if (error.empty()) return send_tool_error(id, "unknown_result", kUnknownResult);
    if (string_member(error, "code") == "unknown_method") {
        return send_error(id, kInvalidParams, string_member(error, "message"));
    }
    send_result(id, tool_error(error));
}

McpAnswer McpServer::ask(const Json& request, int timeout_ms, Json* answer) {
    std::string text;
    const McpAnswer state = send_mcp_request(request.dump(), &text, timeout_ms, pipe_name_);
    if (state != McpAnswer::kAnswered) return state;
    *answer = Json::parse(text, nullptr, false);
    return answer->is_object() ? McpAnswer::kAnswered : McpAnswer::kUnknown;
}

bool McpServer::refresh_tools() {
    Json request = {{"operation", "tools"}, {"client", client_name_}};
    if (!connected_) request["connected"] = true;
    Json answer;
    const McpAnswer state = ask(request, CONTROL_TIMEOUT_MS, &answer);
    if (state == McpAnswer::kNotRunning) connected_ = false;
    if (state != McpAnswer::kAnswered || !answer.contains("tools") || !answer["tools"].is_array()) return false;
    connected_ = true;
    tools_ = std::move(answer["tools"]);
    return true;
}

bool McpServer::refresh_tools_and_notify() {
    const Json before = tools_;
    const bool answered = refresh_tools();
    if (listed_ && tools_ != before) {
        send({{"jsonrpc", "2.0"}, {"method", "notifications/tools/list_changed"}});
    }
    return answered;
}

void McpServer::on_snapshot(const ConfigGeneration& generation) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (server_epoch_ != 0 && server_epoch_ != generation.server_epoch) connected_ = false;
    server_epoch_ = generation.server_epoch;
    refresh_tools_and_notify();
}

} // namespace cxxime
