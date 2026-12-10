// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The message bridge between the WebView2 page and the settings program (dev/settings_web/
// DESIGN.md §5.1), without a window, so it is tested on its own (test/settings/web_bridge_test.cc):
//
//   page -> host   {"id": <number|string>, "type": "config.set", "args": {...}}
//   host -> page   {"id": ..., "ok": true, "result": ...}
//                  {"id": ..., "ok": false, "error": {"code": "bad_request", "text": "..."}}
//   host -> page   {"event": "config.changed", "data": ...}
//
// A handler answers through its Reply at once or later (work on another thread comes back to the
// window thread first: WebView2 is called on that thread only). A Reply answers once; one dropped
// without an answer answers "no_reply", so the page's promise never hangs.

#ifndef CXXIME_SETTINGS_WEB_BRIDGE_H_
#define CXXIME_SETTINGS_WEB_BRIDGE_H_

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <json.hpp>

namespace cxxime {
namespace settings {

class WebBridge {
public:
    using Send = std::function<void(const std::string& json)>;

    class Reply {
    public:
        Reply() = default;
        void ok(const nlohmann::json& result = nullptr) const;
        void fail(const std::string& code, const std::string& text = {}) const;
        bool answered() const;

    private:
        friend class WebBridge;
        struct State;
        std::shared_ptr<State> state_;
    };
    using Handler = std::function<void(const nlohmann::json& args, const Reply& reply)>;

    explicit WebBridge(Send send);

    void on(const std::string& type, Handler handler);
    bool handles(const std::string& type) const;
    std::vector<std::string> types() const;

    // A message from the page (its JSON text). Malformed ones are answered "bad_request" when they
    // have an id, else dropped; unknown types "unknown_type".
    void receive(const std::string& message);
    // An event for the page.
    void emit(const std::string& event, const nlohmann::json& data = nullptr) const;

private:
    std::shared_ptr<Send> send_;
    std::map<std::string, Handler> handlers_;
};

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_WEB_BRIDGE_H_
