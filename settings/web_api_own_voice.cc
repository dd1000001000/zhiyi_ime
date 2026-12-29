// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 只输入我的声音 on the Voice page (settings/web/pages/voice.js; own_voice.h, issue #118): the speaker model and the
// user's voice sample. Its switch, voice.own_voice, is in basic_view_model.cc; an AI app can neither see nor change
// it. The files and the microphone are reached through models_services.h.
//
//   ownVoice.state                       the files again -> {view}
//   ownVoice.check                       -> {view} at once; the result comes with config.changed
//   ownVoice.download                    -> {job, view}
//   ownVoice.remove                      (the page asked first) -> {view}
//   ownVoice.importOffline {confirmed}   file dialog, then -> {job, view} | {confirm: text} | {error: text, view}
//   ownVoice.record                      -> {job, view}; job.progress {level, seconds}. Its end: job.done; job.cancel
//                                        drops it, and the old sample stays
//   ownVoice.stopRecord                  read to the end (as at the longest length): checked and saved
//   ownVoice.deleteSample                (the page asked first) -> {view}
//   view: view["ownVoice"] {model, sample, missing} (view_part below). Never the sample's sound or its path.

#include "web_api.h"
#include "web_api_pages.h"

#include <atomic>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>

#include "models_services.h"

namespace cxxime {
namespace settings {

namespace {

using namespace models_page;
using Json = nlohmann::json;
using Reply = WebBridge::Reply;

constexpr char kDot[] = " \xC2\xB7 ";
constexpr int kDownloadMb = 115;  // said before the manifest is read

// "{0}", "{1}" ... in order.
std::string fill(std::string text, std::initializer_list<std::string> values) {
    int i = 0;
    for (const std::string& value : values) {
        const std::string mark = "{" + std::to_string(i++) + "}";
        const std::size_t at = text.find(mark);
        if (at != std::string::npos) text.replace(at, mark.size(), value);
    }
    return text;
}

const char* error_key(SampleError error) {
    switch (error) {
    case SampleError::kNoMicrophone: return "voice.bar_no_microphone";
    case SampleError::kDenied: return "voice.bar_microphone_denied";
    case SampleError::kTooShort: return "voice.own_too_short";
    case SampleError::kNotSaved: return "voice.own_save_failed";
    default: return "voice.bar_microphone_failed";
    }
}

class OwnVoicePage : public std::enable_shared_from_this<OwnVoicePage> {
public:
    explicit OwnVoicePage(WebApi& api) : api_(api) {}

    void register_all() {
        auto life = std::make_shared<int>(0);
        life_ = life;
        read_files();
        auto self = shared_from_this();
        api_.add_view_part([self, life](Json& view) { self->view_part(view); });
        // Each handler holds the page (the handlers outlive this call) and its life.
        const auto keep = [self, life](void (OwnVoicePage::*handler)(const Json&, const Reply&)) {
            return [self, life, handler](const Json& args, const Reply& reply) { ((*self).*handler)(args, reply); };
        };
        api_.on("ownVoice.state", keep(&OwnVoicePage::state));
        api_.on("ownVoice.check", keep(&OwnVoicePage::check));
        api_.on("ownVoice.download", keep(&OwnVoicePage::download));
        api_.on("ownVoice.remove", keep(&OwnVoicePage::remove));
        api_.on("ownVoice.importOffline", keep(&OwnVoicePage::import_offline));
        api_.on("ownVoice.record", keep(&OwnVoicePage::record));
        api_.on("ownVoice.stopRecord", keep(&OwnVoicePage::stop_record));
        api_.on("ownVoice.deleteSample", keep(&OwnVoicePage::delete_sample));
    }

private:
    // ---------------------------------------------------------------- basics
    ModelsServices& sv() { return services(); }
    std::string tr(const char* key) { return api_.host().text(key); }
    const Config& draft() { return api_.draft().draft(); }
    void emit_change() { api_.bridge().emit("config.changed", api_.view()); }
    // Back to the window thread; dropped once the window is gone.
    void post(std::function<void()> task) {
        std::weak_ptr<int> life = life_;
        if (life.expired()) return;
        api_.host().post_to_window([life, task = std::move(task)] {
            if (!life.expired()) task();
        });
    }
    template <typename Work, typename Done>
    void off_thread(Work work, Done done) {
        auto self = shared_from_this();
        sv().run_worker([self, work = std::move(work), done = std::move(done)] {
            auto result = work();
            self->post([done, result = std::move(result)] { done(result); });
        });
    }
    void read_files() {
        installed_ = sv().own_voice_model();
        sample_ = sv().has_voice_sample();
    }

