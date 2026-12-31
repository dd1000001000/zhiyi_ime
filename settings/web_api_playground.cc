// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The Playground page (settings/web/pages/playground.js, one card per experiment) and the Advanced page's MCP card
// (settings/web/playground/mcp.js): the switches of playground.mcp, how an AI app connects to
// zhiyi-mcp.exe, and the changes AI made, which zhiyi-server keeps. How to add messages: web_api_pages.h.
//
//   playground.history {skip, limit} -> {changes, more, last_connection}   zhiyi-server's answer to "history"
//       (ipc/include/cxxime/mcp_control.h); fails with "not_running" when it does not answer
//   playground.copy {what: command|json}   the path of zhiyi-mcp.exe, or the block an AI app's JSON file takes
//   view: view["playground"]["mcp"] = {methods: [{name, write, title}], program, shown, step}

#include "web_api.h"
#include "web_api_pages.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "basic_services.h"
#include "mcp_methods.h"

namespace cxxime {
namespace settings {

namespace {

using Json = nlohmann::json;

constexpr char kEnable[] = "playground.mcp.enable";
constexpr char kMethods[] = "playground.mcp.methods.";

struct Playground {
    WebApi* api = nullptr;
    std::shared_ptr<BasicServices> services;

    std::string program() const {
        if (api->host().test_mode()) return "C:\\Program Files\\ZhiyiIME\\zhiyi-mcp.exe";
        return services->mcp_program();
    }
};

// Not in settings_tables.h: AI must not reach its own switches.
SettingsTable mcp_table() {
    const auto method_of = [](const std::string& path) { return path.substr(sizeof(kMethods) - 1); };
    SettingsTable table;
    table.paths = {kEnable};
    for (const McpMethod& method : mcp_methods()) table.paths.push_back(kMethods + std::string(method.name));
    table.value = [method_of](const Config& config, const std::string& path) -> Json {
        if (path == kEnable) return config.mcp.enable;
        const auto found = config.mcp.methods.find(method_of(path));
        return found != config.mcp.methods.end() && found->second;
    };
    table.enabled = [](const Config& config, const std::string& path) { return path == kEnable || config.mcp.enable; };
    table.set = [method_of](Config& config, const std::string& path, const Json& value) {
        if (!value.is_boolean()) return general::SetError::kWrongType;
        if (path == kEnable) {
            config.mcp.enable = value.get<bool>();
            return general::SetError::kNone;
        }
        if (!config.mcp.enable) return general::SetError::kDisabled;
        config.mcp.methods[method_of(path)] = value.get<bool>();
        return general::SetError::kNone;
    };
    return table;
}

// The same for every app; ordered_json keeps the usual order of the members.
std::string connection_json(const std::string& program) {
    nlohmann::ordered_json server;
    server["type"] = "stdio";
    server["command"] = program;
    server["args"] = nlohmann::ordered_json::array();
    nlohmann::ordered_json block;
    block["mcpServers"]["zhiyi"] = std::move(server);
    return block.dump(2);
}

// Test mode: seven made-up changes.
Json sample_history(WebApiHost& host, int skip, int limit) {
    constexpr int kCount = 7;
    Json changes = Json::array();
    for (int i = skip; i < std::min(kCount, skip + limit); ++i) {
        const bool vertical = i % 2 != 0;
        const std::string horizontal_text = host.text("general.horizontal");
        const std::string vertical_text = host.text("general.vertical");
        changes.push_back({{"time", "2026-12-22 14:0" + std::to_string(kCount - i) + ":31"},
                           {"client", "claude-ai"},
                           {"method", "change_appearance"},
                           {"items", Json::array({{{"page", "skin"},
                                                   {"name", "style.layout"},
                                                   {"title", host.text("general.layout")},
                                                   {"old", vertical ? "horizontal" : "vertical"},
                                                   {"new", vertical ? "vertical" : "horizontal"},
                                                   {"old_text", vertical ? horizontal_text : vertical_text},
                                                   {"new_text", vertical ? vertical_text : horizontal_text}}})}});
    }
    return {{"changes", std::move(changes)},
            {"more", std::max(0, kCount - skip - limit)},
            {"last_connection", {{"time", "2026-12-22 14:01:05"}, {"client", "claude-ai"}}}};
}

}  // namespace

void register_playground_handlers(WebApi& api) {
    auto self = std::make_shared<Playground>();
    self->api = &api;
    self->services = basic_services();

    api.add_table(mcp_table());
    api.add_view_part([self](Json& view) {
        Json methods = Json::array();
        for (const McpMethod& method : mcp_methods()) {
            methods.push_back({{"name", method.name}, {"write", method.write}, {"title", method.title_key}});
        }
        const Config& config = self->api->draft().draft();
        view["playground"]["mcp"] = {{"methods", std::move(methods)},
                                     {"program", self->program()},
                                     {"shown", config.mcp.history_shown},
                                     {"step", config.mcp.changes_per_reply}};
    });

    api.on("playground.history", [self](const Json& args, const WebBridge::Reply& reply) {
        const int skip = args.at("skip").get<int>();
        const int limit = args.at("limit").get<int>();
        if (skip < 0 || limit < 1) return reply.fail("bad_request");
        WebApiHost* window = &self->api->host();
        if (window->test_mode()) return reply.ok(sample_history(*window, skip, limit));
        const std::string request = Json{{"operation", "history"}, {"skip", skip}, {"limit", limit}}.dump();
        std::weak_ptr<Playground> weak = self;
        std::shared_ptr<BasicServices> services = self->services;
        services->run_worker([weak, window, services, request, reply] {
            std::string text;
            const bool answered = services->mcp_history(request, &text);
            if (weak.expired()) return;
            window->post_to_window([weak, answered, text, reply] {
                if (weak.expired()) return;
                const Json answer = answered ? Json::parse(text, nullptr, false) : Json();
                if (!answer.is_object() || !answer.contains("changes")) return reply.fail("not_running");
                reply.ok(answer);
            });
        });
    });

    api.on("playground.copy", [self](const Json& args, const WebBridge::Reply& reply) {
        const std::string what = args.value("what", std::string());
        if (what != "command" && what != "json") return reply.fail("bad_request");
        const std::string text = what == "json" ? connection_json(self->program()) : self->program();
        WebApiHost& host = self->api->host();
        if (host.test_mode()) return reply.ok({{"testMode", true}, {"text", text}});  // not the user's clipboard
        if (!self->services->copy_text(host.native_window(), text)) {
            return reply.fail("failed", host.text("playground.mcp.copy_failed"));
        }
        reply.ok();
    });

    register_uni_handlers(api);
    register_memory_handlers(api);
}

}  // namespace settings
}  // namespace cxxime
