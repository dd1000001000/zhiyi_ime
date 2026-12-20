// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The WebView2 Models page (INVENTORY.md §3.9, DESIGN.md §5.2): which model serves each scenario (the
// built-in one or a plugin), how much text before the caret each gets (0-1024), the translation and voice
// rows with their built-in models (state, download, update, uninstall, offline package, device, language,
// numbers, the voice key), and the installed plugins (import, delete, reload, folders, status).
//
// The same rules as the Win32 page (editor_models_panel.cc, editor_translator.cc, editor_voice_panel.cc):
//   - a plugin is used only after its consent: the native dialog shows the command and covers the whole
//     package (N3: read before the dialog and again after "yes"); a voice plugin then asks the second,
//     native confirmation (F3 10.2 rule 3); declined -> the row keeps what it had;
//   - plugins.enable follows the choices; the choices and the numbers are saved with Apply, while a consent,
//     Reload, an import, a delete and the built-in models' downloads act at once (on files, and through a
//     config patch with a new plugins.generation where the running server must know);
//   - 2026-12-10 (dev/settings_models_pages/DESIGN.md, user decisions section 8): the translation and voice rows
//     only choose WHICH model serves them; the switches are learning.translator (Learning page) and voice.enable
//     (Voice page). Switched off, a chosen plugin is kept in plugins.translate_paused / voice_paused (the engine
//     never reads them). The rows list only what can be used (downloaded built-in models, plugins); a download
//     never chooses a model or turns a switch on (the user does both); deleting the model in use (or "fix" on a
//     plugin that is gone) falls back to another downloaded built-in model or turns the feature off, at once on
//     disk too (R6, R8); never to a plugin.
// Slow work (package digests, downloads, device tests, unpacking) runs through models_services.h's
// run_worker; results come back with post_to_window, then the page is told (config.changed with the view,
// job.progress / job.done for downloads and imports).
//
// Messages:
//   models.state                     the files again (plugins, consents, models, cards) -> {view}
//   models.choose {row, value}       a row's choice (consent first for a plugin) -> {view, declined?, error?}
//   models.select {id}               the plugin selected in the list ("@builtin", "" none) -> {view}
//   plugins.import                   a .zip (file dialog) -> {job}; job.done {result: {imported | collision | error}}
//   plugins.importFinish {choice}    after a collision: "replace" | "saveas" | "cancel" -> {view, note?, error?}
//   plugins.delete {id}              (the page asked first) -> {view, note?, error?}
//   plugins.reload / plugins.voiceAck   -> {view, error?}
//   plugins.openFolder / plugins.openDataFolder {id}
//   models.fix {row}                 a translation / voice choice that is gone: R6 at once -> {view, note?}
//   translator.check / voice.check {qwen}  -> {view} at once; the result comes with config.changed
//   translator.download / voice.download {qwen}  -> {job}
//   translator.delete / voice.delete {qwen}  (the page asked first) -> {view, note?}
//   translator.importOffline / voice.importOffline {confirmed}  file dialog, then -> {job} | {confirm: text}
//       | {error: text}
//   learning.importOffline           the Learning page's one import: a language pack file goes to the packs
//       (packs.importOffline's answer, kind "glossary"), a translator package here (kind "translator")
// Settings (config.set): plugins.rank, plugins.compose, plugins.next (built-in "" only; plugins go through
// models.choose), models.translate, models.voice (downloaded built-in values only), learning.translator and
// voice.enable (the switches), context.rank / compose / next / translate, learning.translator_device,
// voice.device, voice.language, voice.itn.

#include <algorithm>
#include <atomic>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include <cxxime/context_budget.h>
#include <cxxime/machine_translation.h>

#include "models_services.h"
#include "models_util.h"
#include "web_api.h"
#include "web_api_pages.h"

namespace cxxime {
namespace settings {

namespace models_page {
namespace {
ModelsServices g_defaults;
ModelsServices* g_current = nullptr;
}  // namespace
ModelsServices& services() { return g_current ? *g_current : g_defaults; }
void set_services(ModelsServices* services) { g_current = services; }
}  // namespace models_page

namespace {

using namespace models_page;
using Reply = WebBridge::Reply;
using json = nlohmann::json;

constexpr char kBuiltinId[] = "@builtin";  // the built-in model's line in the list (never a plugin id)
constexpr std::size_t kMostShown = 2001;   // plugin::kMostShownUnits + 1 (the service refuses longer ones)
constexpr char kOfflinePackagesUrl[] = "https://www.modelscope.cn/models/dd1000001000/zhiyi_packages/files";

struct RowDef {
    const char* name;      // the page's name of the row
    const char* path;      // its config.set path
    const char* label;     // ui key
    const char* hint;
    const char* fallback;  // what the scenario shows when its plugin cannot answer
    std::string Config::PluginsConfig::*member;
    bool (PluginInfo::*capability);
};

// The word rows' config paths (plugins.rank ...: not text keys, so not written as one quoted string).
#define kPluginsPrefix "plugins."
const RowDef kRows[models::kScenarioRows] = {
    {"rank", kPluginsPrefix "rank", "models.rank", "models.rank_hint", "models.fallback_rank", &Config::PluginsConfig::rank,
     &PluginInfo::rank},
    {"compose", kPluginsPrefix "compose", "models.compose", "models.compose_hint", "models.fallback_compose",
     &Config::PluginsConfig::compose, &PluginInfo::compose},
    {"next", kPluginsPrefix "next", "models.next", "models.next_hint", "models.fallback_next", &Config::PluginsConfig::next,
     &PluginInfo::next},
    {"translate", "models.translate", "models.translate", "models.translate_choice_hint", "models.fallback_translate",
     &Config::PluginsConfig::translate, &PluginInfo::translate},
    {"voice", "models.voice", "models.voice", "models.voice_choice_hint", "models.fallback_voice",
     &Config::PluginsConfig::voice, &PluginInfo::voice},
};
#undef kPluginsPrefix

struct ContextDef {
    const char* path;
    int Config::ContextConfig::*member;
    ContextRole role;
};
const ContextDef kContexts[4] = {
    {"context.rank", &Config::ContextConfig::rank, ContextRole::kRank},
    {"context.compose", &Config::ContextConfig::compose, ContextRole::kCompose},
    {"context.next", &Config::ContextConfig::next, ContextRole::kNext},
    {"context.translate", &Config::ContextConfig::translate, ContextRole::kTranslate},
};

const char* const kLanguages[] = {"auto", "zh", "en", "yue"};

bool two_part(int row) { return row == models::kTranslateRow || row == models::kVoiceRow; }

// Issue #95: the General page's switch of a word row (rank, compose, next), which holds the built-in model and
// the row's plugin alike. The translation and voice rows have their own (models::feature_on).
bool word_row_on(const Config& config, int row) {
    if (row == 0) return config.laya.rank;
    if (row == 1) return config.laya.compose;
    return config.laya.next_words;
}
// A row is switched off: a word row by its General page switch, translation / voice by theirs.
bool row_off(const Config& config, int row) {
    return two_part(row) ? !models::feature_on(config, row == models::kTranslateRow ? models::Feature::kTranslate
                                                                                    : models::Feature::kVoice)
                         : !word_row_on(config, row);
}

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

// "{0}", "{1}" ... in order (the first of each).
std::string fill(std::string text, std::initializer_list<std::string> values) {
    int i = 0;
    for (const std::string& value : values) {
        const std::string mark = "{" + std::to_string(i++) + "}";
        const std::size_t at = text.find(mark);
        if (at != std::string::npos) text.replace(at, mark.size(), value);
    }
    return text;
}

// Named marks ("{name}"), in one pass: a value is never searched again.
std::string named(const std::string& text, std::initializer_list<std::pair<const char*, std::string>> values) {
    std::wstring out = widen(text);
    std::vector<std::pair<std::wstring, std::wstring>> wide;
    for (const auto& value : values) wide.emplace_back(widen(value.first), widen(value.second));
    std::wstring result;
    for (std::size_t i = 0; i < out.size();) {
        bool replaced = false;
        for (const auto& entry : wide) {
            if (out.compare(i, entry.first.size(), entry.first) != 0) continue;
            result += entry.second;
            i += entry.first.size();
            replaced = true;
            break;
        }
        if (!replaced) result += out[i++];
    }
    return narrow(result);
}

// A manifest's own words on one line: no control characters or direction overrides, not endless.
std::string one_line(const std::string& text, std::size_t most) {
    std::wstring wide = widen(text);
    for (wchar_t& ch : wide) {
        if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F) || (ch >= 0x2028 && ch <= 0x202E) || (ch >= 0x2066 && ch <= 0x2069)) {
            ch = L' ';
        }
    }
    if (wide.size() > most) wide = wide.substr(0, most) + L"\x2026";
    return narrow(wide);
}

// "知意翻译模型 V5（本机，约 360 MB）" -> "知意翻译模型 V5" (the panel's title).
std::string short_name(const std::string& text) {
    std::size_t at = text.find("\xEF\xBC\x88");  // （
    const std::size_t ascii = text.find(" (");
    if (ascii != std::string::npos && (at == std::string::npos || ascii < at)) at = ascii;
    return at == std::string::npos ? text : text.substr(0, at);
}

std::string status_text_key(Status status, bool imported, bool voice) {
    switch (status) {
    case Status::kCancelled: return imported ? "offline.cancelled" : "learning.cancelled";
    case Status::kDisk: return voice ? "voice.failed_disk" : "learning.failed_disk";
    case Status::kInvalid: return imported ? "offline.invalid_file" : "learning.failed_invalid";
    default: return "learning.failed_network";
    }
}

enum class Busy { kNone, kChecking, kDownloading, kTesting };

const char* busy_name(Busy busy) {
    switch (busy) {
    case Busy::kChecking: return "checking";
    case Busy::kDownloading: return "downloading";
    case Busy::kTesting: return "testing";
    case Busy::kNone: break;
    }
    return "none";
}

// One built-in model's work (the translator, or the voice model of the panel).
struct ModelWork {
    Busy busy = Busy::kNone;
    std::string job;  // downloading: the job id
    bool importing = false;
    bool qwen = false;  // voice: the model being downloaded or timed
    std::shared_ptr<std::atomic<bool>> cancel;
    std::uint64_t done_mb = 0;
    std::uint64_t total_mb = 0;
    std::string note;  // the last result ("" none)
};

class ModelsPage : public std::enable_shared_from_this<ModelsPage> {
public:
    explicit ModelsPage(WebApi& api) : api_(api) {}

    void install();

private:
    // ------------------------------------------------------------ basics
    ModelsServices& sv() { return services(); }
    std::string tr(const char* key) { return api_.host().text(key); }
    Config& draft() { return api_.draft().draft(); }
    Config& loaded() { return api_.draft().loaded(); }
    void emit_change() { api_.bridge().emit("config.changed", api_.view()); }
    // Back to the window thread; dropped once the handlers (and with them the window and its WebApi) are
    // gone: a worker still running then (a download, a device test) must not reach the WebApi.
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
        sv().run_worker([self, work = std::move(work), done = std::move(done)]() mutable {
            auto result = work();
            self->post([self, done = std::move(done), result = std::move(result)]() mutable { done(std::move(result)); });
        });
    }

    const PluginInfo* find_plugin(const std::string& id) const {
        for (const PluginInfo& plugin : plugins_) {
            if (plugin.id == id) return &plugin;
        }
        return nullptr;
    }

    std::string plugin_label(const std::string& id) const {
        const PluginInfo* plugin = find_plugin(id);
        if (!plugin || !plugin->valid) return id;
        const std::string name = one_line(plugin->name, 40);
        return plugin->name == id || name.empty() ? id : name + " (" + id + ")";
    }

    // ------------------------------------------------------------ rows
    static models::Feature feature_of(int row) {
        return row == models::kTranslateRow ? models::Feature::kTranslate : models::Feature::kVoice;
    }
    // The choice (the translation and voice rows: the plugin or the built-in model, the switch aside).
    std::string row_value(const Config& config, int row) const {
        if (two_part(row)) return models::choice_value(config, feature_of(row));
        return models::shown_plugins(config.plugins).*(kRows[row].member);
    }
    std::string row_plugin(const Config& config, int row) const {
        const std::string value = row_value(config, row);
        return two_part(row) ? models::row_plugin(value) : value;
    }
    // The plugin that serves the row now: none while the row is switched off (row_off).
    std::string serving_plugin(const Config& config, int row) const {
        if (row_off(config, row)) return std::string();
        return row_plugin(config, row);
    }
    // A plugin the row can use: valid, offering the row's capability, a voice mode this host runs.
    bool plugin_offers(int row, const std::string& id) const {
        const PluginInfo* plugin = find_plugin(id);
        return plugin && plugin->valid && plugin->*(kRows[row].capability) && (row != models::kVoiceRow || plugin->voice_runs);
    }
    // 3.1: a usable choice: a downloaded built-in model, or a plugin the row can use.
    bool value_usable(int row, const std::string& value) const {
        if (!two_part(row)) return value.empty() || plugin_offers(row, value);
        if (models::is_builtin_row_value(value)) return builtin_installed(value);
        return plugin_offers(row, value);
    }
    bool choice_usable(const Config& config, int row) const { return value_usable(row, row_value(config, row)); }
    Config::PluginsConfig chosen_plugins(const Config& config) const {
        Config::PluginsConfig plugins;
        for (int i = 0; i < models::kScenarioRows; ++i) plugins.*(kRows[i].member) = row_plugin(config, i);
        return plugins;
    }