    // ---------------------------------------------------------------- the view
    void view_part(Json& view) {
        Json model = {{"name", tr("voice.own_model")}, {"job", job_}, {"progress", nullptr}, {"action", nullptr}};
        std::string text;
        std::string dot;
        if (busy_ == Busy::kChecking) {
            text = tr("learning.checking");
        } else if (busy_ == Busy::kDownloading) {
            text = progress_text();
            model["progress"] = {{"done", done_mb_}, {"total", total_mb_}};
            model["action"] = {{"act", "own-cancel"}, {"text", tr("learning.cancel")}};
        } else if (!installed_.present) {
            text = fill(tr("learning.status_absent_size"), {std::to_string(kDownloadMb)});
            dot = "warn";
            model["action"] = {{"act", "own-download"}, {"text", tr("learning.download")}};
        } else {
            text = fill(tr("voice.model_installed"), {std::to_string(installed_.version)});
            dot = "ok";
            const std::string remote = std::to_string(remote_version_);
            if (remote_version_ > installed_.version) {
                text += kDot + fill(tr("learning.has_update"), {remote});
                model["action"] = {{"act", "own-download"}, {"text", fill(tr("learning.update_to"), {remote})}};
            } else {
                if (remote_version_ != 0) text += kDot + tr("learning.latest");
                model["action"] = {{"act", "own-check"}, {"text", tr("learning.check")}};
            }
        }
        if (busy_ == Busy::kNone && !note_.empty()) text += kDot + note_;
        model["state"] = text;
        model["dot"] = dot;
        model["actionEnabled"] = model["removeEnabled"] = model["importEnabled"] = busy_ == Busy::kNone;
        model["remove"] = installed_.present && busy_ != Busy::kDownloading;
        // What the switch still needs.
        Json missing = Json::array();
        if (draft().voice_own_voice && !installed_.present) missing.push_back(tr("voice.own_no_model"));
        if (draft().voice_own_voice && !sample_) missing.push_back(tr("voice.own_no_sample"));
        view["ownVoice"] = {{"model", model},
                            {"sample", {{"there", sample_}, {"recording", recording_ != Recording::kNone},
                                        {"saving", recording_ == Recording::kEnding}, {"job", sample_job_}}},
                            {"missing", missing}};
    }
    std::string progress_text() {
        return fill(tr(importing_ ? "learning.importing" : "learning.downloading"),
                    {std::to_string(done_mb_), std::to_string(total_mb_)});
    }

    // ---------------------------------------------------------------- the model
    void state(const Json&, const Reply& reply) {
        read_files();
        reply.ok({{"view", api_.view()}});
    }

    void check(const Json&, const Reply& reply) {
        if (api_.saving() || busy_ != Busy::kNone) return reply.fail("busy");
        busy_ = Busy::kChecking;
        note_.clear();
        reply.ok({{"view", api_.view()}});
        off_thread([this] { return sv().check_own_voice(); },
                   [this](const RemoteCheck& checked) {
                       busy_ = Busy::kNone;
                       if (checked.status == Status::kOk) {
                           remote_version_ = checked.version;
                       } else {
                           note_ = tr(checked.status == Status::kInvalid ? "learning.failed_invalid" : "learning.failed_network");
                       }
                       emit_change();
                   });
    }

    void download(const Json&, const Reply& reply) {
        if (api_.saving() || busy_ != Busy::kNone) return reply.fail("busy");
        start_job(std::wstring(), reply);
    }

    void remove(const Json&, const Reply& reply) {
        if (api_.saving() || busy_ != Busy::kNone) return reply.fail("busy");
        // zhiyi-server may still have it open.
        note_ = sv().remove_own_voice() ? std::string() : tr("learning.translator_remove_later");
        remote_version_ = 0;
        read_files();
        reply.ok({{"view", api_.view()}});
    }

