// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Reading shape table files for import (table_source.h; issue #76, impl_shape.md §2.3 and R2).

#include <cxxime/table_source.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <tuple>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include <windows.h>

#include <cxxime/config.h>
#include <cxxime/scheme_chars.h>
#include <cxxime/utf8_path.h>

namespace cxxime {

namespace {

#include "common_characters.inc"
#include "common_characters_hant.inc"

constexpr wchar_t kReplacement = 0xFFFD;
constexpr std::string_view kReplacementUtf8 = "\xEF\xBF\xBD";

bool in_list(const std::uint16_t* begin, const std::uint16_t* end, std::uint32_t point) {
    return point <= 0xFFFF && std::binary_search(begin, end, static_cast<std::uint16_t>(point));
}

bool common_hans(std::uint32_t point) {
    return in_list(std::begin(kCommonCharacters), std::end(kCommonCharacters), point);
}

bool common_hant(std::uint32_t point) {
    return in_list(std::begin(kCommonCharactersHant), std::end(kCommonCharactersHant), point);
}

// ─── Encodings ───────────────────────────────────────────────────────────────

std::string wide_to_utf8(const wchar_t* text, std::size_t length) {
    if (length == 0) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(length), nullptr, 0,
                                         nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size > 0 ? size : 0), '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(length), out.data(), size, nullptr,
                            nullptr);
    }
    return out;
}

std::string utf16_to_utf8(std::string_view bytes, bool big_endian) {
    std::wstring wide(bytes.size() / 2, L'\0');
    for (std::size_t i = 0; i < wide.size(); ++i) {
        const auto first = static_cast<unsigned char>(bytes[2 * i]);
        const auto second = static_cast<unsigned char>(bytes[2 * i + 1]);
        wide[i] = static_cast<wchar_t>(big_endian ? (first << 8) | second : first | (second << 8));
    }
    return wide_to_utf8(wide.data(), wide.size());
}

bool valid_utf8(std::string_view text) {
    return text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                               static_cast<int>(text.size()), nullptr, 0) > 0;
}

// One code page's reading of the whole file: line by line, a line it cannot read becomes U+FFFD.
struct CodePageReading {
    std::wstring text;
    std::size_t common = 0;  // characters in either common list
    std::size_t failed = 0;  // lines it could not read
};

CodePageReading read_code_page(std::string_view bytes, UINT code_page) {
    CodePageReading reading;
    std::size_t start = 0;
    while (start <= bytes.size()) {
        std::size_t end = bytes.find('\n', start);
        const bool last = end == std::string_view::npos;
        if (last) end = bytes.size();
        const std::string_view line = bytes.substr(start, end - start);
        if (!line.empty()) {
            const int size = MultiByteToWideChar(code_page, MB_ERR_INVALID_CHARS, line.data(),
                                                 static_cast<int>(line.size()), nullptr, 0);
            if (size > 0) {
                const std::size_t place = reading.text.size();
                reading.text.resize(place + static_cast<std::size_t>(size));
                MultiByteToWideChar(code_page, MB_ERR_INVALID_CHARS, line.data(),
                                    static_cast<int>(line.size()), reading.text.data() + place, size);
                for (std::size_t i = place; i < reading.text.size(); ++i) {
                    const auto point = static_cast<std::uint32_t>(reading.text[i]);
                    if (common_hans(point) || common_hant(point)) ++reading.common;
                }
            } else {
                reading.text.push_back(kReplacement);
                ++reading.failed;
            }
        }
        if (last) break;
        reading.text.push_back(L'\n');
        start = end + 1;
    }
    return reading;
}

// ─── Small text helpers ──────────────────────────────────────────────────────

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        lines.push_back(line);
        start = end + 1;
    }
    if (!lines.empty() && lines.back().empty()) lines.pop_back();
    return lines;
}