    bool builtin_installed(const std::string& value) const {
        if (value == models::kRowTranslator) return mt_installed_.present;
        if (value == models::kRowSenseVoice) return voice_installed_[0].present;
        if (value == models::kRowQwen) return voice_installed_[1].present;
        return false;
    }

    // The voice panel's built-in model: the row's, else the one chosen last.
    bool voice_qwen(const Config& config) const {
        const std::string row = row_value(config, models::kVoiceRow);
        if (row == models::kRowQwen) return true;
        if (row == models::kRowSenseVoice) return false;
        return voice::parse_voice_model(config.voice_model) == voice::VoiceModel::kQwen;
    }

    std::vector<std::pair<std::string, std::string>> translator_devices() {
        std::vector<std::pair<std::string, std::string>> items;
        if (mt_installed_.present) {
            for (std::size_t i = 0; i < mt_gpus_.size(); ++i) {
                const std::string& name = mt_gpus_[i].name;
                items.emplace_back(mt_gpus_[i].key, mt_gpus_.size() > 1
                                                        ? fill(tr("general.device_gpu_n"), {name, std::to_string(i + 1)})
                                                        : fill(tr("general.device_gpu"), {name}));
            }
        }
        items.emplace_back(mt::kCpuDevice, cpu_label());
        return items;
    }

    std::string cpu_label() {
        const std::string name = cpu_.name.empty() ? "?" : cpu_.name;
        return cpu_.packages > 1 ? fill(tr("general.device_cpus"), {name, std::to_string(cpu_.packages)})
                                 : fill(tr("general.device_cpu"), {name});
    }

    // The cards voice input is offered on: those not recorded as failing with this driver and model.
    std::vector<GpuAdapter> voice_cards() const {
        std::vector<GpuAdapter> cards;
        for (const GpuAdapter& adapter : voice_gpus_) {
            const json* test = find_voice_test(adapter);
            if (!test || test->value("gpu_ms", -1.0) > 0) cards.push_back(adapter);
        }
        return cards;
    }
    const json* find_voice_test(const GpuAdapter& adapter) const {
        if (!voice_tests_.is_object() || !voice_tests_.contains("tests") || !voice_tests_["tests"].is_array()) {
            return nullptr;
        }
        for (const json& test : voice_tests_["tests"]) {
            if (test.is_object() && test.value("key", "") == adapter.key &&
                test.value("driver", std::uint64_t{0}) == adapter.driver_version &&
                test.value("model", "") == voice_model_id_) {
                return &test;
            }
        }
        return nullptr;
    }
    std::vector<std::pair<std::string, std::string>> voice_devices() {
        std::vector<std::pair<std::string, std::string>> items = {{"", cpu_label()}};
        const std::vector<GpuAdapter> cards = voice_cards();
        for (std::size_t i = 0; i < cards.size(); ++i) {
            items.emplace_back(cards[i].key, cards.size() > 1 ? fill(tr("general.device_gpu_n"), {cards[i].name, std::to_string(i + 1)})
                                                              : fill(tr("general.device_gpu"), {cards[i].name}));
        }
        return items;
    }

    template <typename Items>
    static bool listed(const Items& items, const std::string& key) {
        return std::any_of(items.begin(), items.end(), [&](const auto& item) { return item.first == key; });
    }

    // R4: the built-in translator runs on a listed device; an empty or vanished one becomes the first offered
    // (written to the config, not only used for the test).
    void ensure_translator_device(Config& config) {
        const auto devices = translator_devices();
        if (!listed(devices, config.mt_device)) config.mt_device = devices.front().first;
    }

    // Writes row `row`'s choice into `config` (what Apply saves). The rows that show "built-in" while
    // plugins.enable is off (an old file that kept the ids) are written as shown, so a choice never wakes
    // up a plugin the page did not show. The translation and voice rows change only the choice (R7); true when
    // the built-in translator now runs (translation on): the caller times it on its device.
    bool write_row(Config& config, int row, const std::string& value) {
        if (two_part(row)) {
            const bool test = models::write_choice(&config, feature_of(row), value, translator_devices().front().first);
            if (test) ensure_translator_device(config);
            return test;
        }
        const Config::PluginsConfig shown = models::shown_plugins(config.plugins);
        for (int i = 0; i < models::kScenarioRows; ++i) config.plugins.*(kRows[i].member) = shown.*(kRows[i].member);
        config.plugins.*(kRows[row].member) = value;
        config.plugins.enable = models::derived_enable(config.plugins);
        return false;
    }

    // What the row says it uses: the built-in model's short name or the plugin's label.
    std::string choice_label(int row, const std::string& value) {
        if (!two_part(row)) return value.empty() ? tr("models.builtin") : plugin_label(value);
        if (value == models::kRowTranslator) return short_name(tr("models.row_translator"));
        if (value == models::kRowSenseVoice) return short_name(tr("models.row_sensevoice"));
        if (value == models::kRowQwen) return short_name(tr("models.row_qwen"));
        return plugin_label(value);
    }

    // What `row` lists: [{v, text, sub?, missing?, disabled?}].
    json row_items(const Config& config, int row) {
        json items = json::array();
        std::vector<std::string> values;
        const auto builtin = [&](const char* value, const char* name_key) {
            const bool qwen = std::string(value) == models::kRowQwen;
            const Installed& installed = std::string(value) == models::kRowTranslator ? mt_installed_
                                                                                     : voice_installed_[qwen ? 1 : 0];
            const int remote = std::string(value) == models::kRowTranslator ? 0 : qwen ? 2 : 1;
            const std::string version =
                installed.name.empty() ? std::to_string(installed.version) : installed.name;
            std::string state;
            if (!installed.present) {
                state = tr("models.row_missing");
            } else if (!remote_[remote].empty() && remote_[remote] != version) {
                state = fill(tr("models.row_update"), {version, remote_[remote]});
            } else {
                state = fill(tr("models.row_installed"), {version});
            }
            items.push_back({{"v", value}, {"text", tr(name_key)}, {"sub", state}, {"missing", !installed.present}});
            values.push_back(value);
        };
        // R1 (2026-12-10): only what can be used: the downloaded built-in models; no "not used".
        if (row == models::kTranslateRow) {
            if (mt_installed_.present) builtin(models::kRowTranslator, "models.row_translator");
        } else if (row == models::kVoiceRow) {
            if (voice_installed_[0].present) builtin(models::kRowSenseVoice, "models.row_sensevoice");
            if (voice_installed_[1].present) builtin(models::kRowQwen, "models.row_qwen");
        } else {
            items.push_back({{"v", ""}, {"text", tr("models.builtin")}});
            values.push_back("");
        }
        bool separated = false;
        for (const PluginInfo& plugin : plugins_) {
            if (!plugin.valid || !(plugin.*(kRows[row].capability))) continue;
            if (!separated && !items.empty()) items.push_back({{"sep", true}});
            separated = true;
            // Section 3: a voice plugin of a mode this host does not run is listed, not choosable.
            const bool runs = row != models::kVoiceRow || plugin.voice_runs;
            json item = {{"v", plugin.id}, {"text", plugin_label(plugin.id) + (runs ? "" : tr("models.needs_update"))}};
            if (!plugin.version.empty()) item["sub"] = one_line(plugin.version, 20);
            if (!runs) item["disabled"] = true;
            items.push_back(item);
            values.push_back(plugin.id);
        }
        // R2: a chosen plugin that is gone, broken or no longer offers it stays listed ("missing", with "fix"):
        // opening the page never changes the settings. A built-in model chosen but not downloaded is no
        // missing one: the list shows "not chosen" for it.
        const std::string current = row_value(config, row);
        if (std::find(values.begin(), values.end(), current) == values.end() ||
            (!current.empty() && !models::is_builtin_row_value(current) && !value_usable(row, current))) {
            if (two_part(row) && models::is_builtin_row_value(current)) {
                items.push_back({{"v", current}, {"text", tr("models.not_chosen")}, {"placeholder", true}, {"disabled", true}});
            } else if (std::find(values.begin(), values.end(), current) == values.end()) {
                items.push_back({{"v", current}, {"text", fill(tr("plugins.missing"), {one_line(current, 64)})}, {"gone", true}});
            }
        }
        return items;
    }

    // Whether `value` is one of row's items that can be chosen.
    bool choosable(const Config& config, int row, const std::string& value, bool* disabled = nullptr) {
        for (const json& item : row_items(config, row)) {
            if (item.contains("sep") || item.value("v", std::string("\x01")) != value) continue;
            const bool off = item.value("disabled", false);
            if (disabled) *disabled = off;
            return !off;
        }
        if (disabled) *disabled = false;
        return false;
    }

    // ------------------------------------------------------------ texts of the rows and the list
    std::string context_note(int index, int number, bool plugin) {
        const int builtin = approx_builtin_chars(kContexts[index].role);
        switch (models::context_note(plugin, number, builtin)) {
        case models::ContextNote::kBuiltinCap: return fill(tr("models.context_builtin_cap"), {std::to_string(builtin)});
        case models::ContextNote::kPlugin: return fill(tr("models.context_plugin"), {std::to_string(number)});
        case models::ContextNote::kPluginNone: return tr("models.context_plugin_none");
        case models::ContextNote::kNone: break;
        }
        return {};
    }

    std::string row_desc(const Config& config, int row) {
        std::string text = tr(kRows[row].hint);
        if (row >= 4) return text;
        const std::string note = context_note(row, config.context.*(kContexts[row].member), !row_plugin(config, row).empty());
        if (note.empty()) return text;
        if (!text.empty() && static_cast<unsigned char>(text.back()) < 0x80) text += ' ';
        return text + note;
    }

    std::string fallback_text(const Config& config) {
        std::string parts;
        for (int i = 0; i < models::kScenarioRows; ++i) {
            if (serving_plugin(config, i).empty()) continue;
            if (!parts.empty()) parts += tr("models.fallback_sep");
            parts += tr(kRows[i].fallback);
        }
        if (parts.empty()) return {};
        return tr("models.fallback_head") + parts + tr("models.fallback_end");
    }

    // The scenarios `id` is used for ("" = the built-in models); translation and voice chosen while switched
    // off say so ("Translation (off)").
    json used_for(const Config& config, const std::string& id) {
        json keys = json::array();
        for (int i = 0; i < models::kScenarioRows; ++i) {
            const std::string value = row_value(config, i);
            bool uses = false;
            if (two_part(i)) {
                uses = id.empty() ? (models::is_builtin_row_value(value) && builtin_installed(value))
                                  : models::row_plugin(value) == id;
            } else {
                uses = value == id;
            }
            if (!uses) continue;
            const bool off = row_off(config, i);
            keys.push_back(off ? fill(tr("models.used_off"), {tr(kRows[i].label)}) : tr(kRows[i].label));
        }
        return keys;
    }

