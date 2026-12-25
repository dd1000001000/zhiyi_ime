// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #76: the shape-code tables of the "Languages & input" page (settings/web/pages/input.js,
// input_panels.js). How to add messages: web_api_pages.h; the rules and the files: tables_service.h.
// A table's 12 settings are input:: paths (input_view_model.h) saved with Apply; what changes files
// (import, reimport, rename, delete) is written to the settings at once through zhiyi-server's
// config patch (ListsServices::patch_config), in the saved file and the window's draft alike.
//
//   tables.inspect {lang}              a file picked -> {token, preview} | {cancelled}  (no copy yet)
//   tables.import {token, lang, name?} -> {job}; job.done {id, view}   copied, compiled, listed, ticked
//   tables.rename {id, name}           -> {view}
//   tables.reimport {id}               a file picked -> {job} | {cancelled}; job.done {entries, maxCodeLen
//                                      (the file's), skipped, view}; its error has skipped too
//                                      (skipped: tables_service.h skipped_json)
//   tables.export {lang, method, mode: "tsv" | "original"}  a save picked -> {path, skipped} | {cancelled}
//   tables.delete {id}                 -> {view}   tables\<id>\ to the Recycle Bin
//   tables.info {lang, method}         -> {builtin, name, file, entries, missing, format, encoding,
//                                         warnings, hasRule, words}
//   tables.words {lang, method}        -> {words: [{code, text}], hasRule}
//   tables.wordCode {lang, method, text} -> {code}          the rule's code (造词)
//   tables.addWord {lang, method, text, code?} -> {words}   code "" = the rule's
//   tables.deleteWord {lang, method, text, code} -> {words}
// Errors: bad_request, busy, cancelled, not_found, apply_failed (the server did not take the
// settings), a table_source_error_name (inspect / import), copy, compile, recycle, write, missing,
// and word_error_name's; the text is ui.*.json "tables.err_<code>" where there is one.

#include "web_api.h"
#include "web_api_pages.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include <cxxime/data_path.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/input_methods.h>
#include <cxxime/utf8_path.h>

#include "input_view_model.h"
#include "lists_service.h"
#include "tables_service.h"

namespace cxxime {
namespace settings {

namespace {

using Json = nlohmann::json;
using Reply = WebBridge::Reply;

class Tables : public std::enable_shared_from_this<Tables> {
public:
    WebApi* api = nullptr;
    std::shared_ptr<ListsServices> services;
    std::map<std::string, std::shared_ptr<tables::Inspection>> pending;  // token -> the file inspected
    int next_token = 1;
    std::map<std::string, std::shared_ptr<tables::WordCoder>> coders;  // "<lang>/<method>"

    WebApiHost& host() { return api->host(); }
    Config& draft() { return api->draft().draft(); }
    Config& loaded() { return api->draft().loaded(); }
    std::string text(const std::string& key) { return host().text(key); }

    void fail(const Reply& reply, const std::string& code) {
        const std::string key = "tables.err_" + code;
        const std::string message = text(key);
        reply.fail(code, message == key || message.empty() || message == "<" + key + ">" ? std::string() : message);
    }

    // `work` off the window thread, then `done(self, result)` on it (never when the page is gone).
    template <class Work, class Done>
    void background(Work work, Done done) {
        std::weak_ptr<Tables> weak = weak_from_this();
        WebApiHost* window = &host();
        services->run_worker([weak, window, work, done]() {
            auto result = work();
            window->post_to_window([weak, done, result]() {
                if (auto self = weak.lock()) done(*self, result);
            });
        });
    }

    // Changes the settings at once: `change` on the saved settings goes to zhiyi-server as a patch;
    // when it took it, `change` on the draft too, then `done(true)`; else `done(false)`.
    void commit(std::function<void(Config&)> change, std::function<void(Tables&, bool)> done) {
        Config after = loaded();
        change(after);
        // replace: a name with broken UTF-8 must not throw out of the window's message.
        const std::string body =
            tables::config_patch(loaded(), after).dump(-1, ' ', false, Json::error_handler_t::replace);
        auto services = this->services;
        background(
            [services, body] {
                if (!services->ensure_server()) return false;
                unsigned long error = 0;
                return services->patch_config(body, &error);
            },
            [after, change, done](Tables& self, bool saved) {
                if (saved) {
                    self.loaded() = after;
                    change(self.draft());
                    self.api->bridge().emit("config.changed", self.api->view());
                }
                done(self, saved);
            });
    }

