// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "web_bridge.h"

#include <utility>

namespace cxxime {
namespace settings {

struct WebBridge::Reply::State {
    std::weak_ptr<Send> send;
    nlohmann::json id;
    bool answered = false;

    void answer(nlohmann::json message) {
        if (answered) return;
        answered = true;
        message["id"] = id;
        if (const std::shared_ptr<Send> to = send.lock()) {
            (*to)(message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
        }
    }
    ~State() {
        // A handler that dropped its reply: the page's promise must not wait for ever.
        if (!answered) answer({{"ok", false}, {"error", {{"code", "no_reply"}, {"text", ""}}}});
    }
};

void WebBridge::Reply::ok(const nlohmann::json& result) const {
    if (state_) state_->answer({{"ok", true}, {"result", result}});
}

void WebBridge::Reply::fail(const std::string& code, const std::string& text) const {
    if (state_) state_->answer({{"ok", false}, {"error", {{"code", code}, {"text", text}}}});
}

bool WebBridge::Reply::answered() const {
    return state_ && state_->answered;
}

WebBridge::WebBridge(Send send) : send_(std::make_shared<Send>(std::move(send))) {}

void WebBridge::on(const std::string& type, Handler handler) {
    handlers_[type] = std::move(handler);
}

bool WebBridge::handles(const std::string& type) const {
    return handlers_.count(type) != 0;
}

std::vector<std::string> WebBridge::types() const {
    std::vector<std::string> out;
    for (const auto& entry : handlers_) out.push_back(entry.first);
    return out;
}

void WebBridge::receive(const std::string& message) {
    const nlohmann::json parsed = nlohmann::json::parse(message, nullptr, false);
    if (!parsed.is_object() || !parsed.contains("id")) return;  // nobody to answer
    Reply reply;
    reply.state_ = std::make_shared<Reply::State>();
    reply.state_->send = send_;
    const nlohmann::json& id = parsed["id"];
    if (!id.is_number_integer() && !id.is_string()) {
        reply.state_->id = nullptr;
        reply.fail("bad_request");
        return;
    }
    reply.state_->id = id;
    if (!parsed.contains("type") || !parsed["type"].is_string()) {
        reply.fail("bad_request");
        return;
    }
    const std::string type = parsed["type"].get<std::string>();
    const auto handler = handlers_.find(type);
    if (handler == handlers_.end()) {
        reply.fail("unknown_type");
        return;
    }
    const nlohmann::json args = parsed.contains("args") ? parsed["args"] : nlohmann::json::object();
    if (!args.is_object()) {
        reply.fail("bad_request");
        return;
    }
    try {
        handler->second(args, reply);
    } catch (const nlohmann::json::exception&) {
        // A handler reading an argument of the wrong type: the page's mistake, not a crash.
        if (!reply.answered()) reply.fail("bad_request");
    }
}

void WebBridge::emit(const std::string& event, const nlohmann::json& data) const {
    const nlohmann::json message = {{"event", event}, {"data", data}};
    (*send_)(message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

}  // namespace settings
}  // namespace cxxime