std::vector<std::string_view> split_tabs(std::string_view line) {
    std::vector<std::string_view> fields;
    std::size_t start = 0;
    while (true) {
        const std::size_t tab = line.find('\t', start);
        if (tab == std::string_view::npos) {
            fields.push_back(line.substr(start));
            return fields;
        }
        fields.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
}

// "first<spaces>rest": the first word and the rest, trimmed.
std::pair<std::string_view, std::string_view> split_word(std::string_view line) {
    line = trim(line);
    const std::size_t space = line.find_first_of(" \t");
    if (space == std::string_view::npos) return {line, {}};
    return {line.substr(0, space), trim(line.substr(space))};
}

bool starts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

bool ends_with_lower(std::string_view s, std::string_view suffix) {
    if (s.size() < suffix.size()) return false;
    for (std::size_t i = 0; i < suffix.size(); ++i) {
        char c = s[s.size() - suffix.size() + i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c != suffix[i]) return false;
    }
    return true;
}

bool all_ascii(std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

std::string unquote(std::string_view value) {
    value = trim(value);
    if (value.size() >= 2 && value.front() == value.back() &&
        (value.front() == '"' || value.front() == '\'')) {
        return std::string(value.substr(1, value.size() - 2));
    }
    return std::string(value);
}

// A YAML scalar after "key:": a trailing " # comment" dropped, quotes removed.
std::string yaml_value(std::string_view value) {
    value = trim(value);
    if (!value.empty() && value.front() != '"' && value.front() != '\'') {
        const std::size_t comment = value.find(" #");
        if (comment != std::string_view::npos) value = trim(value.substr(0, comment));
    }
    return unquote(value);
}

std::string file_name(const std::string& path) {
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string directory_of(const std::string& path) {
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

std::int32_t parse_weight(std::string_view text) {
    std::string value(trim(text));
    if (!value.empty() && value.back() == '%') value.pop_back();  // Rime: a percentage
    if (value.empty()) return 0;
    char* end = nullptr;
    const double number = std::strtod(value.c_str(), &end);
    if (end == value.c_str()) return 0;
    const double limit = static_cast<double>((std::numeric_limits<std::int32_t>::max)());
    return static_cast<std::int32_t>(std::clamp(number, -limit, limit));
}

// The first code point of UTF-8 text and whether it is the only one.
bool single_code_point(std::string_view text, std::uint32_t* point) {
    if (text.empty()) return false;
    const auto lead = static_cast<unsigned char>(text[0]);
    std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    if (text.size() != length) return false;
    std::uint32_t value = length == 1 ? lead : length == 2 ? lead & 0x1F : length == 3 ? lead & 0x0F : lead & 0x07;
    for (std::size_t i = 1; i < length; ++i) value = (value << 6) | (static_cast<unsigned char>(text[i]) & 0x3F);
    *point = value;
    return true;
}

// Declared code keys (.cin %keyname, Rime speller/alphabet): lower case, no repeats; "" when they
// are not usable (another character, or more than the index holds), then the keys are collected.
std::string clean_alphabet(std::string_view keys) {
    std::string out;
    for (char key : keys) {
        if (key >= 'A' && key <= 'Z') key = static_cast<char>(key - 'A' + 'a');
        if (key < '!' || key > '~') return {};
        if (out.find(key) == std::string::npos) out.push_back(key);
    }
    return out.size() <= kTableMaxAlphabet ? out : std::string();
}

// ─── Collecting entries ──────────────────────────────────────────────────────

class Collector {
public:
    explicit Collector(TableSource* source) : source_(source) {}

    void set_declared_alphabet(const std::string& alphabet) {
        declared_ = !alphabet.empty();
        source_->alphabet = alphabet;
    }

    void bad(const std::string& file, std::size_t line, const char* reason) {
        ++source_->bad_line_count;
        if (source_->bad_lines.size() < kTableBadLinesKept) {
            source_->bad_lines.push_back({file, line, reason});
        }
    }

    // One data line. Returns false when it was bad.
    bool add(const std::string& file, std::size_t line, std::string_view raw_code,
             std::string_view raw_text, std::string_view weight) {
        ++source_->data_lines;
        const std::string_view code_view = trim(raw_code);
        const std::string_view text = trim(raw_text);
        if (code_view.find(kReplacementUtf8) != std::string_view::npos ||
            text.find(kReplacementUtf8) != std::string_view::npos) {
            bad(file, line, "unreadable");
            return false;
        }
        if (code_view.empty() || text.empty()) {
            bad(file, line, code_view.empty() ? "columns" : "text");
            return false;
        }
        if (code_view.find(' ') != std::string_view::npos) ++pinyin_like_;
        std::string code;
        bool lowered = false;
        for (char c : code_view) {
            if (c < '!' || c > '~') {
                bad(file, line, "code_chars");
                return false;
            }
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
                lowered = true;
            }
            code.push_back(c);
        }
        if (code.size() > kTableMaxCodeLength) {
            ++too_long_;
            longest_ = (std::max)(longest_, code.size());
            bad(file, line, "code_length");
            return false;
        }
        for (char key : code) {
            if (source_->alphabet.find(key) != std::string::npos) continue;
            if (declared_) {
                bad(file, line, "code_keys");
                return false;
            }
            source_->alphabet.push_back(key);
        }
        if (text.size() > kTableMaxTextBytes) {
            bad(file, line, "text");
            return false;
        }
        // Codes that differ only by case: "Ab" and "ab" are two codes the table cannot keep.
        const auto [place, inserted] = originals_.emplace(code, std::string(code_view));
        if (!inserted && place->second != code_view) case_clash_ = true;
        if (lowered) ++source_->lowered_codes;
        source_->entries.push_back({std::move(code), std::string(text), parse_weight(weight)});
        source_->max_code_length =
            (std::max)(source_->max_code_length, static_cast<int>(source_->entries.back().code.size()));
        return true;
    }

    std::size_t pinyin_like() const { return pinyin_like_; }
    std::size_t too_long() const { return too_long_; }
    std::size_t longest() const { return longest_; }
    bool case_clash() const { return case_clash_; }

private:
    TableSource* source_;
    bool declared_ = false;
    std::size_t pinyin_like_ = 0;
    std::size_t too_long_ = 0;
    std::size_t longest_ = 0;
    bool case_clash_ = false;
    std::unordered_map<std::string, std::string> originals_;
};

// ─── Reading files ───────────────────────────────────────────────────────────

struct ReadContext {
    const TableLimits* limits = nullptr;
    std::uint64_t bytes_left = 0;
    TableSource* source = nullptr;
};

TableSourceResult fail(TableSourceError error, std::string detail) {
    return {error, std::move(detail)};
}

// The file as UTF-8 text; counts its bytes against the size limit.
TableSourceResult read_decoded(const std::string& path, ReadContext* context, std::string* text,
                               TextEncoding* encoding) {
    std::uint64_t size = 0;
    if (!file_size_utf8(path, &size)) return fail(TableSourceError::kRead, path);
    const std::uint64_t limit =
        static_cast<std::uint64_t>(context->limits->max_entries) * kTableMaxBytesPerEntry;
    if (size > context->bytes_left) return fail(TableSourceError::kTooLarge, std::to_string(limit));
    context->bytes_left -= size;
    std::string bytes;
    if (!read_text_file_utf8(path, &bytes, size)) return fail(TableSourceError::kRead, path);
    std::size_t unreadable = 0;
    *text = decode_cjk_text(bytes, encoding, &unreadable);
    context->source->unreadable_lines += unreadable;
    context->source->files.push_back(path);
    return {};
}

// .cin (gcin / OpenVanilla): %cname, %ename, %selkey, %keyname begin..end, %chardef begin..end;
// other "%x begin" blocks (%quick, ...) and other % lines are skipped.
void read_cin(const std::string& text, const std::string& name, TableSource* source,
              Collector* collector) {
    enum class Block { kNone, kKeyname, kChardef, kSkip } block = Block::kNone;
    std::string skip_end;
    std::string ename;
    std::string selkey;
    std::string keyname_keys;
    const auto lines = split_lines(text);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view line = trim(lines[i]);
        if (line.empty()) continue;
        const auto [word, rest] = split_word(line);
        if (block == Block::kSkip) {
            if (word == skip_end && rest == "end") block = Block::kNone;
            continue;
        }
        if (block == Block::kChardef) {
            if (word == "%chardef" && rest == "end") {
                block = Block::kNone;
            } else if (line.front() != '#') {
                collector->add(name, i + 1, word, rest, {});
            }
            continue;
        }
        if (line.front() == '#') continue;
        if (block == Block::kKeyname) {
            if (word == "%keyname" && rest == "end") {
                block = Block::kNone;
                collector->set_declared_alphabet(clean_alphabet(keyname_keys));
            } else if (word.size() == 1) {
                char key = word[0];
                if (key >= 'A' && key <= 'Z') key = static_cast<char>(key - 'A' + 'a');
                keyname_keys.push_back(key);
                if (!rest.empty()) source->key_names[key] = std::string(rest);
            }
            continue;
        }
        if (word.empty() || word.front() != '%') continue;
        if (word == "%keyname" && rest == "begin") {
            block = Block::kKeyname;
        } else if (word == "%chardef" && rest == "begin") {
            block = Block::kChardef;
        } else if (rest == "begin") {
            block = Block::kSkip;
            skip_end = std::string(word);
        } else if (word == "%cname") {
            source->name = std::string(rest);
        } else if (word == "%ename") {
            ename = std::string(rest);
        } else if (word == "%selkey") {
            selkey = std::string(rest);
        }
    }
    if (source->name.empty()) source->name = ename;
    source->select_keys = selkey;
}

// Plain text: code<Tab>text[<Tab>weight] (or code and text split by spaces); text<Tab>code when
// the first column is not ASCII and the second is. # starts a comment line.
void read_plain(const std::string& text, const std::string& name, Collector* collector) {
    const auto lines = split_lines(text);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view line = trim(lines[i]);
        if (line.empty() || line.front() == '#') continue;
        std::string_view first, second, weight;
        if (line.find('\t') != std::string_view::npos) {
            const auto fields = split_tabs(line);
            first = fields[0];
            second = fields[1];
            if (fields.size() > 2) weight = fields[2];
        } else {
            std::tie(first, second) = split_word(line);
        }
        first = trim(first);
        second = trim(second);
        if (!all_ascii(first) && !second.empty() && all_ascii(second)) std::swap(first, second);
        collector->add(name, i + 1, first, second, weight);
    }
}

// Rime's encoder block, as build_builtin_tables.py read_encoder_rules reads it.
std::optional<TableEncoder> read_encoder(const std::vector<std::string_view>& header) {
    TableEncoder encoder;
    bool in_encoder = false;
    TableEncoderRule* rule = nullptr;
    for (const std::string_view line : header) {
        if (!starts_with(line, " ") && !starts_with(line, "-")) {
            in_encoder = starts_with(line, "encoder:");
            continue;
        }
        if (!in_encoder) continue;
        std::string_view text = trim(line);
        if (starts_with(text, "- length_equal:") || starts_with(text, "- length_in_range:")) {
            encoder.rules.emplace_back();
            rule = &encoder.rules.back();
            text.remove_prefix(2);
        }
        const std::size_t colon = text.find(':');
        const std::string value = colon == std::string_view::npos ? std::string() : unquote(text.substr(colon + 1));
        if (starts_with(text, "length_equal:") && rule != nullptr) {
            rule->length_low = rule->length_high = std::atoi(value.c_str());
            rule->range = false;
        } else if (starts_with(text, "length_in_range:") && rule != nullptr) {
            const std::string inner = std::string(trim(std::string_view(value)));
            const std::size_t comma = inner.find(',');
            if (comma != std::string::npos) {
                rule->length_low = std::atoi(inner.substr(inner.find('[') + 1).c_str());
                rule->length_high = std::atoi(inner.substr(comma + 1).c_str());
                rule->range = true;
            }
        } else if (starts_with(text, "formula:") && rule != nullptr) {
            rule->formula = value;
        } else if (starts_with(text, "tail_anchor:")) {
            encoder.tail_anchor = value;
        } else if (starts_with(text, "- ") && encoder.rules.empty()) {
            encoder.exclude_patterns.push_back(unquote(text.substr(2)));
        }
    }
    if (encoder.rules.empty()) return std::nullopt;
    return encoder;
}

// "key: [a, b]" or the "  - a" lines after "key:".
std::vector<std::string> yaml_list(const std::vector<std::string_view>& header, std::string_view key) {
    std::vector<std::string> items;
    bool in_list = false;
    for (const std::string_view line : header) {
        if (!starts_with(line, " ") && !starts_with(line, "-")) {
            in_list = false;
            if (starts_with(line, key) && line.size() > key.size() && line[key.size()] == ':') {
                std::string_view value = trim(line.substr(key.size() + 1));
                if (!value.empty() && value.front() == '[') {
                    value = value.substr(1, value.find(']') == std::string_view::npos ? std::string_view::npos
                                                                                      : value.find(']') - 1);
                    std::size_t start = 0;
                    while (start <= value.size()) {
                        std::size_t comma = value.find(',', start);
                        if (comma == std::string_view::npos) comma = value.size();
                        const std::string item = unquote(value.substr(start, comma - start));
                        if (!item.empty()) items.push_back(item);
                        start = comma + 1;
                    }
                } else {
                    in_list = value.empty();
                }
            }
            continue;
        }
        const std::string_view text = trim(line);
        if (in_list && starts_with(text, "- ")) items.push_back(yaml_value(text.substr(2)));
    }
    return items;
}

// A top-level "key: value" of the header.
std::optional<std::string> yaml_top_value(const std::vector<std::string_view>& header, std::string_view key) {
    for (const std::string_view line : header) {
        if (starts_with(line, key) && line.size() > key.size() && line[key.size()] == ':') {
            return yaml_value(line.substr(key.size() + 1));
        }
    }
    return std::nullopt;
}

// "section/key" of a .schema.yaml (two levels, by indentation).
std::optional<std::string> yaml_child_value(const std::vector<std::string_view>& lines,
                                            std::string_view section, std::string_view key) {
    bool in_section = false;
    for (const std::string_view line : lines) {
        if (line.empty() || trim(line).empty() || trim(line).front() == '#') continue;
        if (line.front() != ' ' && line.front() != '\t') {
            in_section = starts_with(line, section) && line.size() > section.size() && line[section.size()] == ':';
            continue;
        }
        if (!in_section) continue;
        // Only the section's direct children: the first indentation level.
        const std::string_view text = trim(line);
        const std::size_t indent = line.find(text.substr(0, 1));
        if (indent > 4) continue;
        if (starts_with(text, key) && text.size() > key.size() && text[key.size()] == ':') {
            return yaml_value(text.substr(key.size() + 1));
        }
    }
    return std::nullopt;
}

struct RimeHeader {
    std::vector<std::string_view> lines;  // between --- and ...
    std::size_t body_start = 0;           // line index of the first body line
};

RimeHeader split_rime_header(const std::vector<std::string_view>& lines) {
    RimeHeader header;
    std::size_t i = 0;
    while (i < lines.size() && (trim(lines[i]).empty() || lines[i].front() == '#')) ++i;
    if (i >= lines.size() || trim(lines[i]) != "---") return header;  // no header
    for (std::size_t j = i + 1; j < lines.size(); ++j) {
        if (trim(lines[j]) == "...") {
            header.lines.assign(lines.begin() + static_cast<std::ptrdiff_t>(i + 1),
                                lines.begin() + static_cast<std::ptrdiff_t>(j));
            header.body_start = j + 1;
            return header;
        }
    }
    header.lines.assign(lines.begin() + static_cast<std::ptrdiff_t>(i + 1), lines.end());
    header.body_start = lines.size();
    return header;
}

struct RimeState {
    ReadContext* context = nullptr;
    Collector* collector = nullptr;
    std::set<std::string> visited;  // lower-case paths
    std::map<std::string, std::vector<std::string>> stems;
    bool no_code_column = false;
};

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

// One .dict.yaml: its import_tables first (as Rime merges them), then its own rows.
TableSourceResult read_rime_dict(const std::string& path, bool main_file, RimeState* state) {
    if (!state->visited.insert(lower_ascii(path)).second) return {};
    std::string text;
    TextEncoding encoding = TextEncoding::kUtf8;
    TableSourceResult result = read_decoded(path, state->context, &text, &encoding);
    if (!result.ok()) return result;
    TableSource* source = state->context->source;
    if (main_file) source->encoding = encoding;
    const auto lines = split_lines(text);
    const RimeHeader header = split_rime_header(lines);
    if (main_file) {
        if (source->name.empty()) source->name = yaml_top_value(header.lines, "name").value_or("");
        source->sort_original = yaml_top_value(header.lines, "sort").value_or("") == "original";
        source->use_preset_vocabulary =
            yaml_top_value(header.lines, "use_preset_vocabulary").value_or("") == "true";
        if (auto encoder = read_encoder(header.lines)) source->encoder = std::move(encoder);
    }
    for (const std::string& table : yaml_list(header.lines, "import_tables")) {
        result = read_rime_dict(directory_of(path) + table + ".dict.yaml", false, state);
        if (!result.ok()) return result;
    }
    std::vector<std::string> columns = yaml_list(header.lines, "columns");
    if (columns.empty()) columns = {"text", "code", "weight"};
    const auto column = [&](std::string_view name) -> int {
        const auto found = std::find(columns.begin(), columns.end(), name);
        return found == columns.end() ? -1 : static_cast<int>(found - columns.begin());
    };
    const int text_column = column("text");
    const int code_column = column("code");
    const int weight_column = column("weight");
    const int stem_column = column("stem");
    const std::string name = file_name(path);
    bool any_row = false;
    for (std::size_t i = header.body_start; i < lines.size(); ++i) {
        const std::string_view line = lines[i];
        if (trim(line).empty() || line.front() == '#') continue;
        any_row = true;
        if (code_column < 0 || text_column < 0) continue;
        const auto fields = split_tabs(line);
        const auto field = [&](int index) -> std::string_view {
            return index >= 0 && static_cast<std::size_t>(index) < fields.size() ? fields[static_cast<std::size_t>(index)]
                                                                                    : std::string_view();
        };
        // A row without a code is a word for Rime's encoder to code; we use only coded rows
        // (as build_builtin_tables.py does), so with an encoder it is not a bad line.
        if (source->encoder && !trim(field(text_column)).empty() && trim(field(code_column)).empty()) {
            ++source->uncoded_rows;
            continue;
        }
        if (static_cast<std::size_t>((std::max)(text_column, code_column)) >= fields.size()) {
            ++source->data_lines;
            state->collector->bad(name, i + 1, "columns");
            continue;
        }
        state->collector->add(name, i + 1, field(code_column), field(text_column), field(weight_column));
        const std::string stem(trim(field(stem_column)));
        if (!stem.empty()) {
            auto& stems = state->stems[std::string(trim(field(text_column)))];
            if (std::find(stems.begin(), stems.end(), stem) == stems.end()) stems.push_back(stem);
        }
    }
    if (any_row && (code_column < 0 || text_column < 0)) state->no_code_column = true;
    return {};
}

// .schema.yaml: speller/alphabet, max_code_length, auto_select; menu/alternative_select_keys;
// schema/name; translator/dictionary; and an encoder block if it has one.
TableSourceResult read_rime_schema(const std::string& path, ReadContext* context, std::string* dictionary,
                                   Collector* collector) {
    std::string text;
    TextEncoding encoding = TextEncoding::kUtf8;
    TableSourceResult result = read_decoded(path, context, &text, &encoding);
    if (!result.ok()) return result;
    TableSource* source = context->source;
    const auto lines = split_lines(text);
    if (auto name = yaml_child_value(lines, "schema", "name")) source->name = *name;
    if (auto alphabet = yaml_child_value(lines, "speller", "alphabet")) {
        collector->set_declared_alphabet(clean_alphabet(*alphabet));
    }
    if (auto length = yaml_child_value(lines, "speller", "max_code_length")) {
        source->schema_max_code_length = std::atoi(length->c_str());
    }
    if (auto auto_select = yaml_child_value(lines, "speller", "auto_select")) {
        source->auto_select = *auto_select == "true";
    }
    if (auto keys = yaml_child_value(lines, "menu", "alternative_select_keys")) source->select_keys = *keys;
    if (auto name = yaml_child_value(lines, "translator", "dictionary")) *dictionary = *name;
    if (auto encoder = read_encoder(lines)) source->encoder = std::move(encoder);
    return {};
}

bool exists(const std::string& path) {
    std::uint64_t size = 0;
    return file_size_utf8(path, &size);
}

// Codes that are also code keys cannot select; what is left, or "" for the default digits.
std::string select_keys_without_codes(const std::string& keys, const std::string& alphabet) {
    std::string out;
    for (char key : keys) {
        if (key < '!' || key > '~' || alphabet.find(key) != std::string::npos ||
            out.find(key) != std::string::npos) {
            continue;
        }
        out.push_back(key);
    }
    return out;
}

}  // namespace

