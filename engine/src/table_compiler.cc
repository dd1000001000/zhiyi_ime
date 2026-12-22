// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Writing shape tables (table_compiler.h); the same steps as data/tools/dict_builder/table_index.py.

#include <cxxime/table_compiler.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <unordered_map>

#include <windows.h>

#include <cxxime/utf8_path.h>

#include "binary_format.h"
#include "wubi_prefix_index_format.h"

namespace cxxime {

namespace {

constexpr char kDictMagic[8] = {'C', 'X', 'D', 'I', 'C', '\x02', '\0', '\0'};
constexpr std::uint32_t kDictVersion = 2;

bool check_alphabet(const std::string& alphabet, std::string* error) {
    bool ok = !alphabet.empty() && alphabet.size() < kWubiPrefixIndexAlphabetSizeV3;
    for (std::size_t i = 0; ok && i < alphabet.size(); ++i) {
        ok = alphabet[i] >= '!' && alphabet[i] <= '~' && alphabet.find(alphabet[i]) == i;
    }
    if (!ok) *error = "alphabet must have 1-63 different printable ASCII keys: " + alphabet;
    return ok;
}

// The key's place in the alphabet + 1, first key highest; false for a bad code.
bool pack_code(const std::string& code, const std::string& alphabet, std::uint32_t* packed) {
    const std::uint32_t bits = wubi_prefix_index_key_bits(alphabet.size());
    const std::size_t longest = bits == 5 ? kWubiPrefixIndexMaxCodeLengthV2 : kWubiPrefixIndexMaxCodeLengthV3;
    if (code.empty() || code.size() > longest) return false;
    std::uint32_t value = 0;
    for (char key : code) {
        const std::size_t place = alphabet.find(key);
        if (place == std::string::npos) return false;
        value = (value << bits) | static_cast<std::uint32_t>(place + 1);
    }
    *packed = value;
    return true;
}

std::vector<TableSourceEntry> merge_duplicates(const std::vector<TableSourceEntry>& entries) {
    std::vector<TableSourceEntry> merged;
    std::unordered_map<std::string, std::size_t> place;
    for (const auto& entry : entries) {
        const auto [found, inserted] = place.emplace(entry.code + '\0' + entry.text, merged.size());
        if (inserted) {
            merged.push_back(entry);
        } else if (entry.weight > merged[found->second].weight) {
            merged[found->second].weight = entry.weight;
        }
    }
    return merged;
}

template <typename T>
void append(std::string* out, const T& value) {
    out->append(reinterpret_cast<const char*>(&value), sizeof(value));
}

// Writes bytes to path through a temporary file in the same folder.
bool replace_file(const std::string& path, const std::string& bytes, std::string* error) {
    const std::string temporary = path + ".tmp" + std::to_string(GetCurrentProcessId());
    {
        std::ofstream file(utf8_fs_path(temporary), std::ios::binary | std::ios::trunc);
        if (!file || !file.write(bytes.data(), static_cast<std::streamsize>(bytes.size())) || !file.flush()) {
            *error = "cannot write " + temporary;
            return false;
        }
    }
    if (MoveFileExW(utf8_to_wide_path(temporary).c_str(), utf8_to_wide_path(path).c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
        DeleteFileW(utf8_to_wide_path(temporary).c_str());
        *error = "cannot replace " + path;
        return false;
    }
    return true;
}

// CXDIC v2 (runtime_dictionary.py's layout): entries in `order`, code then text interned.
std::string dictionary_bytes(const std::vector<TableSourceEntry>& entries, const std::vector<std::size_t>& order) {
    std::string strings;
    std::unordered_map<std::string, std::uint32_t> offsets;
    const auto intern = [&](const std::string& value) {
        const auto [found, inserted] = offsets.emplace(value, static_cast<std::uint32_t>(strings.size()));
        if (inserted) strings += value;
        return found->second;
    };
    std::string records;
    for (const std::size_t index : order) {
        const auto& entry = entries[index];
        DictEntry record{};
        record.syllable_ids_offset = intern(entry.code);
        record.text_offset = intern(entry.text);
        record.syllable_ids_len = static_cast<std::uint32_t>(entry.code.size());
        record.text_len = static_cast<std::uint32_t>(entry.text.size());
        record.frequency = entry.weight;
        append(&records, record);
    }
    DictHeader header{};
    std::memcpy(header.magic, kDictMagic, sizeof(header.magic));
    header.version = kDictVersion;
    header.entry_count = static_cast<std::uint32_t>(order.size());
    header.string_data_size = static_cast<std::uint32_t>(strings.size());
    header.entries_offset = sizeof(DictHeader);
    header.strings_offset = static_cast<std::uint32_t>(sizeof(DictHeader) + records.size());
    std::string out;
    append(&out, header);
    return out + records + strings;
}

// The prefix index v2 (v3 for more than 31 code keys): every prefix of every code, its entries ranked.
std::string index_bytes(const std::vector<TableSourceEntry>& entries, const std::vector<std::size_t>& order,
                        const std::string& alphabet, std::uint32_t max_code_length, bool short_code_first) {
    std::vector<std::uint32_t> dict_place(entries.size());
    for (std::size_t place = 0; place < order.size(); ++place) {
        dict_place[order[place]] = static_cast<std::uint32_t>(place);
    }
    std::map<std::uint32_t, std::vector<std::size_t>> prefixes;  // packed prefix -> entries
    for (std::size_t index = 0; index < entries.size(); ++index) {
        const std::string& code = entries[index].code;
        for (std::size_t length = 1; length <= code.size(); ++length) {
            std::uint32_t packed = 0;
            pack_code(code.substr(0, length), alphabet, &packed);
            prefixes[packed].push_back(index);
        }
    }
    const auto rank_before = [&](std::size_t a, std::size_t b) {
        const std::size_t length_a = short_code_first ? entries[a].code.size() : 0;
        const std::size_t length_b = short_code_first ? entries[b].code.size() : 0;
        if (length_a != length_b) return length_a < length_b;
        if (entries[a].weight != entries[b].weight) return entries[a].weight > entries[b].weight;
        return a < b;
    };
    std::string keys;
    std::vector<std::uint32_t> postings;
    for (auto& [packed, indexes] : prefixes) {
        std::sort(indexes.begin(), indexes.end(), rank_before);
        WubiPrefixIndexKey key{};
        key.packed_code = packed;
        key.posting_offset = static_cast<std::uint32_t>(postings.size());
        key.posting_count = static_cast<std::uint32_t>(indexes.size());
        append(&keys, key);
        for (const std::size_t index : indexes) postings.push_back(dict_place[index]);
    }
    const bool wide = alphabet.size() >= kWubiPrefixIndexAlphabetSize;
    const std::uint32_t alphabet_size = wide ? kWubiPrefixIndexAlphabetSizeV3 : kWubiPrefixIndexAlphabetSize;
    WubiPrefixIndexHeader header{};
    std::memcpy(header.magic, kWubiPrefixIndexMagic, sizeof(header.magic));
    header.version = wide ? kWubiPrefixIndexVersion3 : kWubiPrefixIndexVersion2;
    header.header_size = sizeof(WubiPrefixIndexHeader);
    header.dict_entry_count = static_cast<std::uint32_t>(entries.size());
    header.key_count = static_cast<std::uint32_t>(prefixes.size());
    header.posting_count = static_cast<std::uint32_t>(postings.size());
    header.alphabet_offset = sizeof(WubiPrefixIndexHeader);
    header.keys_offset = header.alphabet_offset + alphabet_size;
    header.postings_offset = header.keys_offset + static_cast<std::uint32_t>(keys.size());
    header.max_code_length = max_code_length;
    header.file_size = header.postings_offset + static_cast<std::uint32_t>(postings.size() * sizeof(std::uint32_t));
    std::string out;
    append(&out, header);
    std::string alphabet_block = alphabet;
    alphabet_block.resize(alphabet_size, '\0');
    out += alphabet_block;
    out += keys;
    out.append(reinterpret_cast<const char*>(postings.data()), postings.size() * sizeof(std::uint32_t));
    return out;
}

nlohmann::json encoder_json(const TableEncoder& encoder) {
    nlohmann::json rules = nlohmann::json::array();
    for (const auto& rule : encoder.rules) {
        nlohmann::json item = {{"formula", rule.formula}};
        if (rule.range) {
            item["length_in_range"] = {rule.length_low, rule.length_high};
        } else {
            item["length_equal"] = rule.length_low;
        }
        rules.push_back(std::move(item));
    }
    nlohmann::json stems = nlohmann::json::object();
    for (const auto& [text, list] : encoder.stems) stems[text] = list;
    return {{"rules", std::move(rules)},
            {"exclude_patterns", encoder.exclude_patterns},
            {"tail_anchor", encoder.tail_anchor ? nlohmann::json(*encoder.tail_anchor) : nlohmann::json(nullptr)},
            {"stems", std::move(stems)}};
}

}  // namespace

bool write_table(const std::string& output_prefix, const std::vector<TableSourceEntry>& source_entries,
                 const std::string& alphabet, const nlohmann::json& meta, bool short_code_first,
                 nlohmann::json* written, std::string* error) {
    std::string unused;
    if (error == nullptr) error = &unused;
    if (!check_alphabet(alphabet, error)) return false;
    const std::vector<TableSourceEntry> entries = merge_duplicates(source_entries);
    if (entries.empty()) {
        *error = "the table has no entries";
        return false;
    }
    std::size_t max_code_length = 0;
    for (const auto& entry : entries) {
        std::uint32_t packed = 0;
        if (!pack_code(entry.code, alphabet, &packed)) {
            *error = "bad code: " + entry.code;
            return false;
        }
        if (entry.text.empty() || entry.text.size() > kTableMaxTextBytes) {
            *error = "bad text for code " + entry.code;
            return false;
        }
        max_code_length = (std::max)(max_code_length, entry.code.size());
    }
    std::vector<std::size_t> order(entries.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (entries[a].code != entries[b].code) return entries[a].code < entries[b].code;
        if (entries[a].weight != entries[b].weight) return entries[a].weight > entries[b].weight;
        return a < b;
    });

