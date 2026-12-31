// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #62: the settings of the "Languages & input" page without a window, as JSON paths with
// their checks, like general:: (settings_view_model.h). The languages the switch key cycles
// through, each language's methods, and each method's own settings (engine/include/cxxime/
// input_methods.h, docs/settings-guide.md "语言与每种输入方式的设置"):
//
//   languages.order / languages.cycle                  the language list and the ticked languages
//   languages.memory_scope                             shared ("global") or per application ("app")
//   languages.<l>.order / languages.<l>.methods        a language's method list and ticked methods
//   engine.input_style / english.word_mode /           the method each language uses now
//   languages.zh_hant.input_style
//   languages.zh_hant.variant (Traditional's punctuation: its own table, web_api_basic.cc)
//   methods.<l>.<m>.<field>                            one method's settings (paths(): the table)
//   methods.mixed.hans / .en / .hant / .space /        混输's own, shown on the page 高级模型; the last one
//     .expand_on_down                                  only in the horizontal layout
//
// Pinyin methods (full / shuangpin, both Chinese) also have shift_letter (PR #88: english | capital,
// what Shift+letter does with nothing typed) and tab_key (issue #96: cycle | lock, Tab moves through
// the candidates or fixes the highlighted one). Traditional's zhuyin has layout, mode, tone,
// initials_only (enabled while tone is "optional"), select_from, space, esc, tab_break; jyutping has
// initials_only, lazy, lazy_pairs (a list of the seven pair ids, enabled with lazy),
// colloquial_first, shift_letter and tab_key (ZHUYIN_JYUTPING_DESIGN §7, §11). Both: "restore defaults" only.
//
// Issue #76: a shape-code table method ("wubi", or an imported "table:<id>" of "shape_tables") has
// 13 settings: name (an imported table's "shape_tables" name; built-in tables keep theirs: shown
// disabled, ""), max_code_len (2-6), auto_commit_unique, commit_on_overflow,
// commit_before_empty_code (空码前顶屏), empty_code
// (hint / keep / clear), select_keys (digits / space_digits / custom; custom needs
// select_keys_custom first), select_keys_custom (1-10 different printable keys), short_code_first,
// words (words / chars), code_hint, pinyin_lookup, pinyin_lookup_key (one ASCII mark, enabled with
// pinyin_lookup). Only Simplified Wubi 86 also has sentence_input, which suspends automatic commits
// and empty-code handling. Wubi 86's max_code_len and short_code_first are shown only (disabled). The paths
// of imported tables come and go with them: paths(config, ...).
//
// l = zh_hans | en | zh_hant (Traditional only once its data is installed: hant_ready). The rules:
// at least one language and one method of each language stay ticked; a language's method in use
// is always ticked (unticking it moves "in use" to the first ticked method, choosing an unticked
// one ticks it); an order is the whole list in another order. Setting any of these marks
// input_methods for the user file (InputMethodsConfig::in_user_file) and keeps Config's flat
// fields Simplified full pinyin's settings, as a file read leaves them.
// Tested in test/settings/input_view_model_test.cc.

#ifndef CXXIME_SETTINGS_INPUT_VIEW_MODEL_H_
#define CXXIME_SETTINGS_INPUT_VIEW_MODEL_H_

#include <functional>
#include <cstddef>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/input_methods.h>
#include <cxxime/scheme_package.h>

#include "settings_view_model.h"

