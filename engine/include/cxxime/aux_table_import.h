// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// A plain aux-code table file turned into an aux-code scheme pack (issue #91): the scheme "Import…"
// takes a .zip pack or one of these, and a table becomes scheme.json + chars.tsv (scheme_chars.h)
// installed like any imported pack. What is read:
//
//   字=码            one character, '=', its code(s) (rime-lua-aux-code, oh-my-rime, 自然码 4.3)
//   字<Tab>码[<Tab>码...][<Tab>拆分]   a tab table; the first column after the codes that is neither
//                    codes nor numbers is kept as the hint; a column of the character's pinyin is not a code
//   字 码 [码...]    space between
//   码=字, 码<Tab>字, 码 字 字   the code first, one or more characters (most lines decide which way
//                    round a file is); joined characters are a word and not read
//   Rime .dict.yaml   its header (--- ... ...) skipped, then the lines as above, or with
//                    "pinyin;aux[;aux...]" / "shuangpin[aux" as the code (rime-wanxiang, moqi, moran):
//                    one scheme after each mark, the caller picks one
//   CSV             "#,万象,墨奇,..." (rime-wanxiang aux_code.csv), "字,码", or no header: one column a
//                    scheme, a cell "[拆分 ]码"; the caller picks one
//
// Several codes in one field: "gc,zh", "gc zh", "gc/zh", "gc｜zh", "gc，zh", "gc、zh".
//
// UTF-8 (BOM or not), UTF-16, GB18030 or Big5 (decode_cjk_text). Blank lines and lines starting
// with '#' are skipped. Several codes of a character (on one line split by ',' or on several lines)
// are merged in file order, 16 at most; a code that is a prefix of another of the same character is
// dropped (the prefix match finds it anyway). A line whose key is not one Chinese character
// (a word, a radical, a broken character) or that has no code of 1-24 letters a-z is skipped and
// counted; so are single codes and characters of a line that is otherwise used (`dropped`).
// Sogou-style phrase tables ("code,1=字") are refused: their codes carry the pinyin. Other tables
// whose codes start with the character's reading (小鹤音形 "vhgi" = vh + gi) keep what follows it, when
// nearly all codes do; when only most do, they are refused (AuxReadings).
// Text in, text out: never reads or writes a file.
#ifndef CXXIME_AUX_TABLE_IMPORT_H_
#define CXXIME_AUX_TABLE_IMPORT_H_

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cxxime/scheme_package.h>

namespace cxxime {

// How characters are read and typed, to tell a table's codes from the pinyin. Empty: not checked.
struct AuxReadings {
    std::unordered_map<char32_t, std::vector<std::string>> syllables;  // 长 -> chang, zhang
    // Each shuangpin scheme: the ui.*.json key of its name, syllable -> its codes.
    std::vector<std::pair<std::string, SchemeCodeMap>> shuangpin;
};

struct AuxTableImport {
    bool ok = false;
    // More than one scheme (a CSV, "pinyin;aux;aux") and no column given: `columns` are their names; ask which.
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
    // Codes or characters not imported from lines that otherwise were ("gc" of "张<Tab>gc,z1" is, "z1" not).
    std::size_t dropped = 0;
    std::vector<std::string> dropped_examples;
    std::size_t over_limit = 0;  // codes past the 16th of a character
    // The codes started with the reading, which was taken off: the ui.*.json key of how it was
    // written ("general.full_pinyin", "general.shuangpin_xiaohe"); and the characters whose codes were
    // only the reading (not imported).
    std::string reading;
    std::size_t no_aux = 0;

    // Not ok: a ui.*.json key and its arguments ("aux_import.err_no_codes", "aux_import.err_phrase_table",
    // "aux_import.err_bad_lines", "aux_import.err_empty", "aux_import.err_only_reading",
    // "aux_import.err_part_reading").
    std::string error_key;
    std::vector<std::string> error_args;
};

// `file_name`: the file's name without folders (UTF-8), for the id, the name and converted_from.
// `column`: the scheme to read of several, 0 = the first after the character; -1: the only one, or ask.
// More skipped lines than `max_bad_ratio` of the lines with data refuse the file (a note, a word
// list): tables.import_max_bad_ratio; also the most codes without the reading in a table whose codes
// start with it. A row without a code in the column is not counted.
AuxTableImport convert_aux_table(std::string_view bytes, std::string_view file_name, int column = -1,
                                 double max_bad_ratio = 0.05, const AuxReadings& readings = {});

}  // namespace cxxime

#endif  // CXXIME_AUX_TABLE_IMPORT_H_
