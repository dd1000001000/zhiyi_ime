// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The WebView2 pages dictionary (learning data, backup, data folder) and learning (language packs), registered
// through web_api_data.cc (data_pages.h; this file is named web_api_* so the page checks see its messages). The rules are dictionary_page.h and learning_page.h, the work
// on the computer data_services.h; everything here runs on the window thread except what DataServices::run_async
// runs, whose results come back through WebApiHost::post_to_window.
//
// Settings (config.set / config.view): engine.candidate_learning; learning.chinese_target,
// learning.english_target, learning.digits_type_translation (options: view.options[path]).
// View parts: view.dictionary {folder, moving, moveJob, backupBusy, clearing}, view.learning {packs, checkingAll,
// importing, preview, offlineUrl}.
//
// Messages (the page asks the in-page questions first, DESIGN §5.3):
//   lexicon.clear                     -> {} | fail server / failed
//   backup.plugins                    -> {bytes, size}: the installed model plugins (asked about first)
//   backup.export {forImport, withPlugins}  folder dialog, export -> {path} | {cancelled} | fail; the
//                                     backup before an import never takes the plugins (an import keeps them)
//   backup.reveal                     the last export in Explorer
//   backup.pick                       file dialog, inspect -> {version, time, size} | {cancelled} | fail invalid
//   backup.import                     the picked file -> {view, lang, strings, packsMissing: [{source, target}],
//                                     skipped (kept: this computer had them), plugins (brought some)}
//   datadir.pick / datadir.reset      -> {state: cancelled | same | existing {text} | confirm {text}} | fail
//   datadir.decide {useExisting}      after "existing" -> {state: confirm, text} | fail no_space
//   datadir.move                      -> {job}; job.progress {done, total, status}; job.done {left} | failed
//   packs.action {id}                 the row's button -> {job} | {restored} | {}
//   packs.checkAll                    -> {job}
//   packs.delete {id}                 -> {} (a list showing that language says Off)
//   packs.importOffline               file dialog -> {job} | {cancelled}; job.done {imported, failed}
// Events: config.changed {view} whenever a part above changes; job.progress / job.done.

#include "data_pages.h"

#include "web_api.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include "data_services.h"
#include "dictionary_page.h"
#include "learning_page.h"
#include "settings_theme.h"

