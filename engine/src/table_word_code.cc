// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 造词 for shape tables (table_word_code.h): Rime's table encoder (TableEncoder::Encode and
// CalculateCodeIndex in librime's table_encoder.cc), one code per character.

#include <cxxime/table_word_code.h>

#include <algorithm>
#include <regex>

#include <cxxime/dict.h>

namespace cxxime {

namespace {

// One step of a formula: a character and a key of its code (negative: from the end).
struct CodeCoords {
    int char_index = 0;
    int code_index = 0;
};

// "AaAbBaBb" -> coords; false for anything else.
bool parse_formula(const std::string& formula, std::vector<CodeCoords>* coords) {
    if (formula.empty() || formula.size() % 2 != 0) return false;
    for (std::size_t i = 0; i < formula.size(); i += 2) {
        const char c = formula[i];
        const char k = formula[i + 1];
        if (c < 'A' || c > 'Z' || k < 'a' || k > 'z') return false;
        CodeCoords step;
        step.char_index = c - 'A';
        if (step.char_index >= 20) step.char_index -= 26;  // U..Z: the sixth last .. the last
        step.code_index = k - 'a';
        if (step.code_index >= 20) step.code_index -= 26;
        coords->push_back(step);
    }
    return true;
}

bool is_anchor(const std::string& anchors, char key) {
    return anchors.find(key) != std::string::npos;
}

// librime CalculateCodeIndex: the place of the index-th key of `code`, tail anchors not counted.
int code_index(const std::string& code, int index, int start, const std::string& anchors) {
    const int n = static_cast<int>(code.size());
    int k = 0;
    if (index < 0) {
        k = n - 1;
        const std::size_t tail = anchors.empty() ? std::string::npos : code.find_first_of(anchors, start + 1);
        if (tail != std::string::npos) k = static_cast<int>(tail) - 1;
        while (++index < 0) {
            while (--k >= 0 && is_anchor(anchors, code[k])) {
            }
        }
    } else {
        while (index-- > 0) {
            while (++k < n && is_anchor(anchors, code[k])) {
            }
        }
    }
    return k;
}

// librime TableEncoder::Encode for one rule.
std::string encode(const std::vector<std::string>& codes, const std::vector<CodeCoords>& coords,
                   const std::string& anchors) {
    const int n = static_cast<int>(codes.size());
    std::string result;
    CodeCoords previous;
    CodeCoords encoded;
    for (const CodeCoords& current : coords) {
        CodeCoords c = current;
        if (c.char_index < 0) c.char_index += n;
        if (c.char_index >= n || c.char_index < 0) continue;
        if (current.char_index < 0 && c.char_index < encoded.char_index) continue;
        const int start = c.char_index == encoded.char_index ? encoded.code_index + 1 : 0;
        const std::string& code = codes[c.char_index];
        c.code_index = code_index(code, c.code_index, start, anchors);
        if (c.code_index >= static_cast<int>(code.size()) || c.code_index < 0) continue;
        if ((current.char_index < 0 || current.code_index < 0) && c.char_index == encoded.char_index &&
            c.code_index <= encoded.code_index &&
            (current.char_index != previous.char_index || current.code_index != previous.code_index)) {
            continue;
        }
        result += code[c.code_index];
        previous = current;
        encoded = c;
    }
    return result;
}

std::vector<std::string> characters(std::string_view text) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        out.emplace_back(text.substr(i, length));
        i += length;
    }
    return out;
}

bool excluded(const std::string& code, const std::vector<std::string>& patterns) {
    for (const std::string& pattern : patterns) {
        try {
            if (std::regex_match(code, std::regex(pattern))) return true;
        } catch (const std::regex_error&) {
            // a pattern std::regex cannot read excludes nothing
        }
    }
    return false;
}

}  // namespace

void TableCharacterCodes::add(std::string_view text, std::string_view code) {
    if (text.empty() || code.empty() || characters(text).size() != 1) return;
    std::vector<std::string>& list = codes_[std::string(text)];
    if (std::find(list.begin(), list.end(), code) != list.end()) return;
    // Longest first; the same length keeps the table's order.
    auto at = std::find_if(list.begin(), list.end(), [&](const std::string& c) { return c.size() < code.size(); });
    list.insert(at, std::string(code));
}