const char* text_encoding_name(TextEncoding encoding) {
    switch (encoding) {
    case TextEncoding::kUtf8: return "utf-8";
    case TextEncoding::kUtf8Bom: return "utf-8-bom";
    case TextEncoding::kUtf16Le: return "utf-16le";
    case TextEncoding::kUtf16Be: return "utf-16be";
    case TextEncoding::kGbk: return "gbk";
    case TextEncoding::kBig5: return "big5";
    }
    return "utf-8";
}

const char* table_format_name(TableFormat format) {
    switch (format) {
    case TableFormat::kRime: return "rime";
    case TableFormat::kCin: return "cin";
    case TableFormat::kPlain: return "plain";
    }
    return "plain";
}

const char* table_source_error_name(TableSourceError error) {
    switch (error) {
    case TableSourceError::kNone: return "none";
    case TableSourceError::kRead: return "read";
    case TableSourceError::kTooLarge: return "too_large";
    case TableSourceError::kNotATable: return "not_a_table";
    case TableSourceError::kPinyin: return "pinyin";
    case TableSourceError::kCaseSensitive: return "case_sensitive";
    case TableSourceError::kTooManyKeys: return "too_many_keys";
    case TableSourceError::kCodeTooLong: return "code_too_long";
    case TableSourceError::kTooManyBadLines: return "too_many_bad_lines";
    case TableSourceError::kUnreadable: return "unreadable";
    case TableSourceError::kTooManyEntries: return "too_many_entries";
    case TableSourceError::kEmpty: return "empty";
    }
    return "none";
}

