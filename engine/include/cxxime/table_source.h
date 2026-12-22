// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Reading a shape (code) table file for import (issue #76, dev/design/issue62/phase1/impl_shape.md
// §2.3 and R2): Rime .dict.yaml (with its import_tables and .schema.yaml), .cin, fcitx / 小小输入法 /
// 极点 text tables (a header, then [Data] / [数据] / [Text]), ibus-table (BEGIN_TABLE), or plain text
// "code<Tab>text[<Tab>weight]" / "code text text ..."; UTF-8 / UTF-16 / GB18030 / Big5.
// table_compiler.h writes what is read.
//
// Lines that cannot be used (a missing column, a code with other characters, a code longer than 6,
// an empty or too long text, an unreadable line, a code that differs from another only by case, a
// code that starts with a key that needs Shift) are skipped and counted; of a line with several words or codes
// only the unusable ones. Too many of them, no entries, too many entries, a pinyin dictionary or a Rime
// file whose columns read wrong (numbers as codes) reject the whole file. Rows whose code uses a key
// outside the declared code keys, and rows that differ from another only by case, are skipped as in
// Rime and do not count against the bad-line ratio; only when they are most rows is the file refused.
// Rows that start with a Shift key and lines read in part do not count against it either.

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
// one U+FFFD (the reader counts it as a bad line) and is counted in *unreadable_lines. Lines that
// end with CR alone (old Mac files) end with LF in the result.
// The word lists and phrases read their files with it too (import_text.h).
// utf8_bad_ratio: UTF-8 with a smaller share of broken lines stays UTF-8 (TableLimits).
std::string decode_cjk_text(std::string_view bytes, TextEncoding* encoding,
                            std::size_t* unreadable_lines = nullptr, double utf8_bad_ratio = 0.01);

enum class TableFormat { kRime, kCin, kPlain, kFcitx, kIbus, kYong, kJidian };
// "rime", "cin", "plain", "fcitx", "ibus", "yong" (小小输入法), "jidian" (极点)
const char* table_format_name(TableFormat format);

// The import limits; from the config (tables.import_max_entries, tables.import_max_bad_ratio,
// tables.import_utf8_bad_ratio, tables.import_full_code_share). A source file may have at most max_entries * kTableMaxBytesPerEntry
// bytes (64 MB for 1 000 000).
struct TableLimits {
    std::size_t max_entries = 1000000;
    double max_bad_ratio = 0.05;
    double utf8_bad_ratio = 0.01;
    double full_code_share = 0.95;  // TableSource::full_code_length
};
constexpr std::uint64_t kTableMaxBytesPerEntry = 64;
TableLimits table_limits(const Config& config);

constexpr std::size_t kTableMaxCodeLength = 6;  // the prefix index packs a code in 30 bits: 5 a key,
constexpr std::size_t kTableNarrowAlphabet = 31;  // or 6 a key for a table with more keys than this,
constexpr std::size_t kTableWideCodeLength = 5;   // whose codes have at most 5 keys
constexpr std::size_t kTableMaxAlphabet = 63;     // packed value 0 means "no key"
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
    // "columns", "code_chars", "code_length", "text", "unreadable", "case" (differs from another
    // code only by case), "selkey" (uses a select key; only when there are over 31 code keys and
    // few codes use one),
    // "shift" (starts with a key typed with Shift, which types punctuation there)
    std::string reason;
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
    kCaseSensitive,   // most rows are codes that differ from others only by case
    kTooManyKeys,     // more than 63 different code keys, or more than 31 with 6-key codes (detail: the count)
    kCodeTooLong,     // most bad lines are codes over 6 keys (detail: the longest)
    kTooManyBadLines, // over max_bad_ratio, or most rows outside the code keys (detail: file:line)
    kUnreadable,      // over max_bad_ratio, mostly lines the code page cannot read (detail: their count)
    kTooManyEntries,  // over max_entries (detail: the count)
    kEmpty,           // no usable entry
    kColumns,         // a Rime file whose code column is mostly numbers: its columns are read wrong (detail: the file)
};
const char* table_source_error_name(TableSourceError error);