    // A download (`path` empty) or an offline package.
    void start_job(const std::wstring& path, const Reply& reply) {
        busy_ = Busy::kDownloading;
        importing_ = !path.empty();
        note_.clear();
        done_mb_ = total_mb_ = 0;
        const auto cancel = std::make_shared<std::atomic<bool>>(false);
        const std::string job = job_ = api_.start_job([cancel] { cancel->store(true); });
        reply.ok({{"job", job}, {"view", api_.view()}});
        emit_change();
        struct Done {
            Status status = Status::kNetwork;
            std::string needs_app;
        };
        auto self = shared_from_this();
        off_thread(
            [self, path, cancel, job] {
                const ProgressMb progress = [self, job](std::uint64_t done, std::uint64_t total) {
                    self->post([self, job, done, total] { self->progressed(job, done, total); });
                };
                Done done;
                done.status = path.empty() ? self->sv().install_own_voice(cancel.get(), progress, &done.needs_app)
                                           : self->sv().install_offline(path, cancel.get(), progress);
                return done;
            },
            [this, job](const Done& done) { finished(job, done.status, done.needs_app); });
    }

    void progressed(const std::string& job, std::uint64_t done, std::uint64_t total) {
        if (job_ != job) return;
        done_mb_ = done;
        total_mb_ = total;
        api_.job_progress(job, {{"done", done}, {"total", total}, {"text", progress_text()}});
    }

    void finished(const std::string& job, Status status, const std::string& needs_app) {
        busy_ = Busy::kNone;
        job_.clear();
        read_files();
        if (status == Status::kOk) {
            api_.job_done(job, {{"installed", true}});
        } else {
            note_ = needs_app.empty() ? tr(failure_key(status)) : fill(tr("voice.needs_app"), {needs_app});
            api_.job_failed(job, status == Status::kCancelled ? "cancelled" : "failed", note_);
        }
        emit_change();
    }
    const char* failure_key(Status status) const {
        switch (status) {
        case Status::kCancelled: return importing_ ? "offline.cancelled" : "learning.cancelled";
        case Status::kDisk: return "voice.failed_disk";
        case Status::kInvalid: return importing_ ? "offline.invalid_file" : "learning.failed_invalid";
        default: return "learning.failed_network";
        }
    }

    void import_offline(const Json& args, const Reply& reply) {
        if (api_.saving() || busy_ != Busy::kNone) return reply.fail("busy");
        if (args.value("confirmed", false)) {  // the older package the page asked about
            if (offline_path_.empty()) return reply.fail("bad_request");
            return start_job(std::exchange(offline_path_, {}), reply);
        }
        WebApiHost::FilePick pick;
        pick.title_key = "offline.pick_title";
        pick.filters = {{"offline.file_type", L"*.zip;*.json"}, {"backup.all_files", L"*.*"}};
        pick.start_in_downloads = true;
        auto self = shared_from_this();
        api_.host().pick_file(pick, [self, reply](bool ok, const std::wstring& path) {
            if (!ok || path.empty()) return reply.ok({{"cancelled", true}});
            self->off_thread([self, path] { return self->sv().open_offline(path); },
                             [self, path, reply](const OfflinePackageInfo& info) { self->offline_opened(path, info, reply); });
        });
    }

    void offline_opened(const std::wstring& path, const OfflinePackageInfo& info, const Reply& reply) {
        const auto fail = [&](const std::string& text) { reply.ok({{"error", text}, {"view", api_.view()}}); };
        if (info.status != Status::kOk) return fail(tr(info.status == Status::kDisk ? "offline.unreadable" : "offline.invalid"));
        if (info.kind != OfflinePackageInfo::Kind::kOwnVoice) {
            const OfflinePlace right = offline_place(info.kind);
            if (!*right.kind) return fail(tr("offline.invalid"));
            return fail(fill(tr("offline.wrong_kind"), {tr(right.kind), fill(tr(right.place), {tr(right.nav)})}));
        }
        if (info.needs_app) return fail(fill(tr("voice.needs_app"), {info.min_app}));
        if (busy_ != Busy::kNone) return reply.fail("busy");
        read_files();
        if (installed_.present && installed_.version == info.version) {
            return fail(fill(tr("offline.same"), {std::to_string(info.version)}));
        }
        if (installed_.present && installed_.version > info.version) {
            offline_path_ = path;
            return reply.ok({{"confirm", fill(tr("offline.older"), {std::to_string(info.version), std::to_string(installed_.version)})}});
        }
        start_job(path, reply);
    }

