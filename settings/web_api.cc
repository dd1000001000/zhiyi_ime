// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "web_api.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "settings_pages.h"
#include "settings_theme.h"
#include "web_api_pages.h"

namespace cxxime {
namespace settings {
namespace {

// DESIGN §4.4: the project's pages, the offline packages, Microsoft's WebView2 page.
constexpr const char* kAllowedUrlPrefixes[] = {
    "https://github.com/dd1000001000/",
    "https://dd1000001000.github.io/zhiyi_ime/",  // About: the official website
    "https://modelscope.cn/",
    "https://www.modelscope.cn/",
    "https://developer.microsoft.com/microsoft-edge/webview2/",
    "https://developer.microsoft.com/en-us/microsoft-edge/webview2/",
    "https://developer.microsoft.com/zh-cn/microsoft-edge/webview2/",
    "https://github.com/deanxyuan/cxx-ime",  // About: the upstream project (CxxIME)
    // The Traditional data's sources (Zhuyin / Jyutping panels, About; ZHUYIN_JYUTPING_DESIGN §10).
    "https://github.com/chewing/libchewing-data/",
    "https://github.com/rime/rime-cantonese/",
    "https://words.hk/faiman/analysis/",
    // Their licences (About).
    "https://creativecommons.org/licenses/by/4.0/",
    "https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html",
};

}  // namespace

nlohmann::json scheme_choices_json(const std::vector<schemes::Choice>& choices) {
    nlohmann::json out = nlohmann::json::array();
    for (const schemes::Choice& choice : choices) {
        nlohmann::json item = {{"v", choice.ref}};
        if (!choice.label_key.empty()) item["key"] = choice.label_key;
        if (!choice.name.empty()) item["name"] = choice.name;
        if (choice.imported) item["imported"] = true;
        if (choice.missing) item["missing"] = true;
        out.push_back(std::move(item));
    }
    return out;
}


bool allowed_url(const std::string& url) {
    // No spaces, quotes or control characters (the shell gets it), and no "user@" part.
    for (const unsigned char c : url) {
        if (c <= 0x20 || c == 0x7F || c == '"' || c == '\\' || c == '<' || c == '>') return false;
    }
    const std::size_t scheme_end = url.find("://");
    if (scheme_end != std::string::npos) {
        const std::size_t host_end = url.find('/', scheme_end + 3);
        if (url.substr(scheme_end + 3, host_end - scheme_end - 3).find('@') != std::string::npos) return false;
    }
    for (const char* prefix : kAllowedUrlPrefixes) {
        if (url.rfind(prefix, 0) == 0) return true;
    }
    return false;
}

const std::vector<std::string>& ported_pages() {
    // All 15, in settings_pages.h kWebPageIds order.
    static const std::vector<std::string> pages = {"input",    "general",  "skin",    "keys",    "dictionary",
                                                   "wordlists", "phrases", "voice",   "learning", "models",
                                                   "advanced", "profile",  "privacy", "update",  "about"};
    return pages;
}

WebApi::WebApi(WebBridge& bridge, WebApiHost& host) : bridge_(bridge), host_(host) {
    register_handlers();
    // The page groups, one file each (web_api_pages.h).
    register_basic_handlers(*this);
    register_lists_handlers(*this);
    register_data_handlers(*this);
    register_models_handlers(*this);
    register_input_handlers(*this);  // after basic: it reuses the aux lead key's items
    register_tables_handlers(*this);  // issue #76: the shape-code tables of the same page
    register_profile_handlers(*this);  // issue #78
}

void WebApi::add_table(SettingsTable table) {
    tables_.push_back(std::move(table));
}

general::SetError WebApi::set(const std::string& path, const nlohmann::json& value) {
    const SettingsTable* table = table_of(path);
    return table ? table->set(draft_.draft(), path, value) : general::SetError::kUnknownPath;
}

void WebApi::add_view_part(std::function<void(nlohmann::json& view)> part) {
    view_parts_.push_back(std::move(part));
}

const SettingsTable* WebApi::table_of(const std::string& path) const {
    for (const SettingsTable& table : tables_) {
        const std::vector<std::string> paths = table.paths_of(draft_.draft());
        if (std::find(paths.begin(), paths.end(), path) != paths.end()) return &table;
    }
    return nullptr;
}

std::string WebApi::start_job(std::function<void()> cancel) {
    const std::string job = "j" + std::to_string(next_job_++);
    jobs_[job] = std::move(cancel);
    return job;
}

void WebApi::job_progress(const std::string& job, nlohmann::json data) {
    if (!job_running(job)) return;
    if (!data.is_object()) data = {{"value", data}};
    data["job"] = job;
    bridge_.emit("job.progress", data);
}

void WebApi::job_done(const std::string& job, nlohmann::json result) {
    if (jobs_.erase(job) == 0) return;
    bridge_.emit("job.done", {{"job", job}, {"ok", true}, {"result", std::move(result)}});
}

void WebApi::job_failed(const std::string& job, const std::string& code, const std::string& text, nlohmann::json more) {
    if (jobs_.erase(job) == 0) return;
    more["code"] = code;
    more["text"] = text;
    bridge_.emit("job.done", {{"job", job}, {"ok", false}, {"error", std::move(more)}});
}

bool WebApi::load() {
    Config config;
    if (!host_.read_config(config)) return false;
    draft_.load(std::move(config));
    return true;
}

general::SetContext WebApi::set_context() {
    general::SetContext context;
    context.language_ok = [this](const std::string& code) {
        for (const auto& language : host_.languages()) {
            if (language.first == code) return true;
        }
        return false;
    };
    return context;
}

nlohmann::json WebApi::view() {
    const Config& draft = draft_.draft();
    const Config& loaded = draft_.loaded();
    nlohmann::json values = nlohmann::json::object();
    nlohmann::json enabled = nlohmann::json::object();
    nlohmann::json dirty = nlohmann::json::array();
    for (const SettingsTable& table : tables_) {
        for (const std::string& path : table.paths_of(draft)) {
            nlohmann::json value = table.value(draft, path);
            if (value != table.value(loaded, path)) dirty.push_back(path);
            values[path] = std::move(value);
            enabled[path] = !table.enabled || table.enabled(draft, path);
        }
    }
    nlohmann::json view = {
        {"values", std::move(values)},
        {"enabled", std::move(enabled)},
        {"dirty", std::move(dirty)},
        {"dirtyAny", draft_.dirty()},
        {"options", nlohmann::json::object()},
    };
    for (const auto& part : view_parts_) part(view);
    view["saving"] = saving_;
    return view;
}

void WebApi::refresh_from_disk() {
    if (saving_) return;  // the save reads them itself and answers with the view
    Config disk;
    if (!host_.read_config(disk)) return;
    const std::string theme_before = stored_settings_theme(draft_.draft().settings_theme);
    draft_.refresh(std::move(disk));
    const std::string theme_now = stored_settings_theme(draft_.draft().settings_theme);
    if (theme_now != theme_before) host_.theme_changed(theme_now);
    bridge_.emit("config.changed", view());
}

void WebApi::input_state_changed() {
    if (saving_) return;  // the save answers with a view that has the new state
    refresh_from_disk();
    const nlohmann::json now = view();
    if (now.contains("input")) bridge_.emit("input.now", now["input"]["now"]);
}

void WebApi::navigate(const std::string& page) {
    bridge_.emit("app.navigate", {{"page", std::string(web_page_id(web_page_index(page)))}});
}

std::string WebApi::save_error_text(const SaveResult& result) {
    std::string text = host_.text(result.error_key.empty() ? "error.save" : result.error_key);
    const std::size_t mark = text.find("{0}");
    if (mark != std::string::npos) text.replace(mark, 3, result.error_arg);
    if (!result.details.empty()) text += "\n\n" + host_.text("error.save_details") + "\n" + result.details;
    return text;
}

void WebApi::apply(const WebBridge::Reply& reply, bool close_after) {
    if (saving_) {
        reply.fail("busy");
        return;
    }
    // Keep what changed elsewhere (e.g. the taskbar menu) since the last load.
    Config disk;
    if (host_.read_config(disk)) draft_.refresh(std::move(disk));
    const std::string keys_error = switch_keys_error_key(draft_.draft());
    if (!keys_error.empty()) {
        reply.fail("invalid", host_.text(keys_error));
        return;
    }
    saving_ = true;
    auto saved = std::make_shared<Config>(draft_.draft());
    host_.save_async(saved->to_user_json(), [this, reply, saved, close_after](const SaveResult& result) {
        saving_ = false;
        if (!result.ok) {
            reply.fail("save_failed", save_error_text(result));
            return;
        }
        // What was saved is what the files hold now (the page could not change meanwhile: it waits).
        draft_.loaded() = *saved;
        reply.ok({{"view", view()}});
        if (close_after) host_.close_window();
    });
}

void WebApi::register_handlers() {
    // The General page (INVENTORY §3.1): its settings and lists.
    SettingsTable general_table;
    general_table.paths = general::paths();
    general_table.value = [](const Config& config, const std::string& path) { return general::value(config, path); };
    general_table.enabled = [](const Config& config, const std::string& path) { return general::enabled(config, path); };
    general_table.set = [this](Config& config, const std::string& path, const nlohmann::json& value) {
        return general::set(config, path, value, set_context());
    };
    add_table(std::move(general_table));
    add_view_part([this](nlohmann::json& view) {
        nlohmann::json languages = nlohmann::json::array({{{"v", "auto"}}});
        for (const auto& language : host_.languages()) {
            languages.push_back({{"v", language.first}, {"name", language.second}});
        }
        view["options"]["ui.language"] = languages;
    });

    bridge_.on("app.init", [this](const nlohmann::json&, const WebBridge::Reply& reply) {
        nlohmann::json result = host_.init_info();
        result["lang"] = host_.language();
        result["strings"] = host_.strings();
        result["ported"] = ported_pages();
        result["theme"] = stored_settings_theme(draft_.draft().settings_theme);
        result["view"] = view();
        reply.ok(result);
    });
    bridge_.on("app.ready", [this](const nlohmann::json&, const WebBridge::Reply& reply) {
        host_.page_ready();
        reply.ok();
    });
    bridge_.on("app.setSidebar", [this](const nlohmann::json& args, const WebBridge::Reply& reply) {
        if (!args.contains("collapsed") || !args["collapsed"].is_boolean()) return reply.fail("bad_request");
        host_.set_sidebar_collapsed(args["collapsed"].get<bool>());
        reply.ok();
    });
    bridge_.on("app.openUrl", [this](const nlohmann::json& args, const WebBridge::Reply& reply) {
        const std::string url = args.value("url", std::string());
        if (!allowed_url(url)) return reply.fail("not_allowed");
        if (!host_.open_url(url)) return reply.fail("failed", host_.text("web.open_failed"));
        reply.ok();
    });
    const auto close = [this](const nlohmann::json&, const WebBridge::Reply& reply) {
        if (saving_) return reply.fail("busy");
        reply.ok();
        host_.close_window();
    };
    bridge_.on("app.close", close);
    bridge_.on("config.cancel", close);
    bridge_.on("config.view", [this](const nlohmann::json&, const WebBridge::Reply& reply) { reply.ok(view()); });
    bridge_.on("config.set", [this](const nlohmann::json& args, const WebBridge::Reply& reply) {
        if (saving_) return reply.fail("busy");
        if (!args.contains("path") || !args["path"].is_string() || !args.contains("value")) {
            return reply.fail("bad_request");
        }
        const std::string path = args["path"].get<std::string>();
        const general::SetError error = set(path, args["value"]);
        if (error != general::SetError::kNone) {
            return reply.fail(general::error_code(error), host_.text("web.invalid_value"));
        }
        nlohmann::json result = nlohmann::json::object();
        if (path == "ui.settings_theme") host_.theme_changed(stored_settings_theme(draft_.draft().settings_theme));
        if (path == "ui.language") {
            // The window speaks the new language at once; saved with Apply.
            const std::string code = host_.resolve_language(draft_.draft().ui_language);
            if (code != host_.language()) {
                host_.load_language(code);
                host_.language_changed();
            }
            result["lang"] = host_.language();
            result["strings"] = host_.strings();
        }
        result["view"] = view();
        reply.ok(result);
    });
    bridge_.on("config.apply", [this](const nlohmann::json&, const WebBridge::Reply& reply) { apply(reply, false); });
    bridge_.on("config.ok", [this](const nlohmann::json&, const WebBridge::Reply& reply) {
        if (!draft_.dirty() && !saving_) {  // nothing to save: OK only closes
            reply.ok({{"view", view()}});
            host_.close_window();
            return;
        }
        apply(reply, true);
    });
    bridge_.on("app.searchStrings", [this](const nlohmann::json&, const WebBridge::Reply& reply) {
        reply.ok({{"zh-CN", host_.strings_for("zh-CN")},
                  {"zh-TW", host_.strings_for("zh-TW")},
                  {"en-US", host_.strings_for("en-US")}});
    });
    bridge_.on("job.cancel", [this](const nlohmann::json& args, const WebBridge::Reply& reply) {
        const std::string job = args.value("job", std::string());
        const auto found = jobs_.find(job);
        if (found == jobs_.end()) return reply.fail("unknown_job");
        reply.ok();
        if (found->second) {
            auto cancel = found->second;  // may end the job (job_done erases it)
            cancel();
        }
    });
}

}  // namespace settings
}  // namespace cxxime
