// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The list pages of the WebView2 settings window without a window (dev/settings_web/DESIGN.md §11
// step 5; INVENTORY §3.2, §3.6, §3.7, §3.14): Skin (the skin list and the candidate box card),
// Phrases, Word lists + My words, and the scheme manager the General page opens. What the old Win32
// pages worked out in their window procedures is here as functions of data, so web_api_lists.cc only
// glues them to the messages and test/settings/lists_view_model_test.cc checks them. Texts are built
// with a Text function (the window's tr(), in UTF-8), with the same ui.*.json keys and placeholders.

#ifndef CXXIME_SETTINGS_LISTS_VIEW_MODEL_H_
#define CXXIME_SETTINGS_LISTS_VIEW_MODEL_H_

#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/custom_phrases.h>
#include <cxxime/scheme_package.h>
#include <cxxime/skin_manage.h>
#include <cxxime/skin_package.h>
#include <cxxime/word_list_control.h>

#include "scheme_choices.h"
#include "scheme_manager.h"
#include "settings_view_model.h"

namespace cxxime {
namespace settings {
namespace lists {

// A ui.*.json key -> its text in the interface language (UTF-8).
using Text = std::function<std::string(const std::string& key)>;

// `text` with each "{name}" of `values` replaced, in one pass: what is put in is never looked at
// again; a placeholder without a value is kept. Names are "0".."9" or words ("count", "name").
std::string fill(const std::string& text, const std::vector<std::pair<std::string, std::string>>& values);

// Text from a file the user or a skin author wrote, on one line: control characters, line breaks
// and direction overrides become spaces (editor_skin_panel.cc one_line).
std::string one_line(const std::string& utf8);

// ---------------------------------------------------------------- settings of these pages
// The candidate box card of the Skin page and the Phrases page's switches, as JSON paths (the box's
// look, light / dark / per mode, is chosen in the skin list: skin_use, skin_follow_patch below):
//   style.font_point     "xsmall" | "small" | "medium" | "large" | "xlarge" | "xxlarge"
//                        (10 / 12 / 14 / 17 / 20 / 25 pt)
//   style.layout         "vertical" | "horizontal"
//   style.pinyin_in_candidates   bool: the typed pinyin on a line above the candidates (#61)
//   style.expand_on_down   bool: Down opens the expanded candidate panel (#69); enabled only in
//                          the horizontal layout
//   engine.page_size     3 .. 10
//   phrases.enable, phrases.builtin_date, phrases.builtin_time, phrases.builtin_week   bool
const std::vector<std::string>& paths();
nlohmann::json value(const Config& config, const std::string& path);
// The three built-in phrases only while phrases are on (the Win32 page grayed them; they keep their
// value); style.expand_on_down only in the horizontal layout (it keeps its value too).
bool enabled(const Config& config, const std::string& path);
general::SetError set(Config& config, const std::string& path, const nlohmann::json& value);

inline constexpr int kFontXSmall = 10;
inline constexpr int kFontSmall = 12;
inline constexpr int kFontMedium = 14;
inline constexpr int kFontLarge = 17;
inline constexpr int kFontXLarge = 20;
inline constexpr int kFontXXLarge = 25;
inline constexpr int kMinPageSize = 3;
inline constexpr int kMaxPageSize = 10;

// ---------------------------------------------------------------- skins
// The candidate box a skin row shows in its preview: the base theme's colours (data/themes.json
// through config.preset_color_schemes), the skin's own over them ("#rrggbb").
struct SkinLook {
    std::string background, border, text, highlight_background, highlight_text;
};
SkinLook skin_look(const SkinEntry& entry, const Config& config);

// The switch at the top of the skin list, "follow Windows' light / dark mode" (user 2026-12-11):
// theme_follow_system without a skin. While it is on, skin_light / skin_dark name the skin of each
// mode ("" = the built-in look of that mode); a skin chosen while following wins over them.
bool skin_follows(const Config& config);
// The row that is the look of Windows' light (`dark` false) or dark mode while following: the
// mode's skin, else "@light" / "@dark".
std::string skin_mode_id(const Config& config, bool dark);

// The row of the list that is in use: "" while the switch above is on (the tags "light mode" /
// "dark mode" show each mode's look instead).
std::string skin_in_use(const Config& config);

// The rows of the list ({id, name, tags: [{text, kind}], detail, error, builtin, missing, canUse,
// canRename, canDelete, forLight, forDark, canLight, canDark, look}): the two built-in looks named
// by the page's texts, the user's and the packaged skins, the configured skin (while following:
// each mode's) kept as a "missing" row when its folder is gone, two of one name told apart by
// their folders (editor_skin_panel.cc populate_skin and the row drawing). forLight / forDark: the
// row is that mode's look while following (tagged); canLight / canDark: "light mode" / "dark
// mode" may choose it (a usable skin, or the built-in look of that mode).
nlohmann::json skin_rows(const std::vector<SkinEntry>& entries, const Config& config, bool english,
                         const Text& text);

// The name a rename starts from: the row's name without the " (folder)" that told two apart.
std::string skin_rename_start(const std::string& shown_name, const std::string& id);

// A skin diagnostic as the page shows it: the text in the interface language, then its place.
std::string skin_diagnostic_text(const SkinDiagnostic& item, bool english);

// What Use writes: the skin and its base theme (skin_manage.h). Use is there while the switch is
// off, so following Windows stays off (theme_follow_system false; user 2026-12-09 / 12-11).
struct SkinUse {
    SkinSelection selection;
    nlohmann::json patch;  // for patch_user_config
};
SkinUse skin_use(const SkinEntry& entry, const Config& config);

// What "light mode" / "dark mode" (`dark`) writes for a row while following: {"skin_light": id},
// "" for the built-in look of that mode; null for the other mode's built-in look.
nlohmann::json skin_mode_patch(const SkinEntry& entry, bool dark);

// What the switch writes. On: {"theme_follow_system": true, "skin": ""}; the per-mode skins are
// kept. Off: the look Windows' current mode shows (`system_light`) stays the one look, as Use writes
// it: that mode's skin when it is in `entries` and loads, else the built-in look of the mode.
nlohmann::json skin_follow_patch(bool on, const std::vector<SkinEntry>& entries, const Config& config,
                                 bool system_light);

// The line under the list for a row (editor_skin_panel.cc show_skin_status): a built-in look, a
// missing folder, a skin with errors (the server's last good version when it reported one), the
// crash guard's message, the first warning, else in use / press Use. While `following` (the switch
// on) the built-in, in-use (a mode's look) and press lines speak of the per-mode buttons. `skin` is
// load_skin's result; `reported` the server's skin_status.json when it is about this skin and the
// saved one, else null.
std::string skin_status_text(bool builtin, bool missing, bool in_use, bool following, const SkinLoadResult& skin,
                             const SkinStatus* reported, bool english, const Text& text);
// Why an import failed: the first error, else the archive's problem, else skin.import_unknown.
std::string skin_import_failed_text(const SkinImportResult& result, bool english, const Text& text);
// skin.import_done, and its first warning on the next line (SK-K4).
std::string skin_import_done_text(const SkinImportResult& result, bool english, const Text& text);

// ---------------------------------------------------------------- phrases
// At most this many rows are listed (more: the file, as the Win32 page said).
inline constexpr std::size_t kMaxPhraseRows = 150;

// The letters lower-cased (ASCII only), as the Win32 dialog's ES_LOWERCASE box.
std::string phrase_code(const std::string& typed);
// The text as phrases.ini keeps it: LF lines, no trailing blank lines or spaces.
std::string phrase_text(const std::string& typed);
// Why a phrase cannot be saved ("" = it can): phrases.err_code (is_valid_custom_phrase_code, not starting
// with u or v, which start U and V mode; `code_before`: the code of the phrase edited, which an import
// may have given such a start and which may stay), phrases.err_position (1..9), phrases.err_text (empty),
// phrases.err_too_long.
std::string phrase_problem(const CustomPhrase& phrase, const std::string& code_before = {});

// Rime's custom_phrase.txt when it reads more phrases, else Sogou's phrases.ini; `skips`: what that
// format's parser left out.
std::vector<CustomPhrase> parse_any_phrase_file(const std::string& bytes, PhraseSkips* skips = nullptr);
// What an import says: phrases read and added, then the entries skipped by reason, if any (#97).
std::string phrases_imported_text(std::size_t added, std::size_t read, const PhraseSkips& skips, const Text& text);
// The same for a file no phrase could be read from.
std::string phrases_not_imported_text(const PhraseSkips& skips, const Text& text);
// Sogou's phrases.ini in UTF-16LE with its BOM (as Sogou writes it), or Rime's custom_phrase.txt
// (`rime`), whose leaves out multi-line and date phrases (`skipped`).
std::string export_phrases(const std::vector<CustomPhrase>& phrases, bool rime, std::size_t* skipped);
// A path ending in .txt is Rime's format (the save dialog's second type adds it).
bool export_as_rime(const std::wstring& path);

// phrases.ini: read (missing = none) and written whole through a temporary file (the server never
// reads half of it), UTF-8 with a BOM.
bool read_phrase_file(const std::wstring& path, std::vector<CustomPhrase>* phrases);
bool write_phrase_file(const std::wstring& path, const std::vector<CustomPhrase>& phrases);

// {total, more, rows: [{i, code, position, text, first}]}: the first kMaxPhraseRows; `text` the
// whole phrase (for the editor), `first` its first line cut to 40 characters (for the list).
nlohmann::json phrase_rows(const std::vector<CustomPhrase>& phrases, const Text& text);
// The phrase as a row describes it (the delete confirmation): "dh  第 1 位  13901234567".
std::string phrase_line(const CustomPhrase& phrase, const Text& text);

// ---------------------------------------------------------------- word lists, My words
inline constexpr std::size_t kShownGuessedWords = 40;
inline constexpr std::size_t kMyWordsPageSize = 100;

// Why a file was not imported (editor_word_list_panel.cc import_error_text).
std::string word_list_error_text(const WordListControlResult& result, const Text& text);
// A change of the lists failed: the storage text for a damaged index, else `fallback_key`.
std::string word_list_change_error(const WordListControlResult& result, const std::string& fallback_key,
                                   const Text& text);
// {mine: {present, enabled, count, detail}, lists: [{id, name, enabled, detail, guessed, format}]}
// (My words' two lists make one row).
nlohmann::json word_lists_json(const std::vector<WordListInfo>& lists, const Text& text);
// No word of the file to import: the dictionaries have them all, or why the others cannot be used.
std::string word_list_nothing_new_text(const WordListInfo& list, const Text& text);
// The question before an import (wordlists.preview with the file's numbers), then why lines were
// left out.
std::string word_list_preview_text(const WordListInfo& list, const Text& text);
// The words whose reading was worked out, as the Win32 message box listed them.
std::string guessed_words_text(const WordListInfo& list,
                               const std::vector<std::pair<std::string, std::string>>& words, const Text& text);

// Lines that are words (not empty, not a # comment): what the limit of 100 counts.
std::size_t word_line_count(const std::string& text);
// The box's text as the server takes it: LF line ends.
std::string word_box_text(const std::string& typed);
// The preview of the Add words box: {rows: [{line, text, reading, status, kind}], summary, added}
// (kind: added | known | invalid).
nlohmann::json my_words_preview_json(const std::vector<MyWordLineInfo>& lines, const Text& text);
// A page of My words: {rows: [{i, text, reading, language, chinese}], page, total, offset, more}.
nlohmann::json my_words_page_json(const std::vector<MyWordInfo>& words, std::size_t offset, std::uint64_t total,
                                  const Text& text);
// "invalid" problems in words (words.problem_*).
std::string my_word_problem_text(const std::string& problem, const Text& text);
// A failed set_reading in words.
std::string set_reading_error_text(const WordListControlResult& result, const Text& text);

// ---- My words to a file and back (issue #61). The file is the Add words box's own format, so
// the import reads it as typed lines: UTF-8 text, CRLF, `#` comment lines first (`header`, one
// "# " line each), then a word a line: Chinese "行长 hang zhang" (the reading kept; a word typed
// with Wubi only is written alone), English as it is ("machine learning"). `words` as the server
// lists them (newest first, Chinese before English): the file has each language oldest first,
// so an import adds them in the order they were added.
std::string my_words_export_text(const std::vector<MyWordInfo>& words, const std::string& header);
// A file's bytes as the box's text (decode_import_text), LF line ends.
std::string my_words_file_text(const std::string& bytes);
// That text in boxes one Add takes (at most kMaxMyWordLines word lines and kMaxMyWordTextBytes
// each, comments and empty lines left out); `too_long`: lines longer than a box, not sent.
std::vector<std::string> my_words_boxes(const std::string& text, std::size_t* too_long);

// ---------------------------------------------------------------- schemes (the scheme manager)
// "key: details" (scheme_manager.h's form of an error) in words.
std::string scheme_error_text(const std::string& error, const Text& text);
std::string scheme_issue_text(const SchemeIssue& issue, const Text& text);
std::string scheme_name(const scheme_manager::Entry& entry, const Text& text);
// The rows of the manager's list ({ref, name, source, version, author, license, state, stateKind,
// builtin, canExport, canDelete, canRecheck, hasFolder, inUse, details}); `in_use`: the values
// saved and chosen on the page.
nlohmann::json scheme_rows(const std::vector<scheme_manager::Entry>& entries, const std::vector<std::string>& in_use,
                           const Text& text);
std::string scheme_key_map_text(const scheme_manager::KeyMap& map, const Text& text);
// The General page's keyboard (2026-12-11), from the same key map: {ok, keys: {"v": {initials:
// ["zh"], finals: ["ui"]}, ...}, zeroKey}. A key's own letter is left out (b types b, a types a),
// ü forms are written with ü, and a ü form on the key of its u form (ve with ue) is left out.
// zeroKey: the key every zero-initial syllable (a, e, o ...) can start with when that is not the
// syllable's own first letter (Microsoft, Sogou, Smart ABC: "o"); empty when there is none (Xiaohe).
nlohmann::json scheme_keyboard_json(const scheme_manager::KeyMap& map);
std::string scheme_table_text(const scheme_manager::TableSummary& summary, const Text& text);
// A scheme's own block on the Languages & input page (DESIGN §3.8, schemes.info): its row (as
// scheme_rows, with deleteText) and, to show only, what its pack carries. `manifest`: null when it
// could not be read ("user", an old column file, a broken pack); `map`: a shuangpin scheme's
// compiled key map (its zero-initial codes are what the IME types), or null.
//   shuangpin: zeroInitials [[syllable, [codes]]], v / ve [keys of lü / lüe], aliases "standard" |
//              "own" (final_aliases_by_initial written or not), example {text, keys}
//   aux: maxCodeLen, alphabet, suggestedMatch ("last" | "any" | ""), hintColumn, example,
//        userFile (aux_user.<id>.tsv, its own supplement; "" for "user")
//   both: description, sourceUrl, file (the file it was converted from), user (the "user" table)
nlohmann::json scheme_info_json(const scheme_manager::Entry& entry, const SchemeManifest* manifest,
                                const scheme_manager::KeyMap* map, bool in_use, bool chinese, const Text& text);
// The re-check's result: the line and up to 12 issues.
std::string scheme_recheck_text(const scheme_manager::CheckResult& result, const Text& text);
// The delete question (scheme.delete_in_use with the default it falls back to).
std::string scheme_delete_question(const scheme_manager::Entry& entry, bool in_use, const Text& text);
std::string scheme_fallback_name(SchemeKind kind, const Text& text);
// An import that failed: its first error, the failure the report does not hold, or "not a pack".
std::string scheme_import_failed_text(const schemes::ImportResult& result, const Text& text);
// An import that went through: the line (chosen in a dropdown or not: its method's aux codes are
// off) and up to 8 warnings, files that were left out.
std::string scheme_import_done_text(const schemes::ImportResult& result, bool chosen, const Text& text);

}  // namespace lists
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_LISTS_VIEW_MODEL_H_
