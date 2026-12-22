// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// A plain aux-code table file turned into an aux-code scheme pack (issue #91): the scheme "Import…"
// takes a .zip pack or one of these, and a table becomes scheme.json + chars.tsv (scheme_chars.h)
// installed like any imported pack. What is read:
//
//   字=码            one character, '=', its code(s) (rime-lua-aux-code, oh-my-rime, 自然码 4.3)
//   字<Tab>码[<Tab>拆分]   a tab table; a third column that is not a number is kept as the hint
//   字 码 [码 ...]    space between
//   码=字, 码<Tab>字, 码 字   the code first (most lines decide which way round a file is)
//   Rime .dict.yaml   its header (--- ... ...) skipped, then the lines as above
//   CSV with a header  "#,万象,墨奇,..." (rime-wanxiang aux_code.csv): one column a scheme, a cell
//                      "[拆分 ]码", several codes split by ｜ or ',' (in quotes); the caller picks one
//
// UTF-8 (BOM or not), UTF-16, GB18030 or Big5 (decode_cjk_text). Blank lines and lines starting
// with '#' are skipped. Several codes of a character (on one line split by ',' or spaces, or on several lines)
// are merged in file order, 16 at most; a code that is a prefix of another of the same character is
// dropped (the prefix match finds it anyway). A line whose key is not one Chinese character
// (a word, a radical, a broken character) or that has no code of 1-24 letters a-z is skipped and
// counted. Sogou-style phrase tables ("code,1=字") are refused: their codes carry the pinyin.
// Text in, text out: never reads or writes a file.
#ifndef CXXIME_AUX_TABLE_IMPORT_H_
#define CXXIME_AUX_TABLE_IMPORT_H_

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

struct AuxTableImport {
    bool ok = false;
    // A CSV with more than one scheme and no column given: `columns` are their names; ask which.
    bool needs_column = false;
    std::vector<std::string> columns;

    std::string format;    // "char=code", "code<Tab>char", "rime char<Tab>code", "csv 自然码", ...
    std::string encoding;  // "utf-8", "utf-16le", "gbk", ...
    std::string id;        // from the file name ("ZRM-moran.txt" -> "zrm-moran"), else "aux-<hash>"
    std::string name;      // the file name without its extension (a CSV: "自然码 (aux_code)")
    std::string scheme_json, chars_tsv;  // the pack

    std::size_t lines = 0;    // lines with data
    std::size_t chars = 0;    // characters with codes
    std::size_t codes = 0;
    std::size_t skipped = 0;  // lines that gave no code
    std::vector<std::string> skipped_examples;  // "12: <line>", the first three

    // Not ok: a ui.*.json key and its arguments ("aux_import.err_no_codes", "aux_import.err_phrase_table",
    // "aux_import.err_bad_lines", "aux_import.err_empty").
    std::string error_key;
    std::vector<std::string> error_args;
};

// `file_name`: the file's name without folders (UTF-8), for the id, the name and converted_from.
// `column`: the CSV column to read, 0 = the first after the character; -1: the only one, or ask.
// More skipped lines than `max_bad_ratio` of the lines with data refuse the file (a note, a word
// list): tables.import_max_bad_ratio. A CSV row whose cell of the column is empty is not counted.
AuxTableImport convert_aux_table(std::string_view bytes, std::string_view file_name, int column = -1,
                                 double max_bad_ratio = 0.05);

}  // namespace cxxime

#endif  // CXXIME_AUX_TABLE_IMPORT_H_
