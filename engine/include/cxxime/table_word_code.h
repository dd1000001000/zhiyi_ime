// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 造词 for shape tables (issue #76, dev/design/issue62/settings/SHAPE_DESIGN.zh-CN.md §5): a word's
// code from its characters' codes by the table's rule. Wubi 86 has its own rule (two characters
// AaAbBaBb, three AaBaCaCb, four or more AaBaCaZa); a Rime table the encoder of its .schema.yaml
// (table_source.h TableEncoder, kept in the compiled table's .json); a .cin or plain text table has
// none, so its words get a code typed by hand.
//
// The formulas are read as Rime's table encoder reads them: an upper-case letter is a character
// (A the first ... T the 20th, U..Z the sixth last .. the last), the lower-case letter after it a key
// of that character's code (a the first, z the last; tail_anchor keys are not counted).

#ifndef CXXIME_TABLE_WORD_CODE_H_
#define CXXIME_TABLE_WORD_CODE_H_

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <json.hpp>

#include <cxxime/table_source.h>

namespace cxxime {

class Dict;

// Each single character's codes in a table: the longest first, then in the table's order.
class TableCharacterCodes {
public:
    // Adds `code` for `text` when `text` is one character (anything else is ignored).
    void add(std::string_view text, std::string_view code);
    // Every single character of an open table dictionary (Wubi 86's or a compiled table's).
    void add_dict(const Dict& dict);
    // The codes of `character`, longest first; nullptr when it has none.
    const std::vector<std::string>* find(const std::string& character) const;
    bool empty() const { return codes_.empty(); }

private:
    std::map<std::string, std::vector<std::string>> codes_;
};

// Wubi 86's rule as an encoder.
TableEncoder wubi86_encoder();

// The "encoder" of a compiled table's .json (table_compiler.h table_meta); nullopt for null or a
// value without rules.
std::optional<TableEncoder> table_encoder_from_json(const nlohmann::json& encoder);

// The code of `text` (two or more characters): the first rule for its length, each character's
// first stem (encoder.stems) or else its longest code that no exclude pattern matches. "" when no
// rule fits the length, a character has no code, or the formula gives nothing.
std::string table_word_code(std::string_view text, const TableEncoder& encoder,
                            const TableCharacterCodes& codes);

}  // namespace cxxime

#endif  // CXXIME_TABLE_WORD_CODE_H_
