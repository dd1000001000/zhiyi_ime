// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #62: the "Languages & input" page of the WebView2 settings window (settings/web/pages/
// input.js). How to add messages and settings: web_api_pages.h. The rules are in
// input_view_model.h.
//
// Settings (config.view / config.set, saved with Apply): input::paths() — languages.order / cycle / memory_scope,
//   languages.<l>.order / methods, engine.input_style, english.word_mode, languages.zh_hant.*,
//   methods.<l>.<m>.<field>. Traditional's only once its data is installed (view.input.hantReady).
//   methods.mixed.* too, which the page 高级模型 shows.
// Messages:
//   input.clearAppLanguages {confirmed: true}  forget the local per-app preferences immediately
//   input.uninstallHant {confirmed: true} -> {view, code}
//   input.installHant {source: "online" | "file", confirmed: true} -> {view, code}
//   input.copyFrom {lang, method, fromLang, fromMethod} -> {view}  "copy settings from" (pinyin methods)
//   input.reset {lang, method} -> {view}   the method's settings as in data\default.json (an
//     imported table: as its file gives them)
//   input.zhuyinKeys {layout} -> {keys}   the Zhuyin panel's keyboard (input::zhuyin_keyboard, from
//     data\zhuyin_layouts.json); {keys: {}} when it does not read
// View: options["methods.<l>.<m>.shuangpin_scheme" | ".aux_code_scheme" | ".aux_code_key" | ".aux_gather_key"],
//   auxStatusBy {<aux scheme>: line} for the schemes the methods use,
//   input {hantReady, hantMissing, tableImport, mixedOn, mixedKeyIssue, now: {language, method, mixed}} (hantReady: Traditional's data
//   installed, or the self-test / test mode; hantMissing: Traditional's built-in methods whose files
//   are not installed, their rows not shown (impl_shape.md §2.8); now: input_state.json and the saved
//   config; tableImport: input::kTableImportShown).

#include "web_api.h"
#include "web_api_pages.h"

#include <algorithm>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/data_path.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/hant_pack.h>
#include <cxxime/input_methods.h>
#include <cxxime/uni_model.h>
#include <cxxime/utf8_path.h>

#include "input_view_model.h"
#include "scheme_choices.h"
#include "tables_service.h"