namespace cxxime {
namespace settings {
namespace {

using learning::PackRow;
using dictionary::utf8_of;
using dictionary::wide_of;

std::string fill(std::string text, const std::vector<std::string>& values) {
    for (std::size_t i = 0; i < values.size(); ++i) {
        const std::string mark = "{" + std::to_string(i) + "}";
        for (std::size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + values[i].size())) {
            text.replace(at, mark.size(), values[i]);
        }
    }
    return text;
}

std::wstring lower(std::wstring text) {
    if (!text.empty()) CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

std::wstring folder_of(const std::wstring& path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

const char* offline_kind_key(update::PackageKind kind) {
    switch (kind) {
    case update::PackageKind::kTranslator: return "translator";
    case update::PackageKind::kVoice:
    case update::PackageKind::kQwenVoice: return "voice";
    case update::PackageKind::kGlossary: return "glossary";
    case update::PackageKind::kNone: break;
    }
    return "";
}

class DataPages : public std::enable_shared_from_this<DataPages> {
public:
    DataPages(WebApi& api, std::shared_ptr<DataServices> services)
        : api_(api), s_(std::move(services)) {}

    void register_all();

private:
    using Reply = WebBridge::Reply;
    using Self = std::shared_ptr<DataPages>;

    WebApiHost& host() { return api_.host(); }
    std::string text(const std::string& key) { return host().text(key); }
    // Back to the window thread from a worker; dropped once the handlers (and the window) are gone.
    void post(std::function<void()> task) {
        std::weak_ptr<int> life = life_;
        if (life.expired()) return;
        host().post_to_window([life, task = std::move(task)] {
            if (!life.expired()) task();
        });
    }
    void push_view() { api_.bridge().emit("config.changed", api_.view()); }
    learning::Offers offers();
    void ensure_rows();
    void refresh_row(PackRow& row);
    void view_part(nlohmann::json& view);
    nlohmann::json preview();

    // Dictionary
    void clear_learning(const Reply& reply);
    void export_backup(bool for_import, bool with_plugins, const Reply& reply);
    void pick_backup(const Reply& reply);
    void import_backup(const Reply& reply);
    void choose_folder(bool to_default, const Reply& reply);
    void plan_folder(const std::wstring& folder, const Reply& reply);
    void decide_folder(bool use_existing, const Reply& reply);
    void move_folder(const Reply& reply);

    // Learning
    void pack_action(const std::string& id, const Reply& reply);
    void start_check(int row, const Reply* reply);
    void start_download(int row, const Reply& reply);
    void delete_pack(const std::string& id, const Reply& reply);
    void import_packs(const Reply& reply);
    void import_packs_path(const std::wstring& path, const Reply& reply);

    WebApi& api_;
    std::shared_ptr<DataServices> s_;
    std::weak_ptr<int> life_;  // the handlers own it: expired once the window's bridge is gone

    bool clearing_ = false;
    bool backup_busy_ = false;
    std::wstring backup_path_;  // picked and inspected, for backup.import
    std::wstring exported_;     // the last export, for backup.reveal
    struct MovePlan {
        bool active = false;
        bool ready = false;  // decided: datadir.move may run
        DataPlaces from, to;
        std::wstring folder;
        bool use_existing = false;
        std::uint64_t bytes = 0;
    } plan_;
    std::string move_job_;
    std::uint64_t move_done_ = 0, move_total_ = 0;

    std::vector<PackRow> rows_;
    bool rows_loaded_ = false;
    std::vector<std::string> check_jobs_all_;  // "check all" jobs running
    std::string import_job_;
    std::string preview_key_;
    nlohmann::json preview_;
};

learning::Offers DataPages::offers() {
    learning::Offers o;
    o.installed = [this](const std::string& source, const std::string& target) {
        ensure_rows();
        const int i = learning::find_row(rows_, glossary_pack_id(source, target));
        return i >= 0 && rows_[i].installed;
    };
    o.plugin_targets = [this](const Config& config, const std::string& source, std::vector<std::string>* targets) {
        return s_->translate_targets(config, source, targets);
    };
    return o;
}

void DataPages::refresh_row(PackRow& row) {
    learning::set_installed(row, s_->installed_pack(row.source, row.target),
                            s_->builtin_pack_version(row.source, row.target) != 0);
}

void DataPages::ensure_rows() {
    if (rows_loaded_) return;
    rows_loaded_ = true;
    // At settings start (Win32: init_learning): the installer's built-in packs are copied in.
    s_->seed_builtin_packs();
    rows_ = learning::make_rows();
    for (PackRow& row : rows_) refresh_row(row);
    // Win32: with update.notify on, opening Settings checks the installed packs too. Never from a test.
    // Posted: this runs inside the first view (app.init), whose answer goes out before the check's
    // config.changed (else the page got a view before it was set up).
    if (s_->available() && !host().test_mode() && api_.draft().draft().update_notify) {
        Self self = shared_from_this();
        post([self] { self->start_check(-1, nullptr); });
    }
}

nlohmann::json DataPages::preview() {
    const learning::Offers o = offers();
    const Config& draft = api_.draft().draft();
    std::string source = "zh";
    std::string target = learning::shown_target(draft, "zh", o);
    if (target.empty()) {
        const std::string english = learning::shown_target(draft, "en", o);
        if (!english.empty()) {
            source = "en";
            target = english;
        }
    }
    std::string key = source + "|" + target;
    const int i = target.empty() ? -1 : learning::find_row(rows_, glossary_pack_id(source, target));
    if (i >= 0) key += "|" + std::to_string(rows_[i].version) + "|" + std::to_string(rows_[i].size);
    if (key != preview_key_) {
        preview_key_ = key;
        preview_ = learning::preview_json(source, target,
                                          target.empty() ? std::vector<std::string>() : s_->preview_glosses(source, target));
    }
    return preview_;
}

void DataPages::view_part(nlohmann::json& view) {
    ensure_rows();
    const Config& draft = api_.draft().draft();
    const learning::Offers o = offers();
    view["options"]["learning.chinese_target"] = learning::target_options(draft, "zh", o);
    view["options"]["learning.english_target"] = learning::target_options(draft, "en", o);
    nlohmann::json folder = dictionary::folder_json(s_->chosen_folder(), s_->chosen_folder_unavailable(), s_->user_dir(),
                                                    s_->default_user_dir());
    view["dictionary"] = {
        {"folder", folder},
        {"moving", !move_job_.empty()},
        {"moveJob", move_job_},
        {"moveDone", move_done_},
        {"moveTotal", move_total_},
        {"backupBusy", backup_busy_},
        {"clearing", clearing_},
    };
    nlohmann::json packs = nlohmann::json::array();
    for (const PackRow& row : rows_) packs.push_back(learning::row_json(row));
    view["learning"] = {
        {"packs", packs},
        {"checkingAll", !check_jobs_all_.empty()},
        {"importing", !import_job_.empty()},
        {"preview", preview()},
        {"offlineUrl", utf8_of(update::kOfflinePackagesUrl)},
    };
}

// ---------------------------------------------------------------- dictionary

void DataPages::clear_learning(const Reply& reply) {
    if (clearing_) return reply.fail("busy");
    clearing_ = true;
    push_view();
    Self self = shared_from_this();
    s_->run_async([self, reply] {
        const bool server = self->s_->ensure_server();
        const bool cleared = server && self->s_->clear_learning();
        self->post([self, reply, server, cleared] {
            self->clearing_ = false;
            self->push_view();
            if (!server) return reply.fail("server", self->text("error.server_unavailable"));
            if (!cleared) return reply.fail("failed", self->text("dictionary.clear_failed"));
            reply.ok();
        });
    });
}

void DataPages::export_backup(bool for_import, bool with_plugins, const Reply& reply) {
    if (backup_busy_) return reply.fail("busy");
    backup_busy_ = true;
    WebApiHost::FilePick pick;
    pick.kind = WebApiHost::FilePick::Kind::kFolder;
    pick.title_key = "backup.pick_folder";
    pick.start_folder = s_->last_backup_folder();
    const std::wstring prefix = wide_of(text("backup.file_prefix"));
    Self self = shared_from_this();
    host().pick_file(pick, [self, reply, prefix, for_import, with_plugins](bool ok, const std::wstring& folder) {
        if (!ok || folder.empty()) {
            self->backup_busy_ = false;
            return reply.ok({{"cancelled", true}});
        }
        self->s_->remember_backup_folder(folder);
        self->push_view();
        self->s_->run_async([self, reply, prefix, folder, for_import, with_plugins] {
            const bool server = self->s_->ensure_server();
            std::wstring path;
            DataServices::ExportResult exported;
            if (server) {
                path = self->s_->new_backup_path(folder, prefix);
                if (!path.empty()) exported = self->s_->export_backup(path, with_plugins && !for_import);
            }
            self->post([self, reply, server, exported, path, for_import] {
                self->backup_busy_ = false;
                self->push_view();
                if (!server) return reply.fail("server", self->text("error.server_unavailable"));
                if (!exported.succeeded) {
                    return reply.fail("failed", self->text(dictionary::export_error_key(exported.error_code)));
                }
                self->exported_ = path;
                reply.ok({{"path", utf8_of(path)}, {"forImport", for_import}, {"problems", exported.problems}});
            });
        });
    });
}

void DataPages::pick_backup(const Reply& reply) {
    if (backup_busy_) return reply.fail("busy");
    backup_busy_ = true;
    WebApiHost::FilePick pick;
    pick.kind = WebApiHost::FilePick::Kind::kOpen;
    pick.title_key = "backup.pick_file";
    pick.filters = {{"backup.file_type", L"*.zhiyi-backup"}, {"backup.all_files", L"*.*"}};
    pick.start_folder = s_->last_backup_folder();
    Self self = shared_from_this();
    host().pick_file(pick, [self, reply](bool ok, const std::wstring& path) {
        if (!ok || path.empty()) {
            self->backup_busy_ = false;
            return reply.ok({{"cancelled", true}});
        }
        self->push_view();
        self->s_->run_async([self, reply, path] {
            const bool server = self->s_->ensure_server();
            const DataServices::BackupSummary summary = server ? self->s_->inspect_backup(path) : DataServices::BackupSummary();
            self->post([self, reply, path, server, summary] {
                self->backup_busy_ = false;
                self->push_view();
                if (!server) return reply.fail("server", self->text("error.server_unavailable"));
                self->s_->remember_backup_folder(folder_of(path));
                if (!summary.ok) return reply.fail("invalid", self->text("backup.import_invalid"));
                self->backup_path_ = path;
                reply.ok({{"version", summary.app_version},
                          {"time", dictionary::local_time_text(summary.created_at_utc)},
                          {"size", dictionary::size_text(summary.total_size)}});
            });
        });
    });
}

void DataPages::import_backup(const Reply& reply) {
    if (backup_busy_ || api_.saving()) return reply.fail("busy");
    if (backup_path_.empty()) return reply.fail("bad_request");
    backup_busy_ = true;
    push_view();
    const std::wstring path = backup_path_;
    Self self = shared_from_this();
    s_->run_async([self, reply, path] {
        const bool server = self->s_->ensure_server();
        const DataServices::ImportResult result = server ? self->s_->import_backup(path) : DataServices::ImportResult();
        self->post([self, reply, server, result] {
            self->backup_busy_ = false;
            self->backup_path_.clear();
            if (!server) {
                self->push_view();
                return reply.fail("server", self->text("error.server_unavailable"));
            }
            if (!result.sent || !result.succeeded) {
                self->push_view();
                return reply.fail("failed", self->text(dictionary::import_error_key(result.sent, result.error_code)));
            }
            // The imported settings, in their interface language and look (Win32: load_config + rebuild_ui).
            WebApiHost& host = self->host();
            Config config;
            if (host.read_config(config)) self->api_.draft().load(std::move(config));
            const Config& draft = self->api_.draft().draft();
            const std::string code = host.resolve_language(draft.ui_language);
            if (code != host.language()) {
                host.load_language(code);
                host.language_changed();
            }
            host.theme_changed(stored_settings_theme(draft.settings_theme));
            const nlohmann::json missing = dictionary::missing_packs(draft, [self](const std::string& source,
                                                                                   const std::string& target) {
                const int i = learning::find_row(self->rows_, glossary_pack_id(source, target));
                return i >= 0 && self->rows_[i].installed;
            });
            reply.ok({{"view", self->api_.view()},
                      {"lang", host.language()},
                      {"strings", host.strings()},
                      {"packsMissing", missing},
                      {"skipped", result.skipped},
                      {"problems", result.problems},
                      {"plugins", result.plugins}});
        });
    });
}

void DataPages::choose_folder(bool to_default, const Reply& reply) {
    if (!move_job_.empty()) return reply.fail("busy");
    plan_ = MovePlan();
    if (to_default) return plan_folder(std::wstring(), reply);
    WebApiHost::FilePick pick;
    pick.kind = WebApiHost::FilePick::Kind::kFolder;
    pick.title_key = "general.data_pick";
    Self self = shared_from_this();
    host().pick_file(pick, [self, reply](bool ok, const std::wstring& path) {
        if (!ok || path.empty()) return reply.ok({{"state", "cancelled"}});
        self->plan_folder(dictionary::trim_folder(self->s_->full_path(path)), reply);
    });
}

void DataPages::plan_folder(const std::wstring& folder, const Reply& reply) {
    const DataPlaces from = s_->current_places();
    const DataPlaces to = s_->places_for(folder);
    if (lower(from.user) == lower(to.user)) {
        // The data is there already; a chosen folder that cannot be used is only forgotten.
        if (s_->chosen_folder() != folder && !s_->set_chosen_folder(folder)) {
            return reply.fail("not_writable", text("general.data_not_writable"));
        }
        push_view();
        return reply.ok({{"state", "same"}});
    }
    if (dictionary::bad_target(from, to, s_->install_base(), s_->windows_dir())) {
        return reply.fail("bad_folder", text("general.data_bad_folder"));
    }
    if (!s_->probe_writable(to.user)) return reply.fail("not_writable", text("general.data_not_writable"));
    plan_.active = true;
    plan_.from = from;
    plan_.to = to;
    plan_.folder = folder;
    // Data there already (a reinstall): use it, or replace it with the current data.
    if (s_->has_zhiyi_data(to.user)) {
        return reply.ok({{"state", "existing"}, {"text", fill(text("general.data_existing_sheet"), {utf8_of(to.user)})}});
    }
    decide_folder(false, reply);
}

void DataPages::decide_folder(bool use_existing, const Reply& reply) {
    if (!plan_.active || !move_job_.empty()) return reply.fail("bad_request");
    const std::uint64_t bytes = use_existing ? 0 : s_->data_bytes(plan_.from);
    std::uint64_t free = 0;
    if (!use_existing && s_->free_bytes(plan_.to.user, &free) && !dictionary::enough_space(free, bytes)) {
        plan_ = MovePlan();
        return reply.fail("no_space", fill(text("general.data_no_space"), {dictionary::size_mb(bytes)}));
    }
    plan_.use_existing = use_existing;
    plan_.bytes = bytes;
    plan_.ready = true;
    const std::string confirm = fill(text(use_existing ? "general.data_confirm_existing" : "general.data_confirm"),
                                     {utf8_of(plan_.to.user), dictionary::size_mb(bytes), utf8_of(plan_.from.user)});
    reply.ok({{"state", "confirm"}, {"text", confirm}});
}

void DataPages::move_folder(const Reply& reply) {
    if (!plan_.ready || !move_job_.empty()) return reply.fail("bad_request");
    if (api_.saving()) return reply.fail("busy");
    const MovePlan plan = plan_;
    plan_ = MovePlan();
    move_job_ = api_.start_job();  // no cancel: the Win32 page had none either (the server is stopped)
    move_done_ = 0;
    move_total_ = plan.bytes;
    const std::string job = move_job_;
    push_view();
    reply.ok({{"job", job}});
    Self self = shared_from_this();
    s_->run_async([self, plan, job] {
        DWORD last = 0;
        const DataServices::MoveOutcome outcome =
            self->s_->move_data(plan.from, plan.to, plan.folder, plan.use_existing, [&](std::uint64_t copied) {
                const DWORD now = GetTickCount();
                if (last != 0 && now - last < 200) return;
                last = now;
                self->post([self, job, copied] {
                    self->move_done_ = copied;
                    self->api_.job_progress(job, {{"done", copied},
                                                  {"total", self->move_total_},
                                                  {"status", {{"key", "general.data_progress"},
                                                              {"args", {std::to_string(copied >> 20),
                                                                        std::to_string(self->move_total_ >> 20)}}}}});
                });
            });
        self->post([self, job, outcome] {
            self->move_job_.clear();
            if (!outcome.ok) {
                self->api_.job_failed(job, outcome.server_busy ? "server_busy" : "copy_failed",
                                      self->text(outcome.server_busy ? "general.data_server_busy" : "general.data_copy_failed"));
            } else {
                nlohmann::json result = {{"left", outcome.left}};
                if (outcome.left > 0) result["text"] = fill(self->text("general.data_left"), {std::to_string(outcome.left)});
                self->api_.job_done(job, result);
            }
            self->push_view();
        });
    });
}

// ---------------------------------------------------------------- learning

void DataPages::start_check(int row, const Reply* reply) {
    const int count = learning::start_check(rows_, row);
    if (count == 0) {
        if (reply) reply->ok(nlohmann::json::object());
        return;
    }
    const std::string job = api_.start_job();
    if (row < 0) check_jobs_all_.push_back(job);
    push_view();
    if (reply) reply->ok({{"job", job}});
    Self self = shared_from_this();
    s_->run_async([self, row, job] {
        const update::GlossaryCheckResult result = self->s_->check_packs();
        self->post([self, row, job, result] {
            learning::apply_check(self->rows_, row, result, self->s_->app_version());
            auto& all = self->check_jobs_all_;
            all.erase(std::remove(all.begin(), all.end(), job), all.end());
            self->api_.job_done(job, {{"ok", result.status == update::Status::kOk}});
            self->push_view();
        });
    });
}

void DataPages::start_download(int index, const Reply& reply) {
    PackRow& row = rows_[index];
    row.busy = PackRow::Busy::kDownloading;
    row.done = 0;
    row.total = row.remote_known ? row.remote.size : 0;
    row.note = nullptr;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    row.job = api_.start_job([cancel] { cancel->store(true); });
    const std::string job = row.job;
    const std::string id = row.id();
    const bool known = row.remote_known;
    const update::GlossaryPack remote = row.remote;
    const std::wstring path = s_->pack_download_path(id);
    push_view();
    reply.ok({{"job", job}});
    Self self = shared_from_this();
    s_->run_async([self, job, id, known, remote, path, cancel] {
        update::GlossaryPack pack = remote;
        update::Status status = update::Status::kOk;
        if (!known) {
            const update::GlossaryCheckResult check = self->s_->check_packs();
            status = check.status;
            if (status == update::Status::kOk) {
                const std::string app = self->s_->app_version();
                const auto found = std::find_if(check.packs.begin(), check.packs.end(), [&](const update::GlossaryPack& p) {
                    return p.id == id && learning::usable(p, app);
                });
                if (found == check.packs.end()) {
                    status = update::Status::kNotFound;
                } else {
                    pack = *found;
                }
            }
        }
        if (status == update::Status::kOk) {
            DWORD last = 0;
            status = self->s_->download_pack(
                pack, path,
                [&](std::uint64_t done, std::uint64_t total) {
                    const DWORD now = GetTickCount();
                    if (last != 0 && now - last < 150 && done < total) return;
                    last = now;
                    self->post([self, job, id, done, total] {
                        const int i = learning::find_row(self->rows_, id);
                        if (i < 0 || self->rows_[i].job != job) return;
                        PackRow& r = self->rows_[i];
                        r.done = done;
                        if (total) r.total = total;
                        self->api_.job_progress(job, {{"done", r.done},
                                                      {"total", r.total},
                                                      {"status", learning::row_json(r)["status"]}});
                    });
                },
                cancel.get());
        }
        self->post([self, job, id, pack, path, status] {
            const int i = learning::find_row(self->rows_, id);
            if (i < 0) return;
            PackRow& r = self->rows_[i];
            if (pack.size) r.total = pack.size;
            bool installed = false;
            if (status == update::Status::kOk) {
                r.remote = pack;
                r.remote_known = true;
                installed = self->s_->install_pack(path, r.source, r.target);
            }
            learning::apply_download(r, status, installed);
            self->refresh_row(r);
            if (status == update::Status::kOk && installed) {
                self->api_.job_done(job, {{"installed", true}});
            } else if (status == update::Status::kCancelled) {
                self->api_.job_done(job, {{"cancelled", true}});
            } else {
                self->api_.job_failed(job, "failed", self->text(r.note.is_object() ? r.note.value("key", std::string("learning.failed_network"))
                                                                               : std::string("learning.failed_network")));
            }
            self->push_view();
        });
    });
}

void DataPages::pack_action(const std::string& id, const Reply& reply) {
    ensure_rows();
    const int index = learning::find_row(rows_, id);
    if (index < 0) return reply.fail("bad_request");
    if (!import_job_.empty()) return reply.fail("busy");
    PackRow& row = rows_[index];
    switch (learning::action_for(row, s_->builtin_pack_version(row.source, row.target))) {
    case learning::Action::kNone:
        return reply.ok(nlohmann::json::object());
    case learning::Action::kCancel: {
        const std::string job = row.job;
        return reply.ok({{"cancel", job}});  // the page sends job.cancel {job}
    }
    case learning::Action::kCheck:
        return start_check(index, &reply);
    case learning::Action::kRestore:
        if (s_->restore_builtin_pack(row.source, row.target)) {
            row.note = nullptr;
            refresh_row(row);
            push_view();
            return reply.ok({{"restored", true}});
        }
        return start_download(index, reply);  // the Win32 page went on to download
    case learning::Action::kDownload:
        return start_download(index, reply);
    }
}

void DataPages::delete_pack(const std::string& id, const Reply& reply) {
    ensure_rows();
    const int index = learning::find_row(rows_, id);
    if (index < 0) return reply.fail("bad_request");
    if (api_.saving() || !import_job_.empty()) return reply.fail("busy");
    PackRow& row = rows_[index];
    if (row.busy != PackRow::Busy::kNone || !row.installed) return reply.fail("busy");
    if (!s_->remove_pack(row.source, row.target)) return reply.fail("failed", text("learning.remove_failed"));
    row.note = nullptr;
    refresh_row(row);
    learning::drop_unoffered_targets(api_.draft().draft(), offers());  // a removed language falls back to Off
    push_view();
    reply.ok(nlohmann::json::object());
}

void DataPages::import_packs(const Reply& reply) {
    ensure_rows();
    if (!import_job_.empty()) return reply.fail("busy");
    WebApiHost::FilePick pick;
    pick.kind = WebApiHost::FilePick::Kind::kOpen;
    pick.title_key = "offline.pick_title";
    pick.filters = {{"offline.file_type", L"*.zip;*.json"}, {"backup.all_files", L"*.*"}};
    pick.start_in_downloads = true;
    import_job_ = "picking";
    Self self = shared_from_this();
    host().pick_file(pick, [self, reply](bool ok, const std::wstring& path) {
        self->import_job_.clear();
        if (!ok || path.empty()) return reply.ok({{"cancelled", true}});
        self->import_packs_path(path, reply);
    });
}

// The packs of the offline package at `path` (picked by import_packs, or by the Learning page's one import:
// web_api_models.cc import_learning): {job, kind: "glossary"}; job.done {imported, failed}.
void DataPages::import_packs_path(const std::wstring& path, const Reply& reply) {
    ensure_rows();
    if (!import_job_.empty()) return reply.fail("busy");
    Self self = shared_from_this();
    {
        const std::string job = self->api_.start_job();
        self->import_job_ = job;
        self->push_view();
        reply.ok({{"job", job}, {"kind", "glossary"}});
        self->s_->run_async([self, job, path] {
            auto package = std::make_shared<update::OfflinePackage>();
            const update::Status status = self->s_->open_offline_package(path, package.get());
            self->post([self, job, package, status] {
                if (status != update::Status::kOk) {
                    self->import_job_.clear();
                    self->api_.job_failed(job, status == update::Status::kDisk ? "unreadable" : "invalid",
                                          self->text(status == update::Status::kDisk ? "offline.unreadable" : "offline.invalid"));
                    self->push_view();
                    return;
                }
                if (package->kind != update::PackageKind::kGlossary) {
                    // 2026-12-10: the translator's card is on the Learning page, the voice models' on the Voice page.
                    const std::string kind = offline_kind_key(package->kind);
                    const std::string place = fill(self->text("offline.place_" + kind + "_web"),
                                                   {self->text(kind == "voice" ? "nav.voice" : "nav.learning")});
                    self->import_job_.clear();
                    self->api_.job_failed(job, "wrong_kind",
                                          fill(self->text("offline.wrong_kind"), {self->text("offline.kind_" + kind), place}));
                    self->push_view();
                    return;
                }
                // Every pack this program reads that is new here or newer than the installed one.
                const std::string app = self->s_->app_version();
                std::vector<update::GlossaryPack> wanted;
                for (const update::GlossaryPack& remote : package->glossaries) {
                    if (!learning::usable(remote, app)) continue;
                    const int i = learning::find_row(self->rows_, remote.id);
                    if (i < 0) continue;
                    const PackRow& row = self->rows_[i];
                    if (row.busy != PackRow::Busy::kNone || (row.installed && row.version >= remote.version)) continue;
                    wanted.push_back(remote);
                }
                self->s_->run_async([self, job, package, wanted] {
                    std::vector<std::pair<update::GlossaryPack, update::Status>> results;
                    for (const update::GlossaryPack& remote : wanted) {
                        const std::wstring path = self->s_->pack_download_path(remote.id);
                        results.emplace_back(remote, self->s_->extract_offline_file(*package, remote, path));
                    }
                    self->post([self, job, results] {
                        int imported = 0, failed = 0;
                        for (const auto& [remote, status] : results) {
                            const int i = learning::find_row(self->rows_, remote.id);
                            if (i < 0) continue;
                            PackRow& row = self->rows_[i];
                            row.note_good = false;
                            if (status == update::Status::kOk &&
                                self->s_->install_pack(self->s_->pack_download_path(remote.id), row.source, row.target)) {
                                row.note = nullptr;
                                row.remote = remote;
                                row.remote_known = true;
                                ++imported;
                            } else {
                                row.note = {{"key", status == update::Status::kInvalid ? "offline.invalid_file" : "learning.failed_disk"},
                                            {"args", nlohmann::json::array()}};
                                ++failed;
                            }
                            self->refresh_row(row);
                        }
                        self->import_job_.clear();
                        self->api_.job_done(job, {{"imported", imported}, {"failed", failed}});
                        self->push_view();
                    });
                });
            });
        });
    }
}

// ---------------------------------------------------------------- registration

void DataPages::register_all() {
    Self self = shared_from_this();
    auto life = std::make_shared<int>(0);  // kept by every handler below, never by a worker
    life_ = life;

    SettingsTable dictionary_table;
    dictionary_table.paths = dictionary::paths();
    dictionary_table.value = [](const Config& config, const std::string& path) { return dictionary::value(config, path); };
    dictionary_table.set = [](Config& config, const std::string& path, const nlohmann::json& value) {
        return dictionary::set(config, path, value);
    };
    api_.add_table(std::move(dictionary_table));

    SettingsTable learning_table;
    learning_table.paths = learning::paths();
    learning_table.value = [self, life](const Config& config, const std::string& path) {
        return learning::value(config, path, self->offers());
    };
    learning_table.enabled = [self, life](const Config& config, const std::string& path) {
        return learning::enabled(config, path, self->offers());
    };
    learning_table.set = [self, life](Config& config, const std::string& path, const nlohmann::json& value) {
        return learning::set(config, path, value, self->offers());
    };
    api_.add_table(std::move(learning_table));
    api_.add_view_part([self, life](nlohmann::json& view) { self->view_part(view); });

    // Every message: nothing runs without services (the base DataServices: a test host).
    using Handler = std::function<void(const nlohmann::json&, const Reply&)>;
    const auto guard = [self, life](Handler handler) -> Handler {
        return [self, life, handler](const nlohmann::json& args, const Reply& reply) {
            if (!self->s_->available()) return reply.fail("unavailable");
            handler(args, reply);
        };
    };
    const auto string_arg = [](const nlohmann::json& args, const char* name) {
        return args.is_object() && args.contains(name) && args[name].is_string() ? args[name].get<std::string>()
                                                                                 : std::string();
    };

    api_.on("lexicon.clear", guard([self](const nlohmann::json&, const Reply& reply) { self->clear_learning(reply); }));
    api_.on("backup.plugins", guard([self](const nlohmann::json&, const Reply& reply) {
        self->s_->run_async([self, reply] {
            const std::uint64_t bytes = self->s_->plugins_size();
            self->post([reply, bytes] { reply.ok({{"bytes", bytes}, {"size", dictionary::size_text(bytes)}}); });
        });
    }));
    api_.on("backup.export", guard([self](const nlohmann::json& args, const Reply& reply) {
        const bool object = args.is_object();
        self->export_backup(object && args.value("forImport", false), !object || args.value("withPlugins", true),
                            reply);
    }));
    api_.on("backup.reveal", guard([self](const nlohmann::json&, const Reply& reply) {
        if (self->exported_.empty()) return reply.fail("bad_request");
        if (!self->s_->reveal_file(self->exported_)) return reply.fail("failed", self->text("web.open_failed"));
        reply.ok();
    }));
    api_.on("backup.pick", guard([self](const nlohmann::json&, const Reply& reply) { self->pick_backup(reply); }));
    api_.on("backup.import", guard([self](const nlohmann::json&, const Reply& reply) { self->import_backup(reply); }));
    api_.on("datadir.pick", guard([self](const nlohmann::json&, const Reply& reply) { self->choose_folder(false, reply); }));
    api_.on("datadir.reset", guard([self](const nlohmann::json&, const Reply& reply) { self->choose_folder(true, reply); }));
    api_.on("datadir.decide", guard([self](const nlohmann::json& args, const Reply& reply) {
        if (!args.is_object() || !args.contains("useExisting") || !args["useExisting"].is_boolean()) {
            return reply.fail("bad_request");
        }
        self->decide_folder(args["useExisting"].get<bool>(), reply);
    }));
    api_.on("datadir.move", guard([self](const nlohmann::json&, const Reply& reply) { self->move_folder(reply); }));
    api_.on("packs.action", guard([self, string_arg](const nlohmann::json& args, const Reply& reply) {
        self->pack_action(string_arg(args, "id"), reply);
    }));
    api_.on("packs.checkAll", guard([self](const nlohmann::json&, const Reply& reply) {
        self->ensure_rows();
        self->start_check(-1, &reply);
    }));
    api_.on("packs.delete", guard([self, string_arg](const nlohmann::json& args, const Reply& reply) {
        self->delete_pack(string_arg(args, "id"), reply);
    }));
    api_.on("packs.importOffline", guard([self](const nlohmann::json&, const Reply& reply) { self->import_packs(reply); }));
    api_.import_packs_from = [self, life](const std::wstring& path, const Reply& reply) { self->import_packs_path(path, reply); };
}

}  // namespace

void register_data_pages(WebApi& api, std::shared_ptr<DataServices> services) {
    if (!services) services = std::make_shared<DataServices>();
    auto pages = std::make_shared<DataPages>(api, std::move(services));
    pages->register_all();
}

// ---- the factory (data_services.h)
namespace {
DataServicesFactory& factory_slot() {
    static DataServicesFactory factory;
    return factory;
}
}  // namespace

void set_data_services_factory(DataServicesFactory factory) {
    factory_slot() = std::move(factory);
}

std::shared_ptr<DataServices> make_data_services(WebApiHost& host) {
    std::shared_ptr<DataServices> services;
    if (factory_slot()) services = factory_slot()(host);
    return services ? services : std::make_shared<DataServices>();
}

namespace {
// web_api_data.cc calls this for every window (the tests of the other page groups do not link this file).
const bool registered = [] {
    data_pages_registrar() = [](WebApi& api) { register_data_pages(api, make_data_services(api.host())); };
    return true;
}();
}  // namespace

}  // namespace settings
}  // namespace cxxime