namespace cxxime {
namespace settings {
namespace input {

// A language's built-in methods in their default order (cxxime::builtin_methods: zh_hant's Wubi 86
// and built-in tables too; the page hides those whose files are not installed, view.input.hantMissing).
const std::vector<std::string>& known_methods(Language language);
// A language's methods as the config lists them (its order: the built-in ones and its imported
// tables).
std::vector<std::string> methods_of(const Config& config, Language language);
// The longest name an imported table may have, in bytes.
constexpr std::size_t kMaxTableNameBytes = 64;
// The page's "Import a table…" links (issue #76): on since Traditional is opened (IMPL P20,
// impl_shape.md S11). Off, the import drawer, the messages and the table panels work all the same.
constexpr bool kTableImportShown = true;
// The languages shown: Traditional only when its data is installed.
std::vector<Language> shown_languages(bool hant_ready);

// Every path of the page (above), Traditional's only when hant_ready; the first without imported
// tables (a default Config's).
std::vector<std::string> paths(bool hant_ready);
std::vector<std::string> paths(const Config& config, bool hant_ready);
// The value of `path` (null for a path not in paths()). languages.order / cycle list the shown
// languages only (cycle: the usable ones when only a hidden one is ticked).
nlohmann::json value(const Config& config, const std::string& path, bool hant_ready);
// A method's aux code options need its aux codes on, its fuzzy pairs its fuzzy pinyin on.
bool enabled(const Config& config, const std::string& path);

struct SetContext {
    bool hant_ready = false;
    // A scheme id the method's dropdown lists; `configured`: the method's value now (kept listed
    // as "not found" when it is gone).
    std::function<bool(SchemeKind kind, const std::string& value, const std::string& configured)> scheme_ok;
};
// Sets `path` when `value` is good for it (and the rules above); else `config` is unchanged.
general::SetError set(Config& config, const std::string& path, const nlohmann::json& value,
                      const SetContext& context);

// 混输 uses a dedicated shortcut. Its switch still uses the "mixed" marker in the saved languages.cycle.
bool mixed_ticked(const Config& config);
void tick_mixed(Config& config, bool on);

// The method a language uses now ("full", "words", ...).
std::string current_method(const Config& config, Language language);

// The page footer. "Copy settings from": between two pinyin methods (the shuangpin scheme only
// from shuangpin to shuangpin), or two table methods (not the name nor max_code_len; Wubi 86 keeps
// short_code_first); false (nothing changed) for methods of another kind or the same one.
bool copy_from(Config& config, Language language, const std::string& method, Language from_language,
               const std::string& from_method);
// "Restore defaults": the method's settings as in `defaults` (the program's data\default.json),
// a shuangpin method's scheme kept; Wubi 86 (either language) as data\default.json's Wubi 86.
// False for a method without settings (en.letters) and for an imported table (reset_table).
bool reset(Config& config, Language language, const std::string& method, const Config& defaults);
// An imported table's "restore defaults": the options its file gives (tables::file_options).
bool reset_table(Config& config, Language language, const std::string& method, const TableOptions& from_file);
// The rule "the method in use is ticked" after the ticks changed elsewhere (a table deleted).
void keep_method_in_use_ticked(Config& config, Language language);

// The schemes of a kind the methods use (the old key's value too; the methods' only once they
// are in the user file, before that they are the old key's copies), each once.
std::vector<std::string> scheme_refs(const Config& config, SchemeKind kind);
// Every method (and the old key) that uses `from` uses `to` (a deleted scheme's fallback).
void replace_scheme(Config& config, SchemeKind kind, const std::string& from, const std::string& to);
// The patch for zhiyi-server's config that does the same to the saved file `saved` (the old key,
// and each method's path when the file has "methods"); an empty object when nothing uses `from`.
nlohmann::json scheme_patch(const Config& saved, SchemeKind kind, const std::string& from, const std::string& to);

// The page's "now": {language, method, mixed}. `state`: input_state.json as zhiyi-server writes it
// ({"language": "zh_hans"} or, before 1.9, {"chinese_mode": true}); a language not shown or not
// ticked reads as the first ticked one. method: that language's method in use in `saved`. mixed: 混输 is in
// use: then only its own shortcut row is marked current. In per-app mode these
// fields describe the default for a new application. The global state has no bearing on it.
nlohmann::json now_json(const Config& saved, const nlohmann::json& state, bool hant_ready, bool mixed_ready = false);

// The Zhuyin panel's keyboard (ZHUYIN_JYUTPING_DESIGN §7) for `layout` of data\zhuyin_layouts.json
// (its text: `layouts_json`), in the form schemes.keys gives a shuangpin scheme's (settings/web/sp_keyboard.js):
// {"keys": {key: {"initials": [its symbol], "finals": [a 26-key layout's second symbol],
// "tones": [a tone key's mark: ˉ ˊ ˇ ˋ ˙]}}}. {"keys": {}} when the text or the layout does not read.
nlohmann::json zhuyin_keyboard(const std::string& layouts_json, const std::string& layout);

}  // namespace input
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_INPUT_VIEW_MODEL_H_
