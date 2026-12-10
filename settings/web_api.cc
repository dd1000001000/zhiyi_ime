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
    "https://modelscope.cn/",
    "https://www.modelscope.cn/",
    "https://developer.microsoft.com/microsoft-edge/webview2/",
    "https://developer.microsoft.com/en-us/microsoft-edge/webview2/",
    "https://developer.microsoft.com/zh-cn/microsoft-edge/webview2/",
    "https://github.com/deanxyuan/cxx-ime",  // About: the upstream project (CxxIME)
};

nlohmann::json choices_json(const std::vector<schemes::Choice>& choices) {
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

bool scheme_kind_of(const nlohmann::json& args, SchemeKind* kind) {
    if (!args.contains("kind") || !args["kind"].is_string()) return false;
    const std::string text = args["kind"].get<std::string>();
    if (text == "shuangpin") {
        *kind = SchemeKind::kShuangpin;
    } else if (text == "aux") {
        *kind = SchemeKind::kAuxCode;
    } else {
        return false;
    }
    return true;
}

}  // namespace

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
    // All 14 (settings_pages.h kWebPageIds order: the Voice page is the WebView2 window's own); the Win32
    // window stays for --legacy until the user switches.
    static const std::vector<std::string> pages = {"general",  "skin",     "fuzzy",   "keys",    "dictionary",
                                                   "wordlists", "phrases", "voice",   "learning", "models",
                                                   "advanced", "privacy",  "update",  "about"};
    return pages;
}

WebApi::WebApi(WebBridge& bridge, WebApiHost& host) : bridge_(bridge), host_(host) {
    register_handlers();
    // The page groups, one file each (web_api_pages.h).
    register_basic_handlers(*this);
    register_lists_handlers(*this);
    register_data_handlers(*this);
    register_models_handlers(*this);
}

void WebApi::add_table(SettingsTable table) {
    tables_.push_back(std::move(table));
}

void WebApi::add_view_part(std::function<void(nlohmann::json& view)> part) {
    view_parts_.push_back(std::move(part));
}

const SettingsTable* WebApi::table_of(const std::string& path) const {
    for (const SettingsTable& table : tables_) {
        if (std::find(table.paths.begin(), table.paths.end(), path) != table.paths.end()) return &table;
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

void WebApi::job_failed(const std::string& job, const std::string& code, const std::string& text) {
    if (jobs_.erase(job) == 0) return;
    bridge_.emit("job.done", {{"job", job}, {"ok", false}, {"error", {{"code", code}, {"text", text}}}});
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
    context.scheme_ok = [this](SchemeKind kind, const std::string& value) {
        const Config& draft = draft_.draft();
        const std::string& configured =
            kind == SchemeKind::kShuangpin ? draft.shuangpin_scheme : draft.advanced.aux_code_scheme;
        return schemes::index_of(host_.scheme_choices(kind, configured), value) >= 0;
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
        for (const std::string& path : table.paths) {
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

void WebApi::navigate(const std::string& page) {
    bridge_.emit("app.navigate", {{"page", web_page_index(page) >= 0 ? page : std::string(web_page_id(0))}});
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
        const Config& draft = draft_.draft();
        nlohmann::json languages = nlohmann::json::array({{{"v", "auto"}}});
        for (const auto& language : host_.languages()) {
            languages.push_back({{"v", language.first}, {"name", language.second}});
        }
        nlohmann::json& options = view["options"];
        options["engine.shuangpin_scheme"] =
            choices_json(host_.scheme_choices(SchemeKind::kShuangpin, draft.shuangpin_scheme));
        options["advanced.aux_code_scheme"] =
            choices_json(host_.scheme_choices(SchemeKind::kAuxCode, draft.advanced.aux_code_scheme));
        options["ui.language"] = languages;
        view["auxStatus"] = host_.aux_status(draft.advanced.aux_code_scheme);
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
    bridge_.on("app.openLegacy", [this](const nlohmann::json& args, const WebBridge::Reply& reply) {
        // A WebView2 page id; the Win32 window has no Voice page: its Models page has the voice row.
        const std::string page = legacy_page_for(args.value("page", std::string()));
        if (page.empty()) return reply.fail("bad_request");
        if (saving_) return reply.fail("busy");
        if (!host_.open_legacy(page)) return reply.fail("failed", host_.text("web.legacy_failed"));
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
        const SettingsTable* table = table_of(path);
        const general::SetError error =
            table ? table->set(draft_.draft(), path, args["value"]) : general::SetError::kUnknownPath;
        if (error != general::SetError::kNone) {
            return reply.fail(general::error_code(error), host_.text("web.invalid_value"));
        }
        nlohmann::json result = nlohmann::json::object();
        if (path == "ui.settings_theme") host_.theme_changed(stored_settings_theme(draft_.draft().settings_theme));
        if (path == "ui.language") {
            // Like the Win32 page: the window speaks the new language at once; saved with Apply.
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
    const auto scheme_dialog = [this](bool manage) {
        return [this, manage](const nlohmann::json& args, const WebBridge::Reply& reply) {
            SchemeKind kind = SchemeKind::kShuangpin;
            if (!scheme_kind_of(args, &kind)) return reply.fail("bad_request");
            if (saving_ || dialog_open_) return reply.fail("busy");
            dialog_open_ = true;
            host_.run_scheme_dialog(manage, kind, draft_, [this, reply] {
                dialog_open_ = false;
                reply.ok({{"view", view()}});
            });
        };
    };
    bridge_.on("scheme.import", scheme_dialog(false));
    bridge_.on("scheme.manage", scheme_dialog(true));
    bridge_.on("app.searchStrings", [this](const nlohmann::json&, const WebBridge::Reply& reply) {
        reply.ok({{"zh-CN", host_.strings_for("zh-CN")}, {"en-US", host_.strings_for("en-US")}});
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
