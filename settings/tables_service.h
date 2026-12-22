// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #76: the shape-code tables of the "Languages & input" page without a window
// (dev/design/issue62/phase1/impl_shape.md §2.7, settings/SHAPE_DESIGN.zh-CN.md §2, §5, §7).
// web_api_tables.cc puts it behind the page's messages; test/settings/tables_service_test.cc tests
// it on a folder of its own.
//
// Where a table's files are (Places; the layout of engine/include/cxxime/table_files.h):
//   <user data>\tables\<id>\source\     the imported file as it was (+ its .schema.yaml and the
//                                        files its import_tables name); "shape_tables" file / schema
//                                        name them as "tables/<id>/source/<name>"
//   <user data>\tables\<id>.user.tsv / .learning.tsv / .order.tsv / .disabled.tsv   zhiyi-server's
//                                        user files of the table (table_user_files)
//   <user data>\tables\<id>.words.tsv    the table's own words made in Settings (造词),
//                                        "code<Tab>text" lines; Wubi 86: words_wubi.tsv and
//                                        words_wubi_hant.tsv in the user data folder
//   <local data>\tables\<id>.dict.bin / .dict.idx / .json   the compiled table (table_compiler.h),
//                                        made again by zhiyi-server when missing or out of date
// Deleting a table moves tables\<id>\ and its user and words files to the Recycle Bin and removes
// its compiled files.
//
// The config side works on a Config (the window's draft or the saved one): "shape_tables", the
// table's options under methods.<l>.table:<id>, and the language's method list (an import adds it
// at the end, ticked; a delete takes it out and keeps the method in use ticked).

#ifndef CXXIME_SETTINGS_TABLES_SERVICE_H_
#define CXXIME_SETTINGS_TABLES_SERVICE_H_

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/input_methods.h>
#include <cxxime/table_source.h>
#include <cxxime/table_word_code.h>

