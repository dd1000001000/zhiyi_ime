// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The WebView2 settings pages of this group: keys, advanced (incl. the punctuation table), privacy,
// update, about, and the saved fuzzy presets of the Languages & input page (web_api_input.cc). How to add messages and settings: web_api_pages.h. The rules are in
// basic_view_model.h and punctuation_table.h, what needs Windows in basic_services.h.
//
// Settings (config.view / config.set, saved with Apply):
//   engine.fuzzy_presets ([{name, groups}], the whole list; view.fuzzyRegions are the built-in
//   ones), voice.key_mode,
//   shortcuts.page_up / page_down, advanced.u_mode / v_mode, privacy.experience_program /
//   collect_input, profile.enabled, update.notify, punctuation.keys (Simplified's table), punctuation.en.keys
//   (English's), punctuation.zh_hant.keys and punctuation.zh_hant.preset (Traditional's table and
//   which of its two presets it is on, "corner" | "curly" | "custom"; setting a preset applies it;
//   only when Traditional's data is installed),
//   punctuation.auto_pair, and the five switch keys shortcuts.ascii_toggle / english_style /
//   punct_toggle / shape_toggle / voice_input (a tapped modifier goes to ascii_composer.switch_key),
//   ascii_composer.shift_action / caps_action (what a tapped switch key and Caps Lock do, #62).
// Messages:
//   keys.captureStart {slot} -> {hooked}   a box waits for a key; hooked: the program reads the keys
//                                          (event keys.captured {slot, ...capture}) and the page
//                                          only shows them
//   keys.captureStop {slot}
//   keys.press {slot, code, ctrl, alt, shift} / keys.tap {slot, key}   the page's keys (not hooked)
//       -> capture {outcome: "set"|"reject"|"cancel"|"taken"|"ignore", message?, other?, view?}
//   keys.set {slot, choice}                -> capture (the side menu, clearing)
//   keys.restore {slots?} -> {view, cleared}  default keys (only the draft): slots 0-3 without `slots`
//                                          (the Keys page), [4] from the Voice page; cleared: [{slot, label,
//                                          page}] boxes of the other page that had a restored key
//   keys.notes -> [note|null x 5]          hotkeys of other programs / Windows (checked each time)
//   punct.table {lang?, keys?} -> {keys, table}   the drawer's copy (default: the draft's); lang:
//       zh_hans (default) | zh_hant | en, each language its own table (#62)
//   punct.edit {lang?, keys, key, column, text} / punct.toggleJoin {lang?, keys, key} / punct.reset
//       {lang?, keys, key, column} -> {keys, table, changed}  OK sets the language's path with config.set
//   punct.copy {lang, from} -> {keys, table, changed}   "Copy from…": the draft's table of `from`
//       as keys of `lang`
//   advanced.auxUser -> {present, chars, skipped, problems: [{key, args, file}]};  advanced.openAuxFolder
//   privacy.openLogs;  privacy.deleteLogs  (the page confirms first)
//   profile.clear  the Profile page's counts (issue #78; the Privacy page confirms first)
//   update.check -> {update};  update.download -> {job} (job.progress {done, total, status},
//       job.done), then the installer (UAC, native) and the window closes;  update.skip {version}
//   about.openLink / about.copyLink {link: website|project|upstream|glossary|privacy_doc|release|
//     libchewing_data|rime_cantonese|wordshk|cc_by_4|lgpl_2_1}
//   events: keys.captured {slot, ...capture}, update.state {update}, update.prompt {version,
//           current, notes} (the automatic check found a version: the page asks in a sheet)
//   view: values of the paths above, options["advanced.aux_code_key"] and ["advanced.aux_gather_key"]
//         (the aux-code lead and gather keys a pinyin method's panel lists, web_api_input.cc), update {...}, startPage

#include "web_api.h"
#include "web_api_pages.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include <windows.h>

#include <cxxime/punctuation.h>

#include "basic_services.h"
#include "basic_view_model.h"
#include "fuzzy_regions.h"
#include "punctuation_table.h"

