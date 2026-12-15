// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The settings' state without a window (dev/settings_web/DESIGN.md §2, §11 step 0): the draft the
// pages edit and the copy last read from or written to the files, picking up changes made
// elsewhere (refresh_config), and the General page's settings as a table of JSON paths with their
// checks and the rules that gray rows out. The Win32 pages (editor_general_panel.cc) and the
// WebView2 pages (web_api.cc) both use it, so the rules are written once and tested
// (test/settings/settings_view_model_test.cc).

#ifndef CXXIME_SETTINGS_SETTINGS_VIEW_MODEL_H_
#define CXXIME_SETTINGS_SETTINGS_VIEW_MODEL_H_

#include <functional>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/scheme_package.h>

namespace cxxime {
namespace settings {

// engine.input_style: "full", "initials", "wubi", "shuangpin" or "shape" from input_mode + pinyin_style.
std::string input_style_of(const Config& config);
// False (nothing changed) for any other value.
bool set_input_style(Config& config, const std::string& style);

// What a file read leaves to Settings to settle: the window's theme (settings_theme.h).
void normalize_loaded(Config& config);

// The files as read again (`disk`), keeping every setting the pages changed since the last load
// (`page` differs from `before`); the five switch keys move together so a merge never repeats a
// key. This was EditorApp::refresh_config's KEEP_PAGE_EDIT list.
Config merge_page_edits(const Config& disk, const Config& page, const Config& before);

class SettingsDraft {
public:
    // A fresh read of the files: the pages show it and nothing is unapplied.
    void load(Config loaded);
    // The files read again: changes made elsewhere come in, the pages' edits stay.
    void refresh(Config disk);
    // Saved: what the pages show is what the files hold.
    void applied() { loaded_ = draft_; }
    void revert() { draft_ = loaded_; }
    Config& draft() { return draft_; }
    const Config& draft() const { return draft_; }
    Config& loaded() { return loaded_; }
    const Config& loaded() const { return loaded_; }
    // Anything at all differs from the files (any page).
    bool dirty() const;

private:
    Config draft_;
    Config loaded_;
};

// The General page (INVENTORY §3.1): its settings by the paths of default.json.
namespace general {

// engine.input_style, engine.shuangpin_scheme, advanced.aux_code, advanced.aux_code_scheme,
// english.word_mode, english.correction, engine.auto_space, english.mixed_in_sentence,
// engine.emoji_candidates, engine.slash_symbols, laya.enable, laya.exact_pinyin_first,
// laya.next_words, ui.settings_theme, ui.language, startup.autostart.
const std::vector<std::string>& paths();

// The value of `path` (null for a path not on the page).
nlohmann::json value(const Config& config, const std::string& path);
// {path: value} for every path.
nlohmann::json values(const Config& config);
// Grayed rows keep their value: laya.exact_pinyin_first needs the built-in model or a rank /
// compose plugin, laya.next_words the built-in model or a next plugin.
bool enabled(const Config& config, const std::string& path);
nlohmann::json enabled_map(const Config& config);

// What a value is checked against that only the program knows (the disk, the UI files).
struct SetContext {
    // A ui.language value other than "auto": a data/ui.<code>.json exists.
    std::function<bool(const std::string&)> language_ok;
    // A scheme id the dropdown lists (built-in, imported, or the configured one kept as "not found").
    std::function<bool(SchemeKind, const std::string&)> scheme_ok;
};

enum class SetError { kNone, kUnknownPath, kWrongType, kBadValue, kDisabled };
// Sets `path` in `config` when `value` is good for it; else `config` is unchanged.
SetError set(Config& config, const std::string& path, const nlohmann::json& value, const SetContext& context);
const char* error_code(SetError error);  // "unknown_path", "wrong_type", ...

// The paths whose value differs between the two, in paths() order.
std::vector<std::string> dirty_paths(const Config& draft, const Config& loaded);

}  // namespace general

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SETTINGS_VIEW_MODEL_H_
