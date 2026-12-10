// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The Models page (docs/model-plugins.md, experimental): for each of three scenarios
// (word choice, sentence composition, next words) the built-in model or one of the installed
// plugins; for those three and translation how much text before the caret goes to whichever model
// serves it (F4: one number each, 0-1024, plugins and built-in alike). The translation and voice rows
// (2026-12-08, the user) are the one place for those models: "not used", the recommended built-in models
// (the offline translator V5; SenseVoice-Small and Qwen3-ASR-0.6B) with their downloads, or a plugin, and
// under each row how it runs (device, and for voice the language, numbers and the voice key); "not used"
// turns translation or voice input off. Then the list of installed plugins (import a
// .zip, delete, reload, open the folder, open a plugin's data folder) and how they are doing. A plugin runs only
// after the user confirmed it here: the dialog shows the command, and the consent is kept on this
// computer (plugin_manifest.h); it covers every file of the plugin's folder, so any change asks
// again (N3). The choices are saved with Apply (plugins.enable follows them:
// any plugin chosen turns the plugins on); a consent, "Reload", an import and a delete act at once
// on files and, where the running server must know (a deleted plugin that was in use), through a
// config patch with a new plugins.generation.
//
// The page keeps its state in this file (the structure Page below), not in EditorApp: the choices
// live outside the controls, because the pages are made again on a DPI change and populated again
// on every page switch. Slow work (copying or unpacking a plugin) runs on a worker thread that
// posts to the settings window itself, so the result is not lost when the pages are made again
// meanwhile.

#include "editor_app.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <shellapi.h>
#include <uxtheme.h>

#include <json.hpp>

#include <cxxime/context_budget.h>
#include <cxxime/control_client.h>
#include <cxxime/machine_translation.h>
#include <cxxime/plugin_package_digest.h>
#include <cxxime/problem_log.h>
#include <cxxime/safe_zip.h>
#include <cxxime/voice_files.h>

#include "editor_app_internal.h"
#include "i18n.h"
#include "models_choice.h"
#include "models_util.h"
#include "plugin_host.h"
#include "plugin_manifest.h"

namespace cxxime {
namespace settings {
namespace {

namespace fs = std::filesystem;

// Ids 6900-6999 belong to this page (the Skin page has 7000-7099).
// 6900 was the master switch (now derived from the choices), 6903 the plugins' single context length
// (F4: the four boxes below); 6907 / 6908 are F3's translation and voice choices.
constexpr int kFolderId = 6904;
constexpr int kReloadId = 6905;
constexpr int kNextId = 6901;
constexpr int kRankId = 6902;
constexpr int kComposeId = 6906;
constexpr int kTranslateId = 6907;  // F3
constexpr int kVoiceId = 6908;      // F3
constexpr int kConfirmVoiceId = 6914;  // F3 10.2 rule 3: "confirm voice" for the selected plugin
constexpr int kListId = 6910;
constexpr int kImportId = 6911;
constexpr int kDeleteId = 6912;
constexpr int kDataFolderId = 6913;  // the selected plugin's data folder (plugin.log is there)
// F4: the "context" boxes, one for each role (the scenarios' order, then translation).
constexpr int kRankContextId = 6920;
constexpr int kComposeContextId = 6921;
constexpr int kNextContextId = 6922;
constexpr int kTranslateContextId = 6923;
constexpr int kContextBoxes = 4;
constexpr int kContextBoxIds[kContextBoxes] = {kRankContextId, kComposeContextId, kNextContextId,
                                               kTranslateContextId};
constexpr ContextRole kContextRoles[kContextBoxes] = {ContextRole::kRank, ContextRole::kCompose,
                                                      ContextRole::kNext, ContextRole::kTranslate};

// Posted to the settings window by the worker thread and by the drop-down lists; the window
// procedure hands them to EditorApp::on_models_import_done (kModelsMessageFirst..Last).
constexpr UINT kProgressMessage = WM_APP + 110;  // lparam: megabytes copied so far
constexpr UINT kDoneMessage = WM_APP + 111;      // the worker has finished
constexpr UINT kChosenMessage = WM_APP + 112;    // wparam: the scenario whose list was used
constexpr UINT kConsentMessage = WM_APP + 113;   // wparam: the serial of a consent check that ended
static_assert(kProgressMessage >= kModelsMessageFirst && kConsentMessage <= kModelsMessageLast,
              "the page's messages are outside the range the window passes on");

constexpr int kStatusLines = 6;
constexpr int kNoteLines = 2;
constexpr int kVisibleRows = 5;
constexpr int kPatchTimeoutMs = 10000;  // the server applies the settings before it answers
constexpr int kWaitStopTenths = 50;  // a plugin that was in use gets this long (x 100 ms) to stop
// The built-in model's row in the list of installed models (first row). Never an installed
// plugin's id (ids start with a letter or digit), never written to the config, where the built-in
// model is the empty string.
constexpr const char* kBuiltinId = "@builtin";

using models::filled;

// One scenario: a drop-down list and what it stands for. Order here is the order on the page.
struct Scenario {
    const char* label_key;
    const char* hint_key;
    const char* fallback_key;  // what happens in this scenario when its plugin cannot answer
    plugin::Capability capability;
    int control_id;
    std::string Config::PluginsConfig::*member;
    HWND combo = nullptr;
    std::vector<std::string> ids;  // the list's items; "" = the built-in model (translation and voice: the
                                   // models::kRow* values and plugin ids)
    std::string choice;            // the accepted selection, kept outside the list
};

// An installed plugin (a folder with a plugin.json), valid or not.
struct Row {
    std::string id;
    bool valid = false;
    plugin::Manifest manifest;
    std::string error;
};

// What an import may bring is limited by SafeZip (ZipLimits::plugin()), whose errors are kZip.
enum class Failure { kNone, kNoManifest, kBadManifest, kZip, kIo };

// The work of one import, run on a worker thread. The worker never touches a window or a string
// of the user interface: it fills the result and posts kDoneMessage.
struct ImportJob {
    std::wstring source;  // the .zip file
    std::wstring plugins_dir;
    unsigned serial = 0;
    HWND target = nullptr;  // the settings window

    std::atomic<bool> finished{false};
    std::atomic<std::uint64_t> bytes{0};
    std::uint64_t last_post = 0;  // GetTickCount64 of the last progress message

    Failure failure = Failure::kNone;
    std::string detail;     // English (a manifest's or the disk's words)
    std::string detail_zh;  // the archive's problem in Chinese
    std::string id;         // derived from the folder or archive name
    std::wstring staging;   // <plugins>\.import-<pid>-<n>
    std::wstring staged;    // <staging>\<id>: the plugin, checked
};

// The consents of the plugins the status shows, checked on a worker thread: since N3 a consent covers
// every file of the plugin's folder, so a check reads the whole package (a model can take a second or
// more). The worker never touches a window or the page: it fills `granted` and posts kConsentMessage.
struct ConsentJob {
    std::string consent_path;
    std::vector<plugin::Manifest> manifests;
    unsigned serial = 0;
    HWND target = nullptr;  // the settings window
    std::vector<std::pair<std::string, bool>> granted;  // id, whether the consent covers it now
};

struct Page {
    Scenario scenarios[models::kScenarioRows] = {
        {"models.rank", "models.rank_hint", "models.fallback_rank", plugin::Capability::kRank, kRankId,
         &Config::PluginsConfig::rank},
        {"models.compose", "models.compose_hint", "models.fallback_compose", plugin::Capability::kCompose, kComposeId,
         &Config::PluginsConfig::compose},
        {"models.next", "models.next_hint", "models.fallback_next", plugin::Capability::kNext, kNextId,
         &Config::PluginsConfig::next},
        // F3: translation and voice, each with its own built-in model (the Learning page's translator, the
        // Voice page's recognizer), which do not follow laya.enable.
        {"models.translate", "models.translate_hint", "models.fallback_translate", plugin::Capability::kTranslate,
         kTranslateId, &Config::PluginsConfig::translate},
        {"models.voice", "models.voice_hint", "models.fallback_voice", plugin::Capability::kVoice, kVoiceId,
         &Config::PluginsConfig::voice},
    };
    // F3: whether each item of each row's list can be chosen (voice: a mode this host runs, section 3).
    std::vector<bool> selectable[models::kScenarioRows];
    // F4: the numbers of the "context" boxes (rank, compose, next, translate), kept outside the boxes:
    // populate() fills the boxes from here, not from the config, so an import or a reload does not undo a
    // number typed but not applied yet. models_populate() takes them from config_.
    int context[kContextBoxes] = {Config::ContextConfig().rank, Config::ContextConfig().compose,
                                  Config::ContextConfig().next, Config::ContextConfig().translate};
    // What an empty box stands for (models::context_box_value): the number it was filled with, had when it got
    // the focus, or was applied with.
    int committed[kContextBoxes] = {Config::ContextConfig().rank, Config::ContextConfig().compose,
                                    Config::ContextConfig().next, Config::ContextConfig().translate};
    HWND context_boxes[kContextBoxes] = {};
    HWND row_hints[kContextBoxes] = {};  // under each row: its hint and what its number means
    HWND restart = nullptr;              // "programs already open read more only after a restart"
    int voice_qwen = 0;                  // the built-in voice model last chosen (1: Qwen3-ASR)
    // What a check found about the built-in models' releases (shown in the rows' items; "" = not known):
    // the translator, SenseVoice, Qwen3-ASR.
    std::wstring remote[3];
    std::string before[models::kScenarioRows];  // a row's choice before the last change (a declined download)
    HWND fallback = nullptr;  // "a failing plugin does not fall back to the built-in model", shown while one is chosen
    HWND list = nullptr;
    HWND status = nullptr;
    HWND note = nullptr;
    HWND import_button = nullptr;
    HWND delete_button = nullptr;
    HWND reload_button = nullptr;
    HWND data_button = nullptr;  // "open data folder"
    HWND confirm_voice_button = nullptr;  // F3: "confirm voice", while the selected plugin needs it
    std::vector<Row> rows;
    std::string selected;       // the row chosen in the list (a plugin id or kBuiltinId), kept outside it
    std::wstring note_text;     // the last result of an import or a delete
    bool populating = false;    // the list is being filled: its notifications are ignored
    int laya_on = 1;            // the General page's "context recommendation" box (laya.enable) as it stands
    int styled_dark = -1;       // the list's colors are those of this mode
    int modal = 0;              // dialogs of this page that are open
    unsigned serial = 0;
    std::shared_ptr<ImportJob> job;
    std::uint64_t progress_mb = 0;
    // What the consent checks found (id -> covered by its consent), since the page was last filled
    // from disk; a check that started before that is not used (consent_serial moved on).
    std::map<std::string, bool> consents;
    std::shared_ptr<ConsentJob> consent_job;  // the check running now
    unsigned consent_serial = 0;
};

Page g;

// The translation and voice rows' values (models_util.h) and the plugin a row names ("" for the others).
bool two_part_row(int row) { return row == models::kTranslateRow || row == models::kVoiceRow; }

std::string row_plugin_of(int row) {
    const std::string& choice = g.scenarios[row].choice;
    return two_part_row(row) ? models::row_plugin(choice) : choice;
}

// What the page needs from the settings window (EditorApp's private parts), made by the members.
struct Env {
    HWND owner;
    Config* config;
    Config* loaded;
    std::string ui_language;
    std::function<bool()> ensure_server;
    std::function<bool(Config&)> read_disk;
};

#define MODELS_ENV(name)                                                                    \
    const Env name {                                                                        \
        hwnd_, &config_, &loaded_config_, ui_language_, [this]() { return ensure_server_running(); }, \
            [this](Config& config) { return read_config_files(config, false); }            \
    }

bool is_window(HWND window) { return window != nullptr && IsWindow(window); }

bool chinese(const Env& env) { return env.ui_language.compare(0, 2, "zh") == 0; }

// ---------------------------------------------------------------------------------------------
// Texts

// A manifest's own words on one line: no control characters, not endless.
std::wstring one_line(const std::string& text, std::size_t most) {
    std::wstring wide = utf8_to_wstr(text);
    for (wchar_t& ch : wide) {
        if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F) || (ch >= 0x2028 && ch <= 0x202E) ||
            (ch >= 0x2066 && ch <= 0x2069)) {  // line breaks and direction overrides
            ch = L' ';
        }
    }
    if (wide.size() > most) wide = wide.substr(0, most) + L"…";
    return wide;
}

std::wstring plugin_label(const Row& row) {
    if (!row.valid) return utf8_to_wstr(row.id);
    const std::wstring name = one_line(row.manifest.name, 40);
    return row.manifest.name == row.id || name.empty()
               ? utf8_to_wstr(row.id)
               : name + L" (" + utf8_to_wstr(row.id) + L")";
}

const Row* find_row(const std::string& id) {
    for (const Row& row : g.rows) {
        if (row.id == id) return &row;
    }
    return nullptr;
}

std::wstring plugin_label(const std::string& id) {
    const Row* row = find_row(id);
    return row ? plugin_label(*row) : utf8_to_wstr(id);
}

std::string install_dir() {
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    std::wstring text(path, length);
    return wstr_to_utf8(text.substr(0, text.find_last_of(L'\\')));
}

nlohmann::json read_status(const std::string& path) {
    std::ifstream file(utf8_to_wstr(path), std::ios::binary);
    if (!file) return nlohmann::json::object();
    std::stringstream text;
    text << file.rdbuf();
    nlohmann::json status = nlohmann::json::parse(text.str(), nullptr, false);
    return status.is_object() ? status : nlohmann::json::object();
}

// ---------------------------------------------------------------------------------------------
// Consent checks
//
// N3 (2026-12-06): a consent covers the whole plugin package, every file in its folder
// (plugin_package_digest); any file added, removed or changed asks for it again. The consent on
// record is plugin_manifest.h's (the server checks the same record before it starts a plugin), so a
// check reads every file of the package: it runs on a worker thread for the status, or under
// run_waiting in the dialog flow, never on the window's thread itself.

// Whether the consent on record covers `manifest`'s plugin as it is now; `program` gets the path
// to run. Reads the whole package (the form of consent_granted that takes the digest itself), so only
// on the worker thread of check_consents.
bool consent_on_record(const std::string& consent_path, const plugin::Manifest& manifest,
                       std::string* program) {
    return plugin::consent_granted(consent_path, manifest, program);
}

// Runs `work` on another thread and waits for it under the wait cursor. Meanwhile only paint messages
// are handled: the window is drawn again and Windows does not call it "not responding", but no click
// or key is taken, so nothing on the page changes under the work (the import's own worker posts and
// is not held up either).
void run_waiting(const std::function<void()>& work) {
    WaitCursor wait;
    std::thread worker([&work] {
        try {
            work();
        } catch (...) {
            // the work's result stays as it was set before (not granted, not ok)
        }
    });
    const HANDLE handle = static_cast<HANDLE>(worker.native_handle());
    while (MsgWaitForMultipleObjects(1, &handle, FALSE, INFINITE, QS_PAINT) == WAIT_OBJECT_0 + 1) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE | PM_QS_PAINT)) DispatchMessageW(&message);
    }
    worker.join();
}