namespace cxxime {
namespace settings {

namespace {

std::mutex& services_mutex() {
    static std::mutex mutex;
    return mutex;
}
std::shared_ptr<BasicServices>& services_slot() {
    static std::shared_ptr<BasicServices> services;
    return services;
}

}  // namespace

std::shared_ptr<BasicServices> basic_services() {
    std::lock_guard<std::mutex> lock(services_mutex());
    if (!services_slot()) services_slot() = std::make_shared<BasicServices>();  // the "nothing there" one
    return services_slot();
}

void set_basic_services(std::shared_ptr<BasicServices> services) {
    std::lock_guard<std::mutex> lock(services_mutex());
    services_slot() = std::move(services);
}

namespace {

constexpr std::size_t kPromptNotesLimit = 600;  // characters of the notes in the reminder
constexpr unsigned long kErrorCancelled = 1223;  // ERROR_CANCELLED: the user declined UAC

// The links the pages open (the URLs stay here: DESIGN §4.4).
const char* link_url(const std::string& link, WebApiHost& host) {
    static std::string privacy;
    if (link == "website") return "https://dd1000001000.github.io/zhiyi_ime/";
    if (link == "project") return "https://github.com/dd1000001000/zhiyi_ime";
    if (link == "upstream") return "https://github.com/deanxyuan/cxx-ime";
    if (link == "glossary") return "https://github.com/dd1000001000/zhiyi-glossary";
    if (link == "release") return "https://github.com/dd1000001000/zhiyi_ime/releases/latest";
    // The Traditional data's sources (ZHUYIN_JYUTPING_DESIGN §7, §10): the Zhuyin and Jyutping panels, About.
    if (link == "libchewing_data") return "https://github.com/chewing/libchewing-data/";
    if (link == "rime_cantonese") return "https://github.com/rime/rime-cantonese/";
    if (link == "wordshk") return "https://words.hk/faiman/analysis/";
    // Their licences (About): CC BY 4.0 asks for a link to it; LGPL-2.1 the text (also in licenses\).
    if (link == "cc_by_4") return "https://creativecommons.org/licenses/by/4.0/";
    if (link == "lgpl_2_1") return "https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html";
    if (link == "privacy_doc") {
        privacy = host.text("privacy.doc_url");  // the document in the UI language
        return privacy.c_str();
    }
    return nullptr;
}

nlohmann::json message(const char* key, nlohmann::json args = nlohmann::json::array()) {
    return {{"key", key}, {"args", std::move(args)}};
}

std::string megabytes(std::uint64_t bytes) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

// The first `limit` characters of UTF-8 text, "…" after a cut.
std::string utf8_prefix(const std::string& text, std::size_t limit) {
    std::size_t chars = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) continue;
        if (chars++ == limit) return text.substr(0, i) + "\xE2\x80\xA6";
    }
    return text;
}

// The notes in `language` (other Chinese: zh-CN), else English, else any (update::Manifest::notes_for).
std::string notes_for(const std::map<std::string, std::string>& notes, const std::string& language) {
    const std::string chinese = language.rfind("zh", 0) == 0 ? "zh-CN" : language;
    for (const std::string& key : {language, chinese, std::string("en-US"), std::string("en")}) {
        const auto found = notes.find(key);
        if (found != notes.end()) return found->second;
    }
    return notes.empty() ? std::string() : notes.begin()->second;
}

// The group's state; the handlers hold it (it lives as long as the bridge).
struct Basic : std::enable_shared_from_this<Basic> {
    WebApi* api = nullptr;
    std::shared_ptr<BasicServices> services;

    // Keys: the box that captures, and whether the program's hook reads its keys.
    int capturing = -1;
    bool hooked = false;

    // Advanced: data/punctuation.json, read once.
    std::optional<PunctMapping> punct_defaults;
    // Traditional's data is installed (read once): its punctuation table is shown.
    bool hant = false;

    // Update (the Win32 page's update_busy_ / have_update_ / update_status_ ...).
    enum class Busy { kNone, kChecking, kDownloading };
    Busy busy = Busy::kNone;
    nlohmann::json status;  // {key, args} or null
    bool have = false;
    UpdateInfo info;
    std::uint64_t done = 0;
    std::uint64_t total = 0;
    std::string job;
    std::shared_ptr<std::atomic<bool>> cancel;
    bool started = false;   // the start-up part ran (first view)
    bool prompted = false;  // the reminder was shown this time
    std::string start_page;
    std::vector<WebBridge::Reply> check_replies;

    ~Basic() {
        if (hooked && services) services->stop_key_hook();
        if (cancel) cancel->store(true);  // a download still running stops with the window
    }

    WebApiHost& host() { return api->host(); }
    // This program's version (the host's CXXIME_VERSION_STRING).
    const std::string& version() {
        if (version_.empty()) version_ = host().init_info().value("version", std::string());
        return version_;
    }
    std::string version_;
    Config& draft() { return api->draft().draft(); }