namespace cxxime {
namespace settings {

namespace {

// The in-use manifest decides availability. Only a matching archive descriptor can offer a download.
struct Traditional {
    bool ready = false;
    bool busy = false;
    update::TranslatorFile archive;
    std::vector<std::string> missing;  // its built-in methods whose files are not installed (hidden)
    nlohmann::json pack = {{"state", "unavailable"}};
};

Traditional traditional(WebApiHost& host) {
    Traditional out;
    if (host.test_mode()) {
        out.ready = true;
        out.pack["state"] = "bundled";
        return out;
    }
    DictionaryManifest manifest;
    nlohmann::json lock;
    if (!host.input_manifest(manifest, lock)) return out;
    out.ready = hant_ready(manifest);
    if (out.ready) out.missing = hant_methods_not_installed(manifest);
    using Status = HantPackStatus;
    switch (manifest.hant_pack) {
    case Status::kBundled:
        out.pack["state"] = out.ready ? "bundled" : "unavailable";
        return out;
    case Status::kReady: {
        out.pack["state"] = out.ready ? "ready" : "damaged";
        std::uint64_t bytes = 0;
        for (const auto& file : manifest.files) {
            if (hant::layout().count(file.role)) bytes += file.size;
        }
        out.pack["installedBytes"] = bytes;
        break;
    }
    case Status::kMissing: out.pack["state"] = "missing"; break;
    case Status::kDamaged: out.pack["state"] = "damaged"; break;
    case Status::kIncompatible: out.pack["state"] = "incompatible"; break;
    }
    out.pack["version"] = manifest.hant_content_id.substr(0, 12);
    hant::Package package;
    const bool available = !out.ready && hant::parse_lock(std::move(lock), hant::Use::kSettings, &package) &&
                           package.id == manifest.hant_content_id;
    out.pack["canInstall"] = available;
    if (available) {
        out.archive = std::move(package.archive);
        out.pack["downloadBytes"] = out.archive.size;
        out.pack["spaceBytes"] = out.archive.size + package.bytes;
        out.pack["file"] = out.archive.file;
        out.pack["url"] = out.archive.url;
    }
    return out;
}

// input_state.json as zhiyi-server wrote it (null when there is none or it does not read).
nlohmann::json read_input_state() {
    std::ifstream file(utf8_to_wide_path(user_data_path("input_state.json")), std::ios::binary);
    if (!file) return nullptr;
    nlohmann::json state = nlohmann::json::parse(file, nullptr, false);
    return state.is_discarded() ? nlohmann::json(nullptr) : state;
}

// The whole of a file of the program's data folder ("" when it does not read).
std::string read_data_file(const char* name) {
    std::ifstream file(utf8_to_wide_path(data_path(name)), std::ios::binary);
    std::ostringstream text;
    if (file) text << file.rdbuf();
    return text.str();
}

// A language the page shows (Traditional only when hant).
bool language_arg(const nlohmann::json& args, const char* key, bool hant, Language* language) {
    if (!args.contains(key) || !args[key].is_string()) return false;
    const auto parsed = parse_language_id(args[key].get<std::string>());
    if (!parsed || *parsed == Language::kMixed || (*parsed == Language::kHant && !hant)) return false;
    *language = *parsed;
    return true;
}

std::string method_arg(const nlohmann::json& args, const char* key) {
    return args.contains(key) && args[key].is_string() ? args[key].get<std::string>() : std::string();
}

// Mixed has its own shortcut. Keep its flag even if Traditional was the only regular language.
bool remove_hant_from_cycle(Config& config) {
    auto& methods = config.input_methods;
    auto& cycle = methods.language_cycle;
    if (std::find(cycle.begin(), cycle.end(), Language::kHant) == cycle.end()) return false;
    auto remaining = usable_cycle(config, false);
    if (input::mixed_ticked(config)) remaining.push_back(Language::kMixed);
    cycle = std::move(remaining);
    methods.in_user_file = true;
    return true;
}

}  // namespace

void WebApi::uninstall_hant(std::function<void(int, const std::string&)> done) {
    Config disk;
    if (!host_.read_config(disk)) return done(-1, host_.text("error.save"));
    draft_.refresh(disk);
    const auto original = disk.input_methods.language_cycle;
    const bool changed = remove_hant_from_cycle(disk);
    // Block another save or a window close until the helper and any rollback finish.
    saving_ = true;
    auto finish = [this, done](int code, const std::string& error = {}) {
        saving_ = false;
        done(code, error);
    };
    auto removed = [this, original, changed, finish](int code) {
        if (code == 0) {
            remove_hant_from_cycle(draft_.loaded());
            remove_hant_from_cycle(draft_.draft());
            return finish(0);
        }
        if (!changed) return finish(code);
        // Re-read before rolling back so a change made during elevation survives.
        Config current;
        if (!host_.read_config(current)) current = draft_.loaded();
        current.input_methods.language_cycle = original;
        current.input_methods.in_user_file = true;
        host_.save_async(current.to_user_json(), [this, finish, code](const SaveResult& result) {
            if (!result.ok) {
                // Keep the original selection in the draft so Apply can retry the failed write.
                remove_hant_from_cycle(draft_.loaded());
                return finish(code, host_.text("input.hant_rollback_failed"));
            }
            finish(code);
        });
    };
    auto run = [this, removed] {
        host_.change_hant_async(WebApiHost::HantAction::kUninstall, {}, nullptr, removed);
    };
    if (!changed) return run();
    host_.save_async(disk.to_user_json(), [this, run, finish](const SaveResult& result) {
        if (!result.ok) return finish(-1, save_error_text(result));
        run();
    });
}

void register_input_handlers(WebApi& api) {
    WebApi* self = &api;
    auto data = std::make_shared<Traditional>(traditional(api.host()));

    SettingsFacts facts;
    facts.hant_ready = data->ready;
    facts.scheme_choices = [self](SchemeKind kind, const std::string& configured) {
        return self->host().scheme_choices(kind, configured);
    };
    const auto index = api.add_table(input_table(facts));
    api.refresh_input_manifest = [self, data, facts, index]() mutable {
        if (data->busy) return;
        *data = traditional(self->host());
        if (facts.hant_ready == data->ready) return;
        facts.hant_ready = data->ready;
        self->replace_table(index, input_table(facts));
        if (self->traditional_changed) self->traditional_changed(data->ready);
    };

    api.add_view_part([self, data](nlohmann::json& view) {
        const bool hant = data->ready;
        const Config& draft = self->draft().draft();
        nlohmann::json& options = view["options"];
        // The lead key's items say what it types on this keyboard (web_api_basic.cc, the same list).
        const nlohmann::json lead_keys =
            options.contains("advanced.aux_code_key") ? options["advanced.aux_code_key"] : nlohmann::json();
        const nlohmann::json gather_keys =
            options.contains("advanced.aux_gather_key") ? options["advanced.aux_gather_key"] : nlohmann::json();
        nlohmann::json aux_status = nlohmann::json::object();
        for (Language language : input::shown_languages(hant)) {
            for (const std::string& method : input::methods_of(draft, language)) {
                const std::string prefix = "methods." + std::string(language_id(language)) + "." + method + ".";
                const nlohmann::json scheme = input::value(draft, prefix + "shuangpin_scheme", hant);
                if (scheme.is_string()) {
                    options[prefix + "shuangpin_scheme"] = scheme_choices_json(
                        self->host().scheme_choices(SchemeKind::kShuangpin, scheme.get<std::string>()));
                }
                const nlohmann::json aux = input::value(draft, prefix + "aux_code_scheme", hant);
                if (!aux.is_string()) continue;
                const std::string aux_scheme = aux.get<std::string>();
                options[prefix + "aux_code_scheme"] =
                    scheme_choices_json(self->host().scheme_choices(SchemeKind::kAuxCode, aux_scheme));
                if (!lead_keys.is_null()) options[prefix + "aux_code_key"] = lead_keys;
                // Issue #93 (shuangpin): the gather key's items, but the lead key in use.
                const nlohmann::json lead = input::value(draft, prefix + "aux_code_key", hant);
                if (!gather_keys.is_null() && input::value(draft, prefix + "aux_gather_key", hant).is_string()) {
                    nlohmann::json gather = nlohmann::json::array();
                    for (const auto& item : gather_keys) {
                        if (item.value("v", std::string()) != lead) gather.push_back(item);
                    }
                    options[prefix + "aux_gather_key"] = std::move(gather);
                }
                if (!aux_status.contains(aux_scheme)) aux_status[aux_scheme] = self->host().aux_status(aux_scheme);
            }
        }
        view["auxStatusBy"] = std::move(aux_status);
        // In per-app mode preview the first usable language, including any pending reorder.
        const Config& saved = self->draft().loaded();
        const bool per_app = draft.input_methods.memory_scope == "app";
        const bool preview = per_app || saved.input_methods.memory_scope != draft.input_methods.memory_scope;
        const Config& shown = preview ? draft : saved;
        const bool draft_mixed = uni::mixed_ready(draft);
        auto pack = data->pack;
        const auto& cycle = draft.input_methods.language_cycle;
        const bool wants_hant = std::find(cycle.begin(), cycle.end(), Language::kHant) != cycle.end();
        pack["wanted"] = wants_hant;
        if (!hant && wants_hant && std::none_of(cycle.begin(), cycle.end(), [](Language l) {
                return l == Language::kEnglish || l == Language::kHans;
            })) {
            pack["fallback"] = std::string(language_id(usable_cycle(draft, false).front()));
        }
        pack["busy"] = data->busy;
        const char* mixed_issue = "";
        if (!usable_mixed_shortcut(draft).enabled()) {
            if (is_reserved_mixed_shortcut(draft.mixed_shortcut)) mixed_issue = "keys.mixed_reserved";
            else if (!draft.mixed_shortcut.enabled() || !is_valid_input_mode_shortcut(draft.mixed_shortcut)) {
                mixed_issue = "keys.mixed_required";
            } else {
                mixed_issue = "keys.mixed_conflict";
            }
        }
        view["input"] = {{"hantReady", hant},
                         {"hantMissing", data->missing},
                         {"hantPack", std::move(pack)},
                         {"tableImport", input::kTableImportShown},
                         {"mixedOn", draft_mixed && input::mixed_ticked(draft)},
                         {"mixedKeyIssue", mixed_issue},
                         {"now", input::now_json(shown, per_app ? nlohmann::json(nullptr) : read_input_state(), hant,
                                                  preview ? draft_mixed : uni::mixed_ready(saved))}};
    });

    api.on("input.uninstallHant", [self, data](const nlohmann::json& args, const WebBridge::Reply& reply) {
        if (self->saving() || data->busy) return reply.fail("busy");
        if (self->host().test_mode()) return reply.fail("test_mode");
        if (args.size() != 1 || !args.contains("confirmed") || args["confirmed"] != true)
            return reply.fail("bad_request");
        self->refresh_input_manifest();
        if (data->pack["state"] != "ready") return reply.fail("unavailable");
        data->busy = true;
        self->uninstall_hant([self, data, reply](int code, const std::string& error) {
            data->busy = false;
            self->refresh_input_manifest();
            if (!error.empty()) {
                self->bridge().emit("config.changed", self->view());
                return reply.fail("save_failed", error);
            }
            reply.ok({{"view", self->view()}, {"code", code}});
        });
    });

    api.on("input.installHant", [self, data](const nlohmann::json& args, const WebBridge::Reply& reply) {
        if (self->saving() || data->busy) return reply.fail("busy");
        if (self->host().test_mode()) return reply.fail("test_mode");
        if (args.size() != 2 || !args.contains("confirmed") || args["confirmed"] != true ||
            !args.contains("source") || (args["source"] != "online" && args["source"] != "file")) {
            return reply.fail("bad_request");
        }
        self->refresh_input_manifest();
        if (!data->pack.value("canInstall", false)) return reply.fail("unavailable");
        data->busy = true;
        const bool online = args["source"] == "online";
        const auto download = online ? std::make_shared<WebApiHost::HantDownload>() : nullptr;
        const auto job = online ? self->start_job([download] { download->cancel = true; }) : std::string{};
        auto finish = [self, data, reply, job](int code) {
            data->busy = false;
            self->refresh_input_manifest();
            if (code == 0 && !data->ready) code = 11;
            nlohmann::json result{{"view", self->view()}, {"code", code}};
            if (job.empty()) reply.ok(result);
            else self->job_done(job, std::move(result));
        };
        if (online) {
            download->archive = data->archive;
            download->progress = [self, job](std::uint64_t done, std::uint64_t total) {
                const std::string text = total ? std::to_string(done / 1000000) + " / " +
                    std::to_string((total + 999999) / 1000000) + " MB" : self->host().text("input.hant_busy");
                self->job_progress(job, {{"done", done}, {"total", total}, {"text", text}, {"installing", total == 0}});
            };
            reply.ok({{"job", job}});
            return self->host().change_hant_async(WebApiHost::HantAction::kInstall, {}, download, finish);
        }
        WebApiHost::FilePick pick;
        pick.title_key = "input.hant_zip_title";
        pick.filters = {{"input.hant_zip_filter", L"*.zip"}};
        pick.start_in_downloads = true;
        self->host().pick_file(pick, [self, finish](bool picked, const std::wstring& path) {
            if (!picked || path.empty()) return finish(-2);  // never fall back to an online install
            self->host().change_hant_async(WebApiHost::HantAction::kInstall, path, nullptr, finish);
        });
    });

    api.on("input.clearAppLanguages", [self](const nlohmann::json& args, const WebBridge::Reply& reply) {
        if (self->saving()) return reply.fail("busy");
        if (!args.contains("confirmed") || args["confirmed"] != true) return reply.fail("bad_request");
        if (self->host().test_mode()) return reply.fail("test_mode");
        self->host().clear_app_languages_async([reply](bool ok) {
            if (ok) reply.ok();
            else reply.fail("clear_failed");
        });
    });

    api.on("input.copyFrom", [self, data](const nlohmann::json& args, const WebBridge::Reply& reply) {
        const bool hant = data->ready;
        if (self->saving()) return reply.fail("busy");
        Language language = Language::kHans;
        Language from = Language::kHans;
        if (!language_arg(args, "lang", hant, &language) || !language_arg(args, "fromLang", hant, &from)) {
            return reply.fail("bad_request");
        }
        if (!input::copy_from(self->draft().draft(), language, method_arg(args, "method"), from,
                              method_arg(args, "fromMethod"))) {
            return reply.fail("bad_request");
        }
        reply.ok({{"view", self->view()}});
    });
    api.on("input.zhuyinKeys", [](const nlohmann::json& args, const WebBridge::Reply& reply) {
        reply.ok(input::zhuyin_keyboard(read_data_file("zhuyin_layouts.json"), method_arg(args, "layout")));
    });
    api.on("input.reset", [self, data](const nlohmann::json& args, const WebBridge::Reply& reply) {
        const bool hant = data->ready;
        if (self->saving()) return reply.fail("busy");
        Language language = Language::kHans;
        if (!language_arg(args, "lang", hant, &language)) return reply.fail("bad_request");
        const std::string method = method_arg(args, "method");
        const std::string table = std::string(table_id_of(method));
        if (!table.empty() && valid_table_id(table)) {
            // An imported table: the options its file gives (its compiled table's .json).
            const TableOptions from_file = tables::file_options(tables::read_meta(tables::current_places(), table));
            if (!input::reset_table(self->draft().draft(), language, method, from_file)) return reply.fail("bad_request");
            return reply.ok({{"view", self->view()}});
        }
        Config defaults;
        defaults.load(data_path("default.json"));  // the program's; Config's own if it does not read
        if (!input::reset(self->draft().draft(), language, method, defaults)) {
            return reply.fail("bad_request");
        }
        reply.ok({{"view", self->view()}});
    });
}

}  // namespace settings
}  // namespace cxxime
