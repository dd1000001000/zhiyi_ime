// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 高级模型 on the Playground page (settings/web/playground/advanced.js): its switch, download, device, speed line
// and removal, playground.uni in the configuration, and the switches of its functions. How to add messages: web_api_pages.h. The files and the model
// are reached through models_services.h.
//
//   uni.state                       the files and the cards again -> {view}
//   uni.imported                    a backup was imported: functions without their files here go off -> {view}
//   uni.check                       -> {view} at once; the result comes with config.changed
//   uni.download                    -> {job, view}
//   uni.remove                      (the page asked first) -> {view}
//   uni.importOffline {confirmed}   file dialog, then -> {job, view} | {confirm: text} | {error: text, view}
//   view: view["playground"]["uni"] (view_part below), view["options"]["playground.uni.device"]
//
// A function (kFunctions) uses the downloaded model or the user's own, a plugin (view.models.own, web_api_models.cc).
// For the downloaded one most have a LoRA, downloaded, with the model when that is missing too, when the function is
// switched on; that job is shown in the model's row and in the function's. A plugin needs no files: nothing here
// switches its function off.
//
// The main switch only lets the functions be used: it downloads and tests nothing, and only the user turns it. The
// switches are saved with Apply; downloads and the removal act at once. A download by the button or from a file
// switches no function on. A function on without its LoRA counts as off (a backup from another computer). Removing the
// model switches off every function that needs it, and so does a card it cannot run on. playground.uni.mixed, the switch of 混输, is no key of the file: it is "mixed" in languages.cycle.

#include "web_api.h"
#include "web_api_pages.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/machine_translation.h>

#include "input_view_model.h"
#include "models_services.h"

namespace cxxime {
namespace settings {

namespace {

using namespace models_page;
using Json = nlohmann::json;
using Reply = WebBridge::Reply;

constexpr char kEnable[] = "playground.uni.enable";
constexpr char kDevice[] = "playground.uni.device";
constexpr char kMixed[] = "playground.uni.mixed";
constexpr char kModelAccess[] = "playground.uni.memory.model_access";
constexpr char kDeviceFailed[] = "playground.uni.device_failed";
constexpr char kDot[] = " \xC2\xB7 ";

// The speed line converts a real sentence with this LoRA and checks the answer; the button brings it with the base.
constexpr char kSpeedLora[] = "compose";
// About what the base, the runtime and one LoRA are, counted as the progress counts it. Said before the click; the
// exact size is in the manifest, which is only read then.
constexpr int kFirstDownloadMb = 710;
constexpr int kLoraMb = 37;  // the same for one function's LoRA

// The functions, each with its switch.
struct Function {
    const char* path;                            // also its place in the file, but for 混输
    int row;                                     // where the user's own model is chosen (models_settings.h); -1: nowhere
    const char* lora;                            // nullptr: none
    bool (*on)(const Config& config);
    void (*set)(Config& config, bool on);
    const char* (*needs)(const Config& config);  // the text of another switch that must be on first, or nullptr
    int (*slow_ms)(const Config& config);        // the page advises against it when the speed line is slower; 0: no advice
};
const char* needs_nothing(const Config&) { return nullptr; }
int never_slow(const Config&) { return 0; }
const Function kFunctions[] = {
    {kMixed, models::kConvertRow, kSpeedLora, input::mixed_ticked, input::tick_mixed, needs_nothing, never_slow},
    {"playground.uni.correct.enable", models::kCorrectRow, "correct", [](const Config& c) { return c.uni.correct.enable; },
     [](Config& c, bool on) { c.uni.correct.enable = on; }, needs_nothing, [](const Config& c) { return c.uni.correct.slow_ms; }},
    {"playground.uni.memory.enable", -1, nullptr, [](const Config& c) { return c.uni.memory.enable; },
     [](Config& c, bool on) { c.uni.memory.enable = on; }, needs_nothing, never_slow},
    // 自动记忆: a choice of three. "read" is off; more than "add" is chosen in the table's `set`.
    {kModelAccess, models::kRememberRow, "memory", [](const Config& c) { return c.uni.memory.model_may_add(); },
     [](Config& c, bool on) { c.uni.memory.model_access = on ? "add" : "read"; },
     [](const Config& c) -> const char* { return c.uni.memory.enable ? nullptr : "playground.uni.memory"; }, never_slow},
    {"playground.uni.choice.enable", models::kAdvancedRankRow, "choice", [](const Config& c) { return c.uni.choice.enable; },
     [](Config& c, bool on) { c.uni.choice.enable = on; },
     [](const Config& c) -> const char* { return c.laya.rank ? nullptr : "general.laya_rank"; },
     [](const Config& c) { return c.uni.choice.slow_ms; }},
    {"playground.uni.predict.enable", models::kAdvancedNextRow, "predict", [](const Config& c) { return c.uni.predict.enable; },
     [](Config& c, bool on) { c.uni.predict.enable = on; },
     [](const Config& c) -> const char* { return c.laya.next_words ? nullptr : "general.next_words"; }, never_slow},
};
const Function* function_of(const std::string& path) {
    for (const Function& one : kFunctions) {
        if (path == one.path) return &one;
    }
    return nullptr;
}

// The function uses the user's own model.
bool own(const Config& config, const Function& function) {
    return function.row >= 0 && !row_value(config, function.row).empty();
}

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

enum class Busy { kNone, kChecking, kDownloading, kTesting, kRemoving };

const char* busy_name(Busy busy) {
    switch (busy) {
    case Busy::kChecking: return "checking";
    case Busy::kDownloading: return "downloading";
    case Busy::kTesting: return "testing";
    case Busy::kRemoving: return "removing";
    case Busy::kNone: break;
    }
    return "none";
}

class UniPage : public std::enable_shared_from_this<UniPage> {
public:
    explicit UniPage(WebApi& api) : api_(api) {}

