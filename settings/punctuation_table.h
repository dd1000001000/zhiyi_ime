// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The Advanced page's custom punctuation table (docs/punctuation.md, issue #43) without a window:
// what the Win32 table window (editor_punctuation.cc) did to its copy of config.punctuation, for
// the WebView2 drawer (web_api_basic.cc). The drawer edits a copy (sent back and forth as the
// "punctuation.keys" JSON of default.json); OK puts it into the draft with config.set, saved with
// Apply. Tested in test/settings/basic_view_model_test.cc.
//
// Issue #62 (owner 2026-12-18): one table per language (Simplified punctuation.keys, Traditional
// punctuation.zh_hant.keys, English punctuation.en.keys), each over its own defaults
// (engine default_punctuation): the functions below take the language's defaults.

#ifndef CXXIME_SETTINGS_PUNCTUATION_TABLE_H_
#define CXXIME_SETTINGS_PUNCTUATION_TABLE_H_

#include <optional>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/punct_types.h>

namespace cxxime {
namespace settings {
namespace punct {

using Keys = std::vector<PunctuationKeyConfig>;

// The table's columns.
enum class Column { kKey, kHalf, kFull, kJoin };
bool column_of(const std::string& name, Column* column);  // "key", "half", "full", "join"

// default.json's form: [{"key": "[", "half": "【", "full": ["“", "”"], "join_code": true}, ...]
nlohmann::json keys_json(const Keys& keys);
// The same, strictly: false for anything config.cc would drop or change (not an array, a key
// that is not a custom punctuation key, a value Settings would not accept, a key twice, an entry
// that sets nothing).
bool keys_from_json(const nlohmann::json& value, Keys* keys);

// A cell as typed: one value, or two separated by spaces (ASCII, tab or U+3000) for a pair;
// nullopt when it is not a value Settings accepts.
std::optional<PunctEntry> parse_cell(const std::string& text);
// What a cell shows: "【", a pair as "“ ”".
std::string cell_text(const PunctEntry& entry);

// The table for the drawer: {"rows": [{"key", "half", "full", "join": "code"|"commit"|"page",
// "changed": {"key", "half", "full", "join"}}], "count": <keys changed>}. A page key (Keys >
// Candidate pages) shows "page" in its In pinyin column: it pages while candidates are shown.
nlohmann::json table_json(const PunctMapping& defaults, const Keys& keys, char page_up, char page_down);

// A cell typed (half or full width): false when the text is not a value (nothing changes); blank
// text puts the default back. The table's own value is no setting.
bool edit_cell(const PunctMapping& defaults, Keys& keys, char key, bool full, const std::string& text);
// The In pinyin column the other way; false for a page key (its cell does nothing).
bool toggle_join(const PunctMapping& defaults, Keys& keys, char key, char page_up, char page_down);
// A cell's default back (on the key: the whole row).
void reset_cell(Keys& keys, char key, Column column);

// "Copy from…": the keys that make a language whose defaults are `to_defaults` type what `from`
// (another language's whole table, language_punctuation) types, cell by cell.
Keys copy_keys(const PunctMapping& from, const PunctMapping& to_defaults);

// Traditional's two presets (engine apply_hant_punctuation_preset: " ' [ ] { } half width), one
// click in its language panel. hant_preset: the one the keys are on ("corner", "curly"), or
// "custom" when those keys type something else. apply_hant_preset: false for an unknown preset.
std::string hant_preset(const PunctMapping& file_table, const Keys& hant_keys);
bool apply_hant_preset(const PunctMapping& file_table, const std::string& preset, Keys& hant_keys);

}  // namespace punct
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_PUNCTUATION_TABLE_H_