struct TableSource {
    TableFormat format = TableFormat::kPlain;
    TextEncoding encoding = TextEncoding::kUtf8;
    std::string name;                // Rime name / .cin %cname (else %ename); "" none
    std::vector<std::string> files;  // full paths: the file, its imported tables, the schema
    std::vector<TableSourceEntry> entries;  // file order; the same code + text may repeat
    // The code keys: .cin %keyname / Rime speller/alphabet / fcitx KeyCode / ..., else as they appear;
    // a key that is not a letter and no code uses is left out.
    std::string alphabet;
    std::map<char, std::string> key_names;  // .cin %keyname, fcitx Prompt, ibus CHAR_PROMPTS
    std::string select_keys;  // .cin %selkey / Rime menu/alternative_select_keys / ibus SELECT_KEYS, without code keys
    // Rime key_binder's "{accept: semicolon, send: 2, when: has_menu}": a mark key -> the candidate it
    // picks (1-10) while candidates show. A key no code uses is not a code key; a key that codes use
    // after their first key is not kept here (code keys win).
    std::map<char, int> extra_select_keys;
    int max_code_length = 0;  // the longest code read
    // The fewest keys that TableLimits::full_code_share of the codes fit in: the length the table
    // is typed at (郑码: 5 at most, 4 for nearly all); 0 = not worked out (max_code_length then).
    int full_code_length = 0;
    int schema_max_code_length = 0;          // Rime speller/max_code_length, fcitx Length, ...; 0 none
    std::optional<bool> auto_select;         // Rime speller/auto_select, ibus AUTO_COMMIT
    bool sort_original = false;              // Rime sort: original (keep the file order)
    bool use_preset_vocabulary = false;      // Rime: the table wants Rime's word list
    std::optional<TableEncoder> encoder;     // Rime encoder rules (fcitx / 小小 / ibus rules as Rime's)
    bool algebra_skipped = false;            // Rime speller/algebra had a rule that could not be applied
    std::size_t data_lines = 0;              // lines that were meant as entries
    std::size_t bad_line_count = 0;
    std::vector<TableBadLine> bad_lines;     // the first kTableBadLinesKept
    std::size_t unreadable_lines = 0;        // GBK / Big5 lines that did not decode
    std::size_t lowered_codes = 0;           // codes with capitals, read in lower case
    std::size_t uncoded_rows = 0;            // Rime rows without a code (left to the encoder), skipped
    std::size_t command_rows = 0;            // rows with a command (the date, a program to open) left out: "$yyyy年"
    std::size_t punctuation_rows = 0;        // rows whose code is one punctuation key, left out: the key types punctuation
    std::size_t lookup_rows = 0;             // rows that look characters up (极点's /strokes, fcitx's @pinyin) or list symbols (zz)
    std::size_t extra_column_rows = 0;       // plain text, the text first: rows with a later column of pinyin or notes, not read
    std::size_t outside_rows = 0;            // rows whose code uses a key outside the declared code keys, skipped
};

struct TableSourceResult {
    TableSourceError error = TableSourceError::kNone;
    std::string detail;  // see TableSourceError
    bool ok() const { return error == TableSourceError::kNone; }
};

// The fewest keys that at least `share` of the entries' codes fit in (TableSource::full_code_length).
int table_full_code_length(const std::vector<TableSourceEntry>& entries, double share);

// Reads a table file (UTF-8 path). The format comes from the name: *.dict.yaml (Rime; a
// *.schema.yaml given here reads its translator/dictionary), *.cin, anything else plain text.
// schema_path: Rime's .schema.yaml; "" looks next to a .dict.yaml for <name>.schema.yaml, else for the
// schema of the name's first part (tiger.extended.dict.yaml: tiger.schema.yaml; array30_main.dict.yaml:
// array30.schema.yaml).
TableSourceResult read_table_source(const std::string& path, const std::string& schema_path,
                                    const TableLimits& limits, TableSource* source);

// What a Rime .dict.yaml's header says, for the word lists' import too (word_list_read.cc).
struct RimeDictHeader {
    std::string name;
    std::vector<std::string> columns;        // {"text", "code", "weight"} when the file names none
    std::vector<std::string> import_tables;  // other dictionaries, without ".dict.yaml"
    std::size_t body_start = 0;              // index of the first line of rows
};
RimeDictHeader read_rime_dict_header(std::string_view text);

// Simplified or Traditional (impl_shape.md §2.3): every character of the table's texts, counted
// against the two common character lists; only a hint for the import preview. No verdict ("") unless
// one side has at least twice the other's count and 5% of the characters.
struct TableScriptGuess {
    std::string lang;  // "zh_hans", "zh_hant" or "" (cannot tell)
    int hans_percent = 0;  // of the sampled characters, Simplified-only / Traditional-only forms
    int hant_percent = 0;
    int sampled = 0;  // characters counted (common in either list)
};
TableScriptGuess guess_table_script(const std::vector<TableSourceEntry>& entries);

// The path of `file` from the folder of `main` (the first of TableSource::files): "flypy/x.dict.yaml"
// for a Rime import_tables file in a sub-folder; the file name alone when it is elsewhere.
std::string table_source_relative_path(const std::string& main, const std::string& file);

// The SHA-256 the compiled table remembers of its sources (data/tools/build_builtin_tables.py):
// sha256 over "<file name>\0<file sha256>\n" for each file in order. "" when a file is unreadable.
std::string table_sources_sha256(const std::vector<std::string>& paths);

}  // namespace cxxime

#endif  // CXXIME_TABLE_SOURCE_H_