    void register_all() {
        auto life = std::make_shared<int>(0);
        life_ = life;
        add_table();
        auto self = shared_from_this();
        api_.add_view_part([self, life](Json& view) { self->view_part(view); });
        // Each handler holds the page (the handlers outlive this call) and its life.
        const auto keep = [self, life](void (UniPage::*handler)(const Json&, const Reply&)) {
            return [self, life, handler](const Json& args, const Reply& reply) { ((*self).*handler)(args, reply); };
        };
        api_.on("uni.state", keep(&UniPage::state));
        api_.on("uni.imported", keep(&UniPage::imported));
        api_.on("uni.check", keep(&UniPage::check));
        api_.on("uni.download", keep(&UniPage::download));
        api_.on("uni.remove", keep(&UniPage::remove));
        api_.on("uni.importOffline", keep(&UniPage::import_offline));
        api_.own_model_chosen = [self](Config& config, int row) { self->own_model_chosen(config, row); };
        api_.own_model_gone = [self] { self->switch_off_everywhere(self->without_lora()); };
    }

private:
    // ---------------------------------------------------------------- basics
    ModelsServices& sv() { return services(); }
    std::string tr(const char* key) { return api_.host().text(key); }
    Config& draft() { return api_.draft().draft(); }
    // A text kept for later views, which may be in another language.
    struct Text {
        std::string key;  // "": none
        std::string first, second;
    };
    std::string text_of(const Text& text) {
        return text.key.empty() ? std::string() : fill(tr(text.key.c_str()), {text.first, text.second});
    }
    void emit_change() { api_.bridge().emit("config.changed", api_.view()); }
    // Back to the window thread; dropped once the window is gone (a download or a test may still run then).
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

    // ---------------------------------------------------------------- what is there
    // Read once for the first view (a function counts as off without files), then on each visit and after each job.
    const UniInstalled& installed() {
        if (!installed_read_) read_installed();
        return installed_;
    }
    void read_installed() {
        installed_ = sv().uni();
        installed_read_ = true;
    }
    bool lora_there(const char* lora) {
        const std::vector<std::string>& loras = installed().loras;
        return installed().present && std::find(loras.begin(), loras.end(), lora) != loras.end();
    }
    bool lora_there(const Function& function) { return !function.lora || lora_there(function.lora); }
    bool downloading(const Function& function) const { return busy_ == Busy::kDownloading && for_function_ == &function; }
    // What the function works with is there, or on its way.
    bool supplied(const Config& config, const Function& function) {
        return own(config, function) || lora_there(function) || downloading(function);
    }

