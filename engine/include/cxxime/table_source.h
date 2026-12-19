// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Reading a shape (code) table file for import (issue #76, dev/design/issue62/phase1/impl_shape.md
// §2.3 and R2): Rime .dict.yaml (with its import_tables and .schema.yaml), .cin, or plain text
// "code<Tab>text[<Tab>weight]"; UTF-8 / UTF-16 / GBK / Big5. table_compiler.h writes what is read.
//
// Lines that cannot be used (a missing column, a code with other characters, a code longer than 6,
// an empty or too long text, an unreadable line) are skipped and counted; too many of them, no
// entries, too many entries, a pinyin dictionary or a case-sensitive table reject the whole file.

#ifndef CXXIME_TABLE_SOURCE_H_
#define CXXIME_TABLE_SOURCE_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

struct Config;

enum class TextEncoding { kUtf8, kUtf8Bom, kUtf16Le, kUtf16Be, kGbk, kBig5 };
const char* text_encoding_name(TextEncoding encoding);  // "utf-8", "utf-16le", "gbk", "big5", ...

// The bytes of a table file as UTF-8 (impl_shape.md §2.3): a BOM, else UTF-16 without one (every
// other byte zero), else strict UTF-8, else GBK or Big5, whichever gives more common characters.
// GBK / Big5 are decoded line by line; a line that is not valid in the chosen code page becomes
// one U+FFFD (the reader counts it as a bad line) and is counted in *unreadable_lines.
// Not the word lists' decode_text (word_list_read.cc), so their import stays as it was.
std::string decode_cjk_text(std::string_view bytes, TextEncoding* encoding,
                            std::size_t* unreadable_lines = nullptr);

enum class TableFormat { kRime, kCin, kPlain };
const char* table_format_name(TableFormat format);  // "rime", "cin", "plain"

// The import limits; from the config (tables.import_max_entries, tables.import_max_bad_ratio).
// A source file may have at most max_entries * kTableMaxBytesPerEntry bytes (64 MB for 1 000 000).
struct TableLimits {
    std::size_t max_entries = 1000000;
    double max_bad_ratio = 0.05;
};
constexpr std::uint64_t kTableMaxBytesPerEntry = 64;
TableLimits table_limits(const Config& config);

constexpr std::size_t kTableMaxCodeLength = 6;  // the prefix index packs 5 bits per key
constexpr std::size_t kTableMaxAlphabet = 31;   // packed value 0 means "no key"
constexpr std::size_t kTableMaxTextBytes = 64;
constexpr std::size_t kTableBadLinesKept = 5;  // the preview lists the first five

struct TableSourceEntry {
    std::string code;  // printable ASCII, lower case
    std::string text;  // UTF-8
    std::int32_t weight = 0;
};

struct TableBadLine {
    std::string file;  // the file name (not the path)
    std::size_t line = 0;  // 1-based
    std::string reason;    // "columns", "code_chars", "code_length", "code_keys", "text", "unreadable"
};

// Rime's encoder (造词: a word's code from its characters' codes), as data/tools/build_builtin_tables.py
// reads it: rules {length_equal | length_in_range [low, high], formula}, exclude_patterns,
// tail_anchor; stems = the files' stem column (text -> its stems, in file order).
struct TableEncoderRule {
    int length_low = 0;
    int length_high = 0;  // == length_low for length_equal
    bool range = false;   // written as length_in_range
    std::string formula;
};
struct TableEncoder {
    std::vector<TableEncoderRule> rules;
    std::vector<std::string> exclude_patterns;
    std::optional<std::string> tail_anchor;
    std::map<std::string, std::vector<std::string>> stems;
};

enum class TableSourceError {
    kNone,
    kRead,            // missing or unreadable file (detail: the path)
    kTooLarge,        // over the size limit (detail: the limit in bytes)
    kNotATable,       // no data lines at all / unknown layout
    kPinyin,          // a pinyin dictionary: codes with spaces, or Rime columns without code
    kCaseSensitive,   // codes differ only by case
    kTooManyKeys,     // more than 31 different code keys (detail: the count)
    kCodeTooLong,     // most bad lines are codes over 6 keys (detail: the longest)
    kTooManyBadLines, // over max_bad_ratio (detail: the first bad line number)
    kUnreadable,      // over max_bad_ratio, mostly lines the code page cannot read (detail: their count)
    kTooManyEntries,  // over max_entries (detail: the count)
    kEmpty,           // no usable entry
};
const char* table_source_error_name(TableSourceError error);

struct TableSource {
    TableFormat format = TableFormat::kPlain;
    TextEncoding encoding = TextEncoding::kUtf8;
    std::string name;                // Rime name / .cin %cname (else %ename); "" none
    std::vector<std::string> files;  // full paths: the file, its imported tables, the schema
    std::vector<TableSourceEntry> entries;  // file order; the same code + text may repeat
    std::string alphabet;  // the code keys: .cin %keyname / Rime speller/alphabet, else as they appear
    std::map<char, std::string> key_names;  // .cin %keyname
    std::string select_keys;  // .cin %selkey / Rime menu/alternative_select_keys, without code keys
    int max_code_length = 0;  // the longest code read
    int schema_max_code_length = 0;          // Rime speller/max_code_length; 0 none
    std::optional<bool> auto_select;         // Rime speller/auto_select
    bool sort_original = false;              // Rime sort: original (keep the file order)
    bool use_preset_vocabulary = false;      // Rime: the table wants Rime's word list
    std::optional<TableEncoder> encoder;     // Rime encoder rules
    std::size_t data_lines = 0;              // lines that were meant as entries
    std::size_t bad_line_count = 0;
    std::vector<TableBadLine> bad_lines;     // the first kTableBadLinesKept
    std::size_t unreadable_lines = 0;        // GBK / Big5 lines that did not decode
    std::size_t lowered_codes = 0;           // codes with capitals, read in lower case
    std::size_t uncoded_rows = 0;            // Rime rows without a code (left to the encoder), skipped
};

struct TableSourceResult {
    TableSourceError error = TableSourceError::kNone;
    std::string detail;  // see TableSourceError
    bool ok() const { return error == TableSourceError::kNone; }
};

// Reads a table file (UTF-8 path). The format comes from the name: *.dict.yaml (Rime; a
// *.schema.yaml given here reads its translator/dictionary), *.cin, anything else plain text.
// schema_path: Rime's .schema.yaml; "" looks for <name>.schema.yaml next to a .dict.yaml.
TableSourceResult read_table_source(const std::string& path, const std::string& schema_path,
                                    const TableLimits& limits, TableSource* source);

// Simplified or Traditional (impl_shape.md §2.3): up to 2000 single characters of the table,
// counted against the two common character lists; only a hint for the import preview.
struct TableScriptGuess {
    std::string lang;  // "zh_hans" or "zh_hant"
    int hans_percent = 0;  // of the sampled characters, Simplified-only / Traditional-only forms
    int hant_percent = 0;
    int sampled = 0;
};
TableScriptGuess guess_table_script(const std::vector<TableSourceEntry>& entries);

// The SHA-256 the compiled table remembers of its sources (data/tools/build_builtin_tables.py):
// sha256 over "<file name>\0<file sha256>\n" for each file in order. "" when a file is unreadable.
std::string table_sources_sha256(const std::vector<std::string>& paths);

}  // namespace cxxime

#endif  // CXXIME_TABLE_SOURCE_H_