    const PunctMapping& defaults() {
        if (!punct_defaults) punct_defaults = services->punctuation_defaults();
        return *punct_defaults;
    }

    // ---- keys
    nlohmann::json capture_json(int slot, const keys::Capture& capture) {
        nlohmann::json out = {{"slot", slot}};
        switch (capture.outcome) {
        case keys::Outcome::kIgnore:
            out["outcome"] = "ignore";
            return out;
        case keys::Outcome::kReject:
            out["outcome"] = "reject";
            out["message"] = capture.message;
            return out;
        case keys::Outcome::kCancel:
            out["outcome"] = "cancel";
            break;
        case keys::Outcome::kTaken:
            out["outcome"] = "taken";
            out["other"] = capture.other;
            out["otherLabel"] = keys::slot_label_key(capture.other);
            out["otherPage"] = keys::slot_page(capture.other);  // the voice key is on the Voice page
            break;
        case keys::Outcome::kSet:
            keys::set_choice(draft(), slot, capture.choice);
            out["outcome"] = "set";
            out["view"] = api->view();
            break;
        }
        // Set, cancelled or refused: the box stops capturing.
        stop_capture();
        return out;
    }

    void stop_capture() {
        if (hooked) services->stop_key_hook();
        hooked = false;
        capturing = -1;
    }

    // ---- update
    nlohmann::json update_json() {
        const char* busy_name = busy == Busy::kChecking ? "checking" : busy == Busy::kDownloading ? "downloading" : "none";
        nlohmann::json out = {
            {"busy", busy_name},
            {"status", status},
            {"current", version()},
            {"have", have},
            {"done", done},
            {"total", total},
            {"job", busy == Busy::kDownloading ? job : std::string()},
        };
        if (have) {
            out["version"] = info.version;
            out["published"] = info.published;
            out["notes"] = notes_for(info.notes, host().language());
        }
        return out;
    }

    void emit_update() { api->bridge().emit("update.state", update_json()); }

    // At start (the first view): the result of an update started from here, then the automatic
    // check (EditorApp::init_update and start_update_check(true)). Only in the real window.
    void start_up() {
        if (started) return;
        started = true;
        if (host().test_mode() || !host().native_window()) return;
        UpdateRecord record = services->read_update_record();
        if (!record.pending_version.empty()) {
            if (record.pending_version == version()) {
                status = message("update.updated", {version()});
                start_page = "update";
                services->clean_update_downloads(true, version());
            }
            record.pending_version.clear();  // else the installation did not finish
            services->write_update_record(record);
        }
        services->clean_update_downloads(false, version());
        if (api->draft().draft().update_notify) start_check(true);
    }

    void start_check(bool automatic) {
        if (busy != Busy::kNone) return;
        busy = Busy::kChecking;
        if (!automatic) status = message("update.checking");
        emit_update();
        std::weak_ptr<Basic> weak = weak_from_this();
        WebApiHost* window = &host();
        std::shared_ptr<BasicServices> worker_services = services;
        const std::string current = version();
        services->run_worker([weak, window, worker_services, automatic, current] {
            UpdateInfo result = worker_services->check_update(current);
            if (weak.expired()) return;
            window->post_to_window([weak, automatic, result] {
                if (auto self = weak.lock()) self->checked(automatic, result);
            });
        });
    }

    void checked(bool automatic, const UpdateInfo& result) {
        busy = Busy::kNone;
        if (result.status == UpdateStatus::kOk && result.newer) {
            const bool same = have && info.version == result.version;
            info = result;
            if (!same) done = 0;
            total = info.size;
            have = true;
            status = message("update.available_status", {info.version});
            if (automatic && draft().update_notify && !prompted &&
                services->read_update_record().skipped_version != info.version) {
                prompted = true;
                std::string notes = utf8_prefix(notes_for(info.notes, host().language()), kPromptNotesLimit);
                api->bridge().emit("update.prompt",
                                   {{"version", info.version}, {"current", version()}, {"notes", notes}});
            }
        } else if (!automatic) {  // quiet: only a check by hand reports problems
            switch (result.status) {
            case UpdateStatus::kOk: status = message("update.latest"); break;
            case UpdateStatus::kNotFound: status = message("update.not_found"); break;
            case UpdateStatus::kInvalid: status = message("update.invalid"); break;
            default: status = message("update.network_failed"); break;
            }
        }
        answer_checks();
        emit_update();
    }

    void answer_checks() {
        std::vector<WebBridge::Reply> replies;
        replies.swap(check_replies);
        for (const WebBridge::Reply& reply : replies) reply.ok({{"update", update_json()}});
    }