    // The cards with enough memory; then the processor. Asked for once (Vulkan, about 0.15 s), not before the
    // page is opened or the switch is used.
    void read_devices() {
        if (devices_read_) return;
        cards_ = sv().translator_gpus(static_cast<std::uint64_t>(draft().uni.min_gpu_memory_mb));
        cpu_ = sv().cpu();
        devices_read_ = true;
    }
    bool listed(const std::string& device) {
        read_devices();
        return device == mt::kCpuDevice ||
               std::any_of(cards_.begin(), cards_.end(), [&](const GpuAdapter& card) { return card.key == device; });
    }
    // The one chosen; none yet, or one this computer does not have (a backup from another one): the first listed.
    std::string device_of(const Config& config) {
        if (listed(config.uni.device)) return config.uni.device;
        return cards_.empty() ? mt::kCpuDevice : cards_.front().key;
    }
    Json device_options() {
        Json options = Json::array();
        if (!devices_read_) return options;
        for (std::size_t i = 0; i < cards_.size(); ++i) {
            const std::string text = cards_.size() > 1 ? fill(tr("general.device_gpu_n"), {cards_[i].name, std::to_string(i + 1)})
                                                       : fill(tr("general.device_gpu"), {cards_[i].name});
            options.push_back({{"v", cards_[i].key}, {"text", text}});
        }
        const std::string name = cpu_.name.empty() ? "?" : cpu_.name;
        const std::string text = cpu_.packages > 1 ? fill(tr("general.device_cpus"), {name, std::to_string(cpu_.packages)})
                                                   : fill(tr("general.device_cpu"), {name});
        options.push_back({{"v", mt::kCpuDevice}, {"text", text}});
        return options;
    }

    // ---------------------------------------------------------------- settings (config.set)
    // Not in settings_tables.h: an AI app cannot change them.
    void add_table() {
        auto self = shared_from_this();
        SettingsTable table;
        table.paths = {kEnable, kDevice};
        for (const Function& function : kFunctions) table.paths.push_back(function.path);
        table.value = [self](const Config& config, const std::string& path) -> Json {
            if (path == kEnable) return config.uni.enable;
            if (const Function* f = function_of(path)) {
                const bool on = config.uni.enable && f->on(config) && self->supplied(config, *f);
                if (path == kModelAccess) return on ? config.uni.memory.model_access : "read";
                return on;
            }
            return self->devices_read_ ? self->device_of(config) : config.uni.device;
        };
        table.enabled = [self](const Config& config, const std::string& path) {
            if (const Function* f = function_of(path)) {
                return config.uni.enable && !f->needs(config) && (self->supplied(config, *f) || self->busy_ == Busy::kNone);
            }
            if (path == kDevice) return self->busy_ == Busy::kNone && self->installed().present;
            return true;
        };
        table.set = [self, enabled = table.enabled](Config& config, const std::string& path, const Json& value) {
            if (path == kDevice || path == kModelAccess ? !value.is_string() : !value.is_boolean()) return general::SetError::kWrongType;
            if (!enabled(config, path)) return general::SetError::kDisabled;
            if (path == kEnable) {
                self->turn(config, value.get<bool>());
                if (value.get<bool>()) drop_taken_correct_shortcut(config);  // as below: its key rested too
                return general::SetError::kNone;
            }
            if (const Function* f = function_of(path)) {
                if (path == kModelAccess) {
                    const std::string access = value.get<std::string>();
                    if (access != "read" && access != "add" && access != "edit") return general::SetError::kBadValue;
                    config.uni.memory.model_access = access;
                } else {
                    f->set(config, value.get<bool>());
                }
                self->function_turned(config, *f);
                drop_taken_correct_shortcut(config);  // another key may have it since: 改错 begins without one then
                return general::SetError::kNone;
            }
            if (!self->listed(value.get<std::string>())) return general::SetError::kBadValue;
            config.uni.device = value.get<std::string>();
            self->forget_speed();
            self->post([self] { self->start_test(); });  // it must run there
            return general::SetError::kNone;
        };
        api_.add_table(std::move(table));
    }

