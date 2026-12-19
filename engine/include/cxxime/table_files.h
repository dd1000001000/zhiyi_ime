// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

// Issue #76 (impl_shape.md §2.6, S5): where a shape-code table method's files are and how the server
// opens one. Simplified Wubi 86 is the loaded runtime's own dictionary and is not opened here.
//
//   Wubi 86 (Traditional)  manifest roles wubi_hant_dict, wubi_hant_prefix_index
//   built-in table:<id>    manifest roles table_<id>_dict, table_<id>_index, table_<id>_meta
//   imported table:<id>    the source files in <user data>\tables\ ("shape_tables"), compiled into
//                          <local data>\tables\<id>.dict.bin / .dict.idx / .json; compiled again
//                          when that is missing or stale (another compiler version, other sources,
//                          short_code_first changed)
//
// User files: Simplified Wubi 86 user_wubi.tsv, learning_wubi.tsv, candidate_order_wubi.tsv,
// disabled_wubi.tsv, words_wubi.tsv; Traditional Wubi 86 the same with _wubi_hant; any other table
// tables\<id>.user.tsv, .learning.tsv, .order.tsv, .disabled.tsv, .words.tsv (all in the user data
// folder). The words file (造词) is the dictionary's TableWords (Dict::table_words), with the rule
// of table_words_encoder.

#ifndef CXXIME_TABLE_FILES_H_
#define CXXIME_TABLE_FILES_H_

#include <memory>
#include <optional>
#include <string>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/input_methods.h>
#include <cxxime/table_source.h>

namespace cxxime {

class Dict;
struct DictionaryManifest;

// The four user files of a table method, as names in the user data folder.
struct TableUserFiles {
    std::string user;      // words the user added
    std::string learning;  // candidates picked (调频)
    std::string order;     // candidate order set by hand
    std::string disabled;  // table entries removed
    std::string words;     // the table's own words (造词, table_words.h): words_wubi.tsv /
                           // words_wubi_hant.tsv, tables\<id>.words.tsv
};
TableUserFiles table_user_files(Language chinese, const std::string& method);

// <local data>\tables\<id> (no extension): the compiled cache of an imported table.
std::string imported_table_cache_prefix(const std::string& id);
// A file of "shape_tables" (relative to the user data folder, / or \) as a full path; "" when it
// is not a plain relative path (absolute, or with "..").
std::string imported_table_source_path(const std::string& relative);

// The cache of an imported table can be used: its .json says this compiler version and
// short_code_first, and the SHA-256 of the source files it names (next to `table.file`) is still
// the one it was compiled from. *meta (optional) gets the .json.
bool imported_table_cache_current(const ShapeTable& table, bool short_code_first, nlohmann::json* meta);
// Reads the source of an imported table and compiles it into its cache (limits from `config`).
bool compile_imported_table(const ShapeTable& table, const Config& config, bool short_code_first,
                            nlohmann::json* meta, std::string* error);

// The rule for a table's words (造词): Wubi 86's for "wubi", else the .json's "encoder" (none
// for a table without one).
std::optional<TableEncoder> table_words_encoder(const std::string& method, const nlohmann::json& meta);

// The options a table's file sets (its .json "options_from_file") over the defaults; the code is
// full at the table's longest code.
TableOptions table_file_options(const nlohmann::json& meta);

// A table method opened with its user files.
struct LoadedTable {
    std::shared_ptr<Dict> dict;
    TableTraits traits;         // code keys and longest code from the index, key names and select keys from the .json
    TableOptions file_options;  // used while the settings have none for the method
    std::string source_key;     // table_source_key when it was opened
};

// What a table method is opened from (files and the settings that change the compiled table); ""
// when nothing here can open it: not a table method, Simplified Wubi 86, an imported table not in
// "shape_tables" for that language, a built-in table or Traditional Wubi 86 without its manifest
// roles. Opened again when this changes.
std::string table_source_key(const Config& config, const DictionaryManifest& manifest, Language chinese,
                             const std::string& method);
// Opens a table method (compiling an imported table first when needed) with its user files; the
// user data folder's tables\ is made for them.
bool load_table(const Config& config, const DictionaryManifest& manifest, Language chinese,
                const std::string& method, LoadedTable* out, std::string* error);
// The configuration a table method types with: method_config, with the table file's options when
// the settings have none for the method, and the table's traits (apply_table_traits).
Config table_method_config(const Config& base, Language chinese, const std::string& method,
                           const LoadedTable& table);

}  // namespace cxxime

#endif  // CXXIME_TABLE_FILES_H_
