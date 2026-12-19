// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "punctuation_table.h"

#include <algorithm>

#include <cxxime/punctuation.h>

namespace cxxime {
namespace settings {
namespace punct {
namespace {

// What a key types: the table's entry, else the key itself.
PunctEntry entry_of(const PunctMapping& table, char key, bool full) {
    const auto& column = full ? table.full_shape : table.half_shape;
    const auto it = column.find(std::string(1, key));
    if (it != column.end()) return it->second;
    return {PunctType::COMMIT, std::string(1, key), {}, {}};
}

std::optional<PunctEntry> value_of(const nlohmann::json& value) {
    PunctEntry entry{};
    if (value.is_string()) {
        entry.type = PunctType::COMMIT;
        entry.commit = value.get<std::string>();
    } else if (value.is_array() && value.size() == 2 && value[0].is_string() && value[1].is_string()) {
        entry.type = PunctType::PAIR;
        entry.pair = {value[0].get<std::string>(), value[1].get<std::string>()};
    } else {
        return std::nullopt;
    }
    if (!valid_punctuation_entry(entry)) return std::nullopt;
    return entry;
}

nlohmann::json value_json(const PunctEntry& entry) {
    if (entry.type == PunctType::PAIR && entry.pair.size() == 2) {
        return nlohmann::json::array({entry.pair[0], entry.pair[1]});
    }
    return entry.commit;
}

PunctuationKeyConfig* find_key(Keys& keys, char key) {
    for (PunctuationKeyConfig& custom : keys) {
        if (custom.key == key) return &custom;
    }
    return nullptr;
}

const PunctuationKeyConfig* find_key(const Keys& keys, char key) {
    for (const PunctuationKeyConfig& custom : keys) {
        if (custom.key == key) return &custom;
    }
    return nullptr;
}

PunctuationKeyConfig& key_config(Keys& keys, char key) {
    if (PunctuationKeyConfig* custom = find_key(keys, key)) return *custom;
    PunctuationKeyConfig custom;
    custom.key = key;
    keys.push_back(custom);
    return keys.back();
}

// A key with nothing set any more is dropped; the keys in the table's order.
void tidy(Keys& keys) {
    keys.erase(std::remove_if(keys.begin(), keys.end(),
                              [](const PunctuationKeyConfig& custom) {
                                  return !custom.half_shape && !custom.full_shape && !custom.join_code;
                              }),
               keys.end());
    std::sort(keys.begin(), keys.end(), [](const PunctuationKeyConfig& a, const PunctuationKeyConfig& b) {
        return kCustomPunctuationKeys.find(a.key) < kCustomPunctuationKeys.find(b.key);
    });
}

bool is_page_key(char key, char page_up, char page_down) {
    return key != 0 && (key == page_up || key == page_down);
}

// Decodes one UTF-8 code point at `i` (the text is valid UTF-8 from JSON); its length.
std::size_t utf8_length(const std::string& text, std::size_t i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
    return std::min(n, text.size() - i);
}

}  // namespace

bool column_of(const std::string& name, Column* column) {
    if (name == "key") {
        *column = Column::kKey;
    } else if (name == "half") {
        *column = Column::kHalf;
    } else if (name == "full") {
        *column = Column::kFull;
    } else if (name == "join") {
        *column = Column::kJoin;
    } else {
        return false;
    }
    return true;
}

nlohmann::json keys_json(const Keys& keys) {
    nlohmann::json out = nlohmann::json::array();
    for (const PunctuationKeyConfig& custom : keys) {
        nlohmann::json item;
        item["key"] = std::string(1, custom.key);
        if (custom.half_shape) item["half"] = value_json(*custom.half_shape);
        if (custom.full_shape) item["full"] = value_json(*custom.full_shape);
        if (custom.join_code) item["join_code"] = *custom.join_code;
        out.push_back(std::move(item));
    }
    return out;
}

bool keys_from_json(const nlohmann::json& value, Keys* keys) {
    if (!value.is_array()) return false;
    Keys out;
    for (const auto& item : value) {
        if (!item.is_object() || !item.contains("key") || !item["key"].is_string()) return false;
        const std::string key = item["key"].get<std::string>();
        if (key.size() != 1 || !is_custom_punctuation_key(key[0]) || find_key(out, key[0])) return false;
        PunctuationKeyConfig custom;
        custom.key = key[0];
        for (const auto& field : item.items()) {
            if (field.key() == "key") continue;
            if (field.key() == "half" || field.key() == "full") {
                const std::optional<PunctEntry> entry = value_of(field.value());
                if (!entry) return false;
                (field.key() == "half" ? custom.half_shape : custom.full_shape) = entry;
            } else if (field.key() == "join_code" && field.value().is_boolean()) {
                custom.join_code = field.value().get<bool>();
            } else {
                return false;
            }
        }
        if (!custom.half_shape && !custom.full_shape && !custom.join_code) return false;
        out.push_back(std::move(custom));
    }
    tidy(out);
    *keys = std::move(out);
    return true;
}

std::optional<PunctEntry> parse_cell(const std::string& text) {
    std::vector<std::string> parts;
    std::string part;
    for (std::size_t i = 0; i <= text.size();) {
        const bool end = i == text.size();
        const std::size_t n = end ? 0 : utf8_length(text, i);
        const std::string ch = end ? std::string() : text.substr(i, n);
        if (end || ch == " " || ch == "\t" || ch == "\xE3\x80\x80") {  // U+3000 ideographic space
            if (!part.empty()) parts.push_back(part);
            part.clear();
            if (end) break;
        } else {
            part += ch;
        }
        i += n;
    }
    PunctEntry entry{};
    if (parts.size() == 1) {
        entry = {PunctType::COMMIT, parts[0], {}, {}};
    } else if (parts.size() == 2) {
        entry = {PunctType::PAIR, "", parts, {}};
    } else {
        return std::nullopt;
    }
    if (!valid_punctuation_entry(entry)) return std::nullopt;
    return entry;
}

std::string cell_text(const PunctEntry& entry) {
    if (entry.type == PunctType::PAIR && entry.pair.size() == 2) return entry.pair[0] + " " + entry.pair[1];
    return punctuation_entry_text(entry);
}

nlohmann::json table_json(const PunctMapping& defaults, const Keys& keys, char page_up, char page_down) {
    const PunctMapping table = apply_punctuation_config(defaults, keys);
    nlohmann::json rows = nlohmann::json::array();
    for (const char key : kCustomPunctuationKeys) {
        const PunctuationKeyConfig* custom = find_key(keys, key);
        const bool joins = table.join_code.find(key) != std::string::npos;
        rows.push_back({
            {"key", std::string(1, key)},
            {"half", cell_text(entry_of(table, key, false))},
            {"full", cell_text(entry_of(table, key, true))},
            {"join", is_page_key(key, page_up, page_down) ? "page" : joins ? "code" : "commit"},
            {"changed",
             {{"key", custom != nullptr},
              {"half", custom && custom->half_shape.has_value()},
              {"full", custom && custom->full_shape.has_value()},
              {"join", custom && custom->join_code.has_value()}}},
        });
    }
    return {{"rows", std::move(rows)}, {"count", keys.size()}};
}

bool edit_cell(const PunctMapping& defaults, Keys& keys, char key, bool full, const std::string& text) {
    if (!is_custom_punctuation_key(key)) return false;
    // Only spaces (U+3000 too): the default back.
    std::string rest = text;
    for (std::size_t at; (at = rest.find("\xE3\x80\x80")) != std::string::npos;) rest.erase(at, 3);
    const bool blank = rest.find_first_not_of(" \t") == std::string::npos;
    std::optional<PunctEntry> value;
    if (!blank) {
        value = parse_cell(text);
        if (!value) return false;
    }
    PunctuationKeyConfig& custom = key_config(keys, key);
    std::optional<PunctEntry>& slot = full ? custom.full_shape : custom.half_shape;
    slot = value && !(*value == entry_of(defaults, key, full)) ? value : std::nullopt;
    tidy(keys);
    return true;
}

bool toggle_join(const PunctMapping& defaults, Keys& keys, char key, char page_up, char page_down) {
    if (!is_custom_punctuation_key(key) || is_page_key(key, page_up, page_down)) return false;
    const PunctMapping table = apply_punctuation_config(defaults, keys);
    const bool joins = table.join_code.find(key) == std::string::npos;  // the other way now
    const bool default_joins = defaults.join_code.find(key) != std::string::npos;
    key_config(keys, key).join_code = joins == default_joins ? std::nullopt : std::optional<bool>(joins);
    tidy(keys);
    return true;
}

void reset_cell(Keys& keys, char key, Column column) {
    PunctuationKeyConfig* custom = find_key(keys, key);
    if (!custom) return;
    switch (column) {
    case Column::kKey:
        custom->half_shape.reset();
        custom->full_shape.reset();
        custom->join_code.reset();
        break;
    case Column::kHalf:
        custom->half_shape.reset();
        break;
    case Column::kFull:
        custom->full_shape.reset();
        break;
    case Column::kJoin:
        custom->join_code.reset();
        break;
    }
    tidy(keys);
}

Keys copy_keys(const PunctMapping& from, const PunctMapping& to_defaults) {
    Keys keys;
    for (const char key : kCustomPunctuationKeys) {
        PunctuationKeyConfig custom;
        custom.key = key;
        for (const bool full : {false, true}) {
            const PunctEntry entry = entry_of(from, key, full);
            if (!valid_punctuation_entry(entry) || entry == entry_of(to_defaults, key, full)) continue;
            (full ? custom.full_shape : custom.half_shape) = entry;
        }
        const bool joins = from.join_code.find(key) != std::string::npos;
        if (joins != (to_defaults.join_code.find(key) != std::string::npos)) custom.join_code = joins;
        if (custom.half_shape || custom.full_shape || custom.join_code) keys.push_back(std::move(custom));
    }
    return keys;
}

std::string hant_preset(const PunctMapping& file_table, const Keys& hant_keys) {
    const PunctMapping defaults = default_punctuation(file_table, Language::kHant);
    const PunctMapping now = apply_punctuation_config(defaults, hant_keys);
    // A preset is the one in use when choosing it changes none of its keys.
    for (const char* preset : {"corner", "curly"}) {
        Keys keys = hant_keys;
        apply_hant_punctuation_preset(file_table, preset, keys);
        const PunctMapping with = apply_punctuation_config(defaults, keys);
        bool same = true;
        for (const char key : kHantPresetKeys) {
            same = same && entry_of(with, key, false) == entry_of(now, key, false) &&
                   entry_of(with, key, true) == entry_of(now, key, true);
        }
        if (same) return preset;
    }
    return "custom";
}

bool apply_hant_preset(const PunctMapping& file_table, const std::string& preset, Keys& hant_keys) {
    if (!apply_hant_punctuation_preset(file_table, preset, hant_keys)) return false;
    // A value equal to the default is no change (as edit_cell keeps it).
    const PunctMapping defaults = default_punctuation(file_table, Language::kHant);
    for (PunctuationKeyConfig& custom : hant_keys) {
        if (custom.half_shape && *custom.half_shape == entry_of(defaults, custom.key, false)) custom.half_shape.reset();
        if (custom.full_shape && *custom.full_shape == entry_of(defaults, custom.key, true)) custom.full_shape.reset();
    }
    tidy(hant_keys);
    return true;
}

}  // namespace punct
}  // namespace settings
}  // namespace cxxime