    std::string status_line(const std::string& id, bool chosen) {
        const PluginInfo* plugin = find_plugin(id);
        PluginInfo missing;
        if (!plugin) {
            missing.id = id;
            missing.error = tr("models.folder_gone");
            plugin = &missing;
        }
        const auto found = status_.find(id);
        const json* entry = found != status_.end() && found->is_object() ? &*found : nullptr;
        const auto text = [&](const char* key) {
            return entry && entry->contains(key) && (*entry)[key].is_string() ? (*entry)[key].get<std::string>() : std::string();
        };
        const auto number = [&](const char* key) {
            return entry && entry->contains(key) && (*entry)[key].is_number() ? (*entry)[key].get<double>() : 0.0;
        };
        const auto flag = [&](const char* key) {
            return entry && entry->contains(key) && (*entry)[key].is_boolean() && (*entry)[key].get<bool>();
        };
        const auto consent = consents_.find(id);
        const bool checked = consent != consents_.end();
        const std::string name = text("state");
        std::string calls;
        if (number("calls") > 0) {
            calls = fill(tr("plugins.status_calls"),
                         {std::to_string(static_cast<long long>(number("calls") + 0.5)),
                          std::to_string(static_cast<long long>(number("p50_ms") + 0.5)),
                          std::to_string(static_cast<long long>(number("p95_ms") + 0.5))});
        }
        std::string state;
        std::string detail;
        switch (models::plugin_line_state(plugin->valid, checked, checked && consent->second, chosen,
                                          flag("consent_withdrawn"), name, flag("needs_voice_ack"))) {
        case models::PluginLineState::kInvalid:
            state = tr("plugins.state_invalid");
            detail = one_line(plugin->error, 120);
            break;
        case models::PluginLineState::kChecking: state = tr("plugins.state_checking"); break;
        case models::PluginLineState::kNotUsed: state = tr("models.state_not_used"); break;
        case models::PluginLineState::kNeedsConsent: state = tr("plugins.state_needs_consent"); break;
        case models::PluginLineState::kNeedsVoiceAck: state = tr("plugins.state_needs_voice_ack") + calls; break;
        case models::PluginLineState::kConsentWithdrawn: state = tr("plugins.state_consent_withdrawn") + calls; break;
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
        std::string line = fill(tr("plugins.status_line"), {id, state});
        if (!detail.empty()) line += " (" + detail + ")";
        return line;
    }

    // The built-in word model runs: one of the three General page switches is on for a row it serves (no plugin
    // chosen there; issue #95), as the engine's laya_needs.
    bool builtin_running(const Config& config) const {
        for (int i = 0; i < models::kTranslateRow; ++i) {
            if (row_plugin(config, i).empty() && word_row_on(config, i)) return true;
        }
        return false;
    }

    json status_lines(const Config& config) {
        json lines = json::array();
        const Config::PluginsConfig chosen = chosen_plugins(config);
        std::vector<std::string> ids = models::distinct_chosen(chosen);
        if (!selected_.empty() && selected_ != kBuiltinId && std::find(ids.begin(), ids.end(), selected_) == ids.end()) {
            ids.insert(ids.begin(), selected_);
        }
        const bool idle_builtin = !builtin_running(config);
        if (selected_ == kBuiltinId) {
            std::string text = tr("models.status_builtin");
            if (idle_builtin) text += " " + tr("models.builtin_not_running");
            lines.push_back(text);
        }
        for (const std::string& id : ids) lines.push_back(status_line(id, models::uses_plugin(chosen, id)));
        if (lines.empty()) {
            lines.push_back(idle_builtin ? tr("models.builtin_not_running") : tr("plugins.status_builtin"));
        } else {
            bool builtin_serves = false;
            for (int i = 0; i < models::kTranslateRow; ++i) builtin_serves = builtin_serves || row_plugin(config, i).empty();
            if (idle_builtin && builtin_serves && selected_ != kBuiltinId) lines.push_back(tr("models.builtin_not_running"));
            // A chosen plugin whose General page switch is off is not asked (issue #95).
            static const char* const kOff[] = {"plugins.rank_off", "plugins.compose_off", "plugins.next_words_off"};
            for (int i = 0; i < models::kTranslateRow; ++i) {
                if (!row_plugin(config, i).empty() && !word_row_on(config, i)) lines.push_back(tr(kOff[i]));
            }
        }
        return lines;
    }

    bool needs_voice_ack(const std::string& id) const {
        const auto entry = status_.find(id);
        return entry != status_.end() && entry->is_object() && entry->contains("needs_voice_ack") &&
               (*entry)["needs_voice_ack"].is_boolean() && (*entry)["needs_voice_ack"].get<bool>();
    }

    // ------------------------------------------------------------ the built-in models' panels
    json translator_view(const Config& config) {
        const bool have = mt_installed_.present;
        const std::string version = mt_installed_.name.empty() ? std::to_string(mt_installed_.version) : mt_installed_.name;
        json view = {{"name", short_name(tr("models.row_translator"))}, {"busy", busy_name(mt_.busy)}, {"job", mt_.job}};
        std::string state;
        std::string dot;
        json action = nullptr;
        const bool update = have && remote_known_[0] && remote_version_[0] > mt_installed_.version;
        switch (mt_.busy) {
        case Busy::kChecking: state = tr("learning.checking"); break;
        case Busy::kTesting: state = tr("learning.translator_testing"); break;
        case Busy::kDownloading:
            state = fill(tr(mt_.importing ? "learning.importing" : "learning.downloading"),
                         {std::to_string(mt_.done_mb), std::to_string(mt_.total_mb)});
            action = {{"act", "mt-cancel"}, {"text", tr("learning.cancel")}};
            view["progress"] = {{"done", mt_.done_mb}, {"total", mt_.total_mb}};
            break;
        case Busy::kNone:
            if (!have) {
                state = tr("learning.translator_missing");
                dot = "warn";
                action = {{"act", "mt-download"}, {"text", tr("learning.download")}, {"primary", true}};
            } else {
                dot = "ok";
                state = fill(tr("learning.translator_installed"), {version});
                if (update) {
                    state += " \xC2\xB7 " + fill(tr("learning.has_update"), {remote_[0]});
                    action = {{"act", "mt-download"}, {"text", fill(tr("learning.update_to"), {remote_[0]})}, {"primary", true}};
                } else {
                    if (remote_known_[0]) state += " \xC2\xB7 " + tr("learning.latest");
                    action = {{"act", "mt-check"}, {"text", tr("learning.check")}};
                }
            }
            if (!mt_.note.empty()) state += " \xC2\xB7 " + mt_.note;
            break;
        }
        // 2026-12-10: the card manages the download whatever serves translation; a chosen plugin only grays the
        // device (the Learning page says the built-in model does not run then).
        const std::string plugin = row_plugin(config, models::kTranslateRow);
        view["state"] = state;
        view["dot"] = dot;
        view["action"] = action;
        view["actionEnabled"] = mt_.busy != Busy::kTesting && mt_.busy != Busy::kChecking;
        view["remove"] = have && mt_.busy == Busy::kNone;
        view["removeEnabled"] = true;
        view["importEnabled"] = mt_.busy == Busy::kNone;
        view["provided"] = plugin.empty() ? std::string() : fill(tr("models.plugin_provides_translate"), {plugin_label(plugin)});
        view["hint"] = !mt_hint_.empty() ? mt_hint_ : tr("learning.translator_hint");
        view["hintWarn"] = mt_hint_warn_;
        view["note"] = mt_.note;
        return view;
    }

    // One built-in voice model's line on the Voice page (2.3): state, download / update / cancel / remove,
    // "use this" while it is downloaded and not the choice. One download at a time: the other line waits.
    json voice_model_view(const Config& config, bool qwen) {
        const Installed& installed = voice_installed_[qwen ? 1 : 0];
        const bool have = installed.present;
        const int remote = qwen ? 2 : 1;
        const bool mine = vo_.busy != Busy::kNone && vo_.qwen == qwen;
        const bool other = vo_.busy != Busy::kNone && vo_.qwen != qwen;
        const std::string value = qwen ? models::kRowQwen : models::kRowSenseVoice;
        json view = {{"qwen", qwen},
                     {"value", value},
                     {"name", short_name(tr(qwen ? "models.row_qwen" : "models.row_sensevoice"))},
                     {"recommended", !qwen},
                     {"busy", busy_name(mine ? vo_.busy : Busy::kNone)},
                     {"job", mine ? vo_.job : std::string()}};
        std::string state;
        std::string dot;
        json action = nullptr;
        const bool update = have && remote_known_[remote] && remote_version_[remote] > installed.version;
        switch (mine ? vo_.busy : Busy::kNone) {
        case Busy::kChecking: state = tr("learning.checking"); break;
        case Busy::kTesting: state = fill(tr("voice.model_installed"), {std::to_string(installed.version)}); break;
        case Busy::kDownloading:
            state = fill(tr(vo_.importing ? "learning.importing" : "learning.downloading"),
                         {std::to_string(vo_.done_mb), std::to_string(vo_.total_mb)});
            action = {{"act", "voice-cancel"}, {"text", tr("learning.cancel")}};
            view["progress"] = {{"done", vo_.done_mb}, {"total", vo_.total_mb}};
            break;
        case Busy::kNone:
            if (!have) {
                state = tr(qwen ? "voice.missing_qwen" : "voice.missing");
                dot = "warn";
                action = {{"act", "voice-download"}, {"text", tr("learning.download")}, {"primary", true}};
            } else {
                dot = "ok";
                state = fill(tr("voice.model_installed"), {std::to_string(installed.version)});
                if (update) {
                    state += " \xC2\xB7 " + fill(tr("learning.has_update"), {std::to_string(remote_version_[remote])});
                    action = {{"act", "voice-download"},
                              {"text", fill(tr("learning.update_to"), {std::to_string(remote_version_[remote])})},
                              {"primary", true}};
                } else {
                    if (remote_known_[remote]) state += " \xC2\xB7 " + tr("learning.latest");
                    action = {{"act", "voice-check"}, {"text", tr("learning.check")}};
                }
            }
            if (!vo_.note.empty() && vo_.qwen == qwen) state += " \xC2\xB7 " + vo_.note;
            break;
        }
        const bool in_use = row_value(config, models::kVoiceRow) == value;
        view["state"] = state;
        view["dot"] = dot;
        view["action"] = action;
        view["actionEnabled"] = !other && (!mine || vo_.busy == Busy::kDownloading);
        view["remove"] = have && !mine;
        view["removeEnabled"] = !other;
        view["otherBusy"] = other;
        view["inUse"] = in_use && have;  // the choice, once it is downloaded
        view["canUse"] = have && !in_use && vo_.busy == Busy::kNone && !choosing_;
        view["hint"] = tr(qwen ? "voice.model_hint_qwen" : "voice.model_hint");
        return view;
    }

    // The Voice page's shared part: what recognizes, the device hint, the key.
    json voice_view(const Config& config) {
        const bool qwen = voice_qwen(config);
        json view = {{"qwen", qwen}, {"busy", busy_name(vo_.busy)}, {"job", vo_.job}, {"jobQwen", vo_.qwen}};
        // F3 11.2: a voice plugin recognizes instead: the device is grayed and the page says who (and its limit).
        const std::string plugin = row_plugin(config, models::kVoiceRow);
        std::string provided;
        if (!plugin.empty()) {
            const PluginInfo* info = find_plugin(plugin);
            const bool stream = info && info->valid && info->voice_stream;
            provided = fill(tr("models.plugin_provides_voice"),
                            {plugin_label(plugin), tr(stream ? "models.voice_mode_stream" : "models.voice_mode_final")});
            if (info && info->valid && info->voice && info->voice_max_seconds < config.voice_max_seconds) {
                provided += " " + fill(tr("models.voice_plugin_max"), {std::to_string(info->voice_max_seconds)});
            }
        }
        view["provided"] = provided;
        view["plugin"] = !plugin.empty();
        view["importEnabled"] = vo_.busy == Busy::kNone;
        // The device hint: a card's recorded times, the CPU's, a test running, or what choosing one does.
        std::string hint;
        bool warn = false;
        if (!plugin.empty()) {
            hint = tr("voice.device_plugin");
        } else if (qwen) {
            hint = tr("voice.device_hint_qwen");
        } else if (vo_.busy == Busy::kTesting) {
            hint = tr("voice.device_testing");
        } else if (!vo_hint_.empty()) {
            hint = vo_hint_;
            warn = vo_hint_warn_;
        } else {
            const auto cards = voice_cards();
            const auto chosen = std::find_if(cards.begin(), cards.end(),
                                             [&](const GpuAdapter& card) { return card.key == config.voice_device; });
            const json* test = chosen != cards.end() ? find_voice_test(*chosen) : nullptr;
            if (test) {
                const double gpu_ms = test->value("gpu_ms", 0.0), cpu_ms = test->value("cpu_ms", 0.0);
                warn = gpu_ms >= cpu_ms;
                hint = fill(tr(warn ? "voice.device_slower" : "voice.device_result"),
                            {std::to_string(static_cast<int>(gpu_ms + 0.5)), std::to_string(static_cast<int>(cpu_ms + 0.5))});
            } else if (chosen == cards.end() && vo_cpu_ms_ > 0) {
                hint = fill(tr("voice.device_cpu_result"), {"0", std::to_string(static_cast<int>(vo_cpu_ms_ + 0.5))});
            } else {
                hint = tr(cards.empty() ? "voice.device_hint_cpu" : "voice.device_hint");
            }
        }
        view["deviceHint"] = hint;
        view["deviceWarn"] = warn;
        const std::string key = sv().voice_key_text(config);
        view["key"] = key;
        view["keyNone"] = tr("voice.key_none");
        view["keyEmpty"] = key.empty();
        return view;
    }

    // ------------------------------------------------------------ the view
    void view_part(json& view) {
        const Config& config = draft();
        json rows = json::object();
        json using_now = json::object();
        for (int i = 0; i < models::kScenarioRows; ++i) {
            const std::string value = row_value(config, i);
            json items = row_items(config, i);
            int usable = 0;
            for (const json& item : items) {
                if (!item.contains("sep") && !item.value("disabled", false) && !item.value("gone", false)) ++usable;
            }
            json row = {{"value", value},
                        {"items", items},
                        {"desc", row_desc(config, i)},
                        {"plugin", !row_plugin(config, i).empty()},
                        {"text", choice_label(i, value)},
                        {"usable", value_usable(i, value)},
                        {"usableCount", usable}};
            if (two_part(i)) {
                const bool builtin = models::is_builtin_row_value(value);
                row["on"] = models::feature_on(config, feature_of(i));
                row["gone"] = !builtin && !value_usable(i, value);         // R2: "missing" + "fix"
                row["notChosen"] = builtin && !builtin_installed(value);  // the built-in model is not downloaded
            }
            rows[kRows[i].name] = std::move(row);
            using_now[kRows[i].name] = choice_label(i, value);
        }
        json installed = json::array();
        installed.push_back({{"id", kBuiltinId},
                             {"name", tr("models.builtin")},
                             {"builtin", true},
                             {"valid", true},
                             {"caps", {tr("models.rank"), tr("models.compose"), tr("models.next"), tr("models.translate"), tr("models.voice")}},
                             {"used", used_for(config, std::string())},
                             {"usedNone", builtin_running(config) ? "" : tr("models.used_not_running")}});
        for (const PluginInfo& plugin : plugins_) {
            json caps = json::array();
            if (plugin.valid) {
                for (const RowDef& row : kRows) {
                    if (plugin.*(row.capability)) caps.push_back(tr(row.label));
                }
            }
            const auto host = status_.find(plugin.id);
            std::string state;
            if (host != status_.end() && host->is_object()) state = host->value("state", std::string());
            // The delete question names the data folder that goes too (only the selected one is looked at).
            const std::string data = plugin.id == selected_ && sv().data_folder_exists(plugin.id) ? sv().data_folder(plugin.id) : "";
            installed.push_back({{"id", plugin.id},
                                 {"dataFolder", data},
                                 {"name", plugin_label(plugin.id)},
                                 {"version", one_line(plugin.version, 20)},
                                 {"valid", plugin.valid},
                                 {"invalid", plugin.valid ? std::string() : tr("plugins.state_invalid")},
                                 {"caps", caps},
                                 {"used", used_for(config, plugin.id)},
                                 {"state", state}});
        }
        const bool plugin_selected = !selected_.empty() && selected_ != kBuiltinId && find_plugin(selected_);
        json part = {
            {"rows", rows},
            {"restart", models::context_needs_restart(loaded(), config)},
            {"fallback", fallback_text(config)},
            {"translator", translator_view(config)},
            {"voice", voice_view(config)},
            {"voiceModels", json::array({voice_model_view(config, false), voice_model_view(config, true)})},
            {"using", using_now},
            {"installed", installed},
            {"selected", selected_},
            {"canDelete", plugin_selected && import_job_.empty() && !working_},
            {"canData", plugin_selected},
            {"confirmVoice", plugin_selected && needs_voice_ack(selected_)},
            {"status", status_lines(config)},
            {"note", note_},
            {"noteError", note_error_},
            {"importing", import_job_.empty() ? json(nullptr) : json{{"job", import_job_}, {"mb", import_mb_}}},
            {"collision", collision_ ? collision_view_ : json(nullptr)},
            {"working", working_},
            {"choosing", choosing_},
            {"offlineUrl", kOfflinePackagesUrl},
        };
        view["models"] = std::move(part);
        json devices = json::array();
        for (const auto& item : translator_devices()) devices.push_back({{"v", item.first}, {"text", item.second}});
        view["options"]["learning.translator_device"] = devices;
        json cards = json::array();
        for (const auto& item : voice_devices()) cards.push_back({{"v", item.first}, {"text", item.second}});
        view["options"]["voice.device"] = cards;
    }

    // ------------------------------------------------------------ refresh
    void refresh() {
        plugins_ = sv().plugins();
        status_ = sv().plugin_status();
        consents_.clear();
        ++consent_serial_;
        mt_installed_ = sv().translator();
        voice_installed_[0] = sv().voice_model(false);
        voice_installed_[1] = sv().voice_model(true);
        voice_tests_ = sv().voice_tests();
        voice_model_id_ = sv().voice_model_id();
        if (!devices_ready_) {
            // Asked once (Vulkan / DXGI, about 0.15 s), as the Win32 page caches them.
            const Config& config = draft();
            cpu_ = sv().cpu();
            mt_gpus_ = sv().translator_gpus(static_cast<std::uint64_t>(config.mt_min_gpu_memory_mb));
            voice_gpus_ = sv().voice_gpus(static_cast<std::uint64_t>(config.voice_min_gpu_memory_mb));
            devices_ready_ = true;
        }
        if (selected_ != kBuiltinId && !selected_.empty() && !find_plugin(selected_)) selected_.clear();
        check_consents();
    }

    // The consents of the plugins the status shows, read on a worker (N3: every file of the package).
    void check_consents() {
        if (consent_running_) return;
        std::vector<std::string> ids = models::distinct_chosen(chosen_plugins(draft()));
        if (!selected_.empty() && selected_ != kBuiltinId) ids.push_back(selected_);
        std::vector<std::string> todo;
        for (const std::string& id : ids) {
            const PluginInfo* plugin = find_plugin(id);
            if (plugin && plugin->valid && !consents_.count(id) &&
                std::find(todo.begin(), todo.end(), id) == todo.end()) {
                todo.push_back(id);
            }
        }
        if (todo.empty()) return;
        consent_running_ = true;
        const unsigned serial = consent_serial_;
        off_thread(
            [this, todo] {
                std::vector<std::pair<std::string, bool>> granted;
                for (const std::string& id : todo) granted.emplace_back(id, sv().consent_covers(id));
                return granted;
            },
            [this, serial](std::vector<std::pair<std::string, bool>> granted) {
                consent_running_ = false;
                if (serial == consent_serial_) {
                    for (const auto& [id, yes] : granted) consents_[id] = yes;
                }
                check_consents();  // plugins chosen meanwhile
                emit_change();
            });
    }

    // ------------------------------------------------------------ consent (native dialogs)
    struct Confirmed {
        bool ok = false;       // may run: on record, or confirmed now
        bool granted = false;  // confirmed now (the server must read the consents again)
        std::string record;
        std::string error;     // shown in the page ("" none)
    };

    // models::confirm_package in three steps: the package and plugin.json on a worker, the native dialog on
    // the window thread, the package again and the record on a worker.
    void confirm_plugin(const std::string& id, std::function<void(Confirmed)> done) {
        off_thread([this, id] { return sv().check_consent(id); },
                   [this, id, done = std::move(done)](ConsentCheck check) mutable {
                       Confirmed result;
                       if (check.step == ConsentCheck::Step::kOnRecord) {
                           consents_[id] = true;
                           result.ok = true;
                           result.record = check.record;
                           return done(result);
                       }
                       if (check.step == ConsentCheck::Step::kUnusable) {
                           if (check.unreadable) consents_[id] = false;
                           const std::string why = check.too_long ? tr("models.consent_too_long")
                                                   : check.unreadable ? tr("models.package_unreadable") + ": " + check.error
                                                                      : check.error;
                           result.error = fill(tr("plugins.unusable"), {one_line(id, 64), one_line(why, 400)});
                           return done(result);
                       }
                       consents_[id] = false;
                       std::string environment;
                       for (const auto& entry : check.env) {
                           environment += "\n    " + one_line(entry.first, kMostShown) + "=" +
                                          one_line(entry.second, kMostShown);
                       }
                       if (!environment.empty()) environment = "\n" + tr("plugins.consent_env") + environment;
                       std::string receives;
                       for (const char* part : models::consent_parts(check.declares)) {
                           if (!receives.empty()) receives += "\n";
                           receives += tr(part);
                       }
                       const std::string message = named(tr("models.consent"),
                                                         {{"{name}", plugin_label(id)},
                                                          {"{command}", one_line(check.command, kMostShown)},
                                                          {"{folder}", check.folder},
                                                          {"{env}", environment},
                                                          {"{files}", std::to_string(check.files)},
                                                          {"{size}", narrow(models::size_text(check.bytes))},
                                                          {"{receives}", receives}});
                       if (!sv().ask_native(api_.host().native_window(), message, tr("plugins.consent_title"))) {
                           return done(result);  // declined
                       }
                       off_thread([this, id, check] { return sv().save_consent(id, check); },
                                  [this, id, done = std::move(done)](ConsentSave saved) mutable {
                                      Confirmed result;
                                      if (saved.step == ConsentSave::Step::kChanged) {
                                          result.error = tr("models.package_changed");
                                      } else if (saved.step == ConsentSave::Step::kNotSaved) {
                                          result.error = tr("plugins.consent_failed");
                                      } else {
                                          consents_[id] = true;
                                          result.ok = true;
                                          result.granted = true;
                                          result.record = saved.record;
                                      }
                                      done(result);
                                  });
                   });
    }

    // F3 10.2 rule 3: the second confirmation for voice, while `id` is `voice_choice` and the one on record
    // is not for `record`. On the window thread (a posted task: never inside a WebView2 event).
    models::VoiceAck confirm_voice(const std::string& voice_choice, const std::string& id, const std::string& record,
                                   std::string* error) {
        if (!models::voice_ack_needed(voice_choice, id, true, sv().voice_acked(id), record)) {
            return models::VoiceAck::kNotNeeded;
        }
        const PluginInfo* plugin = find_plugin(id);
        const bool stream = plugin && plugin->valid && plugin->voice_stream;
        const std::string message =
            named(tr("models.voice_ack"), {{"{name}", plugin_label(id)},
                                          {"{mode}", tr(stream ? "models.voice_mode_stream" : "models.voice_mode_final")}});
        if (!sv().ask_native(api_.host().native_window(), message, tr("models.voice_ack_title"))) {
            return models::VoiceAck::kDeclined;
        }
        if (!sv().grant_voice_ack(id, record)) {
            if (error) *error = tr("models.voice_ack_failed");
            return models::VoiceAck::kDeclined;
        }
        return models::VoiceAck::kGranted;
    }

    // The server restarts the plugins and reads manifests and consents again ("reload").
    void restart_plugins(std::function<void(bool)> done) {
        Config disk;
        if (!api_.host().read_config(disk)) disk = loaded();
        const std::string patch =
            "{\"plugins\":{\"generation\":" + std::to_string(models::next_generation(disk.plugins.generation)) + "}}";
        off_thread([this, patch] { return sv().patch_server(patch); }, std::move(done));
    }

    // ------------------------------------------------------------ handlers: rows
    void choose(const json& args, const Reply& reply) {
        if (api_.saving() || choosing_) return reply.fail("busy");
        const int row = row_index(args);
        if (row < 0 || !args.contains("value") || !args["value"].is_string()) return reply.fail("bad_request");
        const std::string value = args["value"].get<std::string>();
        Config& config = draft();
        if (value == row_value(config, row)) return reply.ok({{"view", api_.view()}});
        bool disabled = false;
        if (!choosable(config, row, value, &disabled)) {
            if (disabled) {
                return reply.ok({{"view", api_.view()},
                                 {"error", fill(tr("models.needs_update_note"), {plugin_label(value)})}});
            }
            return reply.fail("bad_value", tr("web.invalid_value"));
        }
        const std::string plugin = two_part(row) ? models::row_plugin(value) : value;
        if (plugin.empty()) {  // the built-in models need no consent
            const general::SetError error = set_row(config, row, value);
            if (error != general::SetError::kNone) return reply.fail(general::error_code(error), tr("web.invalid_value"));
            return reply.ok({{"view", api_.view()}});
        }
        // The consent belongs to the plugin, not to the scenario; then the voice confirmation.
        choosing_ = true;
        emit_change();
        confirm_plugin(plugin, [this, row, value, plugin, reply](Confirmed confirmed) {
            models::VoiceAck voice = models::VoiceAck::kNotNeeded;
            std::string error = confirmed.error;
            if (confirmed.ok) {
                voice = confirm_voice(row == models::kVoiceRow ? value : row_value(draft(), models::kVoiceRow), plugin,
                                      confirmed.record, &error);
                if (voice == models::VoiceAck::kGranted) confirmed.granted = true;
            }
            const bool declined = models::restore_after_consent(confirmed.ok, voice, row == models::kVoiceRow);
            if (!declined) write_row(draft(), row, value);  // a plugin: the translator never starts for it
            const auto finish = [this, reply, declined, error](bool reloaded) {
                choosing_ = false;
                check_consents();
                json result = {{"view", api_.view()}, {"declined", declined}};
                std::string text = error;
                if (!reloaded) text += (text.empty() ? "" : "\n") + tr("plugins.reload_failed");
                if (!text.empty()) result["error"] = text;
                reply.ok(result);
                emit_change();
            };
            if (confirmed.granted) {
                restart_plugins(finish);
            } else {
                finish(true);
            }
        });
    }

    int row_index(const json& args) const {
        if (!args.contains("row") || !args["row"].is_string()) return -1;
        const std::string name = args["row"].get<std::string>();
        for (int i = 0; i < models::kScenarioRows; ++i) {
            if (name == kRows[i].name) return i;
        }
        return -1;
    }

    // A built-in choice of a row (config.set and models.choose): "" for the word rows, a downloaded built-in
    // model for the translation and voice rows (no "not used": the switches are on the Learning and Voice pages).
    // Plugins go through models.choose.
    general::SetError set_row(Config& config, int row, const std::string& value) {
        if (choosing_) return general::SetError::kDisabled;
        const bool allowed = two_part(row) ? (models::is_builtin_row_value(value) && value != models::kRowOff &&
                                              builtin_installed(value) && choosable(config, row, value))
                                           : value.empty();
        if (!allowed) return general::SetError::kBadValue;
        // Chosen while translation is on: the translator must run on its device (as the old box did).
        if (write_row(config, row, value)) {
            auto self = shared_from_this();
            post([self] { self->start_translator_test(); });
        }
        return general::SetError::kNone;
    }

    // ------------------------------------------------------------ R6 / R8: a choice that cannot serve any more
    // The keys of `feature` a merge patch writes (and nothing else: the user's other unsaved edits stay).
    static json feature_patch(const Config& config, models::Feature feature) {
        if (feature == models::Feature::kTranslate) {
            return {{"learning", {{"translator", config.mt_enable}, {"translator_device", config.mt_device}}},
                    {"plugins", {{"translate", config.plugins.translate},
                                 {"translate_paused", config.plugins.translate_paused},
                                 {"enable", config.plugins.enable}}}};
        }
        return {{"voice", {{"enable", config.voice_enable}, {"model", config.voice_model}}},
                {"plugins", {{"voice", config.plugins.voice},
                             {"voice_paused", config.plugins.voice_paused},
                             {"enable", config.plugins.enable}}}};
    }

    // R6 for the row whose choice `gone` cannot serve (a deleted built-in model, a plugin that is gone): every
    // copy that chose it (the draft, the loaded copy, the file) falls back to another downloaded built-in model
    // or turns the feature off (models::fallback_choice), the file at once through a patch of the feature's own
    // keys (R8: the draft and the loaded copy both, so a later Apply does not write the old choice back). The
    // note for the page ("" when nothing changed: e.g. the translator deleted while translation was off).
    std::string fall_back(int row, const std::string& gone) {
        const models::Feature feature = feature_of(row);
        const auto installed = [this, &gone](const std::string& value) { return value != gone && builtin_installed(value); };
        std::string switched;
        bool changed = false;
        const auto apply = [&](Config* copy) {
            if (row_value(*copy, row) != gone) return false;
            const json before = feature_patch(*copy, feature);
            switched = models::fallback_choice(copy, feature, installed);
            // A translation plugin that was on hands over to the built-in translator: it needs a device (R4).
            if (switched == models::kRowTranslator && copy->mt_enable) ensure_translator_device(*copy);
            const bool differs = feature_patch(*copy, feature) != before;
            changed = changed || differs;
            return differs;
        };
        apply(&draft());
        apply(&loaded());
        Config disk;
        if (api_.host().read_config(disk) && apply(&disk)) {
            const std::string patch = feature_patch(disk, feature).dump();
            off_thread([this, patch] { return sv().patch_server(patch); }, [](bool) {});
        }
        if (!changed) return std::string();
        if (switched == models::kRowTranslator && models::feature_on(draft(), feature)) {
            auto self = shared_from_this();
            post([self] { self->start_translator_test(); });
        }
        if (!switched.empty()) {
            std::string note = fill(tr("models.switched_to"), {choice_label(row, switched)});
            if (switched == models::kRowSenseVoice) note += tr("models.switched_no_live");
            return note;
        }
        return tr(feature == models::Feature::kTranslate ? "models.fallback_off_translate" : "models.fallback_off_voice");
    }

    // "Fix" next to a chosen plugin that is gone (R2, R6).
    void fix(const json& args, const Reply& reply) {
        if (api_.saving() || choosing_ || working_) return reply.fail("busy");
        const int row = row_index(args);
        if (row < 0 || !two_part(row)) return reply.fail("bad_request");
        const std::string value = row_value(draft(), row);
        if (models::is_builtin_row_value(value) || value_usable(row, value)) return reply.ok({{"view", api_.view()}});
        const std::string note = fall_back(row, value);
        json result = {{"view", api_.view()}};
        if (!note.empty()) result["note"] = note;
        reply.ok(result);
        emit_change();
    }

    void select(const json& args, const Reply& reply) {
        if (!args.contains("id") || !args["id"].is_string()) return reply.fail("bad_request");
        const std::string id = args["id"].get<std::string>();
        if (!id.empty() && id != kBuiltinId && !find_plugin(id)) return reply.fail("bad_value");
        selected_ = id;
        check_consents();
        reply.ok({{"view", api_.view()}});
    }

    // ------------------------------------------------------------ handlers: plugins
    void reload(const Reply& reply) {
        if (api_.saving() || working_ || choosing_) return reply.fail("busy");
        working_ = true;
        refresh();
        // Ask about chosen plugins that are new or changed, once each; then the voice row's confirmation.
        auto ids = std::make_shared<std::vector<std::string>>(models::distinct_chosen(chosen_plugins(draft())));
        auto errors = std::make_shared<std::string>();
        confirm_each(ids, 0, errors, [this, reply, errors](bool) {
            // "Reload" always restarts the plugins (the files may have changed).
            restart_plugins([this, reply, errors](bool reloaded) {
                working_ = false;
                refresh();
                json result = {{"view", api_.view()}};
                std::string text = *errors;
                if (!reloaded) text += (text.empty() ? "" : "\n") + tr("plugins.reload_failed");
                if (!text.empty()) result["error"] = text;
                reply.ok(result);
                emit_change();
            });
        });
    }

    void confirm_each(std::shared_ptr<std::vector<std::string>> ids, std::size_t index,
                      std::shared_ptr<std::string> errors, std::function<void(bool)> done) {
        if (index >= ids->size()) return done(true);
        const std::string id = (*ids)[index];
        confirm_plugin(id, [this, ids, index, errors, done, id](Confirmed confirmed) {
            std::string error = confirmed.error;
            if (confirmed.ok) confirm_voice(row_value(draft(), models::kVoiceRow), id, confirmed.record, &error);
            if (!error.empty()) *errors += (errors->empty() ? "" : "\n") + error;
            confirm_each(ids, index + 1, errors, done);
        });
    }

    // F3 10.2 rule 3: "confirm voice" for the selected plugin the server reports as needing it.
    void voice_ack(const Reply& reply) {
        if (api_.saving() || working_ || choosing_) return reply.fail("busy");
        if (selected_.empty() || selected_ == kBuiltinId || !find_plugin(selected_)) return reply.fail("bad_value");
        const std::string id = selected_;
        working_ = true;
        confirm_plugin(id, [this, id, reply](Confirmed confirmed) {
            std::string error = confirmed.error;
            bool granted = confirmed.granted;
            if (confirmed.ok &&
                confirm_voice(row_value(draft(), models::kVoiceRow), id, confirmed.record, &error) == models::VoiceAck::kGranted) {
                granted = true;
            }
            const auto finish = [this, reply, error](bool reloaded) {
                working_ = false;
                status_ = sv().plugin_status();
                json result = {{"view", api_.view()}};
                std::string text = error;
                if (!reloaded) text += (text.empty() ? "" : "\n") + tr("plugins.reload_failed");
                if (!text.empty()) result["error"] = text;
                reply.ok(result);
            };
            if (granted) {
                restart_plugins(finish);
            } else {
                finish(true);
            }
        });
    }

    // Takes plugin `id` out of use (at once on the server when it is in use: it holds its folder), sends its
    // folder and then its data folder to the Recycle Bin and forgets the consent. A folder that stays puts
    // the choices back.
    void remove_plugin(const json& args, const Reply& reply) {
        if (api_.saving() || working_ || choosing_ || !import_job_.empty()) return reply.fail("busy");
        if (!args.contains("id") || !args["id"].is_string()) return reply.fail("bad_request");
        const std::string id = args["id"].get<std::string>();
        if (id.empty() || id == kBuiltinId || !find_plugin(id)) return reply.fail("bad_value");
        Config disk;
        const bool disk_ok = api_.host().read_config(disk);
        // A paused translation / voice choice is not running, yet it goes from the file at once too (names_plugin).
        const bool in_use = (disk_ok && models::names_plugin(disk.plugins, id)) || models::names_plugin(loaded().plugins, id);
        const Config::PluginsConfig base = disk_ok ? disk.plugins : loaded().plugins;
        const Config::PluginsConfig config_before = draft().plugins;
        const Config::PluginsConfig loaded_before = loaded().plugins;
        const int cleared = models::next_generation(base.generation);
        const int restored = models::next_generation(cleared);
        const models::FailedDeleteUndo undo = models::failed_delete_undo(base, config_before, loaded_before, in_use, id, restored);
        const std::string label = plugin_label(id);
        void* window = api_.host().native_window();
        working_ = true;
        emit_change();
        struct Outcome {
            bool patch_failed = false;
            PluginDelete deleted;
            bool back = false;
        };
        off_thread(
            [this, id, in_use, base, undo, window] {
                Outcome outcome;
                if (in_use && !sv().patch_server(models::clear_patch(base, id))) {
                    outcome.patch_failed = true;
                    return outcome;
                }
                sv().wait_until_stopped(id);
                outcome.deleted = sv().delete_plugin(id, window);
                const bool failed = outcome.deleted.folder == models::FolderDelete::kNotMoved ||
                                    outcome.deleted.folder == models::FolderDelete::kNotRecycled;
                if (failed) {
                    // Held, cancelled or refused: when the plugin is in its folder it is in use as before.
                    const std::string left = outcome.deleted.folder_left_at;
                    const std::string tail = "\\" + id;
                    outcome.back = left.size() >= tail.size() && left.compare(left.size() - tail.size(), tail.size(), tail) == 0;
                    if (outcome.back && !undo.server_patch.empty()) sv().patch_server(undo.server_patch);
                } else {
                    sv().revoke_consent(id);
                }
                return outcome;
            },
            [this, id, label, in_use, cleared, undo, reply](Outcome outcome) {
                working_ = false;
                json result = json::object();
                if (outcome.patch_failed) {
                    result["error"] = fill(tr("models.delete_patch_failed"), {id});
                } else {
                    const bool failed = outcome.deleted.folder == models::FolderDelete::kNotMoved ||
                                        outcome.deleted.folder == models::FolderDelete::kNotRecycled;
                    if (failed && outcome.back) {
                        draft().plugins = undo.config;
                        loaded().plugins = undo.loaded;
                        std::string text = fill(tr("models.delete_failed"), {id, outcome.deleted.folder_left_at});
                        if (in_use) text += "\n\n" + tr("models.delete_choices_restored");
                        result["error"] = text;
                    } else {
                        if (in_use) {
                            draft().plugins.generation = cleared;
                            loaded().plugins.generation = cleared;
                        }
                        models::clear_plugin(&draft().plugins, id);
                        models::clear_plugin(&loaded().plugins, id);
                        draft().plugins.enable = models::derived_enable(draft().plugins);
                        if (failed) {
                            result["error"] = fill(tr("models.delete_failed"), {id, outcome.deleted.folder_left_at});
                        } else {
                            selected_.clear();
                            note_ = fill(tr("models.deleted_note"), {label});
                            note_error_ = false;
                            result["note"] = note_;
                            if (outcome.deleted.data == models::FolderDelete::kNotMoved ||
                                outcome.deleted.data == models::FolderDelete::kNotRecycled) {
                                result["error"] = fill(tr("models.data_folder_kept"), {outcome.deleted.data_left_at});
                            }
                        }
                    }
                }
                refresh();
                result["view"] = api_.view();
                reply.ok(result);
                emit_change();
            });
    }

    void import_plugin(const Reply& reply) {
        if (api_.saving() || working_ || choosing_ || !import_job_.empty() || collision_) return reply.fail("busy");
        WebApiHost::FilePick pick;
        pick.title_key = "import.pick_zip";
        pick.filters = {{"import.zip_type", L"*.zip"}, {"import.all_files", L"*.*"}};
        auto self = shared_from_this();
        api_.host().pick_file(pick, [self, reply](bool ok, const std::wstring& path) {
            if (!ok || path.empty()) return reply.ok({{"cancelled", true}});
            if (!self->import_job_.empty()) return reply.fail("busy");
            self->start_import(path, reply);
        });
    }

    void start_import(const std::wstring& path, const Reply& reply) {
        import_job_ = api_.start_job();
        import_mb_ = 0;
        note_.clear();
        const std::string job = import_job_;
        reply.ok({{"job", job}});
        emit_change();
        auto self = shared_from_this();
        off_thread(
            [self, path, job] {
                return std::make_shared<ImportUnpacked>(self->sv().unpack_plugin(path, [self, job](std::uint64_t done, std::uint64_t total) {
                    self->post([self, job, done, total] {
                        self->import_mb_ = done;
                        self->api_.job_progress(job, {{"done", done}, {"total", total},
                                                      {"text", fill(self->tr("models.importing_mb"), {std::to_string(done)})}});
                    });
                }));
            },
            [this, job](std::shared_ptr<ImportUnpacked> unpacked) { import_unpacked(job, unpacked); });
    }

    std::string import_failure(const ImportUnpacked& job) {
        const std::string detail = one_line(job.detail, 300);
        switch (job.failure) {
        case ImportFailure::kNoManifest: return tr("models.import_no_manifest");
        case ImportFailure::kBadManifest: return fill(tr("models.import_bad_manifest"), {detail});
        case ImportFailure::kZip:
            return fill(tr("models.import_zip_error"),
                        {api_.host().language().rfind("zh", 0) == 0 && !job.detail_zh.empty() ? one_line(job.detail_zh, 300) : detail});
        default:
            if (job.detail.empty()) return tr("models.import_unexpected");
            return fill(tr("models.import_io"), {detail});
        }
    }

    void import_unpacked(const std::string& job, std::shared_ptr<ImportUnpacked> unpacked) {
        import_job_.clear();
        if (unpacked->failure != ImportFailure::kNone) {
            sv().discard_staged(*unpacked);
            note_ = import_failure(*unpacked);
            note_error_ = true;
            api_.job_done(job, {{"error", note_}});
            emit_change();
            return;
        }
        if (sv().plugin_exists(unpacked->id)) {
            // A plugin with this id is installed: update it, keep both, or not import (the page asks).
            const std::string other = models::unused_plugin_id(
                unpacked->id, [this](const std::string& candidate) { return sv().plugin_exists(candidate); });
            collision_ = unpacked;
            collision_other_ = other;
            const auto version_text = [this](const std::string& version) {
                return version.empty() ? tr("models.version_none") : one_line(version, 20);
            };
            collision_view_ = {{"id", unpacked->id + "#" + job},
                               {"title", fill(tr("models.exists_title"), {unpacked->id})},
                               {"text", fill(tr("models.exists_text"), {version_text(sv().installed_version(unpacked->id)),
                                                                       version_text(unpacked->version)})},
                               {"replace", tr("models.exists_replace")},
                               {"saveas", fill(tr("models.exists_save_as"), {other})},
                               {"cancel", tr("models.exists_cancel")}};
            api_.job_done(job, {{"collision", collision_view_}});
            emit_change();
            return;
        }
        const std::string error = sv().move_staged(*unpacked, unpacked->id);
        sv().discard_staged(*unpacked);
        if (!error.empty()) {
            note_ = fill(tr("models.import_io"), {one_line(error, 300)});
            note_error_ = true;
            refresh();
            api_.job_done(job, {{"error", note_}});
        } else {
            selected_ = unpacked->id;
            note_ = fill(tr("models.imported_note"), {unpacked->id});
            note_error_ = false;
            refresh();
            api_.job_done(job, {{"imported", unpacked->id}, {"note", note_}});
        }
        emit_change();
    }

    void import_finish(const json& args, const Reply& reply) {
        if (!collision_) return reply.fail("bad_request");
        if (api_.saving() || working_ || choosing_) return reply.fail("busy");
        const std::string choice = args.value("choice", std::string("cancel"));
        const std::shared_ptr<ImportUnpacked> unpacked = collision_;
        collision_.reset();
        if (choice == "saveas") {
            const std::string error = sv().move_staged(*unpacked, collision_other_);
            sv().discard_staged(*unpacked);
            json result = json::object();
            if (!error.empty()) {
                note_ = fill(tr("models.import_io"), {one_line(error, 300)});
                note_error_ = true;
                result["error"] = note_;
            } else {
                selected_ = collision_other_;
                note_ = fill(tr("models.imported_note"), {collision_other_});
                note_error_ = false;
                result["note"] = note_;
            }
            refresh();
            result["view"] = api_.view();
            return reply.ok(result);
        }
        if (choice != "replace") {
            sv().discard_staged(*unpacked);
            note_.clear();
            return reply.ok({{"view", api_.view()}});
        }
        replace_installed(unpacked, reply);
    }

    // An update of installed plugin `id`: the scenarios that use it keep it (the server lets go of the old
    // folder for a moment); the consent stays only when nothing in the package changed (N3), else it is
    // asked again, and when declined the scenarios go back to the built-in model.
    void replace_installed(std::shared_ptr<ImportUnpacked> unpacked, const Reply& reply) {
        const std::string id = unpacked->id;
        Config disk;
        const bool disk_ok = api_.host().read_config(disk);
        const Config::PluginsConfig base = disk_ok ? disk.plugins : loaded().plugins;
        const bool in_use = models::uses_plugin(base, id) || models::uses_plugin(loaded().plugins, id);
        const int after_clear = in_use ? models::next_generation(base.generation) : base.generation;
        const int final_generation = in_use ? models::next_generation(after_clear) : base.generation;
        void* window = api_.host().native_window();
        working_ = true;
        emit_change();
        struct Outcome {
            bool patch_failed = false;
            FolderReplace replaced;
        };
        off_thread(
            [this, id, unpacked, in_use, base, final_generation, window] {
                Outcome outcome;
                if (in_use && !sv().patch_server(models::clear_patch(base, id))) {
                    outcome.patch_failed = true;
                    return outcome;
                }
                if (in_use) sv().wait_until_stopped(id);
                outcome.replaced = sv().replace_folder(id, unpacked->staged, window);
                if (!outcome.replaced.ok && in_use) sv().patch_server(models::restore_patch(base, id, final_generation));
                return outcome;
            },
            [this, id, unpacked, in_use, base, after_clear, final_generation, reply](Outcome outcome) {
                sv().discard_staged(*unpacked);
                json result = json::object();
                const auto done = [this, reply](json result) {
                    working_ = false;
                    refresh();
                    result["view"] = api_.view();
                    reply.ok(result);
                    emit_change();
                };
                if (outcome.patch_failed || !outcome.replaced.ok) {
                    if (!outcome.patch_failed && in_use) {
                        draft().plugins.generation = final_generation;
                        loaded().plugins.generation = final_generation;
                    }
                    note_ = outcome.patch_failed ? fill(tr("models.delete_patch_failed"), {id})
                                                 : fill(tr("models.replace_failed"), {id, one_line(outcome.replaced.why, 300)});
                    note_error_ = true;
                    result["error"] = note_;
                    return done(result);
                }
                refresh();
                selected_ = id;
                note_ = outcome.replaced.recycled ? fill(tr("models.replaced_note"), {id})
                                                  : fill(tr("models.replaced_old_left"), {id, outcome.replaced.old_left_at});
                note_error_ = false;
                if (!(in_use || models::uses_plugin(chosen_plugins(draft()), id))) {
                    result["note"] = note_;
                    return done(result);
                }
                confirm_plugin(id, [this, id, in_use, base, after_clear, final_generation, done](Confirmed confirmed) {
                    json result = json::object();
                    std::string error = confirmed.error;
                    if (confirmed.ok) {
                        // F3: a declined voice confirmation keeps every choice (voice says "confirm voice").
                        bool granted = confirmed.granted;
                        if (confirm_voice(row_value(draft(), models::kVoiceRow), id, confirmed.record, &error) ==
                            models::VoiceAck::kGranted) {
                            granted = true;
                        }
                        if (!error.empty()) result["error"] = error;
                        result["note"] = note_;
                        if (in_use) {
                            const std::string patch = models::restore_patch(base, id, final_generation);
                            draft().plugins.generation = final_generation;
                            loaded().plugins.generation = final_generation;
                            off_thread([this, patch] { return sv().patch_server(patch); },
                                       [done, result](bool) mutable { done(result); });
                        } else if (granted) {
                            restart_plugins([done, result](bool) mutable { done(result); });
                        } else {
                            done(result);
                        }
                        return;
                    }
                    // Not confirmed (or the new manifest is unusable): the scenarios use the built-in model.
                    models::clear_plugin(&draft().plugins, id);
                    models::clear_plugin(&loaded().plugins, id);
                    draft().plugins.enable = models::derived_enable(draft().plugins);
                    loaded().plugins.enable = models::derived_enable(loaded().plugins);
                    if (in_use) {
                        draft().plugins.generation = after_clear;
                        loaded().plugins.generation = after_clear;
                    }
                    note_ = fill(tr("models.replaced_declined"), {id});
                    result["note"] = note_;
                    if (!error.empty()) result["error"] = error;
                    done(result);
                });
            });
    }

    void open_data_folder(const json& args, const Reply& reply) {
        const std::string id = args.value("id", selected_);
        if (id.empty() || id == kBuiltinId || !find_plugin(id)) return reply.fail("bad_value");
        reply.ok({{"opened", sv().open_data_folder(id)}});
    }

    // ------------------------------------------------------------ the translator
    void translator_check(const Reply& reply) {
        if (api_.saving()) return reply.fail("busy");
        if (mt_.busy != Busy::kNone) return reply.fail("busy");
        mt_.busy = Busy::kChecking;
        mt_.note.clear();
        reply.ok({{"view", api_.view()}});
        off_thread([this] { return sv().check_translator(); },
                   [this](RemoteCheck checked) {
                       mt_.busy = Busy::kNone;
                       if (checked.status == Status::kOk) {
                           remote_known_[0] = true;
                           remote_version_[0] = checked.version;
                           remote_[0] = checked.name.empty() ? std::to_string(checked.version) : checked.name;
                       } else {
                           mt_.note = tr(checked.status == Status::kInvalid ? "learning.failed_invalid" : "learning.failed_network");
                       }
                       emit_change();
                   });
    }

    void translator_download(const json& args, const Reply& reply) {
        if (api_.saving()) return reply.fail("busy");
        if (mt_.busy != Busy::kNone) return reply.fail("busy");
        (void)args;  // 2026-12-10: a download never chooses the model (section 8)
        start_model_job(false, false, std::wstring(), reply);
    }

    // A download (`path` empty) or an offline package of the translator (`voice` false) or a voice model.
    void start_model_job(bool voice, bool qwen, const std::wstring& path, const Reply& reply) {
        ModelWork& work = voice ? vo_ : mt_;
        work.busy = Busy::kDownloading;
        work.importing = !path.empty();
        work.qwen = qwen;
        work.note.clear();
        work.done_mb = 0;
        work.total_mb = 0;
        work.cancel = std::make_shared<std::atomic<bool>>(false);
        const auto cancel = work.cancel;
        work.job = api_.start_job([cancel] { cancel->store(true); });
        const std::string job = work.job;
        reply.ok({{"job", job}, {"view", api_.view()}});
        emit_change();
        auto self = shared_from_this();
        struct Done {
            Status status = Status::kNetwork;
            std::string needs_app;
        };
        off_thread(
            [self, voice, qwen, path, cancel, job] {
                const ProgressMb progress = [self, job, voice](std::uint64_t done, std::uint64_t total) {
                    self->post([self, job, voice, done, total] {
                        ModelWork& work = voice ? self->vo_ : self->mt_;
                        if (work.job != job) return;
                        work.done_mb = done;
                        work.total_mb = total;
                        self->api_.job_progress(
                            job, {{"done", done},
                                  {"total", total},
                                  {"text", fill(self->tr(work.importing ? "learning.importing" : "learning.downloading"),
                                                {std::to_string(done), std::to_string(total)})}});
                    });
                };
                Done done;
                if (!path.empty()) {
                    done.status = self->sv().install_offline(path, cancel.get(), progress);
                } else if (voice) {
                    done.status = self->sv().install_voice(qwen, cancel.get(), progress, &done.needs_app);
                } else {
                    done.status = self->sv().install_translator(cancel.get(), progress, &done.needs_app);
                }
                return done;
            },
            [this, voice, qwen, job](Done done) {
                ModelWork& work = voice ? vo_ : mt_;
                const bool imported = work.importing;
                work.busy = Busy::kNone;
                work.job.clear();
                work.importing = false;
                work.cancel.reset();
                const int remote = voice ? (qwen ? 2 : 1) : 0;
                remote_known_[remote] = false;
                remote_[remote].clear();
                if (done.status != Status::kOk) {
                    work.note = !done.needs_app.empty()
                                    ? fill(tr(voice ? "voice.needs_app" : "learning.translator_needs_app"), {done.needs_app})
                                    : tr(status_text_key(done.status, imported, voice).c_str());
                    api_.job_failed(job, done.status == Status::kCancelled ? "cancelled" : "failed", work.note);
                    emit_change();
                    return;
                }
                refresh();
                // Section 8 (user, 2026-12-10): a download only updates the lists and states; the user chooses the
                // model and turns the switch on (the page says where). The choice and the switch stay.
                const Config& config = draft();
                if (voice) {
                    const std::string value = qwen ? models::kRowQwen : models::kRowSenseVoice;
                    if (!qwen) {
                        vo_cpu_ms_ = 0;
                        vo_hint_.clear();
                    }
                    api_.job_done(job, {{"installed", value}, {"chosen", row_value(config, models::kVoiceRow) == value}});
                    if (!qwen) start_voice_test(true);  // also shows that the model runs
                } else {
                    const bool used = row_value(config, models::kTranslateRow) == models::kRowTranslator &&
                                      models::feature_on(config, models::Feature::kTranslate);
                    api_.job_done(job, {{"installed", models::kRowTranslator},
                                        {"chosen", row_value(config, models::kTranslateRow) == models::kRowTranslator}});
                    if (used) start_translator_test();  // an update of the model in use: it must run there
                }
                emit_change();
            });
    }

    void translator_delete(const Reply& reply) {
        if (api_.saving() || mt_.busy != Busy::kNone) return reply.fail("busy");
        const bool gone = sv().remove_translator();
        remote_known_[0] = false;
        remote_[0].clear();
        mt_hint_.clear();
        mt_.note = gone ? std::string() : tr("learning.translator_remove_later");
        refresh();
        // R6 + R8: the copies that chose it turn translation off (at once on disk).
        const std::string note = fall_back(models::kTranslateRow, models::kRowTranslator);
        json result = {{"view", api_.view()}};
        if (!note.empty()) result["note"] = note;
        reply.ok(result);
    }

    void start_translator_test() {
        if (mt_.busy != Busy::kNone || !mt_installed_.present) return;
        const Config& config = draft();
        const auto devices = translator_devices();
        const std::string device = listed(devices, config.mt_device) ? config.mt_device : devices.front().first;
        mt_.busy = Busy::kTesting;
        mt_hint_.clear();
        mt_hint_warn_ = false;
        emit_change();
        off_thread([this, device] { return sv().test_translator(device); },
                   [this](TranslatorTest tested) {
                       mt_.busy = Busy::kNone;
                       if (!tested.works) {
                           // R4: it does not run there: translation turns off (never to the CPU by itself) and
                           // the page says why.
                           if (row_value(draft(), models::kTranslateRow) == models::kRowTranslator &&
                               models::feature_on(draft(), models::Feature::kTranslate)) {
                               models::set_feature_enabled(&draft(), models::Feature::kTranslate, false);
                           }
                           mt_hint_ = tr("learning.translator_card_failed");
                           mt_hint_warn_ = true;
                       } else if (tested.device_ms > 0 && tested.cpu_ms > 0) {
                           const bool slower = tested.device_ms > tested.cpu_ms;
                           mt_hint_ = fill(tr(slower ? "learning.translator_slower" : "learning.translator_speed"),
                                           {std::to_string(tested.device_ms), std::to_string(tested.cpu_ms)});
                           mt_hint_warn_ = slower;
                       }
                       emit_change();
                   });
    }

    // ------------------------------------------------------------ the voice model
    // The model a voice message is about: {qwen} when given, else the voice choice's built-in model.
    bool qwen_arg(const json& args) {
        if (args.contains("qwen") && args["qwen"].is_boolean()) return args["qwen"].get<bool>();
        return voice_qwen(draft());
    }

    void voice_check(const json& args, const Reply& reply) {
        if (api_.saving() || vo_.busy != Busy::kNone) return reply.fail("busy");
        const bool qwen = qwen_arg(args);
        vo_.busy = Busy::kChecking;
        vo_.qwen = qwen;
        vo_.note.clear();
        reply.ok({{"view", api_.view()}});
        off_thread([this, qwen] { return sv().check_voice(qwen); },
                   [this, qwen](RemoteCheck checked) {
                       vo_.busy = Busy::kNone;
                       const int remote = qwen ? 2 : 1;
                       if (checked.status == Status::kOk) {
                           remote_known_[remote] = true;
                           remote_version_[remote] = checked.version;
                           remote_[remote] = std::to_string(checked.version);
                       } else {
                           vo_.note = tr(checked.status == Status::kInvalid ? "learning.failed_invalid" : "learning.failed_network");
                       }
                       emit_change();
                   });
    }

    void voice_download(const json& args, const Reply& reply) {
        if (api_.saving() || vo_.busy != Busy::kNone) return reply.fail("busy");
        start_model_job(true, qwen_arg(args), std::wstring(), reply);
    }

    void voice_delete(const json& args, const Reply& reply) {
        if (api_.saving() || vo_.busy != Busy::kNone) return reply.fail("busy");
        const bool qwen = qwen_arg(args);
        const bool gone = sv().remove_voice(qwen);
        const std::string value = qwen ? models::kRowQwen : models::kRowSenseVoice;
        remote_known_[qwen ? 2 : 1] = false;
        remote_[qwen ? 2 : 1].clear();
        if (!qwen) {
            vo_cpu_ms_ = 0;
            vo_hint_.clear();
        }
        vo_.qwen = qwen;
        vo_.note = gone ? std::string() : tr("learning.translator_remove_later");
        refresh();
        // R6 + R8: the copies that chose it use the other downloaded model, else voice input turns off.
        const std::string note = fall_back(models::kVoiceRow, value);
        json result = {{"view", api_.view()}};
        if (!note.empty()) result["note"] = note;
        reply.ok(result);
    }

    // Times SenseVoice-Small (Qwen3-ASR runs on the CPU only) on the chosen device: a card and then the CPU, or
    // the CPU alone.
    void start_voice_test(bool any_device) {
        const Config& config = draft();
        if (vo_.busy != Busy::kNone || !voice_installed_[0].present) return;
        const auto cards = voice_cards();
        const auto chosen = std::find_if(cards.begin(), cards.end(),
                                         [&](const GpuAdapter& card) { return card.key == config.voice_device; });
        const bool card = chosen != cards.end();
        if (card && !any_device && find_voice_test(*chosen)) return;  // timed before with this driver and model
        const GpuAdapter adapter = card ? *chosen : GpuAdapter{};
        const std::string model = voice_model_id_;
        vo_.busy = Busy::kTesting;
        vo_.qwen = false;
        vo_hint_.clear();
        vo_hint_warn_ = false;
        emit_change();
        struct Timed {
            double gpu_ms = 0.0;
            double cpu_ms = 0.0;
        };
        off_thread(
            [this, card, adapter] {
                Timed timed;
                if (card) timed.gpu_ms = sv().time_voice(static_cast<int>(adapter.index));
                if (!card || timed.gpu_ms > 0) timed.cpu_ms = sv().time_voice(-1);
                return timed;
            },
            [this, card, adapter, model](Timed timed) {
                vo_.busy = Busy::kNone;
                if (!card) {
                    vo_cpu_ms_ = timed.cpu_ms;
                    if (timed.cpu_ms <= 0) {
                        vo_hint_ = tr("voice.model_failed");
                        vo_hint_warn_ = true;
                    }
                    emit_change();
                    return;
                }
                sv().remember_voice_test(adapter, model, timed.gpu_ms, timed.cpu_ms);
                voice_tests_ = sv().voice_tests();
                if (timed.gpu_ms <= 0) {
                    // The model does not run on this card: back to the CPU, and the card is no longer offered.
                    draft().voice_device.clear();
                    vo_hint_ = tr("voice.device_failed");
                    vo_hint_warn_ = true;
                }
                emit_change();
            });
    }

    // ------------------------------------------------------------ offline packages (issue #52)
    void import_offline(bool voice, const json& args, const Reply& reply) {
        if (api_.saving()) return reply.fail("busy");
        ModelWork& work = voice ? vo_ : mt_;
        if (work.busy != Busy::kNone) return reply.fail("busy");
        if (args.value("confirmed", false)) {
            // The page said yes to an older version: the package chosen before.
            if (offline_path_.empty() || offline_voice_ != voice) return reply.fail("bad_request");
            const std::wstring path = offline_path_;
            offline_path_.clear();
            return start_model_job(voice, offline_qwen_, path, reply);
        }
        WebApiHost::FilePick pick;
        pick.title_key = "offline.pick_title";
        pick.filters = {{"offline.file_type", L"*.zip;*.json"}, {"backup.all_files", L"*.*"}};
        pick.start_in_downloads = true;
        auto self = shared_from_this();
        api_.host().pick_file(pick, [self, voice, reply](bool ok, const std::wstring& path) {
            if (!ok || path.empty()) return reply.ok({{"cancelled", true}});
            self->off_thread([self, path] { return self->sv().open_offline(path); },
                             [self, voice, path, reply](OfflinePackageInfo info) { self->offline_opened(voice, path, info, reply); });
        });
    }

    void offline_opened(bool voice, const std::wstring& path, const OfflinePackageInfo& info, const Reply& reply) {
        const auto fail = [&](const std::string& text) { reply.ok({{"error", text}, {"view", api_.view()}}); };
        if (info.status != Status::kOk) return fail(tr(info.status == Status::kDisk ? "offline.unreadable" : "offline.invalid"));
        const bool is_voice = info.kind == OfflinePackageInfo::Kind::kVoice || info.kind == OfflinePackageInfo::Kind::kQwenVoice;
        const bool fits = voice ? is_voice : info.kind == OfflinePackageInfo::Kind::kTranslator;
        if (!fits) {
            const char* kind = info.kind == OfflinePackageInfo::Kind::kTranslator ? "translator"
                               : is_voice                                          ? "voice"
                               : info.kind == OfflinePackageInfo::Kind::kGlossary ? "glossary"
                                                                                  : "";
            if (!*kind) return fail(tr("offline.invalid"));
            // 2026-12-10: the translator's card is on the Learning page, the voice models' on the Voice page.
            const bool card = std::string(kind) != "glossary";  // the built-in model's card, not a row any more
            const std::string place = fill(tr(("offline.place_" + std::string(kind) + (card ? "_web" : "")).c_str()),
                                           {tr(is_voice ? "nav.voice" : "nav.learning")});
            return fail(fill(tr("offline.wrong_kind"), {tr(("offline.kind_" + std::string(kind)).c_str()), place}));
        }
        if (info.needs_app) return fail(fill(tr(voice ? "voice.needs_app" : "learning.translator_needs_app"), {info.min_app}));
        const bool qwen = info.kind == OfflinePackageInfo::Kind::kQwenVoice;
        const Installed installed = voice ? voice_installed_[qwen ? 1 : 0] : mt_installed_;
        const auto shown = [](std::uint32_t version, const std::string& name) {
            return name.empty() ? std::to_string(version) : name;
        };
        // The same version again: nothing to do (installing it would replace the folder the model runs from).
        if (installed.present && installed.version == info.version) {
            return fail(fill(tr("offline.same"), {shown(installed.version, installed.name)}));
        }
        if (installed.present && installed.version > info.version) {
            offline_path_ = path;
            offline_voice_ = voice;
            offline_qwen_ = qwen;
            return reply.ok({{"confirm", fill(tr("offline.older"), {shown(info.version, info.name),
                                                                   shown(installed.version, installed.name)})}});
        }
        if ((voice ? vo_ : mt_).busy != Busy::kNone) return reply.fail("busy");
        start_model_job(voice, qwen, path, reply);
    }

    // The Learning page's "import from file": the package says what it is. A language pack file goes to the
    // packs (web_api_pages.h import_packs_from, the same answer as packs.importOffline plus kind "glossary"), a
    // translator package to the translator (as translator.importOffline, kind "translator"); anything else says
    // where it goes.
    void import_learning(const Reply& reply) {
        if (api_.saving()) return reply.fail("busy");
        WebApiHost::FilePick pick;
        pick.title_key = "offline.pick_title";
        pick.filters = {{"offline.file_type", L"*.zip;*.json"}, {"backup.all_files", L"*.*"}};
        pick.start_in_downloads = true;
        auto self = shared_from_this();
        api_.host().pick_file(pick, [self, reply](bool ok, const std::wstring& path) {
            if (!ok || path.empty()) return reply.ok({{"cancelled", true}});
            self->off_thread([self, path] { return self->sv().open_offline(path); },
                             [self, path, reply](OfflinePackageInfo info) {
                                 if (info.status == Status::kOk && info.kind == OfflinePackageInfo::Kind::kGlossary &&
                                     self->api_.import_packs_from) {
                                     return self->api_.import_packs_from(path, reply);
                                 }
                                 if (self->mt_.busy != Busy::kNone && info.kind == OfflinePackageInfo::Kind::kTranslator) {
                                     return reply.fail("busy");
                                 }
                                 self->offline_opened(false, path, info, reply);
                             });
        });
    }

    // ------------------------------------------------------------ settings (config.set)
    void add_tables() {
        auto self = shared_from_this();
        SettingsTable rows;
        for (const RowDef& row : kRows) rows.paths.push_back(row.path);
        rows.value = [self](const Config& config, const std::string& path) -> json {
            for (int i = 0; i < models::kScenarioRows; ++i) {
                if (path == kRows[i].path) return self->row_value(config, i);
            }
            return nullptr;
        };
        rows.enabled = [self](const Config&, const std::string&) { return !self->choosing_; };
        rows.set = [self](Config& config, const std::string& path, const json& value) {
            if (!value.is_string()) return general::SetError::kWrongType;
            for (int i = 0; i < models::kScenarioRows; ++i) {
                if (path == kRows[i].path) return self->set_row(config, i, value.get<std::string>());
            }
            return general::SetError::kUnknownPath;
        };
        api_.add_table(std::move(rows));

        SettingsTable numbers;
        for (const ContextDef& context : kContexts) numbers.paths.push_back(context.path);
        numbers.value = [](const Config& config, const std::string& path) -> json {
            for (const ContextDef& context : kContexts) {
                if (path == context.path) return config.context.*(context.member);
            }
            return nullptr;
        };
        // A number 0-1024, or the box's text: digits (full-width too), spaces around; blank keeps the number.
        numbers.set = [](Config& config, const std::string& path, const json& value) {
            const ContextDef* found = nullptr;
            for (const ContextDef& context : kContexts) {
                if (path == context.path) found = &context;
            }
            if (!found) return general::SetError::kUnknownPath;
            int& number = config.context.*(found->member);
            int next = number;
            if (value.is_number_integer()) {
                const long long n = value.get<long long>();
                if (n < 0 || n > models::kMaxContext) return general::SetError::kBadValue;
                next = static_cast<int>(n);
            } else if (value.is_string()) {
                const std::wstring text = widen(value.get<std::string>());
                if (!models::context_text_blank(text)) {
                    const int parsed = models::parse_context_edit(text, -1);
                    if (parsed < 0) return general::SetError::kBadValue;
                    next = parsed;
                }
            } else {
                return general::SetError::kWrongType;
            }
            number = next;
            normalize_context(config);  // the built-in models' derived members follow
            return general::SetError::kNone;
        };
        api_.add_table(std::move(numbers));

        SettingsTable options;
        options.paths = {"learning.translator_device", "voice.device", "voice.language", "voice.itn"};
        options.value = [self](const Config& config, const std::string& path) -> json {
            if (path == "learning.translator_device") {
                const auto devices = self->translator_devices();
                return listed(devices, config.mt_device) ? config.mt_device : devices.front().first;
            }
            if (path == "voice.device") {
                return listed(self->voice_devices(), config.voice_device) ? config.voice_device : std::string();
            }
            if (path == "voice.language") return config.voice_language;
            if (path == "voice.itn") return config.voice_itn;
            return nullptr;
        };
        options.enabled = [self](const Config& config, const std::string& path) { return self->option_enabled(config, path); };
        options.set = [self](Config& config, const std::string& path, const json& value) {
            if (!self->option_enabled(config, path)) return general::SetError::kDisabled;
            if (path == "voice.itn") {
                if (!value.is_boolean()) return general::SetError::kWrongType;
                config.voice_itn = value.get<bool>();
                return general::SetError::kNone;
            }
            if (!value.is_string()) return general::SetError::kWrongType;
            const std::string text = value.get<std::string>();
            if (path == "voice.language") {
                if (std::find(std::begin(kLanguages), std::end(kLanguages), text) == std::end(kLanguages)) {
                    return general::SetError::kBadValue;
                }
                config.voice_language = text;
                return general::SetError::kNone;
            }
            if (path == "learning.translator_device") {
                if (!listed(self->translator_devices(), text)) return general::SetError::kBadValue;
                config.mt_device = text;
                self->mt_hint_.clear();
                self->post([self] { self->start_translator_test(); });  // it must run there
                return general::SetError::kNone;
            }
            if (path == "voice.device") {
                if (!listed(self->voice_devices(), text)) return general::SetError::kBadValue;
                config.voice_device = text;
                self->vo_hint_.clear();
                self->post([self] { self->start_voice_test(false); });  // a card not timed yet is timed now
                return general::SetError::kNone;
            }
            return general::SetError::kUnknownPath;
        };
        api_.add_table(std::move(options));

        // 2026-12-10: the two switches (Learning page, Voice page). On = what the engine does (feature_on); a
        // switch that is off and has no usable choice is grayed (R3: "download a model first"); switching
        // never changes the choice (R7) and keeps a plugin while off (plugins.*_paused).
        SettingsTable switches;
        switches.paths = {"learning.translator", "voice.enable"};
        const auto row_of_path = [](const std::string& path) {
            return path == "learning.translator" ? models::kTranslateRow : models::kVoiceRow;
        };
        switches.value = [row_of_path](const Config& config, const std::string& path) -> json {
            return models::feature_on(config, feature_of(row_of_path(path)));
        };
        switches.enabled = [self, row_of_path](const Config& config, const std::string& path) {
            const int row = row_of_path(path);
            if (self->choosing_) return false;
            return models::feature_on(config, feature_of(row)) || self->choice_usable(config, row);
        };
        switches.set = [self, row_of_path](Config& config, const std::string& path, const json& value) {
            if (!value.is_boolean()) return general::SetError::kWrongType;
            const int row = row_of_path(path);
            const models::Feature feature = feature_of(row);
            const bool on = value.get<bool>();
            if (self->choosing_) return general::SetError::kDisabled;
            if (on && !models::feature_on(config, feature) && !self->choice_usable(config, row)) {
                return general::SetError::kDisabled;
            }
            // R4: the built-in translator gets a device written to the config and is timed there.
            if (models::set_feature_enabled(&config, feature, on, self->translator_devices().front().first)) {
                self->ensure_translator_device(config);
                self->mt_hint_.clear();
                self->post([self] { self->start_translator_test(); });
            }
            return general::SetError::kNone;
        };
        api_.add_table(std::move(switches));
    }

    // 2026-12-10 (2.3): the device, language and numbers follow the choice, not the switch (set them before
    // switching on): the device is the built-in model's (grayed for a plugin, and for Qwen3-ASR: CPU only); the
    // language is for plugins too; the numbers for SenseVoice and for plugins that read "itn".
    bool option_enabled(const Config& config, const std::string& path) {
        if (path == "learning.translator_device") {
            return mt_installed_.present && mt_.busy == Busy::kNone &&
                   row_value(config, models::kTranslateRow) == models::kRowTranslator;
        }
        const std::string plugin = row_plugin(config, models::kVoiceRow);
        const bool qwen = voice_qwen(config);
        if (path == "voice.device") return plugin.empty() && !qwen && voice_installed_[0].present && vo_.busy == Busy::kNone;
        if (path == "voice.language") return true;
        if (path == "voice.itn") {
            if (!plugin.empty()) {
                const PluginInfo* info = find_plugin(plugin);
                return info && info->valid && info->voice && info->voice_itn;
            }
            return !qwen;  // Qwen3-ASR writes numbers as it does
        }
        return true;
    }

    WebApi& api_;
    std::vector<PluginInfo> plugins_;
    json status_ = json::object();
    std::map<std::string, bool> consents_;
    unsigned consent_serial_ = 0;
    bool consent_running_ = false;
    Installed mt_installed_;
    Installed voice_installed_[2];  // SenseVoice, Qwen3-ASR
    // What a check found about the releases (translator, SenseVoice, Qwen3-ASR).
    std::string remote_[3];
    bool remote_known_[3] = {false, false, false};
    std::uint32_t remote_version_[3] = {0, 0, 0};
    bool devices_ready_ = false;
    CpuInfo cpu_;
    std::vector<GpuAdapter> mt_gpus_;
    std::vector<GpuAdapter> voice_gpus_;
    json voice_tests_ = {{"tests", json::array()}};
    std::string voice_model_id_;
    ModelWork mt_;
    ModelWork vo_;
    std::string mt_hint_;  // the last test's result
    bool mt_hint_warn_ = false;
    std::string vo_hint_;
    bool vo_hint_warn_ = false;
    double vo_cpu_ms_ = 0.0;
    std::string selected_;
    std::string note_;
    bool note_error_ = false;
    std::string import_job_;
    std::uint64_t import_mb_ = 0;
    std::shared_ptr<ImportUnpacked> collision_;
    std::string collision_other_;
    json collision_view_;  // the page's question: replace, save as another name, or cancel
    std::wstring offline_path_;  // an older package the page is asked about
    bool offline_voice_ = false;
    bool offline_qwen_ = false;
    bool working_ = false;   // a delete, reload or replace on files and the server
    bool choosing_ = false;  // a row's consent dialogs
    std::weak_ptr<int> life_;  // the handlers own it: expired once the window's bridge is gone

public:
    void register_all() {
        auto life = std::make_shared<int>(0);
        life_ = life;
        add_tables();
        auto self = shared_from_this();
        api_.add_view_part([self, life](json& view) { self->view_part(view); });
        // Each handler holds the page (the handlers outlive this call) and its life.
        const auto keep = [self, life](std::function<void(ModelsPage&, const json&, const Reply&)> handler) {
            return [self, life, handler = std::move(handler)](const json& args, const Reply& reply) { handler(*self, args, reply); };
        };
        api_.on("models.state", keep([](ModelsPage& p, const json&, const Reply& reply) {
            p.refresh();
            reply.ok({{"view", p.api_.view()}});
        }));
        api_.on("models.choose", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.choose(args, reply); }));
        api_.on("models.select", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.select(args, reply); }));
        api_.on("plugins.import", keep([](ModelsPage& p, const json&, const Reply& reply) { p.import_plugin(reply); }));
        api_.on("plugins.importFinish", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.import_finish(args, reply); }));
        api_.on("plugins.delete", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.remove_plugin(args, reply); }));
        api_.on("plugins.reload", keep([](ModelsPage& p, const json&, const Reply& reply) { p.reload(reply); }));
        api_.on("plugins.voiceAck", keep([](ModelsPage& p, const json&, const Reply& reply) { p.voice_ack(reply); }));
        api_.on("plugins.openFolder", keep([](ModelsPage& p, const json&, const Reply& reply) { reply.ok({{"opened", p.sv().open_plugins_folder()}}); }));
        api_.on("plugins.openDataFolder", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.open_data_folder(args, reply); }));
        api_.on("translator.check", keep([](ModelsPage& p, const json&, const Reply& reply) { p.translator_check(reply); }));
        api_.on("translator.download", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.translator_download(args, reply); }));
        api_.on("translator.delete", keep([](ModelsPage& p, const json&, const Reply& reply) { p.translator_delete(reply); }));
        api_.on("models.fix", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.fix(args, reply); }));
        api_.on("learning.importOffline", keep([](ModelsPage& p, const json&, const Reply& reply) { p.import_learning(reply); }));
        api_.on("translator.importOffline", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.import_offline(false, args, reply); }));
        api_.on("voice.check", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.voice_check(args, reply); }));
        api_.on("voice.download", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.voice_download(args, reply); }));
        api_.on("voice.delete", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.voice_delete(args, reply); }));
        api_.on("voice.importOffline", keep([](ModelsPage& p, const json& args, const Reply& reply) { p.import_offline(true, args, reply); }));
    }
};

void ModelsPage::install() { register_all(); }

}  // namespace

void register_models_handlers(WebApi& api) {
    auto page = std::make_shared<ModelsPage>(api);
    page->install();  // the handlers and the view part hold it
}

}  // namespace settings
}  // namespace cxxime
