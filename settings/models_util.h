// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The parts of the Models page (web_api_models.cc, models_services.cc) that need no window: the plugin id
// made from a folder or archive name, which scenarios a plugin is chosen for, the derived
// plugins.enable, what a failed delete puts back, the order in which a deleted plugin's folder (and
// then its data folder) reaches the Recycle Bin, what a plugin's status line says (A1), whether a
// consent may be saved for the package the dialog was about and in which order the dialog reads it
// (N3), and the text filling the page's strings use. Header only, so a test can use it without the
// settings window.

#ifndef CXXIME_SETTINGS_MODELS_UTIL_H_
#define CXXIME_SETTINGS_MODELS_UTIL_H_

#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/context_budget.h>
#include <cxxime/voice_files.h>

namespace cxxime {
namespace settings {
namespace models {

// CON, PRN, AUX, NUL, COM1-9, LPT1-9, with or without an extension: not usable as a folder name.
inline bool is_device_name(const std::string& name) {
    std::string base = name.substr(0, name.find('.'));
    for (char& c : base) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (base == "con" || base == "prn" || base == "aux" || base == "nul") return true;
    return base.size() == 4 && (base.compare(0, 3, "com") == 0 || base.compare(0, 3, "lpt") == 0) &&
           base[3] >= '1' && base[3] <= '9';
}

inline bool is_id_letter_or_digit(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

// The id a folder or archive name gives a plugin (UTF-8 in): lower-case ASCII, every other
// character a '-', runs of '-' made one, a first letter or digit, no trailing '.' or '-', at most
// 64 characters; "plugin" when nothing is left or the name is a Windows device name. The result
// always passes plugin::valid_plugin_id (and the skin id rule).
inline std::string derive_plugin_id(const std::string& name) {
    std::string id;
    for (unsigned char byte : name) {
        char c = static_cast<char>(byte);
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        const bool keep = is_id_letter_or_digit(c) || c == '.' || c == '_' || c == '-';
        if (!keep) c = '-';
        if (c == '-' && !id.empty() && id.back() == '-') continue;
        id.push_back(c);
    }
    std::size_t first = 0;
    while (first < id.size() && !is_id_letter_or_digit(id[first])) ++first;
    id.erase(0, first);
    if (id.size() > 64) id.resize(64);
    while (!id.empty() && (id.back() == '.' || id.back() == '-')) id.pop_back();
    if (id.empty() || is_device_name(id)) return "plugin";
    return id;
}

// `base`, else base-2, base-3 ... the first that `exists` does not know; every one is a valid id.
template <typename Exists>
std::string unused_plugin_id(const std::string& base, Exists exists) {
    if (!exists(base)) return base;
    for (int n = 2; n < 10000; ++n) {
        const std::string suffix = "-" + std::to_string(n);
        std::string head = base.substr(0, 64 - suffix.size());
        while (!head.empty() && (head.back() == '.' || head.back() == '-')) head.pop_back();
        if (head.empty()) head = "plugin";
        const std::string candidate = head + suffix;
        if (!exists(candidate)) return candidate;
    }
    return base;
}

// The plugin ids the five scenarios use, each once, in the page's order (选词, 组句, 联想, 翻译, 语音).
inline std::vector<std::string> distinct_chosen(const Config::PluginsConfig& plugins) {
    std::vector<std::string> ids;
    for (const std::string* id :
         {&plugins.rank, &plugins.compose, &plugins.next, &plugins.translate, &plugins.voice}) {
        if (id->empty()) continue;
        bool seen = false;
        for (const std::string& known : ids) seen = seen || known == *id;
        if (!seen) ids.push_back(*id);
    }
    return ids;
}

// The same rule as plugin::valid_plugin_id (server/src/plugin_manifest.cc), kept here so this header
// needs no server code: [a-z0-9][a-z0-9._-]{0,63}. The engine treats a scenario whose id is not
// well formed as served by the built-in model (the host ignores such an id).
inline bool well_formed_plugin_id(const std::string& id) {
    if (id.empty() || id.size() > 64 || !is_id_letter_or_digit(id.front())) return false;
    for (const char c : id) {
        if (!is_id_letter_or_digit(c) && c != '.' && c != '_' && c != '-') return false;
    }
    return true;
}

// A plugin is chosen for a scenario whose id is `id`: plugins.enable and a well-formed id. As in
// the engine (plugin_chosen): consent, a missing folder and crashes do not change the choice.
inline bool plugin_chosen_for(const Config::PluginsConfig& plugins, const std::string& id) {
    return plugins.enable && well_formed_plugin_id(id);
}

// plugins.enable follows the choices: any scenario with a plugin turns the plugins on, none
// turns them off.
inline bool derived_enable(const Config::PluginsConfig& plugins) {
    return !plugins.next.empty() || !plugins.rank.empty() || !plugins.compose.empty() ||
           !plugins.translate.empty() || !plugins.voice.empty();  // F3: translation and voice too
}

// What the page shows for the three scenarios: with plugins.enable off (an old config that kept
// the ids while its master switch was off) the engine uses the built-in model, so the page shows
// "not used" in all three, and a later Apply does not turn the plugin on by itself.
inline Config::PluginsConfig shown_plugins(const Config::PluginsConfig& plugins) {
    if (plugins.enable) return plugins;
    Config::PluginsConfig shown = plugins;
    shown.next.clear();
    shown.rank.clear();
    shown.compose.clear();
    shown.translate.clear();  // F3: the two new rows the same way
    shown.voice.clear();
    return shown;
}

// A Win32 error that a folder move gives while a process that has just been told to stop still
// holds the folder: ERROR_ACCESS_DENIED (5), ERROR_SHARING_VIOLATION (32), ERROR_LOCK_VIOLATION
// (33). The move is tried again for a few seconds. Numbers, so this header needs no windows.h.
inline bool is_busy_error(unsigned long error) { return error == 5 || error == 32 || error == 33; }

inline bool uses_plugin(const Config::PluginsConfig& plugins, const std::string& id) {
    return !id.empty() && (plugins.next == id || plugins.rank == id || plugins.compose == id ||
                           plugins.translate == id || plugins.voice == id);
}

// `id` is chosen for a scenario, or kept for translation / voice while that is off (plugins.*_paused,
// 2026-12-10): a delete or an update must take it out of both.
inline bool names_plugin(const Config::PluginsConfig& plugins, const std::string& id) {
    return uses_plugin(plugins, id) ||
           (!id.empty() && (plugins.translate_paused == id || plugins.voice_paused == id));
}

// "Not used" in every scenario that named `id` (the paused translation / voice choices too); true when
// something changed.
inline bool clear_plugin(Config::PluginsConfig* plugins, const std::string& id) {
    bool changed = false;
    for (std::string* choice : {&plugins->next, &plugins->rank, &plugins->compose, &plugins->translate,
                                &plugins->voice, &plugins->translate_paused, &plugins->voice_paused}) {
        if (!id.empty() && *choice == id) {
            choice->clear();
            changed = true;
        }
    }
    return changed;
}

// The merge patch that clears the scenarios of `disk` naming `id` and raises the generation (the
// server restarts the plugins). The generation counts 0..999999 and wraps to 0; a hand-written
// value outside that range (negative, 1000000 and more, up to INT_MAX) goes to 0 too, so the result
// is never negative, never overflows and always differs from its argument.
inline int next_generation(int generation) {
    return (generation < 0 || generation >= 999999) ? 0 : generation + 1;
}

inline std::string clear_patch(const Config::PluginsConfig& disk, const std::string& id) {
    std::string patch = "{\"plugins\":{";
    const auto field = [&](const char* key, const std::string& value) {
        if (!id.empty() && value == id) patch += std::string("\"") + key + "\":\"\",";
    };
    field("next", disk.next);
    field("rank", disk.rank);
    field("compose", disk.compose);
    field("translate", disk.translate);
    field("voice", disk.voice);
    field("translate_paused", disk.translate_paused);  // 2026-12-10: a paused choice goes too
    field("voice_paused", disk.voice_paused);
    patch += "\"generation\":" + std::to_string(next_generation(disk.generation)) + "}}";
    return patch;
}

// The merge patch that puts plugin `id` back in the scenarios of `before` that named it (after an
// update or a failed delete took them out of use for a moment) and sets the generation.
// plugins.enable is written (true) only when `before` had it on: a plugin kept under a switched-off
// master switch (old config with ids left) must not be switched on by an undo. Ids only hold
// [a-z0-9._-], so they need no escaping.
inline std::string restore_patch(const Config::PluginsConfig& before, const std::string& id,
                                 int generation) {
    std::string patch = "{\"plugins\":{";
    bool any = false;
    const auto field = [&](const char* key, const std::string& value) {
        if (id.empty() || value != id) return;
        patch += std::string("\"") + key + "\":\"" + id + "\",";
        any = true;
    };
    field("next", before.next);
    field("rank", before.rank);
    field("compose", before.compose);
    field("translate", before.translate);
    field("voice", before.voice);
    const bool active = any;  // a paused choice alone never switches the plugins on
    field("translate_paused", before.translate_paused);
    field("voice_paused", before.voice_paused);
    if (active && before.enable) patch += "\"enable\":true,";
    patch += "\"generation\":" + std::to_string(generation) + "}}";
    return patch;
}

// What a delete that did not go through writes back (editor_models_panel.cc, remove_installed):
// `in_use` is true when the plugin was in the loaded or the saved config, so the delete took it out
// of use on the server first; then the choices of `before` (the saved config, else the loaded one)
// go back. "" when nothing was cleared, so there is nothing to undo. Never turns plugins.enable on
// when it was off (restore_patch).
inline std::string failed_delete_patch(const Config::PluginsConfig& before, bool in_use,
                                       const std::string& id, int generation) {
    if (!in_use) return std::string();
    return restore_patch(before, id, generation);
}

// What a delete that did not go through puts back (remove_installed): the server patch of
// failed_delete_patch, and the window's two copies as they were before the delete, unsaved choices
// included (SU-DEL-09: a plugin chosen but not applied is not in use on the server, yet the delete
// cleared it in the window). When a patch was sent both copies take its generation.
struct FailedDeleteUndo {
    std::string server_patch;       // "" when the server was not asked
    Config::PluginsConfig config;   // the window's choices (what Apply saves)
    Config::PluginsConfig loaded;   // the copy of what the file held
};

inline FailedDeleteUndo failed_delete_undo(const Config::PluginsConfig& before,
                                           const Config::PluginsConfig& config_before,
                                           const Config::PluginsConfig& loaded_before, bool in_use,
                                           const std::string& id, int generation) {
    FailedDeleteUndo undo;
    undo.server_patch = failed_delete_patch(before, in_use, id, generation);
    undo.config = config_before;
    undo.loaded = loaded_before;
    if (!undo.server_patch.empty()) {
        undo.config.generation = generation;
        undo.loaded.generation = generation;
    }
    return undo;
}

// What became of a plugin's folder in a delete.
enum class FolderDelete {
    kAbsent,       // there was no folder: nothing to do
    kRecycled,     // in the Recycle Bin
    kNotMoved,     // still held by a process: left where it was, not given to the bin
    kNotRecycled,  // the bin refused or was declined: left_at says where the folder is now
};

struct FolderDeleteResult {
    FolderDelete outcome = FolderDelete::kAbsent;
    std::wstring left_at;  // the folder's place when it was not recycled
};

// Sends `plugins_dir`\`id` to the Recycle Bin under its own name, so that "Restore" in the bin puts
// back a folder the page lists again (SU-DEL-03; the skin delete does the same). The move to
// `.old-<id>` (the first free one of .old-<id>, .old-<id>-2, ...) only proves that no process holds
// the folder any more (`move` may retry while a stopping plugin lets go): the folder is moved back
// at once and then recycled. If that move back fails, the folder aside is recycled instead; if the
// bin refuses that too, it is moved home once more, else `left_at` names it. `exists(path)`,
// `move(from, to)` and `recycle(path)` do the work, so a test needs no disk.
template <typename Exists, typename Move, typename Recycle>
FolderDeleteResult recycle_plugin_folder(const std::wstring& plugins_dir, const std::wstring& id,
                                         Exists exists, Move move, Recycle recycle) {
    FolderDeleteResult result;
    std::wstring dir = plugins_dir;
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
    const std::wstring folder = dir + id;
    if (id.empty() || !exists(folder)) return result;
    std::wstring aside = dir + L".old-" + id;
    for (int n = 2; exists(aside) && n < 100; ++n) aside = dir + L".old-" + id + L"-" + std::to_wstring(n);
    result.left_at = folder;
    if (!move(folder, aside)) {
        result.outcome = FolderDelete::kNotMoved;
        return result;
    }
    std::wstring target = folder;
    if (!move(aside, folder)) target = aside;
    if (recycle(target)) {
        result.outcome = FolderDelete::kRecycled;
        result.left_at.clear();
        return result;
    }
    result.outcome = FolderDelete::kNotRecycled;
    result.left_at = target != folder && move(aside, folder) ? folder : target;
    return result;
}

// The data folder of plugin `id`: <data_dir>\<id> (plugin::HostOptions::data_dir, made by the server
// when it starts the plugin; the plugin writes there and its plugin.log is there). Empty when either is
// empty: never a folder to open or to delete then.
inline std::wstring plugin_data_folder(const std::wstring& data_dir, const std::wstring& id) {
    if (data_dir.empty() || id.empty()) return std::wstring();
    std::wstring folder = data_dir;
    if (folder.back() != L'\\' && folder.back() != L'/') folder += L'\\';
    return folder + id;
}

struct PluginDeleteResult {
    FolderDeleteResult folder;  // the plugin's own folder under the plugins folder
    FolderDeleteResult data;    // its data folder (kAbsent when it was not tried)
};

// A plugin's folder goes to the Recycle Bin (recycle_plugin_folder), then its data folder the same way
// (designer decision, round 4: plugin.log and what the plugin wrote go with it, and Restore in the bin
// brings them back). The data folder is tried only when the plugin's folder is gone (recycled, or
// absent already): a plugin that stays installed keeps its data. Nothing is tried without a data_dir.
template <typename Exists, typename Move, typename Recycle>
PluginDeleteResult recycle_plugin_and_data(const std::wstring& plugins_dir, const std::wstring& data_dir,
                                           const std::wstring& id, Exists exists, Move move, Recycle recycle) {
    PluginDeleteResult result;
    if (id.empty()) return result;
    result.folder = recycle_plugin_folder(plugins_dir, id, exists, move, recycle);
    const bool gone = result.folder.outcome == FolderDelete::kRecycled ||
                      result.folder.outcome == FolderDelete::kAbsent;
    if (gone && !data_dir.empty()) result.data = recycle_plugin_folder(data_dir, id, exists, move, recycle);
    return result;
}

// What a plugin's status line says about its state (status_line in editor_models_panel.cc).
enum class PluginLineState {
    kInvalid,           // plugin.json is missing or has a problem (or the folder is gone)
    kChecking,          // its consent is being checked on another thread (N3 hashes every file)
    kNotUsed,           // no consent that covers it as it is now, and no scenario chooses it
    kNeedsConsent,      // no consent that covers it as it is now, and a scenario chooses it
    kConsentWithdrawn,  // A1: the consent went away while it ran; it runs until the next reload
    kHost,              // consented: the state the server wrote to plugin_status.json
    kNeedsVoiceAck,     // F3: consented, chosen for voice, and only the voice confirmation is missing
};

// `checked`: whether the consent was checked yet (Settings does it on a worker thread); `granted`:
// whether the consent on record covers the plugin as it is now (N3: every file of its folder), only
// meaningful when checked. `withdrawn` and `host_state`: the plugin's entry in plugin_status.json
// ("consent_withdrawn": true, "state"). Decision A1 (2026-12-06): a plugin whose consent is withdrawn
// while it runs keeps running until the next reload and the user is told, so while the server says it
// is still running or starting the line says that, not "needs your confirmation"; once it no longer
// runs (a reload, a restart) it is a plugin that needs consent like any other. A stale flag next to a
// consent given again does not count: a granted consent shows the server's state.
inline PluginLineState plugin_line_state(bool valid, bool checked, bool granted, bool chosen,
                                         bool withdrawn, const std::string& host_state) {
    if (!valid) return PluginLineState::kInvalid;
    const bool still_runs = host_state == "running" || host_state == "starting";
    if (withdrawn && still_runs && !(checked && granted)) return PluginLineState::kConsentWithdrawn;
    if (!checked) return PluginLineState::kChecking;
    if (granted) return PluginLineState::kHost;
    return chosen ? PluginLineState::kNeedsConsent : PluginLineState::kNotUsed;
}

// F3 (10.2 rule 3): the same, with the server's "needs_voice_ack": true of the plugin's entry. A consented
// plugin that only lacks the voice confirmation says so (the "confirm voice" button shows then).
inline PluginLineState plugin_line_state(bool valid, bool checked, bool granted, bool chosen, bool withdrawn,
                                         const std::string& host_state, bool needs_voice_ack) {
    const PluginLineState state = plugin_line_state(valid, checked, granted, chosen, withdrawn, host_state);
    return state == PluginLineState::kHost && needs_voice_ack ? PluginLineState::kNeedsVoiceAck : state;
}

// Decision N3 (2026-12-06): a consent covers the whole plugin package, every file in its folder
// (cxxime::plugin_package_digest, shared/include/cxxime/plugin_package_digest.h); any file added,
// removed or changed asks for it again. The consent dialog is built on the digest taken before it,
// and the consent is saved only when the digest taken after the user said yes is the same one:
// what was shown is what is consented to. `Digest` has `ok` and `hex` (cxxime::PackageDigest), so
// this header needs no shared code. An unreadable package (a link inside, a file that cannot be
// read, an empty folder) is never consented to.
template <typename Digest>
bool same_package(const Digest& shown, const Digest& now) {
    return shown.ok && now.ok && !shown.hex.empty() && shown.hex == now.hex;
}

// The steps of the consent dialog (editor_models_panel.cc, confirm_plugin).
enum class ConsentStep {
    kOnRecord,  // the consent on record covers the package as it is: nothing asked
    kStopped,   // the package cannot be read or plugin.json is unusable (the user was told)
    kDeclined,  // the user said no
    kYes,       // the user said yes (what the reading and asking gives; confirm_package goes on)
    kChanged,   // a file changed after the first digest: nothing saved
    kSaved,     // the consent was saved for the digest the dialog was built on
    kNotSaved,  // saving it failed
};

// The order of the consent dialog (N3, round-3 review): first the package digest, then plugin.json is
// read for the dialog (`read_and_ask(shown)`: also whether the consent on record covers `shown`, the
// dialog and the user's answer), then after "yes" the digest again, and the consent is saved for
// `shown` only when both digests agree (same_package). plugin.json is read after the first digest, so
// any change to it after the reading shows in the second one: the plugin.json the dialog showed is
// always part of the package the consent is saved for. A consent on record costs one digest.
template <typename Digest, typename Take, typename ReadAndAsk, typename Save>
ConsentStep confirm_package(Take take, ReadAndAsk read_and_ask, Save save) {
    const Digest shown = take();
    const ConsentStep asked = read_and_ask(shown);
    if (asked != ConsentStep::kYes) return asked;
    if (!same_package(shown, take())) return ConsentStep::kChanged;
    return save(shown) ? ConsentStep::kSaved : ConsentStep::kNotSaved;
}

// The size of a plugin package in the consent dialog: "0 KB", whole KB (rounded up) below 1 MB,
// then MB and from 1 GB on GB with one decimal ("12.3 MB", "2.0 GB"). The units read the same in
// both languages.
inline std::wstring size_text(std::uint64_t bytes) {
    constexpr std::uint64_t kKb = 1024;
    constexpr std::uint64_t kMb = kKb * 1024;
    constexpr std::uint64_t kGb = kMb * 1024;
    if (bytes < kMb) return std::to_wstring((bytes + kKb - 1) / kKb) + L" KB";
    const bool giga = bytes >= kGb;
    const std::uint64_t unit = giga ? kGb : kMb;
    const std::uint64_t tenths = (bytes * 10 + unit / 2) / unit;  // bytes < 2^60: no overflow in practice
    return std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10) + (giga ? L" GB" : L" MB");
}

// `text` with each {key} replaced, in one pass: what is put in is never looked at again (a
// plugin's name cannot stand in for the command).
inline std::wstring filled(const std::wstring& text,
                           std::initializer_list<std::pair<const wchar_t*, std::wstring>> values) {
    std::wstring result;
    for (std::size_t i = 0; i < text.size();) {
        bool replaced = false;
        for (const auto& entry : values) {
            const std::size_t length = std::wcslen(entry.first);
            if (text.compare(i, length, entry.first) != 0) continue;
            result += entry.second;
            i += length;
            replaced = true;
            break;
        }
        if (!replaced) result += text[i++];
    }
    return result;
}

// ---- F4 (dev/skin_model_plugin_design/v4/F4_context_per_role_design.md 5.1): the "context" boxes. ----

inline bool is_context_space(wchar_t c) { return c == L' ' || c == 0x3000 || c == 0x0009; }

// The number typed in a "context" box. ES_NUMBER can be got around by pasting, so: spaces around are
// dropped, full-width digits count as digits, an empty box or any other character keeps `previous`, and
// more than kMaxContext is kMaxContext (a long run of digits cannot overflow).
constexpr int kMaxContext = 1024;  // cxxime::kMaxContextChars (context_budget.h)
inline int parse_context_edit(const std::wstring& text, int previous) {
    std::size_t first = 0;
    std::size_t last = text.size();
    while (first < last && is_context_space(text[first])) ++first;
    while (last > first && is_context_space(text[last - 1])) --last;
    if (first == last) return previous;
    long long value = 0;
    for (std::size_t i = first; i < last; ++i) {
        wchar_t c = text[i];
        if (c >= 0xFF10 && c <= 0xFF19) c = static_cast<wchar_t>(L'0' + (c - 0xFF10));  // full-width digit
        if (c < L'0' || c > L'9') return previous;
        value = value * 10 + (c - L'0');
        if (value > kMaxContext) value = kMaxContext + 1;  // stays small: only "more than the most" matters
    }
    return value > kMaxContext ? kMaxContext : static_cast<int>(value);
}

// True when a "context" box holds nothing (or only spaces).
inline bool context_text_blank(const std::wstring& text) {
    for (const wchar_t c : text) {
        if (!is_context_space(c)) return false;
    }
    return true;
}

// The number a "context" box stands for while it reads `text` (on EN_CHANGE, and when the page is read for
// Apply). Each box keeps a committed number: the one it was filled with, had when it got the focus, or was
// applied. An empty box stands for that committed number, so deleting "256" digit by digit ends at 256, not
// at the 2 the last keystroke left; a number counts as parse_context_edit reads it; anything else (pasted)
// keeps `current`.
inline int context_box_value(const std::wstring& text, int current, int committed) {
    if (context_text_blank(text)) return committed;
    return parse_context_edit(text, current);
}

// The text a box should show when it loses the focus, for the number it stands for (an empty box: the
// committed number, "0128": "128"); empty when it shows that already.
inline std::wstring context_box_text_on_leave(const std::wstring& text, int value) {
    const std::wstring shown = std::to_wstring(value);
    return text == shown ? std::wstring() : shown;
}

// What a row of the page says under its number (5.1, D2: shown, never confirmed).
enum class ContextNote {
    kNone,        // the built-in model serves it and can use the whole number
    kBuiltinCap,  // the built-in model serves it and uses only about the last `builtin_chars`
    kPlugin,      // a plugin serves it: "up to N characters go to this plugin"
    kPluginNone,  // a plugin serves it and gets nothing (N = 0)
};
inline ContextNote context_note(bool plugin, int chars, int builtin_chars) {
    if (plugin) return chars <= 0 ? ContextNote::kPluginNone : ContextNote::kPlugin;
    return chars > builtin_chars ? ContextNote::kBuiltinCap : ContextNote::kNone;
}

// Programs opened before this version read at most about 170 characters (the old message's 2 x 255 bytes),
// and nothing changes for them while a role reads no more than it did with the settings as loaded. So the
// page says a restart is needed only when a role that runs (role_read_units: what the TSF module reads for
// it, 0 when nothing runs for it, as context_read_units judges) now reads more than
// max(170, what it read with `loaded`): not for the default 256 of next words, nor for a number already
// saved, nor for a built-in role raised above its cap.
constexpr int kOldReadChars = 170;
inline bool context_needs_restart(const Config& loaded, const Config& now) {
    for (const ContextRole role :
         {ContextRole::kRank, ContextRole::kCompose, ContextRole::kNext, ContextRole::kTranslate}) {
        const int before = role_read_units(loaded, role);
        if (role_read_units(now, role) > (before > kOldReadChars ? before : kOldReadChars)) return true;
    }
    return false;
}

// ---- F3 (dev/skin_model_plugin_design/v4/F3_translate_voice_plugins_design.md): translation and voice ----

// The page's rows, in this order (11.1): 选词, 组句, 联想, 翻译, 语音.
constexpr int kScenarioRows = 5;
constexpr int kTranslateRow = 3;
constexpr int kVoiceRow = 4;

// What a plugin's manifest declares (plugin::Manifest::declares, not what this host runs), for the consent
// dialog (10.2 rule 1): one part for each capability, the voice part by its mode.
struct ConsentDeclares {
    bool next = false;
    bool rank = false;
    bool compose = false;
    bool translate = false;
    bool voice = false;
    bool voice_stream = false;     // voice.mode "stream" (else "final")
    bool voice_cloud = false;      // voice.cloud
    bool translate_cloud = false;  // translate.cloud
};

// The string keys of the consent dialog's "it receives" part, in this order: next words, word choice,
// composition, translation, voice (by its mode), "it says it uses the network" when a capability it
// declares says "cloud", and "the text before the caret includes what you committed" when any text goes out.
inline std::vector<const char*> consent_parts(const ConsentDeclares& d) {
    std::vector<const char*> parts;
    if (d.next) parts.push_back("models.consent_next");
    if (d.rank) parts.push_back("models.consent_rank");
    if (d.compose) parts.push_back("models.consent_compose");
    if (d.translate) parts.push_back("models.consent_translate");
    if (d.voice) parts.push_back(d.voice_stream ? "models.consent_voice_stream" : "models.consent_voice_final");
    if ((d.voice && d.voice_cloud) || (d.translate && d.translate_cloud)) parts.push_back("models.consent_cloud");
    if (d.next || d.rank || d.compose || d.translate) parts.push_back("models.consent_caret_note");
    return parts;
}

// The voice confirmation (10.2 rule 3, confirm_voice in editor_models_panel.cc).
enum class VoiceAck { kNotNeeded, kGranted, kDeclined };

// Whether plugin `id` needs the voice confirmation now: it is the voice row's choice, its main consent
// holds for the consent record `consent_hash` (plugin::consent_hash of the package as it is), and the voice
// confirmation on record (`acked`, Consent::voice_ack) is not for that record.
inline bool voice_ack_needed(const std::string& voice_choice, const std::string& id, bool main_consent,
                             const std::string& acked, const std::string& consent_hash) {
    return !id.empty() && voice_choice == id && main_consent && !consent_hash.empty() && acked != consent_hash;
}

// Whether the row that was changed goes back to its earlier choice (apply_choice): a declined main consent
// always; a declined voice confirmation only when the row is the voice row (choosing X for translation while
// X is also the voice choice keeps the translation row).
inline bool restore_after_consent(bool main_consent, VoiceAck voice, bool row_is_voice) {
    return !main_consent || (voice == VoiceAck::kDeclined && row_is_voice);
}

// Whether an item of a row can be chosen: in the voice row only a plugin whose voice mode this host runs
// (plugin::voice_mode_supported); listed with "(needs a newer Zhiyi)" otherwise (section 3).
inline bool choice_selectable(bool voice_row, bool mode_runs_here) { return !voice_row || mode_runs_here; }

// The Learning page's target languages (11.3): one with its language pack installed, or one the chosen
// translation plugin's manifest lists (translate.targets).
inline bool target_offered(bool pack_installed, bool translate_plugin, const std::vector<std::string>& targets,
                           const std::string& target) {
    if (pack_installed) return true;
    if (!translate_plugin) return false;
    for (const std::string& known : targets) {
        if (known == target) return true;
    }
    return false;
}

// ---- 2026-12-08 (user): the translation and voice rows are the one place for those models ----
//
// Each of the two rows is a list: "not used", the recommended built-in models (translation: the offline
// translator V5; voice: SenseVoice-Small and Qwen3-ASR-0.6B) and the installed plugins that declare the
// capability. The row is the one source of truth for turning the feature on: "not used" is off. The config
// keeps its old keys (learning.translator, voice.enable, voice.model, plugins.translate, plugins.voice); these
// functions read a row from them as the engine acts on them, and write a row back consistently.

// The rows' values for what is not a plugin. They start with '@', so they are never plugin ids.
constexpr char kRowOff[] = "@off";
constexpr char kRowTranslator[] = "@translator";  // the offline translator (V5)
constexpr char kRowSenseVoice[] = "@sensevoice";
constexpr char kRowQwen[] = "@qwen";

inline bool is_builtin_row_value(const std::string& value) { return !value.empty() && value[0] == '@'; }

// The plugin a row value names; "" for "not used" and the built-in models.
inline std::string row_plugin(const std::string& value) {
    return is_builtin_row_value(value) ? std::string() : value;
}

// The translation row as the engine acts on `config` now: the chosen plugin (master switch on), else the
// offline translator when it runs (learning.translator on with a device, session_manager's
// translator_enabled), else "not used".
inline std::string translate_row_value(const Config& config) {
    const std::string plugin = shown_plugins(config.plugins).translate;
    if (!plugin.empty()) return plugin;
    return config.mt_enable && !config.mt_device.empty() ? kRowTranslator : kRowOff;
}

// The voice row: "not used" while voice input is off; else the chosen plugin (master switch on), else the
// built-in model voice.model names.
inline std::string voice_row_value(const Config& config) {
    if (!config.voice_enable) return kRowOff;
    const std::string plugin = shown_plugins(config.plugins).voice;
    if (!plugin.empty()) return plugin;
    return voice::parse_voice_model(config.voice_model) == voice::VoiceModel::kQwen ? kRowQwen : kRowSenseVoice;
}

// Writes the translation row into `config` (the Win32 window: its row still has "not used"). "Not used" turns the
// translation off and keeps a chosen plugin as the paused choice (set_feature_enabled, 2026-12-10: the WebView2
// window's switch does the same, so the two windows agree); the offline translator turns it on only when it is
// downloaded (`installed`, as before: a missing model is never switched on); a plugin is chosen and
// learning.translator goes off (the plugin translates, the switch is no second source). Choosing anything but
// "not used" drops the paused choice. plugins.enable is left to the caller (derived_enable).
inline void write_translate_row(Config* config, const std::string& value, bool installed);

// Writes the voice row: "not used" = voice input off, a chosen plugin kept as the paused choice; a built-in model
// = on (only when that model is downloaded) with voice.model set; a plugin = on, chosen. voice.model keeps the
// model last chosen otherwise. Anything but "not used" drops the paused choice.
inline void write_voice_row(Config* config, const std::string& value, bool installed);

// ---- 2026-12-10 (dev/settings_models_pages/DESIGN.md 4.1, user decisions section 8): the WebView2 window ----
//
// Translation and voice each have a switch on their own page (Learning, Voice) and a choice on the Models page
// (which model serves it). Switching off keeps a chosen plugin in plugins.translate_paused / voice_paused, which
// the engine never reads, so it gets nothing; switching on puts it back. Choosing never touches the switch.

enum class Feature { kTranslate, kVoice };

inline std::string& active_plugin(Config::PluginsConfig& plugins, Feature feature) {
    return feature == Feature::kTranslate ? plugins.translate : plugins.voice;
}
inline const std::string& active_plugin(const Config::PluginsConfig& plugins, Feature feature) {
    return feature == Feature::kTranslate ? plugins.translate : plugins.voice;
}
inline std::string& paused_plugin(Config::PluginsConfig& plugins, Feature feature) {
    return feature == Feature::kTranslate ? plugins.translate_paused : plugins.voice_paused;
}
inline const std::string& paused_plugin(const Config::PluginsConfig& plugins, Feature feature) {
    return feature == Feature::kTranslate ? plugins.translate_paused : plugins.voice_paused;
}

// The switch as the engine acts on `config`: translation = a chosen plugin (plugin_chosen_for) or
// learning.translator with a device (session_manager's translator_enabled); voice = voice.enable.
inline bool feature_on(const Config& config, Feature feature) {
    if (feature == Feature::kVoice) return config.voice_enable;
    return plugin_chosen_for(config.plugins, config.plugins.translate) || (config.mt_enable && !config.mt_device.empty());
}

// The built-in model's value for the feature: the translator, or the voice model voice.model names.
inline std::string builtin_choice(const Config& config, Feature feature) {
    if (feature == Feature::kTranslate) return kRowTranslator;
    return voice::parse_voice_model(config.voice_model) == voice::VoiceModel::kQwen ? kRowQwen : kRowSenseVoice;
}

// The current choice (3.1): on, the plugin of plugins.X; off, the paused one (or an id left in plugins.X); no
// plugin = the built-in model. Never "not used": the switch is not part of the choice.
inline std::string choice_value(const Config& config, Feature feature) {
    const Config::PluginsConfig shown = shown_plugins(config.plugins);
    const std::string& active = active_plugin(shown, feature);
    if (!feature_on(config, feature)) {
        const std::string& paused = paused_plugin(config.plugins, feature);
        if (!paused.empty()) return paused;
    }
    return active.empty() ? builtin_choice(config, feature) : active;
}
inline std::string translate_choice_value(const Config& config) { return choice_value(config, Feature::kTranslate); }
inline std::string voice_choice_value(const Config& config) { return choice_value(config, Feature::kVoice); }

// The switch (4.1): off moves a chosen plugin to plugins.X_paused (and learning.translator / voice.enable off); on
// moves it back, or turns the built-in model on. Translation's built-in model needs a device: an empty
// learning.translator_device gets `default_device` (written to the config, R4). True when the built-in translator
// was turned on (the caller times it on that device). Ids kept under a switched-off plugins.enable (an old file)
// are dropped first (shown_plugins), so a switch never wakes a plugin the page did not show; plugins.enable
// follows the choices (derived_enable).
inline bool set_feature_enabled(Config* config, Feature feature, bool on, const std::string& default_device = {}) {
    config->plugins = shown_plugins(config->plugins);
    std::string& active = active_plugin(config->plugins, feature);
    std::string& paused = paused_plugin(config->plugins, feature);
    bool builtin_translator = false;
    if (!on) {
        if (!active.empty()) paused = active;
        active.clear();
        if (feature == Feature::kTranslate) config->mt_enable = false;
        else config->voice_enable = false;
    } else {
        if (!paused.empty()) {
            active = paused;
            paused.clear();
        }
        if (feature == Feature::kVoice) {
            config->voice_enable = true;
        } else if (active.empty()) {
            config->mt_enable = true;
            if (config->mt_device.empty()) config->mt_device = default_device;
            builtin_translator = true;
        } else {
            config->mt_enable = false;  // the plugin translates
        }
    }
    config->plugins.enable = derived_enable(config->plugins);
    return builtin_translator;
}

// Only the choice (4.1, R7): a plugin goes to plugins.X while the feature is on, else to plugins.X_paused; a
// built-in model clears both (voice: voice.model names it). The switch stays as it is: choosing the built-in
// translator while translation is on turns learning.translator on (with `default_device` when none is set) and
// returns true (the caller times it); choosing a plugin then turns learning.translator off.
inline bool write_choice(Config* config, Feature feature, const std::string& value,
                         const std::string& default_device = {}) {
    const bool on = feature_on(*config, feature);
    config->plugins = shown_plugins(config->plugins);
    std::string& active = active_plugin(config->plugins, feature);
    std::string& paused = paused_plugin(config->plugins, feature);
    const std::string plugin = row_plugin(value);
    bool builtin_translator = false;
    if (!plugin.empty()) {
        (on ? active : paused) = plugin;
        (on ? paused : active).clear();
        if (feature == Feature::kTranslate && on) config->mt_enable = false;
    } else {
        active.clear();
        paused.clear();
        if (feature == Feature::kVoice) {
            config->voice_model = voice::voice_model_name(value == kRowQwen ? voice::VoiceModel::kQwen
                                                                            : voice::VoiceModel::kSenseVoice);
        } else if (on) {
            config->mt_enable = true;
            if (config->mt_device.empty()) config->mt_device = default_device;
            builtin_translator = true;
        }
    }
    config->plugins.enable = derived_enable(config->plugins);
    return builtin_translator;
}

// R6 (a model in use deleted, or "fix" on a plugin that is gone): another downloaded built-in model takes over
// (voice only: the one voice.model names first, then the other), the switch as it was; without one the feature
// goes off and the choice back to the built-in model. Never a plugin (its consent, and the data leaving Zhiyi).
// `installed(value)` says whether a built-in model (kRowTranslator, kRowSenseVoice, kRowQwen) is downloaded now.
// The value switched to, or "" when the feature went off.
template <typename Installed>
std::string fallback_choice(Config* config, Feature feature, Installed installed) {
    std::vector<std::string> candidates;
    if (feature == Feature::kTranslate) {
        candidates.push_back(kRowTranslator);
    } else {
        const std::string first = builtin_choice(*config, feature);
        candidates.push_back(first);
        candidates.push_back(first == kRowQwen ? kRowSenseVoice : kRowQwen);
    }
    for (const std::string& value : candidates) {
        if (!installed(value)) continue;
        const bool on = feature_on(*config, feature);
        config->plugins = shown_plugins(config->plugins);
        active_plugin(config->plugins, feature).clear();
        paused_plugin(config->plugins, feature).clear();
        if (feature == Feature::kVoice) {
            config->voice_model = voice::voice_model_name(value == kRowQwen ? voice::VoiceModel::kQwen
                                                                            : voice::VoiceModel::kSenseVoice);
        } else {
            config->mt_enable = on;
        }
        config->plugins.enable = derived_enable(config->plugins);
        return value;
    }
    set_feature_enabled(config, feature, false);
    paused_plugin(config->plugins, feature).clear();
    config->plugins.enable = derived_enable(config->plugins);
    return std::string();
}

// The Win32 rows' "not used": the feature off, the plugin the row showed kept as the paused choice (as
// set_feature_enabled). Only this feature's keys change: the Win32 caller has already written the other rows into
// `config` with the old plugins.enable and derives it afterwards, so set_feature_enabled's shown_plugins (which
// clears every row while plugins.enable is off) would drop a plugin just chosen on the word rows.
inline void pause_row(Config* config, Feature feature) {
    std::string& active = active_plugin(config->plugins, feature);
    std::string& paused = paused_plugin(config->plugins, feature);
    if (config->plugins.enable && !active.empty()) paused = active;  // an id under a switched-off enable was hidden
    active.clear();
    if (feature == Feature::kTranslate) config->mt_enable = false;
    else config->voice_enable = false;
}

inline void write_translate_row(Config* config, const std::string& value, bool installed) {
    if (value == kRowOff) return pause_row(config, Feature::kTranslate);
    config->plugins.translate_paused.clear();
    config->plugins.translate = row_plugin(value);
    config->mt_enable = value == kRowTranslator && installed;
}

inline void write_voice_row(Config* config, const std::string& value, bool installed) {
    if (value == kRowOff) return pause_row(config, Feature::kVoice);
    config->plugins.voice_paused.clear();
    config->plugins.voice = row_plugin(value);
    if (value == kRowSenseVoice || value == kRowQwen) {
        config->voice_model = voice::voice_model_name(value == kRowQwen ? voice::VoiceModel::kQwen
                                                                         : voice::VoiceModel::kSenseVoice);
        config->voice_enable = installed;
    } else {
        config->voice_enable = !config->plugins.voice.empty();
    }
}

}  // namespace models
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_MODELS_UTIL_H_