    nlohmann::json out = meta.is_object() ? meta : nlohmann::json::object();
    out["alphabet"] = alphabet;
    out["max_code_length"] = max_code_length;
    out["entries"] = entries.size();
    out["short_code_first"] = short_code_first;
    out["compiler_version"] = kTableCompilerVersion;
    // json.dump(indent=2, sort_keys=True, ensure_ascii=False) + "\n": nlohmann's objects are sorted.
    const std::string json_text = out.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";

    const std::string json_path = output_prefix + ".json";
    DeleteFileW(utf8_to_wide_path(json_path).c_str());
    if (!replace_file(output_prefix + ".dict.bin", dictionary_bytes(entries, order), error) ||
        !replace_file(output_prefix + ".dict.idx",
                      index_bytes(entries, order, alphabet, static_cast<std::uint32_t>(max_code_length),
                                  short_code_first),
                      error) ||
        !replace_file(json_path, json_text, error)) {
        return false;
    }
    if (written != nullptr) *written = std::move(out);
    return true;
}

nlohmann::json table_meta(const TableSource& source, const TableCompileOptions& options) {
    nlohmann::json files = nlohmann::json::array();
    for (const auto& path : source.files) files.push_back(table_source_relative_path(source.files.front(), path));
    nlohmann::json keynames = nlohmann::json::object();
    for (const auto& [key, name] : source.key_names) keynames[std::string(1, key)] = name;
    nlohmann::json extra_select = nlohmann::json::object();
    for (const auto& [key, candidate] : source.extra_select_keys) extra_select[std::string(1, key)] = candidate;

    // What the file sets of the 13 options (impl_shape.md §2.1); the rest are the defaults.
    nlohmann::json from_file = nlohmann::json::object();
    if (!source.select_keys.empty()) {
        from_file["select_keys"] = "custom";
        from_file["select_keys_custom"] = source.select_keys;
    }
    if (source.schema_max_code_length > 0) {
        from_file["max_code_len"] =
            (std::min)(source.schema_max_code_length, static_cast<int>(kTableMaxCodeLength));
    }
    // 满码唯一上屏 and 空码前顶屏 as the file says (Rime's auto_select does both). When it says
    // nothing, a table of four keys or fewer has them and 满码后顶屏 (五笔、虎码 habits); one of five
    // or six keys (倉頡、行列) commits with Space, as those methods do, so all are off. The length
    // is the one nearly all codes fit in (郑码 has some 5-key codes but is a 4-key table). A table
    // of two keys (速成、簡易) has many codes with several candidates: a third key does not push
    // out the first one (no 满码后顶屏, no 空码前顶屏) unless the file asks for auto_select.
    int full_length = source.schema_max_code_length > 0 ? source.schema_max_code_length : source.max_code_length;
    if (source.full_code_length > 0) full_length = (std::min)(full_length, source.full_code_length);
    if (source.auto_select) {
        from_file["auto_commit_unique"] = *source.auto_select;
        from_file["commit_before_empty_code"] = *source.auto_select;
        if (!*source.auto_select && full_length <= 2) from_file["commit_on_overflow"] = false;
    } else if (full_length >= 5) {
        from_file["auto_commit_unique"] = false;
        from_file["commit_on_overflow"] = false;
    } else if (full_length <= 2) {
        from_file["commit_on_overflow"] = false;
    } else {
        from_file["commit_before_empty_code"] = true;
    }

    const TableScriptGuess guess = guess_table_script(source.entries);
    nlohmann::json warnings = nlohmann::json::array();
    if (source.use_preset_vocabulary) warnings.push_back("use_preset_vocabulary");
    if (source.encoder) warnings.push_back("encoder");  // words only from the table and 造词
    if (source.lowered_codes > 0) warnings.push_back("lowered_codes");
    if (source.algebra_skipped) warnings.push_back("algebra");
    if (source.outside_rows > 0) warnings.push_back("outside_rows");
    if (source.command_rows > 0) warnings.push_back("command_rows");
    return {
        {"id", options.id},
        {"name", options.name.empty() ? source.name : options.name},
        {"lang", options.lang},
        {"format", table_format_name(source.format)},
        {"encoding", text_encoding_name(source.encoding)},
        {"source", {{"files", std::move(files)}}},
        {"source_sha256", table_sources_sha256(source.files)},
        {"keynames", std::move(keynames)},
        {"selkey", source.select_keys},
        {"extra_select_keys", std::move(extra_select)},
        {"options_from_file", std::move(from_file)},
        {"encoder", source.encoder ? encoder_json(*source.encoder) : nlohmann::json(nullptr)},
        {"script_guess",
         {{"lang", guess.lang},
          {"hans_percent", guess.hans_percent},
          {"hant_percent", guess.hant_percent},
          {"sampled", guess.sampled}}},
        {"skipped",
         {{"bad_lines", source.bad_line_count},
          {"unreadable_lines", source.unreadable_lines},
          {"uncoded_rows", source.uncoded_rows},
          {"outside_rows", source.outside_rows},
          {"command_rows", source.command_rows},
          {"punctuation_rows", source.punctuation_rows},
          {"lookup_rows", source.lookup_rows},
          {"extra_columns", source.extra_column_rows}}},
        {"warnings", std::move(warnings)},
    };
}

bool compile_table(const TableSource& source, const TableCompileOptions& options,
                   const std::string& output_prefix, nlohmann::json* written, std::string* error) {
    if (!source.sort_original) {
        return write_table(output_prefix, source.entries, source.alphabet, table_meta(source, options),
                           options.short_code_first, written, error);
    }
    std::vector<TableSourceEntry> entries = source.entries;
    for (auto& entry : entries) entry.weight = 0;
    return write_table(output_prefix, entries, source.alphabet, table_meta(source, options),
                       options.short_code_first, written, error);
}

}  // namespace cxxime