namespace cxxime {

struct DictionaryManifest;

namespace settings {
namespace tables {

struct Places {
    std::string user_dir;   // the user data folder (tables\ goes under it)
    std::string cache_dir;  // the compiled tables' folder
};
// user_data_dir() and local_data_dir()\tables.
Places default_places();
// The places the page uses: a test's (set_places_for_test), else default_places().
Places current_places();
void set_places_for_test(const Places* places);  // nullptr: the default again

// <user_dir>\tables\<id>\ and its source\ (with the trailing \).
std::string table_folder(const Places& places, const std::string& id);
std::string source_folder(const Places& places, const std::string& id);
std::string cache_prefix(const Places& places, const std::string& id);  // <cache_dir>\<id>
// The words file of a table method ("wubi" / "table:<id>"); "" for any other method.
std::string words_path(const Places& places, Language language, const std::string& method);

// ---- Import

// A file read for the preview (and the import that follows it).
struct Inspection {
    std::string path;
    TableSourceResult result;
    TableSource source;
};
Inspection inspect(const std::string& path, const TableLimits& limits);
// The drawer's preview: {format, encoding, alphabet, maxCodeLen, entries, selkey, extraSelect
// [[key, candidate]...] (Rime key_binder's), name,
// headLines[<=6] "code<Tab>text", scriptGuess {lang, percent}, badLines {count, first: [{file,
// line, reason}]}, unreadableLines, warnings: [...]}; or {error: {code, detail}} when it cannot be
// imported (code: table_source_error_name).
nlohmann::json preview_json(const Inspection& inspection);

// What was left out of the file, for the preview and after a reimport: {badLines, unreadableLines,
// warnings} as in preview_json; {} for a refused file unless its bad lines are the reason (then
// preview_json has them too, next to "error").
nlohmann::json skipped_json(const Inspection& inspection);

// A table name of at most input::kMaxTableNameBytes, cut at a whole character.
std::string fit_name(std::string name);

// A name the page never shows (a commercial scheme's, SHAPE_DESIGN §2): an imported table named so
// gets the default name instead.
bool blocked_name(const std::string& name);

struct Imported {
    bool ok = false;
    std::string error;   // "read" / a table_source_error_name / "copy" / "compile"
    std::string detail;
    ShapeTable table;
    TableOptions options;  // the 13 options as the file gives them
    int old_max_code_len = 0;  // reimport: the longest code the old file gave (0: not known)
};

// Off the window thread: a new id (from the file name, none of `taken` nor a folder already under
// tables\), the files copied to tables\<id>\source\, the compiled table written. `name` "" =
// the file's own name, or `default_name` ({0} = `number`) when it has none or a blocked one; a long
// one is cut (fit_name).
// Nothing is left behind when it fails.
Imported import_table(const Places& places, const Inspection& inspection, Language language, const std::string& name,
                      const std::string& default_name, int number, const std::vector<std::string>& taken);
// The same file again for table `old` (tables.reimport): the id, name, language and options stay;
// the old source files go to `recycle` (empty: the Recycle Bin) once the new ones are in.
Imported reimport_table(const Places& places, const ShapeTable& old, const Inspection& inspection,
                        bool short_code_first, const std::function<bool(const std::wstring&)>& recycle);

// The options a table's file gives (table_files.h table_file_options), with a free key for
// temporary pinyin when ` is a code key (none free: temporary pinyin off).
TableOptions file_options(const nlohmann::json& meta);
// The compiled table's .json; null when it is missing or does not read.
nlohmann::json read_meta(const Places& places, const std::string& id);

// ---- The config

// Adds an imported table: "shape_tables", its options, the end of its language's list, ticked.
void add_table(Config& config, const Imported& imported);
// After a reimport: the entry's file, schema, entries and sha256; and the longest code, when the
// setting still was the old file's own.
bool update_table(Config& config, const Imported& imported);
bool rename_table(Config& config, const std::string& id, const std::string& name);
// Takes the table out of "shape_tables", its options and its language's lists; the method in use
// moves to the first ticked one, and a language left without a ticked method ticks its first.
bool remove_table(Config& config, const std::string& id);
// The table `id` of the config, or nullptr.
const ShapeTable* find_table(const Config& config, const std::string& id);
// The merge patch that writes `after`'s languages, methods and shape_tables over the saved file
// whose settings are `before` (a table's options that went are null). It always writes them, so
// the file's old keys and its "methods" then agree (InputMethodsConfig::in_user_file).
nlohmann::json config_patch(const Config& before, const Config& after);

// ---- Delete, export

// tables\<id>\ and tables\<id>.*.tsv to `recycle` (empty: the Recycle Bin), the compiled files
// removed. False when one of them is there and could not be moved.
bool delete_files(const Places& places, const std::string& id, const std::function<bool(const std::wstring&)>& recycle);

// The dictionary of a table method: an imported one's compiled table, a built-in one's from the
// manifest (Wubi 86: wubi_dict; Traditional Wubi 86: wubi_hant_dict; table:<id>: table_<id>_dict
// and table_<id>_meta). Empty paths when it has none.
struct TableFiles {
    std::string dict;
    std::string meta;  // "" for Wubi 86
    bool wubi86 = false;
};
TableFiles table_files(const Places& places, const DictionaryManifest* manifest, Language language,
                       const std::string& method);

// "code<Tab>text<Tab>weight" lines of the dictionary and then the table's own words (weight 0),
// UTF-8 with a header line.
bool export_tsv(const TableFiles& files, const std::string& words_file, const std::string& out_path, std::string* error);
// An imported table's own file to `out_path`; the other files it came with (schema, imported
// tables) next to it under their names, in the same sub-folders, unless such a file is there already
// or cannot be written (*skipped counts them).
bool export_original(const Places& places, const ShapeTable& table, const std::string& out_path, int* skipped,
                     std::string* error);

// ---- The table's own words (造词)

struct TableWord {
    std::string code;
    std::string text;
};
std::vector<TableWord> read_words(const std::string& path);
bool write_words(const std::string& path, const std::vector<TableWord>& words);

// What a word's code is made with: the table's code keys, its longest code, its rule (none: the
// code is typed by hand) and its characters' codes.
struct WordCoder {
    std::string alphabet;
    int max_code_length = 0;
    std::optional<TableEncoder> encoder;
    TableCharacterCodes codes;
};
bool load_word_coder(const TableFiles& files, WordCoder* coder);

enum class WordError {
    kNone,
    kText,     // empty, too long, a tab or a line break
    kCode,     // a key that is not a code key, or longer than the table's codes
    kNoRule,   // no code given and the table has no rule for words
    kNoCode,   // the rule gives nothing (a character without a code)
    kExists,   // the same code and text are there
    kMissing,  // delete: not there
};
const char* word_error_name(WordError error);
// The code of `text` by the table's rule; "" when there is none (see WordError).
std::string word_code(const WordCoder& coder, const std::string& text, WordError* error);
// Adds `text` with `code` ("" = the rule's) to `words`.
WordError add_word(const WordCoder& coder, std::vector<TableWord>& words, const std::string& text,
                   const std::string& code);
WordError remove_word(std::vector<TableWord>& words, const std::string& text, const std::string& code);

}  // namespace tables
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_TABLES_SERVICE_H_