    // The server reads the tables' words again (best effort).
    void reload_server() {
        auto services = this->services;
        services->run_worker([services] {
            unsigned long ignored = 0;
            if (services->ensure_server()) services->patch_config("{}", &ignored);
        });
    }

    std::string token(std::shared_ptr<tables::Inspection> inspection) {
        if (pending.size() > 8) pending.clear();  // previews left unanswered
        const std::string id = "t" + std::to_string(next_token++);
        pending[id] = std::move(inspection);
        return id;
    }

    TableLimits limits() { return table_limits(draft()); }

    void drop_coders() { coders.clear(); }
};

bool chinese_arg(const Json& args, Language* language) {
    if (!args.contains("lang") || !args["lang"].is_string()) return false;
    const auto parsed = parse_language_id(args["lang"].get<std::string>());
    if (parsed != Language::kHans && parsed != Language::kHant) return false;
    *language = *parsed;
    return true;
}

std::string string_arg(const Json& args, const char* key) {
    return args.contains(key) && args[key].is_string() ? args[key].get<std::string>() : std::string();
}

// A table method the language lists ("wubi" / "table:<id>").
bool method_arg(Tables& self, const Json& args, Language* language, std::string* method) {
    if (!chinese_arg(args, language)) return false;
    *method = string_arg(args, "method");
    if (!is_table_method(*method)) return false;
    const auto methods = input::methods_of(self.draft(), *language);
    return std::find(methods.begin(), methods.end(), *method) != methods.end();
}

WebApiHost::FilePick table_pick() {
    WebApiHost::FilePick pick;
    pick.kind = WebApiHost::FilePick::Kind::kOpen;
    pick.title_key = "tables.pick_title";
    pick.filters = {{"tables.filter_tables", L"*.yaml;*.cin;*.txt;*.tsv"}, {"tables.filter_all", L"*.*"}};
    return pick;
}

DictionaryManifest manifest() {
    DictionaryManifest m;
    load_dictionary_manifest(dictionary_manifest_default_path(), m);
    return m;
}

Json words_json(const std::vector<tables::TableWord>& words) {
    Json list = Json::array();
    for (const auto& word : words) list.push_back({{"code", word.code}, {"text", word.text}});
    return list;
}

// Runs `then(coder)` with the table's word coder, loaded off the window thread once.
void with_coder(Tables& self, Language language, const std::string& method,
                std::function<void(Tables&, const std::shared_ptr<tables::WordCoder>&)> then) {
    const std::string key = std::string(language_id(language)) + "/" + method;
    const auto found = self.coders.find(key);
    if (found != self.coders.end()) return then(self, found->second);
    const tables::TableFiles files = [&] {
        const DictionaryManifest m = manifest();
        return tables::table_files(tables::current_places(), &m, language, method);
    }();
    self.background(
        [files] {
            auto coder = std::make_shared<tables::WordCoder>();
            if (!tables::load_word_coder(files, coder.get())) coder.reset();
            return coder;
        },
        [key, then](Tables& tables_self, const std::shared_ptr<tables::WordCoder>& coder) {
            if (coder) tables_self.coders[key] = coder;
            then(tables_self, coder);
        });
}

void register_handlers(const std::shared_ptr<Tables>& self) {
    WebApi& api = *self->api;

    api.on("tables.inspect", [self](const Json& args, const Reply& reply) {
        Language language = Language::kHans;
        if (!chinese_arg(args, &language)) return reply.fail("bad_request");
        std::weak_ptr<Tables> weak = self;
        self->host().pick_file(table_pick(), [weak, reply](bool ok, const std::wstring& path) {
            auto tables_self = weak.lock();
            if (!tables_self) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            const TableLimits limits = tables_self->limits();
            const std::string file = wide_to_utf8_path(path);
            tables_self->background(
                [file, limits] { return std::make_shared<tables::Inspection>(tables::inspect(file, limits)); },
                [reply](Tables& s, const std::shared_ptr<tables::Inspection>& inspection) {
                    Json preview = tables::preview_json(*inspection);
                    if (preview.contains("error")) return reply.ok({{"preview", preview}});
                    reply.ok({{"token", s.token(inspection)}, {"preview", preview}});
                });
        });
    });

    api.on("tables.import", [self](const Json& args, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        Language language = Language::kHans;
        const auto found = self->pending.find(string_arg(args, "token"));
        if (!chinese_arg(args, &language) || found == self->pending.end()) return reply.fail("bad_request");
        const std::string name = string_arg(args, "name");
        if (name.find_first_of("\t\r\n") != std::string::npos) return reply.fail("bad_request");
        const std::shared_ptr<tables::Inspection> inspection = found->second;
        self->pending.erase(found);
        auto cancelled = std::make_shared<std::atomic<bool>>(false);
        const std::string job = self->api->start_job([cancelled] { *cancelled = true; });
        reply.ok({{"job", job}});
        std::vector<std::string> taken;
        int imported = 0;
        for (const Config* config : {&self->loaded(), &self->draft()}) {
            for (const ShapeTable& table : config->input_methods.shape_tables) taken.push_back(table.id);
        }
        imported = static_cast<int>(self->loaded().input_methods.shape_tables.size());
        const std::string default_name = self->text("tables.default_name");
        const tables::Places places = tables::current_places();
        self->background(
            [places, inspection, language, name, default_name, imported, taken] {
                return tables::import_table(places, *inspection, language, name, default_name, imported + 1, taken);
            },
            [places, job, cancelled](Tables& s, const tables::Imported& result) {
                const auto drop = [places](const std::string& id) {
                    // The copy just made (never the user's own file): removed for good.
                    tables::delete_files(places, id, [](const std::wstring& path) {
                        std::error_code error;
                        std::filesystem::remove_all(path, error);
                        return !error;
                    });
                };
                if (!result.ok) return s.api->job_failed(job, result.error, s.text("tables.err_" + result.error));
                if (*cancelled) {
                    drop(result.table.id);
                    return s.api->job_failed(job, "cancelled", "");
                }
                s.commit([result](Config& config) { tables::add_table(config, result); },
                         [job, result, drop](Tables& t, bool saved) {
                             if (!saved) {
                                 drop(result.table.id);
                                 return t.api->job_failed(job, "apply_failed", t.text("tables.err_apply_failed"));
                             }
                             t.api->job_done(job, {{"id", result.table.id}, {"view", t.api->view()}});
                         });
            });
    });

    api.on("tables.rename", [self](const Json& args, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        const std::string id = string_arg(args, "id");
        const std::string name = string_arg(args, "name");
        Config check = self->loaded();
        if (!tables::find_table(check, id)) return reply.fail("not_found");
        if (!tables::rename_table(check, id, name)) return reply.fail("bad_request");
        self->commit([id, name](Config& config) { tables::rename_table(config, id, name); },
                     [reply](Tables& t, bool saved) {
                         if (!saved) return t.fail(reply, "apply_failed");
                         reply.ok({{"view", t.api->view()}});
                     });
    });

    api.on("tables.reimport", [self](const Json& args, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        const ShapeTable* found = tables::find_table(self->loaded(), string_arg(args, "id"));
        if (!found) return reply.fail("not_found");
        const ShapeTable old = *found;
        std::weak_ptr<Tables> weak = self;
        self->host().pick_file(table_pick(), [weak, reply, old](bool ok, const std::wstring& path) {
            auto s = weak.lock();
            if (!s) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            const std::string job = s->api->start_job();
            reply.ok({{"job", job}});
            const TableLimits limits = s->limits();
            const tables::Places places = tables::current_places();
            const bool short_first = table_options(s->loaded().input_methods, old.lang, "table:" + old.id).short_code_first;
            const auto recycle = s->services->recycler();
            const std::string file = wide_to_utf8_path(path);
            s->background(
                [places, old, file, limits, short_first, recycle] {
                    const tables::Inspection inspection = tables::inspect(file, limits);
                    return std::make_pair(tables::reimport_table(places, old, inspection, short_first, recycle),
                                          tables::skipped_json(inspection));
                },
                [job](Tables& t, const std::pair<tables::Imported, Json>& answer) {
                    const tables::Imported result = answer.first;
                    const Json skipped = answer.second;
                    if (!result.ok) {
                        return t.api->job_failed(job, result.error, t.text("tables.err_" + result.error), {{"skipped", skipped}});
                    }
                    t.drop_coders();
                    t.commit([result](Config& config) { tables::update_table(config, result); },
                             [job, result, skipped](Tables& u, bool saved) {
                                 // The files are in already: the server finds them on its next load.
                                 if (!saved) return u.api->job_failed(job, "apply_failed", u.text("tables.err_apply_failed"));
                                 u.api->job_done(job, {{"entries", result.table.entries},
                                                       {"maxCodeLen", result.options.max_code_len},
                                                       {"skipped", skipped},
                                                       {"view", u.api->view()}});
                             });
                });
        });
    });

    api.on("tables.export", [self](const Json& args, const Reply& reply) {
        Language language = Language::kHans;
        std::string method;
        const std::string mode = string_arg(args, "mode");
        if (!method_arg(*self, args, &language, &method) || (mode != "tsv" && mode != "original")) {
            return reply.fail("bad_request");
        }
        const tables::Places places = tables::current_places();
        const ShapeTable* imported = tables::find_table(self->loaded(), std::string(table_id_of(method)));
        if (mode == "original" && !imported) return reply.fail("bad_request");  // built-in: tsv only
        const ShapeTable table = imported ? *imported : ShapeTable{};
        const DictionaryManifest m = manifest();
        const tables::TableFiles files = tables::table_files(places, &m, language, method);
        const std::string words = tables::words_path(places, language, method);
        WebApiHost::FilePick pick;
        pick.kind = WebApiHost::FilePick::Kind::kSave;
        pick.title_key = "tables.export_title";
        std::string base = imported ? table.id : (method == "wubi" ? "wubi86" : std::string(table_id_of(method)));
        if (mode == "tsv") {
            pick.filters = {{"tables.filter_tsv", L"*.tsv"}};
            pick.file_name = utf8_to_wide_path(base + ".tsv");
            pick.default_extension = L"tsv";
        } else {
            const std::string name = table.file.substr(table.file.find_last_of('/') + 1);
            pick.filters = {{"tables.filter_all", L"*.*"}};
            pick.file_name = utf8_to_wide_path(name);
        }
        std::weak_ptr<Tables> weak = self;
        self->host().pick_file(pick, [weak, reply, mode, places, table, files, words](bool ok, const std::wstring& path) {
            auto s = weak.lock();
            if (!s) return;
            if (!ok) return reply.ok({{"cancelled", true}});
            const std::string out = wide_to_utf8_path(path);
            s->background(
                [mode, places, table, files, words, out] {
                    std::pair<std::string, int> result{"", 0};  // error, skipped
                    const bool done = mode == "tsv" ? tables::export_tsv(files, words, out, &result.first)
                                                    : tables::export_original(places, table, out, &result.second, &result.first);
                    if (done) result.first.clear();
                    else if (result.first.empty()) result.first = "write";
                    return result;
                },
                [reply, out](Tables& t, const std::pair<std::string, int>& result) {
                    if (!result.first.empty()) return t.fail(reply, result.first);
                    reply.ok({{"path", out}, {"skipped", result.second}});
                });
        });
    });

    api.on("tables.delete", [self](const Json& args, const Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        const std::string id = string_arg(args, "id");
        if (!tables::find_table(self->loaded(), id) && !tables::find_table(self->draft(), id)) {
            return reply.fail("not_found");
        }
        const tables::Places places = tables::current_places();
        const auto recycle = self->services->recycler();
        // The settings first (a table listed without files shows "file missing"; files without a
        // listing are only left over), then the files.
        self->commit([id](Config& config) { tables::remove_table(config, id); },
                     [id, places, recycle, reply](Tables& t, bool saved) {
                         if (!saved) return t.fail(reply, "apply_failed");
                         t.drop_coders();
                         const bool removed = tables::delete_files(places, id, recycle);
                         reply.ok({{"view", t.api->view()}, {"filesRemoved", removed}});
                     });
    });

    api.on("tables.info", [self](const Json& args, const Reply& reply) {
        Language language = Language::kHans;
        std::string method;
        if (!method_arg(*self, args, &language, &method)) return reply.fail("bad_request");
        const tables::Places places = tables::current_places();
        const ShapeTable* imported = tables::find_table(self->draft(), std::string(table_id_of(method)));
        Json info = {{"builtin", imported == nullptr},
                     {"words", tables::read_words(tables::words_path(places, language, method)).size()}};
        Json meta;
        if (imported) {
            std::string file = places.user_dir;
            if (!file.empty() && file.back() != '\\') file += '\\';
            file += imported->file;
            std::error_code error;
            info["name"] = imported->name;
            info["file"] = imported->file.substr(imported->file.find_last_of('/') + 1);
            info["entries"] = imported->entries;
            info["missing"] = !std::filesystem::exists(utf8_fs_path(file), error);
            meta = tables::read_meta(places, imported->id);
        } else {
            const DictionaryManifest m = manifest();
            const tables::TableFiles files = tables::table_files(places, &m, language, method);
            info["missing"] = files.dict.empty();
            if (!files.meta.empty()) {
                std::string text;
                if (read_text_file_utf8(files.meta, &text)) meta = Json::parse(text, nullptr, false);
            }
        }
        if (meta.is_object()) {
            info["format"] = meta.value("format", std::string());
            info["encoding"] = meta.value("encoding", std::string());
            info["warnings"] = meta.value("warnings", Json::array());
            info["hasRule"] = meta.contains("encoder") && meta["encoder"].is_object();
            if (!imported) info["entries"] = meta.value("entries", 0);
        } else {
            info["hasRule"] = method == "wubi";
        }
        reply.ok(info);
    });

    api.on("tables.words", [self](const Json& args, const Reply& reply) {
        Language language = Language::kHans;
        std::string method;
        if (!method_arg(*self, args, &language, &method)) return reply.fail("bad_request");
        const std::string path = tables::words_path(tables::current_places(), language, method);
        with_coder(*self, language, method, [reply, path](Tables&, const std::shared_ptr<tables::WordCoder>& coder) {
            reply.ok({{"words", words_json(tables::read_words(path))}, {"hasRule", coder && coder->encoder.has_value()}});
        });
    });

    api.on("tables.wordCode", [self](const Json& args, const Reply& reply) {
        Language language = Language::kHans;
        std::string method;
        if (!method_arg(*self, args, &language, &method)) return reply.fail("bad_request");
        const std::string text = string_arg(args, "text");
        with_coder(*self, language, method, [reply, text](Tables& t, const std::shared_ptr<tables::WordCoder>& coder) {
            if (!coder) return t.fail(reply, "missing");
            tables::WordError error = tables::WordError::kNone;
            const std::string code = tables::word_code(*coder, text, &error);
            if (error != tables::WordError::kNone) return t.fail(reply, tables::word_error_name(error));
            reply.ok({{"code", code}});
        });
    });

    const auto change_words = [self](const Json& args, const Reply& reply, bool add) {
        Language language = Language::kHans;
        std::string method;
        if (!method_arg(*self, args, &language, &method)) return reply.fail("bad_request");
        const std::string text = string_arg(args, "text");
        const std::string code = string_arg(args, "code");
        const std::string path = tables::words_path(tables::current_places(), language, method);
        with_coder(*self, language, method, [reply, text, code, path, add](Tables& t, const std::shared_ptr<tables::WordCoder>& coder) {
            if (add && !coder) return t.fail(reply, "missing");
            std::vector<tables::TableWord> words = tables::read_words(path);
            const tables::WordError error =
                add ? tables::add_word(*coder, words, text, code) : tables::remove_word(words, text, code);
            if (error != tables::WordError::kNone) return t.fail(reply, tables::word_error_name(error));
            if (!tables::write_words(path, words)) return t.fail(reply, "write");
            t.reload_server();
            reply.ok({{"words", words_json(words)}});
        });
    };
    api.on("tables.addWord", [change_words](const Json& args, const Reply& reply) { change_words(args, reply, true); });
    api.on("tables.deleteWord", [change_words](const Json& args, const Reply& reply) { change_words(args, reply, false); });
}

}  // namespace

void register_tables_handlers(WebApi& api) {
    auto self = std::make_shared<Tables>();
    self->api = &api;
    self->services = lists_services_override();
    if (!self->services) {
        self->services = api.host().test_mode() ? make_test_lists_services() : make_windows_lists_services();
    }
    register_handlers(self);
    // The handlers hold `self`; it lives as long as the bridge keeps them.
}

}  // namespace settings
}  // namespace cxxime