    void start_download(const WebBridge::Reply& reply) {
        if (busy != Busy::kNone || !have) return reply.fail("busy");
        busy = Busy::kDownloading;
        total = info.size;
        status = message("update.downloading", {megabytes(done), megabytes(total)});
        cancel = std::make_shared<std::atomic<bool>>(false);
        std::shared_ptr<std::atomic<bool>> flag = cancel;
        job = api->start_job([flag] { flag->store(true); });
        reply.ok({{"job", job}, {"update", update_json()}});
        emit_update();
        std::weak_ptr<Basic> weak = weak_from_this();
        WebApiHost* window = &host();
        std::shared_ptr<BasicServices> worker_services = services;
        services->run_worker([weak, window, worker_services, flag] {
            auto last = std::make_shared<std::chrono::steady_clock::time_point>();
            const auto progress = [weak, window, last](std::uint64_t got, std::uint64_t all) {
                // At most ten a second (and the last one): each is a message to the page.
                const auto now = std::chrono::steady_clock::now();
                if (got < all && now - *last < std::chrono::milliseconds(100)) return;
                *last = now;
                if (weak.expired()) return;
                window->post_to_window([weak, got, all] {
                    if (auto self = weak.lock()) self->progress(got, all);
                });
            };
            std::wstring path;
            const UpdateStatus result = worker_services->download_update(progress, flag.get(), &path);
            if (weak.expired()) return;
            window->post_to_window([weak, result, path] {
                if (auto self = weak.lock()) self->downloaded(result, path);
            });
        });
    }

    void progress(std::uint64_t got, std::uint64_t all) {
        if (busy != Busy::kDownloading) return;
        done = got;
        total = all;
        status = done >= total ? message("update.verifying")
                               : message("update.downloading", {megabytes(done), megabytes(total)});
        api->job_progress(job, {{"done", done}, {"total", total}, {"status", status}});
    }

    void downloaded(UpdateStatus result, const std::wstring& path) {
        busy = Busy::kNone;
        cancel.reset();
        const std::string finished = job;
        switch (result) {
        case UpdateStatus::kOk: break;
        case UpdateStatus::kCancelled: status = message("update.cancelled"); break;
        case UpdateStatus::kInvalid: status = message("update.verify_failed"); break;
        case UpdateStatus::kDisk: status = message("update.disk_failed"); break;
        default: status = message("update.download_failed"); break;
        }
        if (result != UpdateStatus::kOk) {
            if (result == UpdateStatus::kInvalid) done = 0;
            api->job_failed(finished, result == UpdateStatus::kCancelled ? "cancelled" : "failed", "");
            emit_update();
            return;
        }
        status = message("update.starting");
        api->job_done(finished, {{"update", update_json()}});
        emit_update();
        // Remembered first: the installer opens settings again, which then reports the update.
        UpdateRecord record = services->read_update_record();
        record.pending_version = info.version;
        services->write_update_record(record);
        unsigned long error = 0;
        if (host().test_mode()) {
            // Never UAC or an installer from a test (it would show on the user's screen): as declined.
            error = kErrorCancelled;
        } else if (services->launch_installer(path, host().native_window(), &error)) {
            host().close_window();  // the installer replaces this program
            return;
        }
        record.pending_version.clear();
        services->write_update_record(record);
        status = host().test_mode() || error == kErrorCancelled ? message("update.install_cancelled")
                                                                : message("update.launch_failed");
        emit_update();
    }
};

// Each language's punctuation table (#62): its path, the language of a path.
std::string punctuation_path(Language language) {
    return language == Language::kHans ? "punctuation.keys" : "punctuation." + std::string(language_id(language)) + ".keys";
}

std::vector<std::string> punctuation_paths(bool hant) {
    std::vector<std::string> paths = {punctuation_path(Language::kHans), punctuation_path(Language::kEnglish)};
    if (hant) {
        paths.push_back(punctuation_path(Language::kHant));
        paths.push_back("punctuation.zh_hant.preset");
    }
    return paths;
}

Language punctuation_language(const std::string& path) {
    if (path == punctuation_path(Language::kEnglish)) return Language::kEnglish;
    if (path == punctuation_path(Language::kHant)) return Language::kHant;
    return Language::kHans;
}

general::SetError punctuation_set(Config& config, Language language, const nlohmann::json& value) {
    punct::Keys keys;
    if (!punct::keys_from_json(value, &keys)) return general::SetError::kBadValue;
    punctuation_keys_for_edit(config, language) = std::move(keys);
    return general::SetError::kNone;
}

bool slot_arg(const nlohmann::json& args, int* slot) {
    if (!args.contains("slot") || !args["slot"].is_number_integer()) return false;
    *slot = args["slot"].get<int>();
    return *slot >= 0 && *slot < keys::kSlotCount;
}

bool key_arg(const nlohmann::json& args, char* key) {
    if (!args.contains("key") || !args["key"].is_string()) return false;
    const std::string text = args["key"].get<std::string>();
    if (text.size() != 1) return false;
    *key = text[0];
    return true;
}

}  // namespace

