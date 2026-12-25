// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 记忆, a sub-page of 高级模型 (settings/web/playground/memory.js): the user's notes, which zhiyi-server keeps
// (ipc/include/cxxime/memory_control.h). Its two switches are in web_api_uni.cc. How to add messages: web_api_pages.h.
//
//   memory.list                        -> {notes, changes, limits, broken}
//   memory.add {text, global}          -> the new list, as from each of the next ones
//   memory.edit {id, old, text}
//   memory.setGlobal {id, old, global}
//   memory.delete {id, old}
//   memory.clear                       (the page asked first)
//   They act at once and fail with an error of memory_control.h, or "server" when zhiyi-server does not answer.

#include "web_api.h"
#include "web_api_pages.h"

#include <cstdint>
#include <ctime>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "basic_services.h"

namespace cxxime {
namespace settings {

namespace {

using Json = nlohmann::json;
using Send = std::function<bool(const std::string& request, std::string* answer)>;

// Test mode: made-up notes in memory, answered as zhiyi-server does.
class Sample {
public:
    explicit Sample(std::int64_t now) {
        const auto note = [now](int id, const char* text, bool global, bool automatic, int days) {
            return Json{{"id", id}, {"text", text}, {"global", global}, {"auto", automatic}, {"changed", now - days * 86400}};
        };
        notes_ = {note(1, "我叫章炜，在黔东南做旅游。", true, false, 4), note(2, "英文产品名保留原来的大小写。", true, false, 3),
                  note(3, "项目组的测试同事叫周梓萱。", false, true, 0), note(4, "现在在贵阳上班。", false, true, 1),
                  note(5, "团队用 Linear 管理任务，<b>周五</b>交周报。", false, false, 6)};
        const auto change = [now](const char* kind, const char* old_text, const char* new_text, int days) {
            return Json{{"time", now - days * 86400}, {"kind", kind}, {"old", old_text}, {"new", new_text}};
        };
        changes_ = {change("add", "", "项目组的测试同事叫周梓萱。", 0), change("change", "在凯里上班", "现在在贵阳上班。", 1),
                    change("delete", "每周五要交周报。", "", 3), change("add", "", "在凯里上班", 5),
                    change("add", "", "每周五要交周报。", 8), change("add", "", "喜欢喝茉莉花茶。", 9),
                    change("delete", "喜欢喝茉莉花茶。", "", 10)};
    }
    bool answer(const std::string& text, std::string* out) {
        const Json request = Json::parse(text);
        const std::string operation = request["operation"];
        Json reply = {{"ok", true}, {"revision", 1}};
        if (operation == "list") {
            reply.update({{"notes", notes_}, {"next", nullptr}, {"total", notes_.size()},
                          {"limits", {{"notes", 1000}, {"chars", 256}, {"global", 5}}}, {"broken", ""}});
        } else if (operation == "changes") {
            reply.update({{"changes", changes_}, {"next", nullptr}});
        } else if (operation == "clear") {
            notes_ = changes_ = Json::array();
        } else {
            if (operation != "add") {
                for (std::size_t i = 0; i < notes_.size(); ++i) {
                    if (notes_[i]["id"] == request["id"]) held_ = notes_[i], notes_.erase(i);
                }
            } else {
                held_ = {{"id", next_id_++}, {"global", request["global"]}};
            }
            if (operation == "set_global") {
                held_["global"] = request["global"];
            } else if (operation != "delete") {
                held_.update({{"text", request["text"]}, {"auto", false}, {"changed", std::time(nullptr)}});
            }
            if (operation != "delete") notes_.insert(notes_.begin(), held_);
        }
        *out = reply.dump();
        return true;
    }

private:
    Json notes_, changes_, held_;
    int next_id_ = 100;
};

// {ok, ...}; {error: "server"} when nothing came or it is no answer.
Json ask(const Send& send, const Json& request) {
    std::string text;
    Json answer = send(request.dump(), &text) ? Json::parse(text, nullptr, false) : Json();
    if (!answer.is_object() || !answer.contains("ok")) return {{"ok", false}, {"error", "server"}};
    return answer;
}

// All pages of the notes and of the changes. An edit in between starts it again.
Json whole_list(const Send& send) {
    for (int tries = 0; tries < 5; ++tries) {
        Json list, revision;
        bool same = true;
        for (const char* operation : {"list", "changes"}) {
            const std::string key = operation == std::string("list") ? "notes" : "changes";
            Json entries = Json::array();
            for (Json from = 0; same && !from.is_null();) {
                Json page = ask(send, {{"operation", operation}, {"from", from}});
                if (!page["ok"].get<bool>()) return page;
                if (revision.is_null()) {
                    revision = page["revision"];
                    list = {{"ok", true}, {"limits", page["limits"]}, {"broken", page["broken"]}};
                }
                same = page["revision"] == revision;
                for (Json& entry : page[key]) entries.push_back(std::move(entry));
                from = page["next"];
            }
            list[key] = std::move(entries);
        }
        if (same) return list;
    }
    return {{"ok", false}, {"error", "server"}};
}

class MemoryPage : public std::enable_shared_from_this<MemoryPage> {
public:
    explicit MemoryPage(WebApi& api) : api_(api), services_(basic_services()) {}