// The plugin package in `folder` as it is now (N3), read under run_waiting.
PackageDigest package_digest(const std::string& folder) {
    PackageDigest digest;
    run_waiting([&] { digest = plugin_package_digest(fs::path(utf8_to_wstr(folder))); });
    return digest;
}

// What was found about the consents is forgotten: the page was filled from disk again.
void forget_consents() {
    g.consents.clear();
    ++g.consent_serial;
}

// Starts a check of the consents of `ids` that are installed, valid and not checked yet, unless a
// check is running (its end shows the status again, which starts the next one).
void check_consents(const Env& env, const std::vector<std::string>& ids) {
    if (g.consent_job) return;
    auto job = std::make_shared<ConsentJob>();
    for (const std::string& id : ids) {
        const Row* row = find_row(id);
        if (row && row->valid && g.consents.find(id) == g.consents.end()) job->manifests.push_back(row->manifest);
    }
    if (job->manifests.empty()) return;
    job->consent_path = plugin::HostOptions::for_user().consent_path;
    job->serial = g.consent_serial;
    job->target = env.owner;
    g.consent_job = job;
    std::thread([job] {
        for (const plugin::Manifest& manifest : job->manifests) {
            bool granted = false;
            try {
                std::string program;
                granted = consent_on_record(job->consent_path, manifest, &program);
            } catch (...) {
                granted = false;
            }
            job->granted.emplace_back(manifest.id, granted);
        }
        PostMessageW(job->target, kConsentMessage, static_cast<WPARAM>(job->serial), 0);
    }).detach();
}

// "name: state, 12 requests, median 40 ms (last error)". `chosen`: used for a scenario now.
std::wstring status_line(const Row& row, bool chosen, const nlohmann::json& status) {
    const auto found = status.find(row.id);
    const nlohmann::json* entry = found != status.end() && found->is_object() ? &*found : nullptr;
    const auto text = [&](const char* key) {
        if (!entry) return std::string();
        const auto value = entry->find(key);
        return value != entry->end() && value->is_string() ? value->get<std::string>() : std::string();
    };
    const auto number = [&](const char* key) {
        if (!entry) return 0.0;
        const auto value = entry->find(key);
        return value != entry->end() && value->is_number() ? value->get<double>() : 0.0;
    };
    const auto flag = [&](const char* key) {
        if (!entry) return false;
        const auto value = entry->find(key);
        return value != entry->end() && value->is_boolean() && value->get<bool>();
    };
    const bool withdrawn = flag("consent_withdrawn");
    const bool needs_voice_ack = flag("needs_voice_ack");  // F3 10.2 rule 3
    const auto consent = g.consents.find(row.id);
    const bool checked = consent != g.consents.end();
    const std::string name = text("state");
    std::wstring calls;
    if (number("calls") > 0) {
        calls = filled(tr("plugins.status_calls"), {{L"{0}", std::to_wstring(std::llround(number("calls")))},
                                                   {L"{1}", std::to_wstring(std::llround(number("p50_ms")))}});
    }
    std::wstring state;
    std::wstring detail;
    switch (models::plugin_line_state(row.valid, checked, checked && consent->second, chosen, withdrawn, name,
                                      needs_voice_ack)) {
    case models::PluginLineState::kInvalid:
        state = tr("plugins.state_invalid");
        detail = one_line(row.error, 120);
        break;
    case models::PluginLineState::kChecking:
        state = tr("plugins.state_checking");
        break;
    case models::PluginLineState::kNotUsed:
        state = tr("models.state_not_used");
        break;
    case models::PluginLineState::kNeedsConsent:
        state = tr("plugins.state_needs_consent");
        break;
    case models::PluginLineState::kNeedsVoiceAck:
        state = std::wstring(tr("plugins.state_needs_voice_ack")) + calls;
        break;
    case models::PluginLineState::kConsentWithdrawn:
        // A1: it still answers until the next reload; the server's English reason is left out.
        state = std::wstring(tr("plugins.state_consent_withdrawn")) + calls;
        break;
    case models::PluginLineState::kHost:
        state = tr("plugins.state_none");
        if (entry) {
            for (const char* known : {"idle", "starting", "running", "stopping", "restarting", "disabled"}) {
                if (name == known) state = tr(("plugins.state_" + name).c_str());
            }
            state += calls;
            detail = one_line(text("last_error"), 120);
        }
        break;
    }
    std::wstring line =
        filled(tr("plugins.status_line"), {{L"{0}", utf8_to_wstr(row.id)}, {L"{1}", state}});
    if (!detail.empty()) line += L" (" + detail + L")";
    return line;
}

// "选词 · 联想": the scenarios `id` is chosen for / the capabilities a manifest offers.
std::wstring joined_names(const std::vector<const char*>& keys) {
    std::wstring text;
    for (const char* key : keys) {
        if (!text.empty()) text += L" · ";
        text += tr(key);
    }
    return text;
}

// Whether the built-in model runs at all: the General page's "context recommendation" switch (laya.enable,
// the box as it stands now). With it off no scenario is served by the model.
bool builtin_running() { return g.laya_on != 0; }

std::wstring used_for(const std::string& id) {
    std::vector<const char*> keys;
    for (int i = 0; i < models::kScenarioRows; ++i) {
        const Scenario& s = g.scenarios[i];
        // The built-in word model serves the first three only while it runs (translation and voice have
        // built-in models of their own, in use unless the row says "not used").
        if (id.empty() && i < models::kTranslateRow && !builtin_running()) continue;
        const bool builtin_row = two_part_row(i) && models::is_builtin_row_value(s.choice) && s.choice != models::kRowOff;
        if (two_part_row(i) ? (id.empty() ? builtin_row : row_plugin_of(i) == id) : s.choice == id) {
            keys.push_back(s.label_key);
        }
    }
    // The built-in model's row while it does not run and nothing else is built-in: "in use" for nothing.
    if (id.empty() && keys.empty() && !builtin_running()) return tr("models.used_not_running");
    return joined_names(keys);
}

std::wstring capabilities_of(const Row& row) {
    if (!row.valid) return tr("plugins.state_invalid");
    std::vector<const char*> keys;
    for (const Scenario& s : g.scenarios) {
        if (row.manifest.declares(s.capability)) keys.push_back(s.label_key);
    }
    return joined_names(keys);
}

bool busy() { return g.job != nullptr; }

// The choices as a plugins section (the scenarios' members; the rest stays default).
Config::PluginsConfig chosen_plugins() {
    Config::PluginsConfig plugins;
    for (int i = 0; i < models::kScenarioRows; ++i) plugins.*(g.scenarios[i].member) = row_plugin_of(i);
    return plugins;
}

int message_box(const Env& env, const std::wstring& text, const wchar_t* title, UINT flags) {
    ++g.modal;
    const int answer = MessageBoxW(env.owner, text.c_str(), title, flags);
    --g.modal;
    return answer;
}

void failure_box(const Env& env, const std::wstring& text) {
    message_box(env, text, tr("window.title"), MB_OK | MB_ICONERROR);
}

// ---------------------------------------------------------------------------------------------
// Installed plugins

std::vector<Row> load_rows() {
    const plugin::HostOptions paths = plugin::HostOptions::for_user();
    std::vector<Row> rows;
    for (const std::string& id : plugin::list_plugin_ids(paths.plugins_dir)) {
        Row row;
        row.id = id;
        row.valid = plugin::load_manifest(paths.plugins_dir, id, &row.manifest, &row.error);
        rows.push_back(std::move(row));
    }
    return rows;
}

int remote_index(const std::string& value) {
    return value == models::kRowTranslator ? 0 : value == models::kRowSenseVoice ? 1 : value == models::kRowQwen ? 2 : -1;
}

// "知意翻译模型 V5（本机，约 0.4 GB）· 已下载 v5" and the like: a built-in model of the two rows with its state
// (not downloaded / the installed version / an update found by a check).
std::wstring builtin_model_text(const std::string& value) {
    std::wstring installed;
    if (value == models::kRowTranslator) {
        mt::InstalledModel model;
        if (mt::find_installed(&model)) {
            installed = model.name.empty() ? std::to_wstring(model.version) : utf8_to_wstr(model.name);
        }
    } else {
        voice::InstalledModel model;
        const voice::VoiceModel kind = value == models::kRowQwen ? voice::VoiceModel::kQwen : voice::VoiceModel::kSenseVoice;
        if (voice::find_installed(kind, &model)) installed = std::to_wstring(model.version);
    }
    const char* name = value == models::kRowTranslator ? "models.row_translator"
                       : value == models::kRowQwen      ? "models.row_qwen"
                                                        : "models.row_sensevoice";
    const int remote = remote_index(value);
    std::wstring state;
    if (installed.empty()) {
        state = tr("models.row_missing");
    } else if (remote >= 0 && !g.remote[remote].empty() && g.remote[remote] != installed) {
        state = filled(tr("models.row_update"), {{L"{0}", installed}, {L"{1}", g.remote[remote]}});
    } else {
        state = filled(tr("models.row_installed"), {{L"{0}", installed}});
    }
    return std::wstring(tr(name)) + L" · " + state;
}

bool builtin_installed(const std::string& value) {
    if (value == models::kRowTranslator) return mt::find_installed(nullptr);
    if (value == models::kRowSenseVoice) return voice::find_installed(voice::VoiceModel::kSenseVoice, nullptr);
    if (value == models::kRowQwen) return voice::find_installed(voice::VoiceModel::kQwen, nullptr);
    return false;
}

