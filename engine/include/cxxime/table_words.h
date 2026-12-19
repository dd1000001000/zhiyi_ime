// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 造词 for shape tables (issue #76, dev/design/issue62/settings/SHAPE_DESIGN.zh-CN.md §5): a table's
// own words. They live in the table's words file in the user data folder (table_files.h
// TableUserFiles::words): "code<Tab>text" lines, # starts a comment. Settings writes the file too
// ("添加词…", deleting a word; settings/tables_service.h).
//
// zhiyi-server gives each table dictionary one (Dict::set_table_words) and calls refresh() when a
// session takes the table, so words added or deleted in Settings are typed with the next time; the
// engine adds the words made by typing: 2-4 single characters committed one after another from the
// table (Engine, tables.auto_word_min_chars / max_chars). A word's code comes from its characters'
// codes by the table's rule (table_word_code.h); a table without a rule makes no word by typing.

#ifndef CXXIME_TABLE_WORDS_H_
#define CXXIME_TABLE_WORDS_H_

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/table_source.h>

namespace cxxime {

class Dict;

class TableWords {
public:
    struct Word {
        std::string code;
        std::string text;
    };

    TableWords(std::string path, std::optional<TableEncoder> encoder);

    const std::string& path() const { return path_; }
    bool has_rule() const { return encoder_.has_value(); }

    // Reads the file again when it changed since it was read last (another size or write time;
    // the first call always reads) and gives its words to `dict` (Dict::set_own_words).
    void refresh(Dict& dict);

    // The code of `text` (two or more characters) by the table's rule, its characters' codes read
    // from `dict`; "" when the table has no rule or the rule gives nothing.
    std::string code_for(const Dict& dict, std::string_view text) const;

    // 造词: adds `text` with its rule's code to the file and to `dict`. False when there is no
    // code for it (code_for), the table has the word already (any code, or in the file) or the
    // file cannot be written.
    bool make_word(Dict& dict, const std::string& text);

    std::vector<Word> words() const;

private:
    // The size and write time of the file (0 when it is missing).
    struct Stamp {
        std::uint64_t size = 0;
        std::int64_t time = 0;
        bool operator==(const Stamp& other) const { return size == other.size && time == other.time; }
    };
    Stamp stamp() const;
    void give_words(Dict& dict) const;  // mutex_ held

    const std::string path_;
    const std::optional<TableEncoder> encoder_;
    mutable std::mutex mutex_;
    std::vector<Word> words_;
    std::optional<Stamp> read_;  // the file as read last
};

}  // namespace cxxime

#endif  // CXXIME_TABLE_WORDS_H_