    void register_all() {
        const auto on = [this](const char* message, const char* operation) {
            api_.on(message, [self = shared_from_this(), operation = std::string(operation)](const Json& args, const WebBridge::Reply& reply) {
                Json request = args.is_object() ? args : Json::object();
                request["operation"] = operation;
                self->run(std::move(request), reply);
            });
        };
        on("memory.list", "list");
        on("memory.add", "add");
        on("memory.edit", "edit");
        on("memory.setGlobal", "set_global");
        on("memory.delete", "delete");
        on("memory.clear", "clear");
    }

private:
    void run(Json request, const WebBridge::Reply& reply) {
        if (api_.host().test_mode()) {
            if (!sample_) sample_ = std::make_shared<Sample>(std::time(nullptr));
            answer(work([sample = sample_](const std::string& text, std::string* out) { return sample->answer(text, out); }, request), reply);
            return;
        }
        WebApiHost* window = &api_.host();
        services_->run_worker([weak = weak_from_this(), window, services = services_, request = std::move(request), reply] {
            const Json result = work([&](const std::string& text, std::string* out) { return services->memory_request(text, out); }, request);
            if (weak.expired()) return;
            window->post_to_window([weak, result, reply] {
                if (const auto self = weak.lock()) self->answer(result, reply);
            });
        });
    }
    static Json work(const Send& send, const Json& request) {
        if (request["operation"] != "list") {
            Json done = ask(send, request);
            if (!done["ok"].get<bool>()) return done;
        }
        return whole_list(send);
    }
    void answer(Json result, const WebBridge::Reply& reply) {
        if (!result["ok"].get<bool>()) {
            const std::string error = result.value("error", std::string("invalid"));
            return reply.fail(error, error_text(error));
        }
        result.erase("ok");
        limits_ = result["limits"];
        reply.ok(result);
    }
    std::string error_text(const std::string& error) {
        const auto tr = [this](const char* key, const char* limit = nullptr) {
            std::string text = api_.host().text(key);
            const std::size_t at = limit && limits_.contains(limit) ? text.find("{0}") : std::string::npos;
            if (at != std::string::npos) text.replace(at, 3, limits_[limit].dump());
            return text;
        };
        if (error == "server") return tr("error.server_unavailable");
        if (error == "changed") return tr("playground.uni.memory_stale");
        if (error == "full") return tr("playground.uni.memory_full", "notes");
        if (error == "too_long") return tr("playground.uni.memory_too_long", "chars");
        if (error == "global_full") return tr("playground.uni.memory_global_full", "global");
        if (error == "global_long") return tr("playground.uni.memory_global_long");
        if (error == "not_written") return tr("playground.uni.memory_not_written");
        if (error == "unreadable") return tr("playground.uni.memory_unreadable");
        return tr("web.invalid_value");
    }

    WebApi& api_;
    std::shared_ptr<BasicServices> services_;
    std::shared_ptr<Sample> sample_;
    Json limits_ = Json::object();  // of the last list
};

}  // namespace

void register_memory_handlers(WebApi& api) { std::make_shared<MemoryPage>(api)->register_all(); }

}  // namespace settings
}  // namespace cxxime