// Built-in first, then every valid plugin with the capability. A chosen one that is gone, broken
// or no longer offers it stays listed, so opening this page never changes the settings.
// 2026-12-08: the translation and voice rows list "not used", their built-in models with their state, then the
// plugins.
void fill_row(int i) {
    Scenario& s = g.scenarios[i];
    if (!is_window(s.combo)) return;
    if (SendMessageW(s.combo, CB_GETDROPPEDSTATE, 0, 0)) return;  // open: filled again when chosen
    std::vector<std::wstring> names;
    if (i == models::kTranslateRow) {
        s.ids = {models::kRowOff, models::kRowTranslator};
    } else if (i == models::kVoiceRow) {
        s.ids = {models::kRowOff, models::kRowSenseVoice, models::kRowQwen};
    } else {
        s.ids = {std::string()};
        names.push_back(tr("models.builtin"));
    }
    for (std::size_t k = names.size(); k < s.ids.size(); ++k) {
        names.push_back(s.ids[k] == models::kRowOff ? std::wstring(tr("models.row_off")) : builtin_model_text(s.ids[k]));
    }
    g.selectable[i].assign(s.ids.size(), true);
    for (const Row& row : g.rows) {
        if (!row.valid || !row.manifest.declares(s.capability)) continue;
        // Section 3: a voice plugin of a mode this host does not run is listed, not choosable.
        const bool runs = s.capability != plugin::Capability::kVoice ||
                          plugin::voice_mode_supported(row.manifest.voice_options.mode);
        s.ids.push_back(row.id);
        g.selectable[i].push_back(models::choice_selectable(i == models::kVoiceRow, runs));
        names.push_back(runs ? plugin_label(row) : plugin_label(row) + tr("models.needs_update"));
    }
    if (std::find(s.ids.begin(), s.ids.end(), s.choice) == s.ids.end()) {
        s.ids.push_back(s.choice);
        g.selectable[i].push_back(true);  // what was chosen stays as it is
        names.push_back(filled(tr("plugins.missing"), {{L"{0}", one_line(s.choice, 64)}}));
    }
    SendMessageW(s.combo, CB_RESETCONTENT, 0, 0);
    for (const std::wstring& name : names) combo_add(s.combo, name.c_str());
    combo_set_index(s.combo, static_cast<int>(std::find(s.ids.begin(), s.ids.end(), s.choice) - s.ids.begin()));
    set_combo_drop_count(s.combo, (std::min)(static_cast<int>(names.size()), 8));
}

void fill_combos() {
    for (int i = 0; i < models::kScenarioRows; ++i) fill_row(i);
}

// ---------------------------------------------------------------------------------------------
// F4: the "context" numbers (dev/skin_model_plugin_design/v4/F4_context_per_role_design.md 5.1)

std::wstring box_text(HWND box) {
    const int length = GetWindowTextLengthW(box);
    if (length <= 0) return std::wstring();
    std::wstring text(static_cast<std::size_t>(length) + 1, L' ');
    GetWindowTextW(box, &text[0], length + 1);
    text.resize(static_cast<std::size_t>(length));
    return text;
}

// Whether a plugin serves row `i` (F3: translation too).
bool row_has_plugin(int i) { return i < models::kScenarioRows && !row_plugin_of(i).empty(); }

// What `number` means for row `i`, served by a plugin or by the built-in model (D2: shown, not asked).
std::wstring context_note_text(int i, int number, bool plugin) {
    const int builtin = approx_builtin_chars(kContextRoles[i]);
    switch (models::context_note(plugin, number, builtin)) {
    case models::ContextNote::kBuiltinCap:
        return filled(tr("models.context_builtin_cap"), {{L"{0}", std::to_wstring(builtin)}});
    case models::ContextNote::kPlugin:
        return filled(tr("models.context_plugin"), {{L"{0}", std::to_wstring(number)}});
    case models::ContextNote::kPluginNone:
        return tr("models.context_plugin_none");
    case models::ContextNote::kNone:
        break;
    }
    return std::wstring();
}

// The hint under row `i`: its own text, then the note (a space between English sentences only).
std::wstring row_hint_text(int i, const std::wstring& note) {
    std::wstring text = tr(g.scenarios[i].hint_key);  // the context rows are the first four scenarios
    if (note.empty()) return text;
    if (!text.empty() && text.back() < 0x80) text += L' ';
    return text + note;
}

// Every text the hint of row `i` can show (the layout keeps room for the longest).
std::vector<std::wstring> row_hint_texts(int i) {
    std::vector<std::wstring> texts = {row_hint_text(i, std::wstring()),
                                       row_hint_text(i, context_note_text(i, kMaxContextChars, false))};
    {  // F3: every row with a context box can have a plugin
        texts.push_back(row_hint_text(i, context_note_text(i, kMaxContextChars, true)));
        texts.push_back(row_hint_text(i, context_note_text(i, 0, true)));
    }
    return texts;
}

// The settings as the page stands now, for the restart line: the numbers and choices of this page, the
// General page's "context recommendation" box and the Learning page's translator box as they are.
void write_choices(Config& config);

Config page_context_config(const Env& env) {
    Config now = *env.config;
    write_choices(now);  // the plugins and the translation and voice rows
    now.laya.enable = builtin_running();
    now.context = {g.context[0], g.context[1], g.context[2], g.context[3]};
    return now;
}

// The row hints and the restart line from the page's numbers and choices.
void show_context_notes(const Env& env) {
    for (int i = 0; i < kContextBoxes; ++i) {
        if (!is_window(g.row_hints[i])) continue;
        const std::wstring text = row_hint_text(i, context_note_text(i, g.context[i], row_has_plugin(i)));
        SetWindowTextW(g.row_hints[i], text.c_str());
        InvalidateRect(g.row_hints[i], nullptr, TRUE);
    }
    if (is_window(g.restart)) {
        // Only a role that runs and now reads more than max(170, what the saved settings read) (F4 5.1).
        const bool restart = models::context_needs_restart(*env.loaded, page_context_config(env));
        SetWindowTextW(g.restart, restart ? tr("models.context_restart") : L"");
        InvalidateRect(g.restart, nullptr, TRUE);
    }
}

// The boxes from the page's numbers. A box with the keyboard focus, or already showing its number, is
// left alone: refresh_config runs on WM_ACTIVATE, and rewriting the text would move the caret.
void fill_context_boxes() {
    for (int i = 0; i < kContextBoxes; ++i) {
        HWND box = g.context_boxes[i];
        if (!is_window(box) || GetFocus() == box) continue;
        const std::wstring text = std::to_wstring(g.context[i]);
        if (box_text(box) != text) SetWindowTextW(box, text.c_str());
    }
}

// The translation and voice rows again: their built-in items say the models' state (a download, a removal, an
// update found).
void show_builtin_rows() {
    fill_row(models::kTranslateRow);
    fill_row(models::kVoiceRow);
}