void TableCharacterCodes::add_dict(const Dict& dict) {
    const CandidateStoreView store = dict.candidate_store();
    for (std::uint32_t i = 0; i < store.entry_count; ++i) {
        const CandidateStoreEntry& e = store.entries[i];
        if (!candidate_store_range_inside(e.text_offset, e.text_len, store.string_size) ||
            !candidate_store_range_inside(e.syllable_ids_offset, e.syllable_ids_len, store.string_size)) {
            continue;
        }
        add({store.strings + e.text_offset, e.text_len}, {store.strings + e.syllable_ids_offset, e.syllable_ids_len});
    }
}

const std::vector<std::string>* TableCharacterCodes::find(const std::string& character) const {
    const auto it = codes_.find(character);
    return it == codes_.end() ? nullptr : &it->second;
}

TableEncoder wubi86_encoder() {
    TableEncoder encoder;
    encoder.rules = {{2, 2, false, "AaAbBaBb"}, {3, 3, false, "AaBaCaCb"}, {4, 64, true, "AaBaCaZa"}};
    return encoder;
}

std::optional<TableEncoder> table_encoder_from_json(const nlohmann::json& j) {
    if (!j.is_object() || !j.contains("rules") || !j["rules"].is_array()) return std::nullopt;
    TableEncoder encoder;
    for (const auto& item : j["rules"]) {
        if (!item.is_object() || !item.contains("formula") || !item["formula"].is_string()) continue;
        TableEncoderRule rule;
        rule.formula = item["formula"].get<std::string>();
        if (item.contains("length_equal") && item["length_equal"].is_number_integer()) {
            rule.length_low = rule.length_high = item["length_equal"].get<int>();
        } else if (item.contains("length_in_range") && item["length_in_range"].is_array() &&
                   item["length_in_range"].size() == 2 && item["length_in_range"][0].is_number_integer() &&
                   item["length_in_range"][1].is_number_integer()) {
            rule.range = true;
            rule.length_low = item["length_in_range"][0].get<int>();
            rule.length_high = item["length_in_range"][1].get<int>();
        } else {
            continue;
        }
        encoder.rules.push_back(rule);
    }
    if (encoder.rules.empty()) return std::nullopt;
    if (j.contains("exclude_patterns") && j["exclude_patterns"].is_array()) {
        for (const auto& p : j["exclude_patterns"]) {
            if (p.is_string()) encoder.exclude_patterns.push_back(p.get<std::string>());
        }
    }
    if (j.contains("tail_anchor") && j["tail_anchor"].is_string()) encoder.tail_anchor = j["tail_anchor"].get<std::string>();
    if (j.contains("stems") && j["stems"].is_object()) {
        for (const auto& [text, list] : j["stems"].items()) {
            if (!list.is_array()) continue;
            for (const auto& stem : list) {
                if (stem.is_string()) encoder.stems[text].push_back(stem.get<std::string>());
            }
        }
    }
    return encoder;
}

std::string table_word_code(std::string_view text, const TableEncoder& encoder, const TableCharacterCodes& codes) {
    const std::vector<std::string> chars = characters(text);
    const int n = static_cast<int>(chars.size());
    if (n < 2) return {};
    std::vector<std::string> char_codes;
    for (const std::string& ch : chars) {
        std::string chosen;
        const auto stems = encoder.stems.find(ch);
        const std::vector<std::string>* list = stems != encoder.stems.end() ? &stems->second : codes.find(ch);
        if (list) {
            for (const std::string& code : *list) {
                if (!excluded(code, encoder.exclude_patterns)) {
                    chosen = code;
                    break;
                }
            }
        }
        if (chosen.empty()) return {};
        char_codes.push_back(chosen);
    }
    const std::string anchors = encoder.tail_anchor.value_or("");
    for (const TableEncoderRule& rule : encoder.rules) {
        if (n < rule.length_low || n > rule.length_high) continue;
        std::vector<CodeCoords> coords;
        if (!parse_formula(rule.formula, &coords)) continue;
        const std::string code = encode(char_codes, coords, anchors);
        if (!code.empty()) return code;
    }
    return {};
}

}  // namespace cxxime