TableLimits table_limits(const Config& config) {
    TableLimits limits;
    limits.max_entries = static_cast<std::size_t>((std::max)(config.tables_import_max_entries, 1));
    limits.max_bad_ratio = config.tables_import_max_bad_ratio;
    return limits;
}

std::string decode_cjk_text(std::string_view bytes, TextEncoding* encoding, std::size_t* unreadable_lines) {
    TextEncoding unused = TextEncoding::kUtf8;
    if (encoding == nullptr) encoding = &unused;
    if (unreadable_lines != nullptr) *unreadable_lines = 0;
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(bytes[i]); };
    if (bytes.size() >= 3 && byte(0) == 0xEF && byte(1) == 0xBB && byte(2) == 0xBF) {
        *encoding = TextEncoding::kUtf8Bom;
        return std::string(bytes.substr(3));
    }
    if (bytes.size() >= 2 && byte(0) == 0xFF && byte(1) == 0xFE) {
        *encoding = TextEncoding::kUtf16Le;
        return utf16_to_utf8(bytes.substr(2), false);
    }
    if (bytes.size() >= 2 && byte(0) == 0xFE && byte(1) == 0xFF) {
        *encoding = TextEncoding::kUtf16Be;
        return utf16_to_utf8(bytes.substr(2), true);
    }
    // UTF-16 without a BOM: ASCII text has every other byte zero.
    if (bytes.size() >= 4) {
        std::size_t odd_zero = 0, even_zero = 0;
        const std::size_t sample = (std::min)(bytes.size() & ~std::size_t{1}, std::size_t{4096});
        for (std::size_t i = 0; i < sample; i += 2) {
            even_zero += bytes[i] == '\0' ? 1 : 0;
            odd_zero += bytes[i + 1] == '\0' ? 1 : 0;
        }
        // A Chinese character can have a zero byte too (U+4E00 is 00 4E), so one side only needs
        // far more zeros than the other.
        const std::size_t pairs = sample / 2;
        if (odd_zero * 4 > pairs && even_zero * 8 < odd_zero) {
            *encoding = TextEncoding::kUtf16Le;
            return utf16_to_utf8(bytes, false);
        }
        if (even_zero * 4 > pairs && odd_zero * 8 < even_zero) {
            *encoding = TextEncoding::kUtf16Be;
            return utf16_to_utf8(bytes, true);
        }
    }
    if (valid_utf8(bytes)) {
        *encoding = TextEncoding::kUtf8;
        return std::string(bytes);
    }
    // UTF-8 with a few broken lines, GBK or Big5: most Big5 bytes are valid GBK too, so the reading
    // with more common characters wins (a wrong reading gives rare ones); then fewer unreadable
    // lines; then the first of UTF-8, GBK, Big5.
    const struct {
        TextEncoding encoding;
        CodePageReading reading;
    } readings[] = {{TextEncoding::kUtf8, read_code_page(bytes, CP_UTF8)},
                    {TextEncoding::kGbk, read_code_page(bytes, 936)},
                    {TextEncoding::kBig5, read_code_page(bytes, 950)}};
    const auto* chosen = &readings[0];
    for (const auto& candidate : readings) {
        if (candidate.reading.common > chosen->reading.common ||
            (candidate.reading.common == chosen->reading.common && candidate.reading.failed < chosen->reading.failed)) {
            chosen = &candidate;
        }
    }
    *encoding = chosen->encoding;
    if (unreadable_lines != nullptr) *unreadable_lines = chosen->reading.failed;
    return wide_to_utf8(chosen->reading.text.data(), chosen->reading.text.size());
}

