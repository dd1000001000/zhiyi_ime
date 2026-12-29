// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The settings' state without a window (dev/settings_web/DESIGN.md §2, §11 step 0): the draft the
// pages edit and the copy last read from or written to the files, picking up changes made
// elsewhere (refresh_config), and the General page's settings as a table of JSON paths with their
// checks and the rules that gray rows out. The pages (web_api.cc) use it, so the rules are tested
// without a window (test/settings/settings_view_model_test.cc).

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

// engine.input_style: "full", "wubi" or "shuangpin" from input_mode + pinyin_style.
std::string input_style_of(const Config& config);
// False (nothing changed) for any other value.
bool set_input_style(Config& config, const std::string& style);

// What a file read leaves to Settings to settle: the window's theme (settings_theme.h).
void normalize_loaded(Config& config);

// Issue #62: two input_methods (Config::input_methods) the same, as the user file would hold them
// (whether they are written there apart).
bool same_input_methods(const InputMethodsConfig& left, const InputMethodsConfig& right);
// Config's flat fields from input_methods, as a file read leaves them (input_methods.h
// load_input_methods): Simplified full pinyin's settings, Simplified shuangpin's scheme, Wubi's
// four options, English words' correction and spaces.
void flat_from_input_methods(Config& config);

// The files as read again (`disk`), keeping every setting the pages changed since the last load
// (`page` differs from `before`); the five switch keys move together so a merge never repeats a
// key; the languages and methods (input_methods) move as one. This was EditorApp::refresh_config's
// KEEP_PAGE_EDIT list.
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

// engine.emoji_candidates, engine.slash_symbols, laya.rank, laya.compose, laya.promote_position (1 / 2),
// laya.exact_pinyin_first, laya.next_words, laya.intel_npu, ui.settings_theme, ui.language, startup.autostart.
// Input methods and their settings (shuangpin and aux-code schemes, English correction and
// spaces, mixed input) are input:: paths since #62, input_view_model.h.
const std::vector<std::string>& paths();

// The value of `path` (null for a path not on the page).
nlohmann::json value(const Config& config, const std::string& path);
// {path: value} for every path.
nlohmann::json values(const Config& config);
// Grayed rows keep their value: laya.exact_pinyin_first needs laya.rank or laya.compose,
// laya.promote_position needs laya.rank. The three switches themselves never gray (issue #95: no master switch).
bool enabled(const Config& config, const std::string& path);
nlohmann::json enabled_map(const Config& config);

// What a value is checked against that only the program knows (the disk, the UI files).
struct SetContext {
    // A ui.language value other than "auto": a data/ui.<code>.json exists.
    std::function<bool(const std::string&)> language_ok;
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
