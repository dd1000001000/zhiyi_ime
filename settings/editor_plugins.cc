// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// "Experimental: your own models" on the Advanced page (docs/model-plugins.md): the switch, which
// plugin suggests next words and which one chooses candidates, how much text before the caret
// they get, the plugins' folder and how they are doing, and what they can see. A plugin runs only
// after the user confirmed it here: the dialog shows the command, and the consent is kept on this
// computer (plugin_manifest.h). The choices are saved with Apply; a consent and "Reload" apply at
// once (plugins.generation).

#include "editor_app.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <fstream>
#include <sstream>

#include <shellapi.h>

#include <json.hpp>

#include <cxxime/control_client.h>
#include <cxxime/problem_log.h>

#include "editor_app_internal.h"
#include "i18n.h"
#include "plugin_host.h"
#include "plugin_manifest.h"

namespace cxxime {
namespace settings {
namespace {

constexpr int kPluginsEnableId = 6900;
constexpr int kPluginNextId = 6901;
constexpr int kPluginRankId = 6902;
constexpr int kPluginContextId = 6903;
constexpr int kPluginFolderId = 6904;
constexpr int kPluginReloadId = 6905;
constexpr int kPluginStatusLines = 4;
constexpr int kPatchTimeoutMs = 10000;  // the server applies the settings before it answers
// A command line and environment longer than this cannot be shown whole in the dialog, so the
// plugin cannot be consented to.
constexpr std::size_t kMostShownCommand = 2000;

// `text` with each {key} replaced, in one pass: what is put in is never looked at again (a
// plugin's name cannot stand in for the command).
std::wstring filled(const std::wstring& text,
                    std::initializer_list<std::pair<const wchar_t*, std::wstring>> values) {
    std::wstring result;
    for (std::size_t i = 0; i < text.size();) {
        bool replaced = false;
        for (const auto& [key, value] : values) {
            const std::size_t length = std::wcslen(key);
            if (text.compare(i, length, key) != 0) continue;
            result += value;
            i += length;
            replaced = true;
            break;
        }
        if (!replaced) result += text[i++];
    }
    return result;
}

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

std::wstring plugin_label(const std::string& id) {
    const plugin::HostOptions paths = plugin::HostOptions::for_user();
    plugin::Manifest manifest;
    std::string error;
    if (!plugin::load_manifest(paths.plugins_dir, id, &manifest, &error)) return utf8_to_wstr(id);
    const std::wstring name = one_line(manifest.name, 40);
    return manifest.name == id || name.empty() ? utf8_to_wstr(id)
                                               : name + L" (" + utf8_to_wstr(id) + L")";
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

// "name: state, 12 requests, median 40 ms (last error)".
std::wstring status_line(const std::string& id, const nlohmann::json& status) {
    const plugin::HostOptions paths = plugin::HostOptions::for_user();
    plugin::Manifest manifest;
    std::string error;
    std::string program;
    std::wstring state;
    std::wstring detail;
    if (!plugin::load_manifest(paths.plugins_dir, id, &manifest, &error)) {
        state = tr("plugins.state_invalid");
        detail = one_line(error, 120);
    } else if (!plugin::consent_granted(paths.consent_path, manifest, &program)) {
        state = tr("plugins.state_needs_consent");
    } else {
        const auto entry = status.find(id);
        state = tr("plugins.state_none");
        if (entry != status.end() && entry->is_object()) {
            const auto text = [&](const char* key) {
                const auto value = entry->find(key);
                return value != entry->end() && value->is_string() ? value->get<std::string>()
                                                                   : std::string();
            };
            const auto number = [&](const char* key) {
                const auto value = entry->find(key);
                return value != entry->end() && value->is_number() ? value->get<double>() : 0.0;
            };
            const std::string name = text("state");
            for (const char* known : {"idle", "starting", "running", "stopping", "restarting",
                                      "disabled"}) {
                if (name == known) state = tr(("plugins.state_" + name).c_str());
            }
            if (number("calls") > 0) {
                state += filled(tr("plugins.status_calls"),
                                {{L"{0}", std::to_wstring(std::llround(number("calls")))},
                                 {L"{1}", std::to_wstring(std::llround(number("p50_ms")))}});
            }
            detail = one_line(text("last_error"), 120);
        }
    }
    std::wstring line = filled(tr("plugins.status_line"), {{L"{0}", utf8_to_wstr(id)}, {L"{1}", state}});
    if (!detail.empty()) line += L" (" + detail + L")";
    return line;
}

}  // namespace

int EditorApp::create_plugins_card(HWND panel, int top) {
    RECT client = {};
    GetClientRect(panel, &client);
    const int x0 = kPanelPadLeft;
    const int width = client.right - x0 * 2;
    const int labels = label_width({"plugins.next", "plugins.rank", "plugins.context"});

    int y = card_begin(panel, top, tr("plugins.card"));
    hPlugins_ = make_check(kPluginsEnableId, tr("plugins.enable"), x0, y, width, panel);
    y += kRowH;
    const auto row = [&](const char* label, int id) {
        const int x = make_aligned_label(tr(label), x0, labels, y, panel);
        HWND combo = make_combo(id, x, y, S(260), panel);
        y += kRowH;
        return combo;
    };
    hPluginNext_ = row("plugins.next", kPluginNextId);
    hPluginRank_ = row("plugins.rank", kPluginRankId);
    hPluginContext_ = row("plugins.context", kPluginContextId);

    y += S(2);
    make_button(kPluginFolderId, tr("plugins.open_folder"), x0, y, S(180), panel);
    make_button(kPluginReloadId, tr("plugins.reload"), x0 + S(192), y, S(140), panel);
    y += S(30) + S(8);
    hPluginStatus_ = make_hint(L"", x0, y, width, panel, kPluginStatusLines);
    y += S(kPluginStatusLines * (kFontPt + 6)) + S(8);

    // What a plugin can see: always shown.
    const int lines = hint_lines(tr("plugins.privacy"), x0, width, panel);
    make_hint(tr("plugins.privacy"), x0, y, width, panel, lines);
    y += S(lines * (kFontPt + 6)) + S(6);
    make_web_link(kPluginDocLinkId, tr("plugins.doc_link"), x0, y, S(400), panel);
    const int bottom = card_end(panel, y + kCtrlH);
    populate_plugins();
    return bottom;
}

void EditorApp::populate_plugins() {
    if (!hPlugins_) return;
    set_check(hPlugins_, config_.plugins.enable);
    plugin_next_choice_ = config_.plugins.next;
    plugin_rank_choice_ = config_.plugins.rank;
    fill_plugin_combos();

    plugin_context_values_ = {0, 32, 64, 128, 256};
    const int chars = config_.plugins.context_chars;
    if (std::find(plugin_context_values_.begin(), plugin_context_values_.end(), chars) ==
        plugin_context_values_.end()) {  // set by hand in default.json
        plugin_context_values_.push_back(chars);
        std::sort(plugin_context_values_.begin(), plugin_context_values_.end());
    }
    SendMessageW(hPluginContext_, CB_RESETCONTENT, 0, 0);
    for (const int value : plugin_context_values_) {
        const std::wstring item = value == 0 ? std::wstring(tr("plugins.context_none"))
                                             : filled(tr("plugins.context_chars"),
                                                      {{L"{0}", std::to_wstring(value)}});
        combo_add(hPluginContext_, item.c_str());
        if (value == chars) {
            combo_set_index(hPluginContext_,
                            static_cast<int>(SendMessageW(hPluginContext_, CB_GETCOUNT, 0, 0)) - 1);
        }
    }
    update_plugin_controls();
}

// Built-in first, then every valid plugin with the capability. A chosen one that is gone or
// broken stays listed, so opening this page never changes the settings.
void EditorApp::fill_plugin_combos() {
    const plugin::HostOptions paths = plugin::HostOptions::for_user();
    plugin_next_ids_ = {std::string()};
    plugin_rank_ids_ = {std::string()};
    std::vector<std::wstring> next_names = {tr("plugins.builtin")};
    std::vector<std::wstring> rank_names = {tr("plugins.builtin")};
    for (const std::string& id : plugin::list_plugin_ids(paths.plugins_dir)) {
        plugin::Manifest manifest;
        std::string error;
        if (!plugin::load_manifest(paths.plugins_dir, id, &manifest, &error)) continue;
        if (manifest.next) {
            plugin_next_ids_.push_back(id);
            next_names.push_back(plugin_label(id));
        }
        if (manifest.rank) {
            plugin_rank_ids_.push_back(id);
            rank_names.push_back(plugin_label(id));
        }
    }
    const auto fill = [](HWND combo, std::vector<std::string>& ids, std::vector<std::wstring>& names,
                         const std::string& chosen) {
        if (std::find(ids.begin(), ids.end(), chosen) == ids.end()) {
            ids.push_back(chosen);
            names.push_back(filled(tr("plugins.missing"), {{L"{0}", one_line(chosen, 64)}}));
        }
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        for (const std::wstring& name : names) combo_add(combo, name.c_str());
        combo_set_index(combo, static_cast<int>(std::find(ids.begin(), ids.end(), chosen) - ids.begin()));
    };
    fill(hPluginNext_, plugin_next_ids_, next_names, plugin_next_choice_);
    fill(hPluginRank_, plugin_rank_ids_, rank_names, plugin_rank_choice_);
}

void EditorApp::read_plugins() {
    if (!hPlugins_) return;
    config_.plugins.enable = get_check(hPlugins_);
    config_.plugins.next = plugin_next_choice_;
    config_.plugins.rank = plugin_rank_choice_;
    const int index = combo_index(hPluginContext_);
    if (index >= 0 && index < static_cast<int>(plugin_context_values_.size())) {
        config_.plugins.context_chars = plugin_context_values_[index];
    }
}

void EditorApp::update_plugin_controls() {
    const BOOL on = get_check(hPlugins_);
    EnableWindow(hPluginNext_, on);
    EnableWindow(hPluginRank_, on);
    EnableWindow(hPluginContext_, on);
    show_plugin_status();
}

void EditorApp::show_plugin_status() {
    if (!hPluginStatus_) return;
    std::wstring text;
    if (get_check(hPlugins_)) {
        const nlohmann::json status = read_status(plugin::HostOptions::for_user().status_path);
        if (!plugin_next_choice_.empty()) text = status_line(plugin_next_choice_, status);
        if (!plugin_rank_choice_.empty() && plugin_rank_choice_ != plugin_next_choice_) {
            if (!text.empty()) text += L"\n";
            text += status_line(plugin_rank_choice_, status);
        }
        if (text.empty()) {
            text = tr("plugins.status_builtin");
        } else if (!plugin_next_choice_.empty() && !config_.laya.next_words) {
            text += L"\n";
            text += tr("plugins.next_words_off");
        }
    }
    SetWindowTextW(hPluginStatus_, text.c_str());
    InvalidateRect(hPluginStatus_, nullptr, TRUE);
}

// True when the plugin may be run: consented to already, or confirmed in the dialog now
// (`granted` is then set).
bool EditorApp::confirm_plugin(const std::string& id, bool* granted) {
    const plugin::HostOptions paths = plugin::HostOptions::for_user();
    const auto unusable = [&](const std::string& error) {
        const std::wstring message = filled(
            tr("plugins.unusable"), {{L"{0}", one_line(id, 64)}, {L"{1}", one_line(error, 400)}});
        MessageBoxW(hwnd_, message.c_str(), tr("window.title"), MB_OK | MB_ICONERROR);
        return false;
    };
    plugin::Manifest manifest;
    std::string error;
    std::string program;
    if (!plugin::load_manifest(paths.plugins_dir, id, &manifest, &error)) return unusable(error);
    if (plugin::consent_granted(paths.consent_path, manifest, &program)) return true;
    if (!plugin::resolve_command(manifest, install_dir(), &program, &error)) return unusable(error);

    // Shown whole: nothing the user consents to is cut off.
    const std::wstring command =
        one_line(plugin::command_line(program, manifest.command), kMostShownCommand + 1);
    std::wstring environment;
    for (const auto& [name, value] : manifest.env) {
        environment += L"\n    " + one_line(name, kMostShownCommand + 1) + L"=" +
                       one_line(value, kMostShownCommand + 1);
    }
    if (command.size() + environment.size() > kMostShownCommand) {
        return unusable("the command and environment are too long to show");
    }
    if (!environment.empty()) environment = L"\n" + std::wstring(tr("plugins.consent_env")) + environment;
    const std::wstring message = filled(tr("plugins.consent"),
                                        {{L"{name}", plugin_label(id)},
                                         {L"{command}", command},
                                         {L"{folder}", utf8_to_wstr(manifest.folder)},
                                         {L"{env}", environment}});
    if (MessageBoxW(hwnd_, message.c_str(), tr("plugins.consent_title"),
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return false;
    }
    // What was shown is what is consented to: the manifest as read before the dialog.
    if (!plugin::grant_consent(paths.consent_path, manifest, program)) {
        MessageBoxW(hwnd_, tr("plugins.consent_failed"), tr("window.title"), MB_OK | MB_ICONERROR);
        return false;
    }
    if (granted) *granted = true;
    return true;
}

// The server restarts the plugins (and reads manifests and consents again): "reload".
void EditorApp::restart_plugins() {
    if (!ensure_server_running()) return;
    Config disk;
    if (!read_config_files(disk, false)) return;
    const std::string patch = "{\"plugins\":{\"generation\":" +
                              std::to_string((disk.plugins.generation + 1) % 1000000) + "}}";
    unsigned long error_code = ERROR_SUCCESS;
    bool saved = false;
    {
        WaitCursor wait;
        saved = patch_user_config(patch, nullptr, &error_code, 1500, L"", kPatchTimeoutMs);
    }
    if (!saved) {
        log_problem("settings", "reloading the plugins failed: " + windows_error_text(error_code));
        MessageBoxW(hwnd_, tr("plugins.reload_failed"), tr("window.title"), MB_OK | MB_ICONERROR);
    }
}

// Posted from a drop-down list: a dialog is not opened inside its notification.
void EditorApp::apply_plugin_choice(int control_id) {
    const bool next = control_id == kPluginNextId;
    HWND combo = next ? hPluginNext_ : hPluginRank_;
    if (!combo || SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) return;
    // Copies: the dialog runs a message loop, in which the lists may be made again.
    const std::vector<std::string> ids = next ? plugin_next_ids_ : plugin_rank_ids_;
    const std::string before = next ? plugin_next_choice_ : plugin_rank_choice_;
    const int index = combo_index(combo);
    if (index < 0 || index >= static_cast<int>(ids.size()) || ids[index] == before) return;
    const std::string id = ids[index];
    (next ? plugin_next_choice_ : plugin_rank_choice_) = id;  // what a rebuild would show
    bool granted = false;
    if (!id.empty() && !confirm_plugin(id, &granted)) {
        (next ? plugin_next_choice_ : plugin_rank_choice_) = before;
        read_plugins();
        fill_plugin_combos();
    }
    read_plugins();
    if (granted) restart_plugins();
    show_plugin_status();
}

// The switch turned on, or "Reload": ask about chosen plugins that are new or have changed.
bool EditorApp::confirm_chosen_plugins() {
    const std::string next = plugin_next_choice_;
    const std::string rank = plugin_rank_choice_;
    bool granted = false;
    if (!next.empty()) confirm_plugin(next, &granted);
    // Asked once when one plugin has both parts (declined: not asked again).
    if (!rank.empty() && rank != next) confirm_plugin(rank, &granted);
    return granted;
}

bool EditorApp::handle_plugin_command(int control_id, int notification) {
    switch (control_id) {
    case kPluginsEnableId:
        if (notification == BN_CLICKED) {
            read_plugins();
            update_plugin_controls();
            if (get_check(hPlugins_) && confirm_chosen_plugins()) restart_plugins();
            show_plugin_status();
        }
        return true;
    case kPluginNextId:
    case kPluginRankId:
        if (notification == CBN_SELCHANGE || notification == CBN_CLOSEUP) {
            PostMessageW(hwnd_, kPluginChosenMessage, static_cast<WPARAM>(control_id), 0);
        }
        return true;
    case kPluginContextId:
        return true;
    case kPluginFolderId:
        if (notification == BN_CLICKED) {
            const std::wstring folder = utf8_to_wstr(plugin::HostOptions::for_user().plugins_dir);
            CreateDirectoryW(folder.c_str(), nullptr);
            ShellExecuteW(hwnd_, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return true;
    case kPluginReloadId:
        if (notification == BN_CLICKED) {
            read_plugins();
            fill_plugin_combos();
            if (get_check(hPlugins_)) confirm_chosen_plugins();
            restart_plugins();
            show_plugin_status();
        }
        return true;
    default:
        return false;
    }
}

}  // namespace settings
}  // namespace cxxime