TableSourceResult read_table_source(const std::string& path, const std::string& schema_path,
                                    const TableLimits& limits, TableSource* source) {
    *source = TableSource{};
    ReadContext context;
    context.limits = &limits;
    context.bytes_left = static_cast<std::uint64_t>(limits.max_entries) * kTableMaxBytesPerEntry;
    context.source = source;
    Collector collector(source);

    TableSourceResult result;
    if (ends_with_lower(path, ".dict.yaml") || ends_with_lower(path, ".schema.yaml")) {
        source->format = TableFormat::kRime;
        std::string dict_path = path;
        std::string schema = schema_path;
        if (ends_with_lower(path, ".schema.yaml")) {
            schema = path;
            dict_path.clear();
        } else if (schema.empty()) {
            const std::string name = file_name(path);
            const std::string guess =
                directory_of(path) + name.substr(0, name.size() - std::string_view(".dict.yaml").size()) + ".schema.yaml";
            if (exists(guess)) schema = guess;
        }
        if (!schema.empty()) {
            std::string dictionary;
            result = read_rime_schema(schema, &context, &dictionary, &collector);
            if (!result.ok()) return result;
            if (dict_path.empty()) {
                if (dictionary.empty()) return fail(TableSourceError::kNotATable, schema);
                dict_path = directory_of(schema) + dictionary + ".dict.yaml";
            }
        }
        RimeState state;
        state.context = &context;
        state.collector = &collector;
        const std::size_t schema_files = source->files.size();
        result = read_rime_dict(dict_path, true, &state);
        if (!result.ok()) return result;
        // The dictionary first in files, the schema last.
        if (schema_files == 1) std::rotate(source->files.begin(), source->files.begin() + 1, source->files.end());
        if (state.no_code_column) return fail(TableSourceError::kPinyin, file_name(dict_path));
        if (source->encoder && !state.stems.empty()) source->encoder->stems = std::move(state.stems);
    } else {
        std::string text;
        result = read_decoded(path, &context, &text, &source->encoding);
        if (!result.ok()) return result;
        if (ends_with_lower(path, ".cin")) {
            source->format = TableFormat::kCin;
            read_cin(text, file_name(path), source, &collector);
        } else {
            source->format = TableFormat::kPlain;
            read_plain(text, file_name(path), &collector);
        }
    }

    source->select_keys = select_keys_without_codes(source->select_keys, source->alphabet);
    if (source->data_lines == 0) return fail(TableSourceError::kNotATable, file_name(path));
    if (collector.pinyin_like() * 2 > source->data_lines) return fail(TableSourceError::kPinyin, file_name(path));
    if (collector.case_clash()) return fail(TableSourceError::kCaseSensitive, file_name(path));
    if (source->alphabet.size() > kTableMaxAlphabet) {
        return fail(TableSourceError::kTooManyKeys, std::to_string(source->alphabet.size()));
    }
    if (static_cast<double>(source->bad_line_count) > limits.max_bad_ratio * static_cast<double>(source->data_lines)) {
        if (collector.too_long() * 2 > source->bad_line_count) {
            return fail(TableSourceError::kCodeTooLong, std::to_string(collector.longest()));
        }
        if (source->unreadable_lines * 2 > source->bad_line_count) {  // "please save it as UTF-8"
            return fail(TableSourceError::kUnreadable, std::to_string(source->unreadable_lines));
        }
        const TableBadLine& first = source->bad_lines.front();
        return fail(TableSourceError::kTooManyBadLines, first.file + ":" + std::to_string(first.line));
    }
    if (source->entries.empty()) return fail(TableSourceError::kEmpty, file_name(path));
    if (source->entries.size() > limits.max_entries) {
        std::unordered_set<std::string> unique;
        for (const auto& entry : source->entries) unique.insert(entry.code + '\t' + entry.text);
        if (unique.size() > limits.max_entries) {
            return fail(TableSourceError::kTooManyEntries, std::to_string(unique.size()));
        }
    }
    return {};
}