    // ---------------------------------------------------------------- the voice sample
    void record(const Json&, const Reply& reply) {
        if (recording_ != Recording::kNone) return reply.fail("busy");
        recording_ = Recording::kStarting;
        wanted_ = Wanted::kNothing;
        const std::string job = sample_job_ = api_.start_job([this] { end_recording(Wanted::kCancel); });
        reply.ok({{"job", job}, {"view", api_.view()}});
        auto self = shared_from_this();
        const Config config = draft();
        off_thread(
            [self, config, job] {
                return self->sv().start_sample(
                    config,
                    [self, job](float level, int seconds) {
                        self->post([self, job, level, seconds] {
                            self->api_.job_progress(job, {{"level", level}, {"seconds", seconds}});
                        });
                    },
                    [self, job](SampleError error) {
                        self->post([self, job, error] {
                            if (self->sample_job_ != job) return;
                            self->microphone_error_ = error;
                            self->end_recording(error == SampleError::kNone ? Wanted::kSave : Wanted::kCancel);
                        });
                    });
            },
            [this](SampleError error) {
                if (error != SampleError::kNone) return recorded(error);
                recording_ = Recording::kRunning;
                if (wanted_ != Wanted::kNothing) end_recording(wanted_);  // asked for while the microphone was opened
            });
    }

    void stop_record(const Json&, const Reply& reply) {
        if (recording_ == Recording::kNone) return reply.fail("bad_request");
        reply.ok();
        end_recording(Wanted::kSave);
    }

    enum class Wanted { kNothing, kSave, kCancel };
    void end_recording(Wanted wanted) {
        if (recording_ == Recording::kStarting) wanted_ = wanted;
        if (recording_ != Recording::kRunning) return;
        recording_ = Recording::kEnding;
        emit_change();
        auto self = shared_from_this();
        const Config config = draft();
        if (wanted == Wanted::kSave) {
            off_thread([self, config] { return self->sv().finish_sample(config); },
                       [this](SampleError error) { recorded(error); });
        } else {
            off_thread([self] { self->sv().cancel_sample(); return true; },
                       [this](bool) { recorded(microphone_error_, true); });
        }
    }

    void recorded(SampleError error, bool dropped = false) {
        recording_ = Recording::kNone;
        microphone_error_ = SampleError::kNone;
        const std::string job = std::exchange(sample_job_, {});
        read_files();
        if (error != SampleError::kNone) {
            api_.job_failed(job, "failed", tr(error_key(error)));
        } else if (dropped) {
            api_.job_failed(job, "cancelled", "");
        } else {
            api_.job_done(job, Json::object());
        }
        emit_change();
    }

    void delete_sample(const Json&, const Reply& reply) {
        if (recording_ != Recording::kNone) return reply.fail("busy");
        const bool gone = sv().delete_voice_sample();
        read_files();
        if (!gone) return reply.ok({{"error", tr("voice.own_delete_failed")}, {"view", api_.view()}});
        reply.ok({{"view", api_.view()}});
    }

    WebApi& api_;
    std::weak_ptr<int> life_;  // the handlers own it: expired once the window's bridge is gone
    Installed installed_;
    bool sample_ = false;  // one is recorded
    // The model.
    enum class Busy { kNone, kChecking, kDownloading };
    Busy busy_ = Busy::kNone;
    std::uint32_t remote_version_ = 0;  // what the last check found (0: not checked)
    std::string note_;                  // why the last check, download or removal did not work
    std::string job_;
    bool importing_ = false;
    std::uint64_t done_mb_ = 0;
    std::uint64_t total_mb_ = 0;
    std::wstring offline_path_;  // an older package the page is asked about
    // The sample's recording.
    enum class Recording { kNone, kStarting, kRunning, kEnding };
    Recording recording_ = Recording::kNone;
    Wanted wanted_ = Wanted::kNothing;
    SampleError microphone_error_ = SampleError::kNone;  // why it ended by itself
    std::string sample_job_;
};

}  // namespace

void register_own_voice_handlers(WebApi& api) { std::make_shared<OwnVoicePage>(api)->register_all(); }

}  // namespace settings
}  // namespace cxxime