    void turn(Config& config, bool on) {
        config.uni.enable = on;
        if (on) config.uni.device = device_of(config);
        else if (for_function_) cancel_->store(true);
    }

    void function_turned(const Config& config, const Function& function) {
        if (!function.on(config)) {
            if (downloading(function)) cancel_->store(true);
        } else if (own(config, function)) {
            return;
        } else if (!lora_there(function) && busy_ == Busy::kNone) {
            for_function_ = &function;
            start_job(std::wstring());
        } else if (function.lora && hint_.key == kDeviceFailed) {
            auto self = shared_from_this();
            post([self] { self->start_test(); });  // the user tries again
        }
    }

    // The function of `row` has got another model. With the user's own it is switched on at once, unless another
    // switch must be on first; back on the downloaded one, it stays on only with its files.
    void own_model_chosen(Config& config, int row) {
        for (const Function& function : kFunctions) {
            if (function.row != row) continue;
            if (!own(config, function)) {
                if (!supplied(config, function)) function.set(config, false);
            } else if (!function.needs(config) && !function.on(config)) {
                function.set(config, true);
                drop_taken_correct_shortcut(config);
            }
        }
    }

    // ---------------------------------------------------------------- the view
    void view_part(Json& view) {
        const bool have = installed().present;
        Json part = {{"present", have}, {"busy", busy_name(busy_)}, {"job", job_}, {"progress", nullptr}, {"action", nullptr}};
        std::string state;
        std::string dot;
        if (busy_ == Busy::kChecking) {
            state = tr("learning.checking");
        } else if (busy_ == Busy::kRemoving) {
            state = tr("playground.uni.removing");
        } else if (busy_ == Busy::kDownloading) {
            state = progress_text();
            part["progress"] = {{"done", done_mb_}, {"total", total_mb_}};
            part["action"] = {{"act", "uni-cancel"}, {"text", tr("learning.cancel")}};
        } else if (!have) {
            state = fill(tr("learning.status_absent_size"), {std::to_string(kFirstDownloadMb)});
            dot = "warn";
            part["action"] = {{"act", "uni-download"}, {"text", tr("learning.download")}};
        } else {
            state = fill(tr("playground.uni.installed"), {std::to_string(installed_.size_mb)});
            dot = "ok";
            const std::string remote = std::to_string(remote_version_);
            if (remote_version_ > installed_.version) {
                state += kDot + fill(tr("learning.has_update"), {remote});
                part["action"] = {{"act", "uni-download"}, {"text", fill(tr("learning.update_to"), {remote})}};
            } else {
                if (remote_version_ != 0) state += kDot + tr("learning.latest");
                part["action"] = {{"act", "uni-check"}, {"text", tr("learning.check")}};
            }
        }
        const std::string note = text_of(note_);
        if (busy_ == Busy::kNone && !note.empty()) state += kDot + note;
        part["state"] = state;
        part["dot"] = dot;
        part["note"] = note;
        part["actionEnabled"] = busy_ == Busy::kNone || busy_ == Busy::kDownloading;
        part["remove"] = (have || left_) && (busy_ == Busy::kNone || busy_ == Busy::kTesting);
        part["removeEnabled"] = busy_ == Busy::kNone;
        part["importEnabled"] = busy_ == Busy::kNone;
        part["hint"] = busy_ == Busy::kTesting ? tr("playground.uni.testing") : text_of(hint_);
        part["hintWarn"] = busy_ != Busy::kTesting && hint_warn_;
        part["functions"] = Json::object();
        bool any_own = false;
        for (const Function& function : kFunctions) {
            any_own = any_own || own(draft(), function);
            part["functions"][function.path] = function_hint(function);
        }
        part["desc"] = tr(any_own ? "playground.uni.desc_own" : "playground.uni.desc");
        part["jobFunction"] = busy_ == Busy::kDownloading && for_function_ ? for_function_->path : "";
        view["playground"]["uni"] = std::move(part);
        view["options"][kDevice] = device_options();
    }
    // What a function's row says after its description: why it cannot be switched on, or how large it is; and whether
    // its model can be chosen now ("choose"). What is wrong with the user's own model: view.models.own.
    Json function_hint(const Function& function) {
        const Config& config = draft();
        std::string text;
        bool warn = false;
        if (const char* other = function.needs(config)) {
            text = fill(tr("playground.uni.needs_switch"), {tr(other)});
        } else if (downloading(function)) {
            text = progress_text();
        } else if (own(config, function)) {
            // neither a download nor this computer's speed
        } else if (!lora_there(function)) {
            text = fill(tr("learning.status_absent_size"), {std::to_string(installed().present ? kLoraMb : kFirstDownloadMb)});
        } else if (function.slow_ms(config) > 0 && speed_ms_ > function.slow_ms(config)) {
            text = tr("playground.uni.slow");
            warn = true;
        }
        return {{"hint", text}, {"warn", warn}, {"choose", config.uni.enable && !downloading(function)}};
    }
    std::string progress_text() {
        return fill(tr(importing_ ? "learning.importing" : "learning.downloading"),
                    {std::to_string(done_mb_), std::to_string(total_mb_)});
    }