TableScriptGuess guess_table_script(const std::vector<TableSourceEntry>& entries) {
    constexpr int kSample = 2000;
    TableScriptGuess guess;
    std::unordered_set<std::uint32_t> seen;
    int hans_only = 0;
    int hant_only = 0;
    for (const auto& entry : entries) {
        std::uint32_t point = 0;
        if (!single_code_point(entry.text, &point) || point < 0x80 || !seen.insert(point).second) continue;
        const bool hans = common_hans(point);
        const bool hant = common_hant(point);
        if (hans && !hant) ++hans_only;
        if (hant && !hans) ++hant_only;
        if (++guess.sampled >= kSample) break;
    }
    if (guess.sampled > 0) {
        guess.hans_percent = hans_only * 100 / guess.sampled;
        guess.hant_percent = hant_only * 100 / guess.sampled;
    }
    guess.lang = hant_only > hans_only ? "zh_hant" : "zh_hans";
    return guess;
}

std::string table_sources_sha256(const std::vector<std::string>& paths) {
    std::string lines;
    for (const std::string& path : paths) {
        std::uint64_t size = 0;
        std::string bytes;
        if (!file_size_utf8(path, &size) || !read_text_file_utf8(path, &bytes, size)) return {};
        const std::string digest = sha256_hex(bytes);
        if (digest.empty()) return {};
        lines += file_name(path);
        lines += '\0';
        lines += digest;
        lines += '\n';
    }
    return sha256_hex(lines);
}

}  // namespace cxxime