void style_list() {
    if (!is_window(g.list)) return;
    const UiColors& colors = ui_colors();
    ListView_SetBkColor(g.list, colors.control);
    ListView_SetTextBkColor(g.list, colors.control);
    ListView_SetTextColor(g.list, colors.text);
    SetWindowTheme(g.list, colors.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    SetWindowTheme(ListView_GetHeader(g.list), colors.dark ? L"DarkMode_ItemsView" : L"ItemsView",
                   nullptr);
    g.styled_dark = colors.dark ? 1 : 0;
}

void set_cell(int row, int column, const std::wstring& text) {
    ListView_SetItemText(g.list, row, column, const_cast<wchar_t*>(text.c_str()));
}

void fill_list() {
    if (!is_window(g.list)) return;
    g.populating = true;
    ListView_DeleteAllItems(g.list);
    int selected = -1;
    const auto add_row = [&](int index, const std::wstring& name, const std::wstring& caps,
                             const std::wstring& used) {
        LVITEMW item = {};
        item.mask = LVIF_TEXT;
        item.iItem = index;
        item.pszText = const_cast<wchar_t*>(name.c_str());
        ListView_InsertItem(g.list, &item);
        set_cell(index, 1, caps);
        set_cell(index, 2, used);
    };
    // Row 0: the built-in model. It offers all three scenarios and is "in use" for the ones
    // whose choice is empty.
    add_row(0, tr("models.builtin"),
            joined_names({"models.rank", "models.compose", "models.next", "models.translate", "models.voice"}),
            used_for(std::string()));
    if (g.selected == kBuiltinId) selected = 0;
    for (std::size_t i = 0; i < g.rows.size(); ++i) {
        const Row& row = g.rows[i];
        std::wstring name = plugin_label(row);
        if (row.valid && !row.manifest.version.empty()) name += L"  " + one_line(row.manifest.version, 20);
        const int index = static_cast<int>(i) + 1;
        add_row(index, name, capabilities_of(row), used_for(row.id));
        if (row.id == g.selected) selected = index;
    }
    if (selected >= 0) {
        ListView_SetItemState(g.list, selected, LVIS_SELECTED | LVIS_FOCUSED,
                              LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(g.list, selected, FALSE);
    } else {
        g.selected.clear();
    }
    g.populating = false;
}

void show_status(const Env& env) {
    if (!is_window(g.status)) return;
    const nlohmann::json status = read_status(plugin::HostOptions::for_user().status_path);
    std::vector<std::string> ids = models::distinct_chosen(chosen_plugins());
    if (!g.selected.empty() && g.selected != kBuiltinId &&
        std::find(ids.begin(), ids.end(), g.selected) == ids.end()) {
        ids.insert(ids.begin(), g.selected);
    }
    check_consents(env, ids);  // the lines of plugins not checked yet say "checking" until it ends
    // The built-in model has no process and needs no consent: its status is a fixed sentence.
    std::wstring text;
    const bool idle_builtin = !builtin_running();
    if (g.selected == kBuiltinId) {
        text = tr("models.status_builtin");
        if (idle_builtin) text += std::wstring(L" ") + tr("models.builtin_not_running");
    }
    for (const std::string& id : ids) {
        const Row* row = find_row(id);
        Row missing;
        if (!row) {  // chosen, but the folder is gone
            missing.id = id;
            missing.error = wstr_to_utf8(tr("models.folder_gone"));
            row = &missing;
        }
        if (!text.empty()) text += L"\n";
        text += status_line(*row, models::uses_plugin(chosen_plugins(), id), status);
    }
    if (text.empty()) {
        text = idle_builtin ? tr("models.builtin_not_running") : tr("plugins.status_builtin");
    } else {
        bool builtin_serves = false;  // a scenario of the built-in word model still on it
        for (int i = 0; i < models::kTranslateRow; ++i) builtin_serves = builtin_serves || g.scenarios[i].choice.empty();
        if (idle_builtin && builtin_serves && g.selected != kBuiltinId) {
            text += L"\n";
            text += tr("models.builtin_not_running");
        }
        if (!g.scenarios[2].choice.empty() && !env.config->laya.next_words) {
            text += L"\n";
            text += tr("plugins.next_words_off");
        }
    }
    SetWindowTextW(g.status, text.c_str());
    InvalidateRect(g.status, nullptr, TRUE);
}

// Under the pickers while a scenario has a plugin: the built-in model is not its fallback, and what
// each of those scenarios shows when its plugin cannot answer. `every_scenario`: the longest text
// (all three), which the layout reserves room for.
std::wstring fallback_text(bool every_scenario) {
    std::wstring parts;
    for (int i = 0; i < models::kScenarioRows; ++i) {
        if (!every_scenario && row_plugin_of(i).empty()) continue;
        if (!parts.empty()) parts += tr("models.fallback_sep");
        parts += tr(g.scenarios[i].fallback_key);
    }
    if (parts.empty()) return std::wstring();
    return std::wstring(tr("models.fallback_head")) + parts + tr("models.fallback_end");
}

void show_fallback() {
    if (!is_window(g.fallback)) return;
    SetWindowTextW(g.fallback, fallback_text(false).c_str());
    InvalidateRect(g.fallback, nullptr, TRUE);
}

void show_note() {
    if (!is_window(g.note)) return;
    std::wstring text = g.note_text;
    if (busy()) {
        text = g.progress_mb > 0 ? filled(tr("models.importing_mb"), {{L"{0}", std::to_wstring(g.progress_mb)}})
                                 : std::wstring(tr("models.importing"));
    }
    SetWindowTextW(g.note, text.c_str());
    InvalidateRect(g.note, nullptr, TRUE);
}

void update_controls(const Env& env) {
    const bool idle = !busy();
    // A disabled window cannot keep the keyboard focus (it would be lost): the list gets it first.
    const auto enable = [](HWND window, bool on) {
        if (!is_window(window)) return;
        if (!on && GetFocus() == window && is_window(g.list)) SetFocus(g.list);
        EnableWindow(window, on);
    };
    enable(g.import_button, idle);
    enable(g.reload_button, idle);
    enable(g.delete_button, idle && !g.selected.empty() && find_row(g.selected) != nullptr);
    enable(g.data_button, !g.selected.empty() && find_row(g.selected) != nullptr);
    if (is_window(g.confirm_voice_button)) {  // F3: only while the server says the selected plugin needs it
        bool needs = false;
        if (!g.selected.empty() && g.selected != kBuiltinId && find_row(g.selected)) {
            const nlohmann::json status = read_status(plugin::HostOptions::for_user().status_path);
            const auto entry = status.find(g.selected);
            if (entry != status.end() && entry->is_object()) {
                const auto flag = entry->find("needs_voice_ack");
                needs = flag != entry->end() && flag->is_boolean() && flag->get<bool>();
            }
        }
        ShowWindow(g.confirm_voice_button, needs ? SW_SHOW : SW_HIDE);
        enable(g.confirm_voice_button, idle && needs);
    }
    // F4: the four numbers are always usable (the built-in models follow them too).
    show_context_notes(env);
    show_fallback();
    show_note();
    show_status(env);
}

// The rows' choices from `config`: plugins.enable off (an old config that kept the ids) shows the built-in
// models; the translation and voice rows as the engine acts on the config (models_util.h).
void choices_from(const Config& config) {
    const Config::PluginsConfig shown = models::shown_plugins(config.plugins);
    for (int i = 0; i < models::kTranslateRow; ++i) g.scenarios[i].choice = shown.*(g.scenarios[i].member);
    g.scenarios[models::kTranslateRow].choice = models::translate_row_value(config);
    g.scenarios[models::kVoiceRow].choice = models::voice_row_value(config);
    if (g.scenarios[models::kVoiceRow].choice == models::kRowQwen) g.voice_qwen = 1;
    if (g.scenarios[models::kVoiceRow].choice == models::kRowSenseVoice) g.voice_qwen = 0;
}

// The rows that chose plugin `id` after it went out of use in `config` (models::clear_plugin): the word rows
// say "built-in", the translation and voice rows what the server does now (the row value of `config`).
void drop_plugin_choice(const Config& config, const std::string& id) {
    for (int i = 0; i < models::kScenarioRows; ++i) {
        if (row_plugin_of(i) != id || id.empty()) continue;
        g.scenarios[i].choice = i == models::kTranslateRow ? models::translate_row_value(config)
                                : i == models::kVoiceRow    ? models::voice_row_value(config)
                                                            : std::string();
    }
}

// Everything on the page from disk and the settings; the selection in the list stays.
void populate(const Env& env) {
    if (!is_window(g.list)) return;
    // plugins.enable off (an old config that kept the ids): the built-in model is in use, so the
    // page shows "not used" and Apply does not turn the plugin on by itself.
    choices_from(*env.config);
    g.rows = load_rows();
    forget_consents();  // the files may have changed: checked again (N3)
    fill_combos();
    fill_context_boxes();
    show_builtin_rows();
    fill_list();
    if (g.styled_dark != (ui_colors().dark ? 1 : 0)) style_list();
    update_controls(env);
}

// ---------------------------------------------------------------------------------------------
// Consent and the server

// True when the plugin may be run: consented to already, or confirmed in the dialog now
// (`granted` is then set). N3: the consent covers every file of the plugin's folder, so the package
// is read (under run_waiting) first, then plugin.json for the dialog, which says how much the consent
// covers, and the package again after "yes": the consent is saved, for the digest the dialog was
// built on, only when both agree (models::confirm_package). plugin.json is read after the first
// digest, so the plugin.json the dialog shows is always part of the package the consent is saved for
// (round-3 review). A consent on record costs one reading of the package. F3: `record` (if given) gets the
// consent record the main consent holds for (plugin::consent_hash of the package read here), which the voice
// confirmation is bound to (confirm_voice), so the package is not read again.
bool confirm_plugin(const Env& env, const std::string& id, bool* granted, std::string* record = nullptr) {
    const plugin::HostOptions paths = plugin::HostOptions::for_user();
    const auto unusable = [&](const std::string& error) {
        failure_box(env, filled(tr("plugins.unusable"),
                                {{L"{0}", one_line(id, 64)}, {L"{1}", one_line(error, 400)}}));
        return models::ConsentStep::kStopped;
    };
    const std::string folder = plugin::plugin_folder(paths.plugins_dir, id);  // empty for a bad id
    plugin::Manifest manifest;
    std::string program;
    const auto read_and_ask = [&](const PackageDigest& shown) {
        std::string error;
        if (!plugin::load_manifest(paths.plugins_dir, id, &manifest, &error)) return unusable(error);
        if (!shown.ok) {
            g.consents[id] = false;
            return unusable(wstr_to_utf8(tr("models.package_unreadable")) + ": " + shown.error);
        }
        // The package as it is now: what the consent on record must cover, and what a new one will.
        const bool on_record = plugin::consent_granted(paths.consent_path, manifest, shown.hex, &program);
        g.consents[id] = on_record;
        if (on_record) {
            if (record) *record = plugin::consent_hash(shown.hex, program);
            return models::ConsentStep::kOnRecord;
        }
        if (!plugin::resolve_command(manifest, install_dir(), &program, &error)) return unusable(error);

        // Shown whole: nothing the user consents to is cut off.
        const std::wstring command =
            one_line(plugin::command_line(program, manifest.command), plugin::kMostShownUnits + 1);
        std::wstring environment;
        for (const auto& entry : manifest.env) {
            environment += L"\n    " + one_line(entry.first, plugin::kMostShownUnits + 1) + L"=" +
                           one_line(entry.second, plugin::kMostShownUnits + 1);
        }
        if (command.size() + environment.size() > plugin::kMostShownUnits) {
            return unusable(wstr_to_utf8(tr("models.consent_too_long")));
        }
        if (!environment.empty()) environment = L"\n" + std::wstring(tr("plugins.consent_env")) + environment;
        const std::wstring name = [&] {
            const Row* row = find_row(id);
            return row ? plugin_label(*row) : utf8_to_wstr(id);
        }();
        // F3 10.2 rules 1-2: what it receives, from what plugin.json declares (not what this host runs).
        models::ConsentDeclares declares;
        declares.next = manifest.declares(plugin::Capability::kNext);
        declares.rank = manifest.declares(plugin::Capability::kRank);
        declares.compose = manifest.declares(plugin::Capability::kCompose);
        declares.translate = manifest.declares(plugin::Capability::kTranslate);
        declares.voice = manifest.declares(plugin::Capability::kVoice);
        declares.voice_stream = manifest.voice_options.mode == plugin::VoiceMode::kStream;
        declares.voice_cloud = manifest.voice_options.cloud;
        declares.translate_cloud = manifest.translate_options.cloud;
        std::wstring receives;
        for (const char* part : models::consent_parts(declares)) {
            if (!receives.empty()) receives += L"\n";
            receives += tr(part);
        }
        const std::wstring message = filled(tr("models.consent"),
                                            {{L"{name}", name},
                                             {L"{command}", command},
                                             {L"{folder}", utf8_to_wstr(manifest.folder)},
                                             {L"{env}", environment},
                                             {L"{files}", std::to_wstring(shown.files)},
                                             {L"{size}", models::size_text(shown.bytes)},
                                             {L"{receives}", receives}});
        return message_box(env, message, tr("plugins.consent_title"),
                           MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES
                   ? models::ConsentStep::kYes
                   : models::ConsentStep::kDeclined;
    };
    // What was shown is what is consented to: the manifest read after the first digest, and the package
    // the dialog was built on (a file that changed meanwhile asks again, at the next choice).
    std::string saved_digest;
    const models::ConsentStep step = models::confirm_package<PackageDigest>(
        [&] { return package_digest(folder); }, read_and_ask, [&](const PackageDigest& shown) {
            saved_digest = shown.hex;
            return plugin::grant_consent(paths.consent_path, manifest, program, shown.hex);
        });
    switch (step) {
    case models::ConsentStep::kOnRecord:
        return true;
    case models::ConsentStep::kChanged:
        failure_box(env, tr("models.package_changed"));
        return false;
    case models::ConsentStep::kNotSaved:
        failure_box(env, tr("plugins.consent_failed"));
        return false;
    case models::ConsentStep::kSaved:
        g.consents[id] = true;
        if (granted) *granted = true;
        if (record) *record = plugin::consent_hash(saved_digest, program);
        return true;
    default:  // stopped (the user was told), declined
        return false;
    }
}

// A config patch the server applies before it answers; false (reported to the log) when it could
// not be sent.
bool patch_server(const Env& env, const std::string& patch) {
    if (!env.ensure_server()) return false;
    unsigned long error_code = ERROR_SUCCESS;
    bool saved = false;
    {
        WaitCursor wait;
        saved = patch_user_config(patch, nullptr, &error_code, 1500, L"", kPatchTimeoutMs);
    }
    if (!saved) log_problem("settings", "a plugin config patch failed: " + windows_error_text(error_code));
    return saved;
}

// The server restarts the plugins (and reads manifests and consents again): "reload".
void restart_plugins(const Env& env) {
    Config disk;
    if (!env.read_disk(disk)) return;
    const std::string patch = "{\"plugins\":{\"generation\":" +
                              std::to_string(models::next_generation(disk.plugins.generation)) + "}}";
    if (!patch_server(env, patch)) failure_box(env, tr("plugins.reload_failed"));
}

// Writes the choices into `config` (what Apply saves): the plugins, and the translation and voice rows, which
// turn those on or off (a built-in model only when it is downloaded).
void write_choices(Config& config) {
    for (int i = 0; i < models::kTranslateRow; ++i) config.plugins.*(g.scenarios[i].member) = g.scenarios[i].choice;
    const std::string& translate = g.scenarios[models::kTranslateRow].choice;
    const std::string& voice = g.scenarios[models::kVoiceRow].choice;
    models::write_translate_row(&config, translate, builtin_installed(translate));
    models::write_voice_row(&config, voice, builtin_installed(voice));
    config.plugins.enable = models::derived_enable(config.plugins);
}

// F3 10.2 rule 3: the second confirmation for voice, for plugin `id` whose main consent holds for consent
// record `record` (confirm_plugin's). Asked only while `id` is the voice row's choice and the voice
// confirmation on record is not for `record` (models::voice_ack_needed); saved bound to `record`.
models::VoiceAck confirm_voice(const Env& env, const std::string& id, const std::string& record) {
    const plugin::HostOptions paths = plugin::HostOptions::for_user();
    const std::map<std::string, plugin::Consent> consents = plugin::read_consents(paths.consent_path);
    const auto found = consents.find(id);
    const std::string acked = found != consents.end() ? found->second.voice_ack : std::string();
    if (!models::voice_ack_needed(g.scenarios[models::kVoiceRow].choice, id, true, acked, record)) {
        return models::VoiceAck::kNotNeeded;
    }
    plugin::Manifest manifest;
    std::string error;
    const bool stream = plugin::load_manifest(paths.plugins_dir, id, &manifest, &error) &&
                        manifest.voice_options.mode == plugin::VoiceMode::kStream;
    const std::wstring message =
        filled(tr("models.voice_ack"), {{L"{name}", plugin_label(id)},
                                        {L"{mode}", tr(stream ? "models.voice_mode_stream" : "models.voice_mode_final")}});
    if (message_box(env, message, tr("models.voice_ack_title"), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return models::VoiceAck::kDeclined;
    }
    // Written only while the main consent on record is still `record` (the package did not change since).
    if (!plugin::grant_voice_ack(paths.consent_path, id, record)) {
        failure_box(env, tr("models.voice_ack_failed"));
        return models::VoiceAck::kDeclined;
    }
    return models::VoiceAck::kGranted;
}

// Posted from a drop-down list: a dialog is not opened inside its notification. True when the row's choice
// changed (also when it was put back after a declined consent).
bool apply_choice(const Env& env, int index) {
    if (index < 0 || index >= models::kScenarioRows) return false;
    Scenario& s = g.scenarios[index];
    if (!is_window(s.combo) || SendMessageW(s.combo, CB_GETDROPPEDSTATE, 0, 0)) return false;
    // Copies: the dialog runs a message loop, in which the lists may be made again.
    const std::vector<std::string> ids = s.ids;
    const std::vector<bool> selectable = g.selectable[index];
    const std::string before = s.choice;
    const int selected = combo_index(s.combo);
    if (selected < 0 || selected >= static_cast<int>(ids.size()) || ids[selected] == before) return false;
    const std::string id = ids[selected];
    if (selected < static_cast<int>(selectable.size()) && !selectable[selected]) {
        // Section 3: a voice mode this host does not run is listed but not chosen; nothing is written.
        fill_combos();
        message_box(env, filled(tr("models.needs_update_note"), {{L"{0}", plugin_label(id)}}), tr("window.title"),
                    MB_OK | MB_ICONINFORMATION);
        return false;
    }
    s.choice = id;  // what a rebuild would show (and what confirm_voice looks at)
    g.before[index] = before;  // a built-in model not downloaded and its download declined: back to it
    if (index == models::kVoiceRow && (id == models::kRowQwen || id == models::kRowSenseVoice)) {
        g.voice_qwen = id == models::kRowQwen ? 1 : 0;
    }
    // "not used" and the built-in models need no consent.
    const std::string plugin_id = two_part_row(index) ? models::row_plugin(id) : id;
    bool granted = false;
    // The consent belongs to the plugin, not to the scenario: one that was confirmed for another
    // scenario is not asked about again. F3: then the voice confirmation, when `id` is the voice choice.
    std::string record;
    const bool main_consent = plugin_id.empty() || confirm_plugin(env, plugin_id, &granted, &record);
    models::VoiceAck voice = models::VoiceAck::kNotNeeded;
    if (!plugin_id.empty() && main_consent) {
        voice = confirm_voice(env, plugin_id, record);
        if (voice == models::VoiceAck::kGranted) granted = true;
    }
    if (models::restore_after_consent(main_consent, voice, index == models::kVoiceRow)) {
        g.scenarios[index].choice = before;
        fill_combos();
    }
    write_choices(*env.config);
    if (granted) restart_plugins(env);  // one generation patch, also after the voice confirmation
    fill_list();
    update_controls(env);
    return true;
}

// "Reload": ask about chosen plugins that are new or have changed, once for each plugin; F3: then the
// voice confirmation of the voice row's plugin, when it lapsed (declined: the choice stays).
bool confirm_chosen(const Env& env) {
    bool granted = false;
    for (const std::string& id : models::distinct_chosen(chosen_plugins())) {
        std::string record;
        if (confirm_plugin(env, id, &granted, &record) &&
            confirm_voice(env, id, record) == models::VoiceAck::kGranted) {
            granted = true;
        }
    }
    return granted;
}

// F3 10.2 rule 3: the "confirm voice" button, for the selected plugin the server reports as needing it.
void confirm_selected_voice(const Env& env) {
    if (g.selected.empty() || g.selected == kBuiltinId || !find_row(g.selected)) return;
    const std::string id = g.selected;
    bool granted = false;
    std::string record;
    if (!confirm_plugin(env, id, &granted, &record)) return;
    const models::VoiceAck voice = confirm_voice(env, id, record);
    if (granted || voice == models::VoiceAck::kGranted) restart_plugins(env);
}

// ---------------------------------------------------------------------------------------------
// The data folder

// <local data>\zhiyi\plugin-data\<id>: where plugin `id` may write and the server keeps its
// plugin.log (plugin::HostOptions::data_dir). Empty when there is none.
std::wstring data_folder_of(const std::string& id) {
    return models::plugin_data_folder(utf8_to_wstr(plugin::HostOptions::for_user().data_dir), utf8_to_wstr(id));
}

// "Open plugin data folder" (designer decision, round 4): the selected plugin's data folder in Explorer. A
// plugin that never ran has none yet; it is made here as the server would at the first start, so the
// button always shows the place (an empty folder).
void open_data_folder(HWND owner) {
    if (g.selected.empty() || g.selected == kBuiltinId || !find_row(g.selected)) return;
    const std::wstring folder = data_folder_of(g.selected);
    if (folder.empty()) return;
    std::error_code ignored;
    fs::create_directories(fs::path(folder), ignored);
    ShellExecuteW(owner, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ---------------------------------------------------------------------------------------------
// Deleting

// Waits (up to about five seconds) until the server has stopped the plugin's process: it holds
// the plugin's folder as its working directory.
void wait_until_stopped(const std::string& id) {
    const std::string path = plugin::HostOptions::for_user().status_path;
    for (int i = 0; i < kWaitStopTenths; ++i) {
        const nlohmann::json status = read_status(path);
        const auto entry = status.find(id);
        if (entry == status.end() || !entry->is_object()) return;
        const auto state = entry->find("state");
        const std::string name = state != entry->end() && state->is_string() ? state->get<std::string>() : "";
        if (name.empty() || name == "idle" || name == "disabled") return;
        Sleep(100);
    }
}

// Renames a plugin folder. wait_until_stopped cannot see a plugin that is still shutting down (the
// status file no longer lists it) and that one still holds its folder, so a sharing or access
// error is tried again for about five seconds (10 x 500 ms). `error` gets the last Win32 error.
bool move_folder_retrying(const std::wstring& from, const std::wstring& to, DWORD* error) {
    constexpr int kTries = 10;
    constexpr DWORD kDelayMs = 500;
    for (int attempt = 0; attempt < kTries; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), 0)) return true;
        *error = GetLastError();
        if (!models::is_busy_error(*error) || attempt + 1 == kTries) break;
        Sleep(kDelayMs);
    }
    return false;
}

// Takes plugin `id` out of use and sends its folder to the Recycle Bin, then its data folder
// (<local data>\zhiyi\plugin-data\<id>: plugin.log and what the plugin wrote; designer decision,
// round 4): the scenarios that use it become "not used" (here and, at once, on the server), the
// process is stopped, the consent forgotten. False, after telling the user, when it did not work:
// nothing is then deleted. A data folder that stays (held, or the bin refused it) is told, but the
// plugin is deleted all the same.
bool remove_installed(const Env& env, const std::string& id) {
    const plugin::HostOptions paths = plugin::HostOptions::for_user();
    Config disk;
    const bool disk_ok = env.read_disk(disk);
    const bool on_disk = disk_ok && models::uses_plugin(disk.plugins, id);
    const bool in_loaded = models::uses_plugin(env.loaded->plugins, id);
    const bool in_use = on_disk || in_loaded;
    const Config::PluginsConfig base = disk_ok ? disk.plugins : env.loaded->plugins;
    // For undoing: the choices as they were, and the generation the undo patch sets.
    const Config::PluginsConfig config_before = env.config->plugins;
    const Config::PluginsConfig loaded_before = env.loaded->plugins;
    const int cleared_generation = models::next_generation(base.generation);
    const int restored_generation = models::next_generation(cleared_generation);
    if (in_use) {
        // The running plugin holds its folder: the server must let go first, so this is a patch at
        // once, not left to Apply. Not sent: the plugin is not deleted (the server would go on
        // drawing on it until restarted).
        if (!patch_server(env, models::clear_patch(base, id))) {
            failure_box(env, filled(tr("models.delete_patch_failed"), {{L"{0}", utf8_to_wstr(id)}}));
            return false;
        }
        env.config->plugins.generation = cleared_generation;
        env.loaded->plugins.generation = cleared_generation;
    }
    models::clear_plugin(&env.config->plugins, id);
    models::clear_plugin(&env.loaded->plugins, id);
    drop_plugin_choice(*env.config, id);
    env.config->plugins.enable = models::derived_enable(env.config->plugins);
    // The folder stays (the move or the Recycle Bin did not work, or was declined): the scenarios
    // go back to the plugin, on the server and in the window (unsaved choices too, SU-DEL-09).
    const auto put_choices_back = [&] {
        const models::FailedDeleteUndo undo =
            models::failed_delete_undo(base, config_before, loaded_before, in_use, id, restored_generation);
        if (!undo.server_patch.empty()) patch_server(env, undo.server_patch);
        env.config->plugins = undo.config;
        env.loaded->plugins = undo.loaded;
        choices_from(*env.config);
    };

    const fs::path plugins(utf8_to_wstr(paths.plugins_dir));
    const fs::path folder = plugins / utf8_to_wstr(id);
    std::error_code ec;
    if (fs::exists(folder, ec)) {
        WaitCursor wait;
        wait_until_stopped(id);
    }
    // Moved aside first (a plugin that is still stopping gets a few seconds to let go; the shell
    // would only show an "in use" dialog for the folder), moved back, then sent to the Recycle Bin
    // under its own name, so that Restore there brings back a folder this page lists (SU-DEL-03).
    const models::PluginDeleteResult deleted = models::recycle_plugin_and_data(
        plugins.wstring(), utf8_to_wstr(paths.data_dir), utf8_to_wstr(id),
        [](const std::wstring& path) {
            std::error_code exists_error;
            return fs::exists(fs::path(path), exists_error);
        },
        [](const std::wstring& from, const std::wstring& to) {
            WaitCursor wait;
            DWORD error = ERROR_SUCCESS;
            return move_folder_retrying(from, to, &error);
        },
        [&env](const std::wstring& path) { return move_to_recycle_bin(env.owner, path); });
    const models::FolderDeleteResult& removed = deleted.folder;
    if (removed.outcome == models::FolderDelete::kNotMoved ||
        removed.outcome == models::FolderDelete::kNotRecycled) {
        // Held, cancelled or refused: when the plugin is in its folder it is in use as before.
        const bool back = removed.left_at == folder.wstring();
        if (back) put_choices_back();
        std::wstring text = filled(tr("models.delete_failed"),
                                   {{L"{0}", utf8_to_wstr(id)}, {L"{1}", removed.left_at}});
        if (back && in_use) text += std::wstring(L"\n\n") + tr("models.delete_choices_restored");
        failure_box(env, text);
        return false;
    }
    plugin::revoke_consent(paths.consent_path, id);
    if (deleted.data.outcome == models::FolderDelete::kNotMoved ||
        deleted.data.outcome == models::FolderDelete::kNotRecycled) {
        failure_box(env, filled(tr("models.data_folder_kept"), {{L"{0}", deleted.data.left_at}}));
    }
    return true;
}

// Updates installed plugin `id` with the checked copy in `staged` (a folder holding the new
// version). The scenarios that use it keep using it: the server lets go of the old folder for a
// moment (a patch that takes them out of use), the old folder is renamed and the new one moved in,
// and the choices are put back (a second patch). The consent on record stays only when nothing in
// the package changed: since N3 it covers every file of the folder, so an update that adds, removes
// or changes any file asks for it again (confirm_plugin); when the user declines, the scenarios go back to the built-in model. The old folder goes to the
// Recycle Bin. False, with `note` telling why, when nothing was replaced (the old plugin and the
// choices stay as they were). On success `note` is the result to show.
bool replace_installed(const Env& env, const std::string& id, const std::wstring& staged,
                       std::wstring* note) {
    const plugin::HostOptions paths = plugin::HostOptions::for_user();
    Config disk;
    const bool disk_ok = env.read_disk(disk);
    const Config::PluginsConfig base = disk_ok ? disk.plugins : env.loaded->plugins;
    const bool in_use = models::uses_plugin(base, id) || models::uses_plugin(env.loaded->plugins, id);
    const int after_clear = in_use ? models::next_generation(base.generation) : base.generation;
    const int final_generation = in_use ? models::next_generation(after_clear) : base.generation;
    const std::wstring label = utf8_to_wstr(id);

    if (in_use && !patch_server(env, models::clear_patch(base, id))) {
        *note = filled(tr("models.delete_patch_failed"), {{L"{0}", label}});
        return false;
    }
    // Puts the choices back on the server and in the settings window's copies.
    const auto put_back = [&] {
        if (!in_use) return;
        patch_server(env, models::restore_patch(base, id, final_generation));
        env.config->plugins.generation = final_generation;
        env.loaded->plugins.generation = final_generation;
    };
    const auto fail_with = [&](const std::wstring& why) {
        put_back();
        *note = filled(tr("models.replace_failed"), {{L"{0}", label}, {L"{1}", why}});
        return false;
    };

    if (in_use) {
        WaitCursor wait;
        wait_until_stopped(id);
    }
    const fs::path plugins(utf8_to_wstr(paths.plugins_dir));
    const fs::path folder = plugins / utf8_to_wstr(id);
    std::error_code ec;
    fs::path old = plugins / (L".old-" + utf8_to_wstr(id));
    for (int n = 2; fs::exists(old, ec) && n < 100; ++n) {
        old = plugins / (L".old-" + utf8_to_wstr(id) + L"-" + std::to_wstring(n));
    }
    DWORD move_error = ERROR_SUCCESS;
    bool moved_aside = false;
    {
        WaitCursor wait;
        moved_aside = move_folder_retrying(folder.wstring(), old.wstring(), &move_error);
    }
    if (!moved_aside) return fail_with(utf8_to_wstr(windows_error_text(move_error)));
    if (!MoveFileExW(staged.c_str(), folder.c_str(), 0)) {
        const std::wstring why = utf8_to_wstr(windows_error_text(GetLastError()));
        MoveFileExW(old.c_str(), folder.c_str(), 0);  // the old plugin stays
        return fail_with(why);
    }
    // Replaced. The old copy goes to the Recycle Bin; if that fails it stays under a name that is
    // no plugin id, so nothing is lost and the list shows only the new one.
    const bool recycled = move_to_recycle_bin(env.owner, old.wstring());

    g.rows = load_rows();
    *note = filled(tr("models.replaced_note"), {{L"{0}", label}});
    if (!recycled) {
        *note = filled(tr("models.replaced_old_left"), {{L"{0}", label}, {L"{1}", old.wstring()}});
    }
    if (in_use || models::uses_plugin(chosen_plugins(), id)) {
        bool granted = false;
        std::string record;
        if (confirm_plugin(env, id, &granted, &record)) {
            // F3: a declined voice confirmation keeps every choice (voice says "confirm voice").
            if (confirm_voice(env, id, record) == models::VoiceAck::kGranted) granted = true;
            if (in_use) {
                put_back();
            } else if (granted) {
                restart_plugins(env);
            }
        } else {
            // Not confirmed (or the new manifest is unusable): the scenarios use the built-in
            // model. On the server they are out of use already (the first patch).
            models::clear_plugin(&env.config->plugins, id);
            models::clear_plugin(&env.loaded->plugins, id);
            drop_plugin_choice(*env.config, id);
            env.config->plugins.enable = models::derived_enable(env.config->plugins);
            env.loaded->plugins.enable = models::derived_enable(env.loaded->plugins);
            if (in_use) {
                env.config->plugins.generation = after_clear;
                env.loaded->plugins.generation = after_clear;
            }
            *note = filled(tr("models.replaced_declined"), {{L"{0}", label}});
        }
    }
    return true;
}

void delete_selected(const Env& env) {
    if (busy() || g.selected.empty() || g.selected == kBuiltinId) return;  // the built-in cannot go
    const std::string id = g.selected;
    const Row* row = find_row(id);
    if (!row) return;
    const std::wstring label = plugin_label(*row);
    std::wstring question = filled(tr("models.delete_confirm"), {{L"{0}", label}});
    const std::wstring data = data_folder_of(id);
    std::error_code ec;
    if (!data.empty() && fs::exists(fs::path(data), ec)) {
        question += L"\n\n" + filled(tr("models.delete_confirm_data"), {{L"{0}", data}});
    }
    if (message_box(env, question, tr("window.title"), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }
    const bool removed = remove_installed(env, id);
    if (removed) {
        g.selected.clear();
        g.note_text = filled(tr("models.deleted_note"), {{L"{0}", label}});
    }
    populate(env);
}

// ---------------------------------------------------------------------------------------------
// Importing (worker thread)

void post_progress(ImportJob& job, bool force) {
    const std::uint64_t now = GetTickCount64();
    if (!force && now - job.last_post < 250) return;
    job.last_post = now;
    PostMessageW(job.target, kProgressMessage, 0, static_cast<LPARAM>(job.bytes.load() >> 20));
}

bool fail(ImportJob& job, Failure failure, std::string detail = {}) {
    job.failure = failure;
    job.detail = std::move(detail);
    return false;
}

bool import_zip(ImportJob& job, const fs::path& staging) {
    SafeZip zip;
    ZipError error;
    if (!zip.open(job.source, ZipLimits::plugin(), &error)) {
        job.detail_zh = error.zh;
        return fail(job, Failure::kZip, error.en);
    }
    // plugin.json at the top, else in the one folder that has it.
    std::string prefix;
    std::string name = wstr_to_utf8(fs::path(job.source).stem().wstring());
    bool top = false;
    std::vector<std::string> folders;
    for (const ZipEntry& entry : zip.files()) {
        if (entry.path == "plugin.json") {
            top = true;
            continue;
        }
        const std::size_t slash = entry.path.find('/');
        if (slash != std::string::npos && slash > 0 && entry.path.substr(slash + 1) == "plugin.json") {
            const std::string folder = entry.path.substr(0, slash);
            if (std::find(folders.begin(), folders.end(), folder) == folders.end()) folders.push_back(folder);
        }
    }
    if (!top) {
        if (folders.size() != 1) return fail(job, Failure::kNoManifest);
        name = folders[0];
        prefix = folders[0] + "/";
    }
    job.id = models::derive_plugin_id(name);
    const fs::path destination = staging / utf8_to_wstr(job.id);
    std::error_code ec;
    fs::create_directory(destination, ec);
    if (ec) return fail(job, Failure::kIo, ec.message());
    for (const ZipEntry& entry : zip.files()) {
        if (!prefix.empty() && entry.path.compare(0, prefix.size(), prefix) != 0) continue;
        if (!zip.extract(entry, destination.wstring(), prefix, &error)) {
            job.detail_zh = error.zh;
            return fail(job, Failure::kZip, error.en);
        }
        job.bytes += entry.size;
        post_progress(job, false);
    }
    job.staged = destination.wstring();
    return true;
}

// Staging folders a crashed import left behind (our own temporary folders, older than an hour).
void clean_old_staging(const fs::path& plugins) {
    std::error_code ec;
    for (fs::directory_iterator it(plugins, ec), end; !ec && it != end; it.increment(ec)) {
        const std::wstring name = it->path().filename().wstring();
        if (name.compare(0, 8, L".import-") != 0 || !it->is_directory(ec)) continue;
        const auto written = fs::last_write_time(it->path(), ec);
        if (!ec && fs::file_time_type::clock::now() - written > std::chrono::hours(1)) {
            fs::remove_all(it->path(), ec);
        }
    }
}

void import_work(ImportJob& job) {
    const fs::path plugins(job.plugins_dir);
    std::error_code ec;
    fs::create_directories(plugins, ec);
    clean_old_staging(plugins);
    const fs::path staging =
        plugins / (L".import-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(job.serial));
    fs::remove_all(staging, ec);
    fs::create_directory(staging, ec);
    if (ec) {
        fail(job, Failure::kIo, ec.message());
        return;
    }
    job.staging = staging.wstring();
    if (!import_zip(job, staging)) return;
    // The manifest must load: nothing is installed that Settings could not list.
    plugin::Manifest manifest;
    std::string error;
    if (!plugin::load_manifest(wstr_to_utf8(staging.wstring()), job.id, &manifest, &error)) {
        fail(job, Failure::kBadManifest, error);
    }
}

void run_import(const std::shared_ptr<ImportJob>& job) {
    try {
        import_work(*job);
    } catch (...) {
        fail(*job, Failure::kIo);
    }
    job->finished = true;
    PostMessageW(job->target, kDoneMessage, 1, 0);
}

std::wstring failure_text(const Env& env, const ImportJob& job) {
    const std::wstring detail = one_line(job.detail, 300);
    switch (job.failure) {
    case Failure::kNoManifest:
        return tr("models.import_no_manifest");
    case Failure::kBadManifest:
        return filled(tr("models.import_bad_manifest"), {{L"{0}", detail}});
    case Failure::kZip:
        return filled(tr("models.import_zip_error"),
                      {{L"{0}", chinese(env) && !job.detail_zh.empty() ? one_line(job.detail_zh, 300) : detail}});
    default:
        // No detail: the worker stopped on an exception (the text comes from the table, not from code).
        if (job.detail.empty()) return tr("models.import_unexpected");
        return filled(tr("models.import_io"), {{L"{0}", detail}});
    }
}

// The import button: choose a .zip (plugins are imported from a zip only), then the worker thread
// unpacks it.
void start_import(const Env& env) {
    if (busy()) return;
    ++g.modal;
    std::wstring path;
    const bool picked = pick_zip_file(env.owner, &path);
    --g.modal;
    if (!picked || path.empty()) return;

    auto job = std::make_shared<ImportJob>();
    job->source = path;
    job->plugins_dir = utf8_to_wstr(plugin::HostOptions::for_user().plugins_dir);
    job->serial = ++g.serial;
    job->target = env.owner;
    g.job = job;
    g.progress_mb = 0;
    g.note_text.clear();
    update_controls(env);
    std::thread([job] { run_import(job); }).detach();
}

enum class Collision { kReplace, kSaveAs, kCancel };

// A plugin with this id is installed already: update it (replace), keep both (save under `other`)
// or do not import. Shows the installed and the imported version when they are known.
Collision ask_collision(const Env& env, const ImportJob& job, const std::string& other) {
    constexpr int kReplaceId = 101;
    constexpr int kSaveAsId = 102;
    constexpr int kCancelId = 103;
    const auto version_text = [](const std::string& version) {
        return version.empty() ? std::wstring(tr("models.version_none")) : one_line(version, 20);
    };
    std::wstring installed = version_text(std::string());
    if (const Row* row = find_row(job.id)) {
        if (row->valid) installed = version_text(row->manifest.version);
    }
    std::wstring imported = version_text(std::string());
    {
        plugin::Manifest manifest;
        std::string error;
        if (plugin::load_manifest(wstr_to_utf8(job.staging), job.id, &manifest, &error)) {
            imported = version_text(manifest.version);
        }
    }
    const std::wstring main = filled(tr("models.exists_title"), {{L"{0}", utf8_to_wstr(job.id)}});
    const std::wstring content =
        filled(tr("models.exists_text"), {{L"{0}", installed}, {L"{1}", imported}});
    const std::wstring replace = tr("models.exists_replace");
    const std::wstring save_as = filled(tr("models.exists_save_as"), {{L"{0}", utf8_to_wstr(other)}});
    const std::wstring cancel = tr("models.exists_cancel");
    const TASKDIALOG_BUTTON buttons[] = {
        {kReplaceId, replace.c_str()},
        {kSaveAsId, save_as.c_str()},
        {kCancelId, cancel.c_str()},
    };
    TASKDIALOGCONFIG dialog = {sizeof(dialog)};
    dialog.hwndParent = env.owner;
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_COMMAND_LINKS | TDF_POSITION_RELATIVE_TO_WINDOW;
    dialog.pszWindowTitle = tr("window.title");
    dialog.pszMainIcon = TD_INFORMATION_ICON;
    dialog.pszMainInstruction = main.c_str();
    dialog.pszContent = content.c_str();
    dialog.pButtons = buttons;
    dialog.cButtons = ARRAYSIZE(buttons);
    dialog.nDefaultButton = kCancelId;
    int pressed = kCancelId;
    ++g.modal;
    const HRESULT result = TaskDialogIndirect(&dialog, &pressed, nullptr, nullptr);
    --g.modal;
    if (FAILED(result)) return Collision::kCancel;
    if (pressed == kReplaceId) return Collision::kReplace;
    if (pressed == kSaveAsId) return Collision::kSaveAs;
    return Collision::kCancel;
}

// The worker has finished: on failure say why; else settle a name already taken (update, keep
// both or cancel), move the plugin into place and show it.
void finish_import(const Env& env) {
    const std::shared_ptr<ImportJob> job = g.job;
    if (!job || !job->finished) return;
    if (g.modal > 0) {  // another dialog of the page is open: not on top of it, a little later
        const HWND target = env.owner;
        std::thread([target] {
            Sleep(300);
            PostMessageW(target, kDoneMessage, 0, 0);
        }).detach();
        return;
    }
    g.job.reset();
    std::error_code ec;
    const auto cleanup = [&] {  // our own staging folder
        if (!job->staging.empty()) fs::remove_all(job->staging, ec);
    };
    const auto stop = [&](const std::wstring& note, bool show) {
        cleanup();
        g.note_text = note;
        if (show) failure_box(env, note);
        update_controls(env);
    };
    if (job->failure != Failure::kNone) {
        stop(failure_text(env, *job), true);
        return;
    }

    const fs::path plugins(job->plugins_dir);
    std::string id = job->id;
    if (fs::exists(plugins / utf8_to_wstr(id), ec)) {
        const std::string other = models::unused_plugin_id(id, [&](const std::string& candidate) {
            return fs::exists(plugins / utf8_to_wstr(candidate), ec);
        });
        const Collision answer = ask_collision(env, *job, other);
        if (answer == Collision::kReplace) {
            // An update: the plugin keeps the scenarios it is chosen for.
            std::wstring note;
            const bool replaced = replace_installed(env, id, job->staged, &note);
            if (replaced) g.selected = id;
            stop(note, !replaced);
            populate(env);
            return;
        } else if (answer == Collision::kSaveAs) {
            id = other;
        } else {
            stop(std::wstring(), false);
            return;
        }
    }
    if (!MoveFileExW(job->staged.c_str(), (plugins / utf8_to_wstr(id)).c_str(), 0)) {
        const std::wstring why = utf8_to_wstr(windows_error_text(GetLastError()));
        stop(filled(tr("models.import_io"), {{L"{0}", why}}), true);
        populate(env);
        return;
    }
    cleanup();
    g.selected = id;
    g.note_text = filled(tr("models.imported_note"), {{L"{0}", utf8_to_wstr(id)}});
    populate(env);
}

// ---------------------------------------------------------------------------------------------
// The list's look

// The wheel over a list that has no bar of its own scrolls the page.
LRESULT CALLBACK list_wheel_proc(HWND list, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                 DWORD_PTR) {
    if (message == WM_MOUSEWHEEL && (GetWindowLongPtrW(list, GWL_STYLE) & WS_VSCROLL) == 0) {
        return SendMessageW(GetParent(list), WM_MOUSEWHEEL, wparam, lparam);
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(list, list_wheel_proc, id);
    return DefSubclassProc(list, message, wparam, lparam);
}

int text_width(HWND parent, const wchar_t* text) {
    HDC dc = GetDC(parent);
    HGDIOBJ old_font = SelectObject(dc, get_font());
    SIZE size = {};
    GetTextExtentPoint32W(dc, text, static_cast<int>(std::wcslen(text)), &size);
    SelectObject(dc, old_font);
    ReleaseDC(parent, dc);
    return size.cx;
}

// The list of installed plugins, with room for kVisibleRows rows. Returns the height used.
int make_plugin_list(HWND panel, int x, int y, int width) {
    g.list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL |
                                 LVS_SHOWSELALWAYS,
                             x, y, width, S(200), panel,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(kListId)),
                             GetModuleHandleW(nullptr), nullptr);
    SendMessageW(g.list, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    ListView_SetExtendedListViewStyle(g.list,
                                      LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    SetWindowSubclass(g.list, list_wheel_proc, 1, 0);

    const int inner = width - 2 * GetSystemMetrics(SM_CXEDGE) - GetSystemMetrics(SM_CXVSCROLL);
    const int widths[3] = {inner * 4 / 10, inner * 3 / 10, inner - inner * 4 / 10 - inner * 3 / 10};
    const char* titles[3] = {"models.col_name", "models.col_caps", "models.col_used"};
    for (int i = 0; i < 3; ++i) {
        LVCOLUMNW column = {};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        column.fmt = LVCFMT_LEFT;
        column.cx = widths[i];
        column.pszText = const_cast<wchar_t*>(tr(titles[i]));
        ListView_InsertColumn(g.list, i, &column);
    }
    // One row measured, so the height fits the font at this scale.
    LVITEMW probe = {};
    probe.mask = LVIF_TEXT;
    probe.pszText = const_cast<wchar_t*>(L"x");
    ListView_InsertItem(g.list, &probe);
    RECT row = {};
    ListView_GetItemRect(g.list, 0, &row, LVIR_BOUNDS);
    ListView_DeleteAllItems(g.list);
    RECT header = {};
    GetWindowRect(ListView_GetHeader(g.list), &header);
    const int row_height = (std::max)(static_cast<int>(row.bottom - row.top), S(22));
    const int height = (header.bottom - header.top) + row_height * kVisibleRows +
                       2 * GetSystemMetrics(SM_CYEDGE) + S(4);
    SetWindowPos(g.list, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER);
    style_list();
    return height;
}

// A consent check has ended: what it found is used unless the page was filled from disk meanwhile;
// then the status is shown again (which checks what is still unchecked).
void consents_checked(const Env& env, unsigned serial) {
    const std::shared_ptr<ConsentJob> job = g.consent_job;
    if (!job || job->serial != serial) return;
    g.consent_job.reset();
    if (serial == g.consent_serial) {
        for (const auto& [id, granted] : job->granted) g.consents.emplace(id, granted);
    }
    show_status(env);
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// EditorApp

void EditorApp::create_models_panel() {
    HWND panel = hPanels_[kModelsPanel];
    RECT client = {};
    GetClientRect(panel, &client);
    const int x0 = kPanelPadLeft;
    const int width = client.right - x0 * 2;

    // The hints wrap to as many lines as the page's width needs.
    const auto hint = [&](const wchar_t* text, int x, int y, int hint_width) {
        const int lines = hint_lines(text, x, hint_width, panel);
        make_hint(text, x, y, hint_width, panel, lines);
        return y + S(lines * (kFontPt + 6));
    };

    // What a plugin can see: first on the page, always shown.
    int y = card_begin(panel, kPanelPadTop, tr("models.card"));
    y = hint(tr("models.privacy"), x0, y, width) + S(6);
    make_web_link(kPluginDocLinkId, tr("plugins.doc_link"), x0, y, S(400), panel);
    y = card_end(panel, y + kCtrlH);

    // One list for each scenario.
    y = card_begin(panel, y, tr("models.card_use"));
    y = hint(tr("models.use_hint"), x0, y, width) + S(6);
    const int labels =
        label_width({"models.rank", "models.compose", "models.next", "models.translate", "models.voice"});
    // F4 5.1: "Context [n] chars" after a row's list; under it when the list would be narrower than
    // S(200) (English at 96 DPI: label, list and group are wider than the card).
    const int right = x0 + width;
    const int head_width = text_width(panel, tr("models.context")) + S(4);
    const int unit_width = text_width(panel, tr("models.context_unit")) + S(4);
    const int box_width = S(56);
    const int group_width = head_width + S(8) + box_width + S(6) + unit_width;
    const auto list_width = [&](int x, bool* same_line) {
        const int fitted = (std::min)(S(320), right - group_width - S(8) - x);
        *same_line = fitted >= S(200);
        return *same_line ? fitted : (std::min)(S(320), right - x);
    };
    const auto context_group = [&](int i, int x, int row_y) {
        const int box_x = make_aligned_label(tr("models.context"), x, head_width, row_y, panel);
        g.context_boxes[i] = make_edit(kContextBoxIds[i], box_x, row_y, box_width, panel);
        SendMessageW(g.context_boxes[i], EM_SETLIMITTEXT, 4, 0);
        make_aligned_label(tr("models.context_unit"), box_x + box_width + S(6), unit_width, row_y, panel);
    };
    // A row: what serves it (a list, or a read-only text), its number, and its hint with room for the
    // longest text it can get (row_hint_texts).
    const auto context_row = [&](int i, int x, const std::function<void(int)>& make_server) {
        bool same_line = true;
        const int server_width = list_width(x, &same_line);
        make_server(server_width);
        if (!same_line) y += kRowH - S(4);
        context_group(i, same_line ? x + server_width + S(8) : x, y);
        y += kRowH - S(4);
        const int hint_width = width - (x - x0);
        int lines = 1;
        for (const std::wstring& text : row_hint_texts(i)) {
            lines = (std::max)(lines, hint_lines(text.c_str(), x, hint_width, panel));
        }
        g.row_hints[i] = make_hint(L"", x, y, hint_width, panel, lines);
        y += S(lines * (kFontPt + 6)) + S(8);
    };
    // Selection, composition, next words and (F3) translation: a list and a context box each. Under the
    // translation row (2026-12-08) the built-in model's downloads and how it runs.
    for (int i = 0; i < kContextBoxes; ++i) {
        Scenario& s = g.scenarios[i];
        const int x = make_aligned_label(tr(s.label_key), x0, labels, y, panel);
        context_row(i, x, [&](int list) { s.combo = make_combo(s.control_id, x, y, list, panel); });
        if (i == models::kTranslateRow) y = create_translator_controls(panel, x, y - S(4), right - x) + S(8);
    }
    {  // F3 voice: a list; it reads no text before the caret, so no box. Under it (2026-12-08) the built-in
       // models' downloads, how it runs, the voice key and how to use it.
        Scenario& s = g.scenarios[models::kVoiceRow];
        const int x = make_aligned_label(tr(s.label_key), x0, labels, y, panel);
        s.combo = make_combo(s.control_id, x, y, (std::min)(S(320), right - x), panel);
        y += kRowH - S(4);
        y = hint(tr(s.hint_key), x, y, width - (x - x0)) + S(4);
        y = create_voice_controls(panel, x, y, right - x) + S(8);
    }
    y = hint(tr("models.context_hint"), x0, y, width) + S(4);
    {
        const int lines = hint_lines(tr("models.context_restart"), x0, width, panel);
        g.restart = make_hint(L"", x0, y, width, panel, lines);
        y += S(lines * (kFontPt + 6)) + S(4);
    }
    // Always room for it (the window is not moved when a plugin is picked); empty without a plugin.
    {
        const int lines = hint_lines(fallback_text(true).c_str(), x0, width, panel);
        g.fallback = make_hint(L"", x0, y, width, panel, lines);
        y += S(lines * (kFontPt + 6));
    }
    y = card_end(panel, y);

    // The installed plugins.
    y = card_begin(panel, y, tr("models.card_installed"));
    y = hint(tr("models.installed_hint"), x0, y, width) + S(6);
    y += make_plugin_list(panel, x0, y, width) + S(10);
    int x = x0;
    int row_bottom = y;
    const auto place = [&](int id, const char* key, bool primary) {
        const int button_width = (std::max)(S(88), text_width(panel, tr(key)) + S(32));
        if (x > x0 && x + button_width > x0 + width) {  // does not fit: the next row
            x = x0;
            y = row_bottom + S(8);
        }
        HWND button = make_button(id, tr(key), x, y, button_width, panel);
        if (primary) set_button_primary(button, true);
        x += button_width + S(10);
        row_bottom = y + S(30);
        return button;
    };
    g.import_button = place(kImportId, "models.import", true);
    g.delete_button = place(kDeleteId, "models.delete", false);
    g.reload_button = place(kReloadId, "plugins.reload", false);
    place(kFolderId, "plugins.open_folder", false);
    g.data_button = place(kDataFolderId, "plugins.open_data_folder", false);
    g.confirm_voice_button = place(kConfirmVoiceId, "models.confirm_voice", false);  // F3, shown when needed
    y = row_bottom + S(10);
    g.note = make_hint(L"", x0, y, width, panel, kNoteLines);
    y += S(kNoteLines * (kFontPt + 6)) + S(6);
    g.status = make_hint(L"", x0, y, width, panel, kStatusLines);
    y += S(kStatusLines * (kFontPt + 6));
    y = card_end(panel, y);

    models_populate();
}

void EditorApp::models_populate() {
    MODELS_ENV(env);
    g.laya_on = config_.laya.enable ? 1 : 0;
    // F4: the numbers from config_ (read_controls put the page's into it before a refresh).
    g.context[0] = config_.context.rank;
    g.context[1] = config_.context.compose;
    g.context[2] = config_.context.next;
    g.context[3] = config_.context.translate;
    // A box being typed in keeps the number it had when it got the focus (a refresh on WM_ACTIVATE must not
    // make a half-typed number the one an emptied box stands for).
    for (int i = 0; i < kContextBoxes; ++i) {
        if (!is_window(g.context_boxes[i]) || GetFocus() != g.context_boxes[i]) g.committed[i] = g.context[i];
    }
    g.voice_qwen = voice::parse_voice_model(config_.voice_model) == voice::VoiceModel::kQwen ? 1 : 0;
    populate(env);
    // The built-in models' controls under the two rows follow what the rows show.
    show_translator_state();
    show_voice_state();
    show_voice_device();
}

// The settings were saved: each "context" box's number is the committed one (what an emptied box stands
// for), the box being typed in too.
void EditorApp::models_context_applied() {
    for (int i = 0; i < kContextBoxes; ++i) g.committed[i] = g.context[i];
    if (!is_window(g.list)) return;
    MODELS_ENV(env);
    show_context_notes(env);  // the saved numbers are no news: the restart line follows
}

// The General page's box changed (not saved yet): the built-in row and status say whether it runs.
void EditorApp::models_laya_changed(bool enabled) {
    g.laya_on = enabled ? 1 : 0;
    if (!is_window(g.list)) return;
    MODELS_ENV(env);
    fill_list();
    update_controls(env);
}

// A built-in model was downloaded, removed or checked: the rows' items say it.
void EditorApp::models_builtin_shown() { show_builtin_rows(); }

std::string EditorApp::models_row(int row) const { return models_page_row(config_, row); }

void EditorApp::models_set_row(int row, const std::string& value) {
    if (!two_part_row(row) || !is_window(g.scenarios[row].combo)) return;
    Scenario& s = g.scenarios[row];
    if (std::find(s.ids.begin(), s.ids.end(), value) == s.ids.end()) return;
    g.before[row] = s.choice;
    s.choice = value;
    if (row == models::kVoiceRow && (value == models::kRowQwen || value == models::kRowSenseVoice)) {
        g.voice_qwen = value == models::kRowQwen ? 1 : 0;
    }
    fill_row(row);
    write_choices(config_);
    MODELS_ENV(env);
    fill_list();
    update_controls(env);
    show_translator_state();
    show_voice_state();
}

void EditorApp::models_remote_version(const std::string& value, const std::wstring& version) {
    const int index = remote_index(value);
    if (index < 0) return;
    g.remote[index] = version;
    show_builtin_rows();
}

void EditorApp::models_read_controls(Config& c) {
    if (!is_window(g.context_boxes[0])) return;  // the page is not made (yet)
    write_choices(c);
    // F4: the boxes as they read now (Enter or a shortcut saves without the box losing the focus first); an
    // empty box is its committed number.
    for (int i = 0; i < kContextBoxes; ++i) {
        if (is_window(g.context_boxes[i])) {
            g.context[i] = models::context_box_value(box_text(g.context_boxes[i]), g.context[i], g.committed[i]);
        }
    }
    c.context.rank = g.context[0];
    c.context.compose = g.context[1];
    c.context.next = g.context[2];
    c.context.translate = g.context[3];
    normalize_context(c);  // the built-in models' derived members (laya.context_chars and the like) follow
}

bool EditorApp::handle_models_command(WORD id, WORD code) {
    switch (id) {
    case kRankId:
    case kComposeId:
    case kNextId:
    case kTranslateId:
    case kVoiceId:
        // Taken at the end of a choice (the mouse or the keyboard): handled when the message
        // arrives, not inside the list's notification.
        if (code == CBN_SELCHANGE || code == CBN_SELENDOK || code == CBN_CLOSEUP) {
            int index = 0;
            while (index + 1 < models::kScenarioRows && g.scenarios[index].control_id != id) ++index;
            PostMessageW(hwnd_, kChosenMessage, static_cast<WPARAM>(index), 0);
        }
        return true;
    case kConfirmVoiceId:
        if (code == BN_CLICKED) {
            MODELS_ENV(env);
            confirm_selected_voice(env);
            update_controls(env);
        }
        return true;
    case kRankContextId:
    case kComposeContextId:
    case kNextContextId:
    case kTranslateContextId: {
        const int i = id - kRankContextId;
        HWND box = g.context_boxes[i];
        if (!is_window(box)) return true;
        if (code == EN_SETFOCUS) {  // what the box stands for if it is emptied
            g.committed[i] = g.context[i];
        } else if (code == EN_CHANGE) {
            // A number counts; an empty box is the committed number; anything else (pasted) keeps the number.
            g.context[i] = models::context_box_value(box_text(box), g.context[i], g.committed[i]);
            MODELS_ENV(env);
            show_context_notes(env);
        } else if (code == EN_KILLFOCUS) {  // the box shows the number that counts (an empty one: the committed)
            const std::wstring shown = models::context_box_text_on_leave(box_text(box), g.context[i]);
            if (!shown.empty()) SetWindowTextW(box, shown.c_str());
        }
        return true;
    }
    case kFolderId:
        if (code == BN_CLICKED) {
            const std::wstring folder = utf8_to_wstr(plugin::HostOptions::for_user().plugins_dir);
            CreateDirectoryW(folder.c_str(), nullptr);
            ShellExecuteW(hwnd_, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return true;
    case kDataFolderId:
        if (code == BN_CLICKED) open_data_folder(hwnd_);
        return true;
    case kReloadId:
        if (code == BN_CLICKED) {
            MODELS_ENV(env);
            populate(env);
            confirm_chosen(env);
            restart_plugins(env);
            update_controls(env);
        }
        return true;
    case kImportId:
        if (code == BN_CLICKED) {
            MODELS_ENV(env);
            start_import(env);
        }
        return true;
    case kDeleteId:
        if (code == BN_CLICKED) {
            MODELS_ENV(env);
            delete_selected(env);
        }
        return true;
    default:
        return false;
    }
}

bool EditorApp::handle_models_notify(NMHDR* header, LRESULT* result) {
    if (!header || !is_window(g.list) || header->hwndFrom != g.list) return false;
    switch (header->code) {
    case LVN_ITEMCHANGED: {
        const auto* change = reinterpret_cast<const NMLISTVIEW*>(header);
        if (!g.populating && (change->uChanged & LVIF_STATE) != 0 &&
            ((change->uNewState ^ change->uOldState) & LVIS_SELECTED) != 0) {
            const int index = ListView_GetNextItem(g.list, -1, LVNI_SELECTED);
            // Row 0 is the built-in model, the installed plugins follow.
            g.selected = index == 0 ? std::string(kBuiltinId)
                         : index > 0 && index <= static_cast<int>(g.rows.size()) ? g.rows[index - 1].id
                                                                                  : std::string();
            MODELS_ENV(env);
            update_controls(env);
        }
        *result = 0;
        return true;
    }
    case NM_CUSTOMDRAW: {
        // The list follows the window's light or dark mode (it is not restyled with the buttons).
        auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(header);
        if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) {
            if (g.styled_dark != (ui_colors().dark ? 1 : 0)) style_list();
            *result = CDRF_NOTIFYITEMDRAW;
        } else {
            draw->clrText = ui_colors().text;
            *result = CDRF_DODEFAULT;
        }
        return true;
    }
    default:
        return false;
    }
}

// The window procedure passes on the page's messages (models_message_ tells which): the worker's
// progress (lparam: megabytes) and end, a drop-down list used (wparam: the scenario) and the end of a
// consent check (wparam: its serial).
void EditorApp::on_models_import_done(WPARAM wparam, LPARAM lparam) {
    MODELS_ENV(env);
    switch (models_message_) {
    case kProgressMessage:
        if (busy()) {
            g.progress_mb = static_cast<std::uint64_t>(lparam);
            show_note();
        }
        break;
    case kDoneMessage:
        finish_import(env);
        break;
    case kChosenMessage: {
        const int index = static_cast<int>(wparam);
        const bool changed = apply_choice(env, index);
        if (changed && two_part_row(index)) {
            const std::string value = g.scenarios[index].choice;
            if (index == models::kVoiceRow) {  // another model: its state and devices
                voice_remote_known_ = false;
                voice_note_.clear();
            }
            if (value != models::kRowOff && models::is_builtin_row_value(value)) {
                if (!builtin_installed(value)) {
                    // Not downloaded: offered now; declined, the row goes back.
                    const std::wstring name = tr(value == models::kRowTranslator ? "models.row_translator"
                                                 : value == models::kRowQwen      ? "models.row_qwen"
                                                                                  : "models.row_sensevoice");
                    const bool idle = value == models::kRowTranslator ? mt_busy_ == MtBusy::kNone
                                                                       : voice_busy_ == VoiceBusy::kNone;
                    if (idle && message_box(env, filled(tr("models.download_ask"), {{L"{0}", name}}), tr("window.title"),
                                            MB_YESNO | MB_ICONQUESTION) == IDYES) {
                        if (value == models::kRowTranslator) {
                            start_translator_install();
                        } else {
                            start_voice_install();
                        }
                    } else if (idle) {
                        g.scenarios[index].choice = g.before[index];
                        if (index == models::kVoiceRow) {
                            if (g.before[index] == models::kRowQwen) g.voice_qwen = 1;
                            if (g.before[index] == models::kRowSenseVoice) g.voice_qwen = 0;
                        }
                        fill_row(index);
                        write_choices(*env.config);
                        fill_list();
                        update_controls(env);
                    }
                } else if (value == models::kRowTranslator) {
                    start_translator_test();  // it must run on the chosen device (as the old box did)
                }
            }
        }
        // F3: the built-in models' controls under the rows and the Learning page's targets follow the
        // translation and voice rows (11.2, 11.3).
        show_translator_state();
        show_voice_state();
        show_voice_device();
        if (hChineseTarget_) fill_target_combo(hChineseTarget_, "zh", combo_target(hChineseTarget_, "zh"));
        if (hEnglishTarget_) fill_target_combo(hEnglishTarget_, "en", combo_target(hEnglishTarget_, "en"));
        break;
    }
    case kConsentMessage:
        consents_checked(env, static_cast<unsigned>(wparam));
        break;
    default:
        break;
    }
    update_enabled_controls();  // the General page's two switches follow the choices
}

// ---------------------------------------------------------------------------------------------
// F3: what the other cards need from the translation and voice rows (models_choice.h)

std::string models_page_choice(const Config& config, int row) {
    if (row < 0 || row >= models::kScenarioRows) return std::string();
    const Scenario& s = g.scenarios[row];
    if (is_window(s.combo)) return row_plugin_of(row);
    return models::shown_plugins(config.plugins).*(s.member);
}

std::string models_page_row(const Config& config, int row) {
    if (row < 0 || row >= models::kScenarioRows) return std::string();
    const Scenario& s = g.scenarios[row];
    if (is_window(s.combo)) return s.choice;
    if (row == models::kTranslateRow) return models::translate_row_value(config);
    if (row == models::kVoiceRow) return models::voice_row_value(config);
    return models::shown_plugins(config.plugins).*(s.member);
}

int models_voice_builtin_qwen(const Config& config) {
    const std::string row = models_page_row(config, models::kVoiceRow);
    if (row == models::kRowQwen) return 1;
    if (row == models::kRowSenseVoice) return 0;
    if (is_window(g.scenarios[models::kVoiceRow].combo)) return g.voice_qwen;
    return voice::parse_voice_model(config.voice_model) == voice::VoiceModel::kQwen ? 1 : 0;
}

namespace {

// The manifest of plugin `id`; false for none ("") or an unreadable manifest.
bool manifest_of(const std::string& id, plugin::Manifest* manifest) {
    if (id.empty()) return false;
    std::string error;
    return plugin::load_manifest(plugin::HostOptions::for_user().plugins_dir, id, manifest, &error);
}

// The manifest of the plugin row `row` shows; false for the built-in model or an unreadable manifest.
bool chosen_manifest(const Config& config, int row, plugin::Manifest* manifest) {
    return manifest_of(models_page_choice(config, row), manifest);
}

// The translation plugin whose languages the Learning page offers: the chosen one, else the one kept while
// translation is switched off (plugins.translate_paused, 2026-12-10: switching it on again must not find the
// target language cleared). The Win32 row choosing a built-in model drops the paused one.
std::string translate_targets_plugin(const Config& config) {
    const std::string id = models_page_choice(config, models::kTranslateRow);
    if (!id.empty()) return id;
    const Scenario& s = g.scenarios[models::kTranslateRow];
    if (is_window(s.combo) && s.choice != models::kRowOff) return std::string();
    return config.plugins.translate_paused;
}

}  // namespace

std::wstring models_provides_text(const Config& config, int row) {
    const std::string id = models_page_choice(config, row);
    if (id.empty()) return std::wstring();
    const std::wstring name = plugin_label(id);
    if (row == models::kTranslateRow) return filled(tr("models.plugin_provides_translate"), {{L"{0}", name}});
    plugin::Manifest manifest;
    const bool stream = chosen_manifest(config, row, &manifest) && manifest.voice_options.mode == plugin::VoiceMode::kStream;
    return filled(tr("models.plugin_provides_voice"),
                  {{L"{0}", name}, {L"{1}", tr(stream ? "models.voice_mode_stream" : "models.voice_mode_final")}});
}

bool models_translate_targets(const Config& config, const std::string& source, std::vector<std::string>* targets) {
    plugin::Manifest manifest;
    if (!manifest_of(translate_targets_plugin(config), &manifest) || !manifest.translate) return false;
    const std::vector<std::string>& sources = manifest.translate_options.sources;
    if (std::find(sources.begin(), sources.end(), source) == sources.end()) return false;
    if (targets) *targets = manifest.translate_options.targets;
    return true;
}

bool models_voice_plugin(const Config& config, bool* itn, int* max_seconds) {
    plugin::Manifest manifest;
    if (!chosen_manifest(config, models::kVoiceRow, &manifest) || !manifest.voice) return false;
    if (itn) *itn = manifest.voice_options.itn;
    if (max_seconds) *max_seconds = manifest.voice_options.max_seconds;
    return true;
}

}  // namespace settings
}  // namespace cxxime