    // ---------------------------------------------------------------- messages
    void state(const Json&, const Reply& reply) {
        read_installed();
        read_devices();
        if (draft().uni.enable) draft().uni.device = device_of(draft());
        reply.ok({{"view", api_.view()}});
    }

    // The backup of a computer with more of the model than this one. The page shows as off what has no files, but
    // other programs only see the file: 改错's key would be taken from them.
    void imported(const Json&, const Reply& reply) {
        read_installed();
        if (busy_ != Busy::kDownloading) switch_off_everywhere(without_lora());
        reply.ok({{"view", api_.view()}});
    }

    void check(const Json&, const Reply& reply) {
        if (api_.saving() || busy_ != Busy::kNone) return reply.fail("busy");
        busy_ = Busy::kChecking;
        note_ = {};
        reply.ok({{"view", api_.view()}});
        off_thread([this] { return sv().check_uni(); },
                   [this](const RemoteCheck& checked) {
                       busy_ = Busy::kNone;
                       if (checked.status == Status::kOk) {
                           remote_version_ = checked.version;
                       } else {
                           note_ = {checked.status == Status::kInvalid ? "learning.failed_invalid" : "learning.failed_network"};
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
        busy_ = Busy::kRemoving;
        note_ = {};
        hint_ = {};
        emit_change();
        off_thread([this] { return sv().remove_uni(); },
                   [this, reply](bool gone) {
                       busy_ = Busy::kNone;
                       left_ = !gone;
                       if (left_) note_ = {"playground.uni.remove_left"};
                       read_installed();
                       if (!installed_.present) switch_off_everywhere(without_lora());
                       reply.ok({{"view", api_.view()}});
                       emit_change();
                   });
    }
    std::vector<const Function*> without_lora() {
        std::vector<const Function*> functions;
        for (const Function& function : kFunctions) {
            if (!lora_there(function) && !downloading(function)) functions.push_back(&function);
        }
        return functions;
    }
    // For when the page switches functions off by itself, but for those with the user's own model: at once in the file
    // too. Else zhiyi-server would go on with them, and a download or an import later would find them switched on.
    void switch_off_everywhere(const std::vector<const Function*>& functions) {
        Config disk;
        const bool have_disk = api_.host().read_config(disk);
        const auto place = [](std::string path) {
            std::replace(path.begin(), path.end(), '.', '/');
            return Json::json_pointer("/" + path);
        };
        Json patch;
        for (const Function* function : functions) {
            for (Config* config : {&draft(), &api_.draft().loaded()}) {
                if (!own(*config, *function)) function->set(*config, false);
            }
            if (!have_disk || !function->on(disk) || own(disk, *function)) continue;
            function->set(disk, false);
            const std::string path = function->path;
            if (path == kMixed) {
                Json& cycle = patch["languages"]["cycle"] = Json::array();
                for (const Language language : disk.input_methods.language_cycle) cycle.push_back(std::string(language_id(language)));
            } else if (path == kModelAccess) {
                patch[place(path)] = disk.uni.memory.model_access;
            } else {
                patch[place(path)] = false;
            }
        }
        if (patch.is_null()) return;
        off_thread([this, text = patch.dump()] { return sv().patch_server(text); }, [](bool) {});
    }

    // ---------------------------------------------------------------- download and import
    // A download (`path` empty) or an offline package. `reply`: the message that asked, answered once the job
    // has begun; none when a function's switch did.
    void start_job(const std::wstring& path, const Reply& reply = {}) {
        // What comes switches nothing on by itself: a function may be on in the file without its LoRA (a backup of
        // another computer), and counted as off until now.
        std::vector<const Function*> functions = without_lora();
        functions.erase(std::remove(functions.begin(), functions.end(), for_function_), functions.end());
        switch_off_everywhere(functions);
        busy_ = Busy::kDownloading;
        importing_ = !path.empty();
        note_ = {};
        done_mb_ = total_mb_ = 0;
        cancel_ = std::make_shared<std::atomic<bool>>(false);
        const auto cancel = cancel_;
        const std::string job = job_ = api_.start_job([this, cancel] {  // the page's cancel button
            if (for_function_ && !own(draft(), *for_function_)) for_function_->set(draft(), false);
            cancel->store(true);
        });
        reply.ok({{"job", job}, {"view", api_.view()}});
        emit_change();
        struct Done {
            Status status = Status::kNetwork;
            std::string needs_app;
        };
        const std::vector<std::string> loras = {for_function_ ? for_function_->lora : kSpeedLora};
        auto self = shared_from_this();
        off_thread(
            [self, path, cancel, job, loras] {
                const ProgressMb progress = [self, job](std::uint64_t done, std::uint64_t total) {
                    self->post([self, job, done, total] { self->progressed(job, done, total); });
                };
                Done done;
                done.status = path.empty() ? self->sv().install_uni(loras, cancel.get(), progress, &done.needs_app)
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
        const bool still_wanted = for_function_ && draft().uni.enable && for_function_->on(draft()) && !own(draft(), *for_function_);
        if (status == Status::kCancelled && cancel_->load() && still_wanted) {
            // Switched off, and on again before the download had ended: it goes on with what has come.
            api_.job_failed(job, "cancelled", tr("learning.cancelled"));
            return start_job(std::wstring());
        }
        busy_ = Busy::kNone;
        job_.clear();
        cancel_.reset();
        const Function* const function = std::exchange(for_function_, nullptr);
        const bool tested = !installed().loras.empty();
        read_installed();
        if (status != Status::kOk) {
            note_ = needs_app.empty() ? Text{failure_key(status)} : Text{"playground.uni.needs_app", needs_app};
            if (function) switch_off_everywhere({function});
            api_.job_failed(job, status == Status::kCancelled ? "cancelled" : "failed", text_of(note_));
        } else {
            left_ = false;
            api_.job_done(job, {{"installed", true}});
            if (!function || !tested || function->lora == kSpeedLora) start_test();  // also shows that it runs
        }
        emit_change();
    }
    const char* failure_key(Status status) const {
        switch (status) {
        case Status::kCancelled: return importing_ ? "offline.cancelled" : "learning.cancelled";
        case Status::kDisk: return "playground.uni.failed_disk";
        case Status::kInvalid: return importing_ ? "offline.invalid_file" : "learning.failed_invalid";
        default: return "learning.failed_network";
        }
    }

    void import_offline(const Json& args, const Reply& reply) {
        if (api_.saving() || busy_ != Busy::kNone) return reply.fail("busy");
        if (args.value("confirmed", false)) {
            // The page said yes to an older version: the package chosen before.
            if (offline_path_.empty()) return reply.fail("bad_request");
            const std::wstring path = std::exchange(offline_path_, {});
            return start_job(path, reply);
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
        if (info.kind != OfflinePackageInfo::Kind::kUni) {
            const OfflinePlace right = offline_place(info.kind);
            if (!*right.kind) return fail(tr("offline.invalid"));
            return fail(fill(tr("offline.wrong_kind"), {tr(right.kind), fill(tr(right.place), {tr(right.nav)})}));
        }
        if (info.needs_app) return fail(fill(tr("playground.uni.needs_app"), {info.min_app}));
        if (busy_ != Busy::kNone) return reply.fail("busy");
        read_installed();
        const UniInstalled& here = installed_;
        if (here.present && here.version == info.version) {
            // The same version again brings the functions that are still missing.
            const bool more = std::any_of(info.loras.begin(), info.loras.end(), [&](const std::string& id) {
                return std::find(here.loras.begin(), here.loras.end(), id) == here.loras.end();
            });
            if (!more) return fail(fill(tr("offline.same"), {std::to_string(info.version)}));
        }
        if (here.present && here.version > info.version) {
            offline_path_ = path;
            return reply.ok({{"confirm", fill(tr("offline.older"), {std::to_string(info.version), std::to_string(here.version)})}});
        }
        start_job(path, reply);
    }

    // ---------------------------------------------------------------- the speed line
    void forget_speed() {
        hint_ = {};
        hint_warn_ = false;
        speed_ms_ = 0;
    }
    void start_test() {
        if (busy_ != Busy::kNone || installed().loras.empty()) return;
        const std::string device = device_of(draft());
        const int threads = draft().uni.cpu_threads;
        busy_ = Busy::kTesting;
        forget_speed();
        emit_change();
        off_thread([this, device, threads] { return sv().test_uni(device, threads); },
                   [this, device](const TranslatorTest& tested) {
                       busy_ = Busy::kNone;
                       if (tested.works) speed_ms_ = tested.device_ms > 0 ? tested.device_ms : tested.cpu_ms;
                       const std::string device_ms = std::to_string(tested.device_ms), cpu_ms = std::to_string(tested.cpu_ms);
                       if (!tested.works) {
                           // Never to the processor by itself: the page says why, and the user chooses. The file
                           // keeps another device that was only left to try this one.
                           Config disk;
                           const bool in_use = api_.host().read_config(disk) && disk.uni.device == device;
                           std::vector<const Function*> stopped;
                           for (const Function& function : kFunctions) {
                               if (!function.lora) continue;
                               stopped.push_back(&function);
                               if (!own(draft(), function)) function.set(draft(), false);
                           }
                           if (in_use) switch_off_everywhere(stopped);
                           hint_ = {kDeviceFailed};
                           hint_warn_ = true;
                       } else if (tested.device_ms == 0 && tested.cpu_ms == 0) {
                           hint_ = {};  // it starts; the speed is measured with 混输's LoRA
                       } else if (tested.device_ms == 0) {
                           hint_ = {"playground.uni.speed_cpu", cpu_ms};
                       } else if (tested.cpu_ms > 0) {
                           hint_warn_ = tested.device_ms > tested.cpu_ms;
                           hint_ = {hint_warn_ ? "playground.uni.speed_slower" : "playground.uni.speed", device_ms, cpu_ms};
                       } else {
                           hint_ = {"playground.uni.speed_gpu", device_ms};
                       }
                       emit_change();
                   });
    }

    WebApi& api_;
    std::weak_ptr<int> life_;  // the handlers own it: expired once the window's bridge is gone
    UniInstalled installed_;
    bool installed_read_ = false;
    bool devices_read_ = false;
    std::vector<GpuAdapter> cards_;
    CpuInfo cpu_;
    std::uint32_t remote_version_ = 0;  // what the last check found (0: not checked)
    Busy busy_ = Busy::kNone;
    bool left_ = false;  // an uninstall could not delete everything: it is offered again
    Text note_;  // why the last check, download or removal did not work
    Text hint_;  // the last test's result
    bool hint_warn_ = false;
    int speed_ms_ = 0;  // the last test's time on the device in use; 0: none
    // The running download or import.
    std::string job_;
    std::shared_ptr<std::atomic<bool>> cancel_;
    bool importing_ = false;
    const Function* for_function_ = nullptr;  // whose switch started it: switched off again, it is cancelled
    std::uint64_t done_mb_ = 0;
    std::uint64_t total_mb_ = 0;
    std::wstring offline_path_;  // an older package the page is asked about
};

}  // namespace

void register_uni_handlers(WebApi& api) { std::make_shared<UniPage>(api)->register_all(); }

}  // namespace settings
}  // namespace cxxime
