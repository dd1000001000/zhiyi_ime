// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Writing a shape table (issue #76, impl_shape.md §2.2): <prefix>.dict.bin (CXDIC v2, the code in
// the syllable_ids field as Wubi 86), <prefix>.dict.idx (the prefix index, version 2) and
// <prefix>.json (the table's properties), the same bytes as data/tools/dict_builder/table_index.py
// write_table (test/engine/table_compiler_test.cc compares them).
//
// Each file is written to a temporary name and moved over the old one; the .json is removed first
// and written last, so a reader that finds the .json finds the other two complete.

#ifndef CXXIME_TABLE_COMPILER_H_
#define CXXIME_TABLE_COMPILER_H_

#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/table_source.h>

namespace cxxime {

constexpr int kTableCompilerVersion = 1;  // table_index.py COMPILER_VERSION

// table_index.py write_table: entries in file order (the same code + text twice keep one entry,
// the first place and the higher weight); meta = the table's own fields; alphabet,
// max_code_length, entries, short_code_first and compiler_version are filled in. Candidate order
// under a prefix: shorter codes first when short_code_first, then weight (high first), then file
// order. *written (optional) gets the metadata written.
bool write_table(const std::string& output_prefix, const std::vector<TableSourceEntry>& entries,
                 const std::string& alphabet, const nlohmann::json& meta, bool short_code_first,
                 nlohmann::json* written, std::string* error);

struct TableCompileOptions {
    std::string id;    // a-z, 0-9 and _
    std::string name;  // "" = the file's name
    std::string lang;  // "zh_hans" or "zh_hant"
    bool short_code_first = true;
};

// The metadata of an imported table: id, name, lang, format, encoding, source {files:
// their paths from the first one's folder},
// source_sha256, keynames, selkey, extra_select_keys (key -> candidate 1-10), options_from_file (what the file sets of the 13 options),
// encoder (Rime's rules, or null), script_guess, skipped {bad_lines, unreadable_lines}, warnings.
nlohmann::json table_meta(const TableSource& source, const TableCompileOptions& options);

// read_table_source's result into <output_prefix>.*: table_meta + write_table. A Rime table with
// "sort: original" keeps its file order (all weights 0).
bool compile_table(const TableSource& source, const TableCompileOptions& options,
                   const std::string& output_prefix, nlohmann::json* written, std::string* error);

}  // namespace cxxime

#endif  // CXXIME_TABLE_COMPILER_H_