void register_basic_handlers(WebApi& api) {
    auto self = std::make_shared<Basic>();
    self->api = &api;
    self->services = basic_services();

    // ---- settings: fuzzy, page keys, voice key mode, advanced, privacy, update reminder
    SettingsTable table;
    table.paths = basic::paths();
    table.value = [](const Config& config, const std::string& path) { return basic::value(config, path); };
    table.enabled = [](const Config& config, const std::string& path) { return basic::enabled(config, path); };
    table.set = [](Config& config, const std::string& path, const nlohmann::json& value) {
        return basic::set(config, path, value);
    };
    api.add_table(std::move(table));

    // The five switch keys: a key is pressed (keys.press / the hook), a tap or none chosen.
    SettingsTable switch_keys;
    switch_keys.paths = keys::paths();
    switch_keys.value = [](const Config& config, const std::string& path) { return keys::value(config, path); };
    switch_keys.set = [](Config& config, const std::string& path, const nlohmann::json& value) {
        KeyChoice choice;
        if (!keys::choice_from_json(value, &choice)) return general::SetError::kBadValue;
        const int slot = keys::slot_of(path);
        if (keys::choose(config, slot, choice).outcome != keys::Outcome::kSet) return general::SetError::kBadValue;
        keys::set_choice(config, slot, choice);
        return general::SetError::kNone;
    };
    api.add_table(std::move(switch_keys));

    // As the Languages & input page (web_api_input.cc): the self-test and test mode show Traditional.
    self->hant = self->host().test_mode() || self->services->traditional_ready();
    SettingsTable punctuation;
    punctuation.paths = punctuation_paths(self->hant);
    punctuation.value = [self](const Config& config, const std::string& path) -> nlohmann::json {
        if (path == "punctuation.zh_hant.preset") return punct::hant_preset(self->defaults(), config.punctuation_hant);
        return punct::keys_json(punctuation_keys(config, punctuation_language(path)));
    };
    punctuation.set = [self](Config& config, const std::string& path, const nlohmann::json& value) {
        if (path != "punctuation.zh_hant.preset") return punctuation_set(config, punctuation_language(path), value);
        if (!value.is_string()) return general::SetError::kWrongType;
        punct::Keys keys = config.punctuation_hant;
        if (!punct::apply_hant_preset(self->defaults(), value.get<std::string>(), keys)) return general::SetError::kBadValue;
        config.punctuation_hant = std::move(keys);
        return general::SetError::kNone;
    };
    api.add_table(std::move(punctuation));

    api.add_view_part([self](nlohmann::json& view) {
        self->start_up();
        // The aux lead key's and gather key's items say what the key types on this keyboard when that is
        // not the US character (editor_advanced_panel.cc key_label).
        const struct {
            const char* value;
            const char* key;
            unsigned int vk;
            wchar_t us;
        } aux_keys[] = {{"`", "advanced.aux_code_key_backtick", VK_OEM_3, L'`'},
                        {"/", "advanced.aux_code_key_slash", VK_OEM_2, L'/'},
                        {",", "advanced.aux_code_key_comma", VK_OEM_COMMA, L','}};
        nlohmann::json items = nlohmann::json::array();
        for (const auto& key : aux_keys) {
            nlohmann::json item = {{"v", key.value}, {"key", key.key}};
            const wchar_t typed = self->services->typed_character(key.vk);
            if (typed != 0 && typed != key.us) {
                char utf8[8] = {};
                const int n = WideCharToMultiByte(CP_UTF8, 0, &typed, 1, utf8, sizeof(utf8), nullptr, nullptr);
                if (n > 0) item["typed"] = std::string(utf8, n);
            }
            items.push_back(std::move(item));
        }
        view["options"]["advanced.aux_code_key"] = {items[0], items[1]};  // the comma only gathers (#97)
        view["options"]["advanced.aux_gather_key"] = std::move(items);
        auto regions = nlohmann::json::array();
        for (const auto& region : kFuzzyRegions) {
            regions.push_back({{"label", region.label}, {"mask", region.mask}});
        }
        view["fuzzyRegions"] = std::move(regions);
        view["fuzzyPresetMax"] = kMaxFuzzyPresets;  // engine.fuzzy_presets
        view["update"] = self->update_json();
        if (!self->start_page.empty()) view["startPage"] = self->start_page;
    });

    // ---- keys
    api.on("keys.captureStart", [self](const nlohmann::json& args, const WebBridge::Reply& reply) {
        int slot = 0;
        if (!slot_arg(args, &slot)) return reply.fail("bad_request");
        if (self->api->saving()) return reply.fail("busy");
        self->stop_capture();
        self->capturing = slot;
        if (!self->host().test_mode()) {
            std::weak_ptr<Basic> weak = self;
            self->hooked = self->services->start_key_hook(
                self->host().native_window(),
                [weak](std::uint32_t vk, std::uint32_t modifiers) {
                    auto me = weak.lock();
                    if (!me || me->capturing < 0) return;
                    const int at = me->capturing;
                    nlohmann::json out = me->capture_json(at, keys::press(me->draft(), at, vk, modifiers));
                    if (out["outcome"] != "ignore") me->api->bridge().emit("keys.captured", out);
                },
                [weak](std::uint32_t family) {
                    auto me = weak.lock();
                    if (!me || me->capturing < 0) return;
                    const int at = me->capturing;
                    me->api->bridge().emit("keys.captured", me->capture_json(at, keys::tap(me->draft(), at, family)));
                });
        }
        reply.ok({{"hooked", self->hooked}});
    });
    api.on("keys.captureStop", [self](const nlohmann::json&, const WebBridge::Reply& reply) {
        self->stop_capture();
        reply.ok();
    });
    api.on("keys.press", [self](const nlohmann::json& args, const WebBridge::Reply& reply) {
        int slot = 0;
        if (!slot_arg(args, &slot) || !args.contains("code") || !args["code"].is_string()) return reply.fail("bad_request");
        if (self->api->saving()) return reply.fail("busy");
        std::uint32_t modifiers = 0;
        if (args.value("ctrl", false)) modifiers |= kKeyModifierControl;
        if (args.value("alt", false)) modifiers |= kKeyModifierAlt;
        if (args.value("shift", false)) modifiers |= kKeyModifierShift;
        const std::uint32_t vk = keys::vk_of_code(args["code"].get<std::string>());
        reply.ok(self->capture_json(slot, keys::press(self->draft(), slot, vk, modifiers)));
    });
    api.on("keys.tap", [self](const nlohmann::json& args, const WebBridge::Reply& reply) {
        int slot = 0;
        if (!slot_arg(args, &slot) || !args.contains("key") || !args["key"].is_string()) return reply.fail("bad_request");
        if (self->api->saving()) return reply.fail("busy");
        const std::uint32_t vk = keys::tap_vk_of(args["key"].get<std::string>());
        if (vk == 0) return reply.fail("bad_request");
        reply.ok(self->capture_json(slot, keys::tap(self->draft(), slot, vk)));
    });
    api.on("keys.set", [self](const nlohmann::json& args, const WebBridge::Reply& reply) {
        int slot = 0;
        KeyChoice choice;
        if (!slot_arg(args, &slot) || !args.contains("choice") || !keys::choice_from_json(args["choice"], &choice)) {
            return reply.fail("bad_request");
        }
        if (self->api->saving()) return reply.fail("busy");
        reply.ok(self->capture_json(slot, keys::choose(self->draft(), slot, choice)));
    });
    // 2026-12-10: each page restores its own boxes (the Keys page its four, the Voice page the voice key and its
    // mode); a box of the other page left with the same key is cleared and named in the answer.
    api.on("keys.restore", [self](const nlohmann::json& args, const WebBridge::Reply& reply) {
        if (self->api->saving()) return reply.fail("busy");
        std::vector<int> slots = {0, 1, 2, 3};
        if (args.contains("slots")) {
            if (!args["slots"].is_array()) return reply.fail("bad_request");
            slots.clear();
            for (const nlohmann::json& slot : args["slots"]) {
                if (!slot.is_number_integer() || slot.get<int>() < 0 || slot.get<int>() >= keys::kSlotCount) {
                    return reply.fail("bad_request");
                }
                slots.push_back(slot.get<int>());
            }
        }
        const std::vector<int> cleared = keys::restore_defaults(self->draft(), slots);
        if (std::find(slots.begin(), slots.end(), keys::kVoiceSlot) != slots.end()) {
            self->draft().voice_key_mode = Config().voice_key_mode;
        }
        nlohmann::json gone = nlohmann::json::array();
        for (const int slot : cleared) {
            gone.push_back({{"slot", slot}, {"label", keys::slot_label_key(slot)}, {"page", keys::slot_page(slot)}});
        }
        reply.ok({{"view", self->api->view()}, {"cleared", gone}});
    });
    api.on("keys.notes", [self](const nlohmann::json&, const WebBridge::Reply& reply) {
        keys::HotkeyProbe probe;
        std::shared_ptr<BasicServices> services = self->services;
        // Probing registers the hotkey for a moment (global to the session): never from a test.
        if (!self->host().test_mode()) {
            probe.taken_by_other_program = [services](const KeyboardShortcut& s) {
                return services->hotkey_taken_by_other_program(s);
            };
        }
        probe.system_ime_hotkey = [services](const KeyboardShortcut& s) { return services->system_ime_hotkey(s); };
        nlohmann::json notes = nlohmann::json::array();
        for (int slot = 0; slot < keys::kSlotCount; ++slot) {
            notes.push_back(keys::note_json(keys::choice_of(self->draft(), slot), probe));
        }
        reply.ok(notes);
    });

    // ---- the punctuation table (the drawer edits a copy; OK: config.set punctuation.keys)
    // Each language's own table (#62): its defaults, and the draft's keys unless the call has a copy.
    const auto lang_arg = [self](const nlohmann::json& args, const char* name, Language* language) {
        *language = Language::kHans;
        if (!args.contains(name)) return std::string(name) == "lang";  // "from" must be given
        if (!args[name].is_string()) return false;
        const auto parsed = parse_language_id(args[name].get<std::string>());
        if (!parsed || (*parsed == Language::kHant && !self->hant)) return false;
        *language = *parsed;
        return true;
    };
    const auto table_defaults = [self](Language language) { return default_punctuation(self->defaults(), language); };
    const auto table_answer = [self, table_defaults](Language language, const punct::Keys& keys, bool changed) {
        return nlohmann::json{
            {"keys", punct::keys_json(keys)},
            {"table", punct::table_json(table_defaults(language), keys, self->draft().page_up_key, self->draft().page_down_key)},
            {"changed", changed}};
    };
    const auto keys_arg = [self, lang_arg](const nlohmann::json& args, Language* language, punct::Keys* keys) {
        if (!lang_arg(args, "lang", language)) return false;
        if (!args.contains("keys")) {
            *keys = punctuation_keys(self->draft(), *language);
            return true;
        }
        return punct::keys_from_json(args["keys"], keys);
    };
    api.on("punct.table", [table_answer, keys_arg](const nlohmann::json& args, const WebBridge::Reply& reply) {
        Language language = Language::kHans;
        punct::Keys keys;
        if (!keys_arg(args, &language, &keys)) return reply.fail("bad_request");
        reply.ok(table_answer(language, keys, false));
    });
    api.on("punct.edit", [self, table_defaults, table_answer, keys_arg](const nlohmann::json& args, const WebBridge::Reply& reply) {
        Language language = Language::kHans;
        punct::Keys keys;
        char key = 0;
        if (!keys_arg(args, &language, &keys) || !key_arg(args, &key) || !args.contains("text") || !args["text"].is_string()) {
            return reply.fail("bad_request");
        }
        const std::string column = args.value("column", std::string());
        if (column != "half" && column != "full") return reply.fail("bad_request");
        if (!punct::edit_cell(table_defaults(language), keys, key, column == "full", args["text"].get<std::string>())) {
            return reply.fail("bad_value", self->host().text("web.invalid_value"));
        }
        reply.ok(table_answer(language, keys, true));
    });
    api.on("punct.toggleJoin", [self, table_defaults, table_answer, keys_arg](const nlohmann::json& args, const WebBridge::Reply& reply) {
        Language language = Language::kHans;
        punct::Keys keys;
        char key = 0;
        if (!keys_arg(args, &language, &keys) || !key_arg(args, &key)) return reply.fail("bad_request");
        const bool changed = punct::toggle_join(table_defaults(language), keys, key, self->draft().page_up_key,
                                                self->draft().page_down_key);
        reply.ok(table_answer(language, keys, changed));
    });
    api.on("punct.reset", [table_answer, keys_arg](const nlohmann::json& args, const WebBridge::Reply& reply) {
        Language language = Language::kHans;
        punct::Keys keys;
        char key = 0;
        punct::Column column = punct::Column::kKey;
        if (!keys_arg(args, &language, &keys) || !key_arg(args, &key) ||
            !punct::column_of(args.value("column", std::string()), &column)) {
            return reply.fail("bad_request");
        }
        punct::reset_cell(keys, key, column);
        reply.ok(table_answer(language, keys, true));
    });
    api.on("punct.copy", [self, lang_arg, table_defaults, table_answer](const nlohmann::json& args, const WebBridge::Reply& reply) {
        Language language = Language::kHans, from = Language::kHans;
        if (!args.contains("lang") || !lang_arg(args, "lang", &language) || !lang_arg(args, "from", &from) || from == language) {
            return reply.fail("bad_request");
        }
        const PunctMapping source = language_punctuation(self->defaults(), self->draft(), from);
        reply.ok(table_answer(language, punct::copy_keys(source, table_defaults(language)), true));
    });

    // ---- advanced: the user's aux-code tables
    api.on("advanced.auxUser", [self](const nlohmann::json&, const WebBridge::Reply& reply) {
        const BasicServices::AuxUserTables tables = self->services->aux_user_tables();
        nlohmann::json problems = nlohmann::json::array();
        for (const SchemeIssue& issue : tables.problems) {
            problems.push_back({{"key", issue.key}, {"args", issue.args}, {"file", issue.where}});
        }
        reply.ok({{"present", tables.present}, {"chars", tables.chars}, {"skipped", tables.skipped}, {"problems", problems}});
    });
    const auto open_folder = [self](BasicServices::Folder folder) {
        return [self, folder](const nlohmann::json&, const WebBridge::Reply& reply) {
            if (self->host().test_mode()) return reply.ok({{"testMode", true}});  // never on the user's screen
            if (!self->services->open_folder(self->host().native_window(), folder)) {
                return reply.fail("failed", self->host().text("web.open_failed"));
            }
            reply.ok();
        };
    };
    api.on("advanced.openAuxFolder", open_folder(BasicServices::Folder::kAuxCode));

    // ---- privacy
    api.on("privacy.openLogs", open_folder(BasicServices::Folder::kLogs));
    api.on("privacy.deleteLogs", [self](const nlohmann::json&, const WebBridge::Reply& reply) {
        self->services->delete_experience_logs();
        reply.ok();
    });
    api.on("profile.clear", [self](const nlohmann::json&, const WebBridge::Reply& reply) {
        if (self->host().test_mode()) return reply.ok({{"testMode", true}});  // never the user's file
        if (!self->services->clear_profile_stats()) return reply.fail("failed", self->host().text("web.invalid_value"));
        reply.ok();
    });

    // ---- update
    api.on("update.check", [self](const nlohmann::json&, const WebBridge::Reply& reply) {
        if (self->busy == Basic::Busy::kDownloading) return reply.fail("busy");
        self->check_replies.push_back(reply);  // answered when the check is done
        if (self->busy == Basic::Busy::kNone) self->start_check(false);
    });
    api.on("update.download", [self](const nlohmann::json&, const WebBridge::Reply& reply) {
        self->start_download(reply);
    });
    api.on("update.skip", [self](const nlohmann::json& args, const WebBridge::Reply& reply) {
        if (!args.contains("version") || !args["version"].is_string()) return reply.fail("bad_request");
        UpdateRecord record = self->services->read_update_record();
        record.skipped_version = args["version"].get<std::string>();
        self->services->write_update_record(record);
        reply.ok();
    });

    // ---- about (and the other pages' links)
    api.on("about.openLink", [self](const nlohmann::json& args, const WebBridge::Reply& reply) {
        const char* url = link_url(args.value("link", std::string()), self->host());
        if (!url || !allowed_url(url)) return reply.fail("bad_request");
        if (!self->host().open_url(url)) return reply.fail("failed", self->host().text("about.open_failed"));
        reply.ok();
    });
    api.on("about.copyLink", [self](const nlohmann::json& args, const WebBridge::Reply& reply) {
        const char* url = link_url(args.value("link", std::string()), self->host());
        if (!url) return reply.fail("bad_request");
        if (self->host().test_mode()) return reply.ok({{"testMode", true}, {"url", url}});  // not the user's clipboard
        if (!self->services->copy_text(self->host().native_window(), url)) {
            return reply.fail("failed", self->host().text("about.copy_failed"));
        }
        reply.ok();
    });
}

}  // namespace settings
}  // namespace cxxime
