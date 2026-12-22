// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Plain aux-code tables as scheme packs (cxxime/aux_table_import.h, issue #91).

#include <cxxime/aux_table_import.h>

#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>

#include <json.hpp>

#include <cxxime/scheme_chars.h>
#include <cxxime/scheme_package.h>
#include <cxxime/table_source.h>
#include <cxxime/word_gap.h>

namespace cxxime {
namespace {

constexpr std::size_t kMaxCodeLength = 24;  // scheme.json's max_code_len
constexpr std::size_t kMaxCodesPerChar = 16;
constexpr std::size_t kMaxHintChars = 16;
constexpr std::size_t kNameChars = 40;
constexpr std::size_t kMaxExamples = 3;
// What separates codes (or characters) in one field, besides ',' ' ' '/' '|'.
constexpr const char* kWideSeparators[] = {"，", "、", "｜"};

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> lines_of(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        lines.push_back(line);
        start = end + 1;
    }
    return lines;
}

bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// 1-24 letters a-z (either case), lowercased; empty when it is not a code.
std::string code_of(std::string_view s) {
    if (s.empty() || s.size() > kMaxCodeLength || !std::all_of(s.begin(), s.end(), is_letter)) return {};
    std::string code(s);
    for (char& c : code) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return code;
}

// The character `s` is, folded; 0 unless it is exactly one Chinese character.
char32_t han_of(std::string_view s) {
    if (s.empty()) return 0;
    std::size_t i = 0;
    const char32_t c = fold_cjk_compatibility(utf8_code_point_at(s, &i));
    return i == s.size() && is_aux_han(c) ? c : 0;
}

// One code point and nothing else (any character: a radical or a broken one is still "a character").
bool one_code_point(std::string_view s) {
    if (s.empty()) return false;
    std::size_t i = 0;
    utf8_code_point_at(s, &i);
    return i == s.size() && static_cast<unsigned char>(s[0]) >= 0x80;
}

// The items of a field: "gc,zh", "gc zh", "gc/zh", "gc｜zh".
std::vector<std::string> items_in(std::string_view field) {
    std::string text(field);
    for (const char* wide : kWideSeparators) {
        const std::string_view mark = wide;
        for (std::size_t at; (at = text.find(mark)) != std::string::npos;) text.replace(at, mark.size(), ",");
    }
    std::vector<std::string> items;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = (std::min)(text.find_first_of(", /|", start), text.size());
        if (end > start) items.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return items;
}

// The field's codes, and the items that are none.
void read_codes(std::string_view field, std::vector<std::string>* codes, std::vector<std::string>* bad) {
    for (const std::string& item : items_in(field)) {
        const std::string code = code_of(item);
        if (code.empty()) bad->push_back(item);
        else codes->push_back(code);
    }
}

bool has_code(std::string_view field) {
    const std::vector<std::string> items = items_in(field);
    return std::any_of(items.begin(), items.end(), [](const std::string& item) { return !code_of(item).empty(); });
}

bool has_character(std::string_view field) {
    const std::vector<std::string> items = items_in(field);
    return std::any_of(items.begin(), items.end(), [](const std::string& item) { return one_code_point(item); });
}

// A line of the table cut into its fields: at the tabs, else at the first '=', else at the spaces.
struct Row {
    std::size_t number = 0;  // of the line, from 1
    std::string_view text;
    char separator = 0;      // 0: only one field
    std::vector<std::string_view> fields;
};
Row read_row(std::size_t number, std::string_view line) {
    Row row;
    row.number = number;
    row.text = trim(line);
    if (line.find('\t') != std::string_view::npos) {
        row.separator = '\t';
    } else if (row.text.find('=') != std::string_view::npos) {
        row.separator = '=';
    } else if (row.text.find(' ') != std::string_view::npos) {
        row.separator = ' ';
    }
    std::string_view rest = row.separator == '\t' ? line : row.text;
    while (true) {
        const bool cut = row.separator && !(row.separator == '=' && !row.fields.empty());
        const std::size_t end = cut ? rest.find(row.separator) : std::string_view::npos;
        const std::string_view field = trim(rest.substr(0, end));
        if (row.separator != ' ' || !field.empty()) row.fields.push_back(field);
        if (end == std::string_view::npos) return row;
        rest.remove_prefix(end + 1);
    }
}

// "weiva,5" of a Sogou phrase table: letters, a comma, a position.
bool sogou_code(std::string_view s) {
    const std::size_t comma = s.find(',');
    if (comma == std::string_view::npos || comma == 0 || comma + 1 == s.size()) return false;
    return std::all_of(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(comma), is_letter) &&
           std::all_of(s.begin() + static_cast<std::ptrdiff_t>(comma) + 1, s.end(),
                       [](char c) { return c >= '0' && c <= '9'; });
}

bool is_number(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || c == '.'; });
}

// The cells of a CSV line ("a,\"b,c\",d"); "" in a quoted cell is one quote.
std::vector<std::string> csv_cells(std::string_view line) {
    std::vector<std::string> cells(1);
    bool quoted = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '"' && i + 1 < line.size() && line[i + 1] == '"') {
                cells.back() += '"';
                ++i;
            } else if (c == '"') {
                quoted = false;
            } else {
                cells.back() += c;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            cells.emplace_back();
        } else {
            cells.back() += c;
        }
    }
    return cells;
}

// A wanxiang cell: "口可 kk", "口可kk", "爫夊vw｜心夊xw", "wp,wy": the trailing letters of each item
// are a code, what is before the first one its hint. `bad`: the items that should be a code and are not.
void read_cell(const std::string& cell, std::vector<std::string>* codes, std::string* hint,
               std::vector<std::string>* bad) {
    std::size_t first_code = std::string::npos;
    std::size_t at = 0;
    for (const std::string& item : items_in(cell)) {
        at = cell.find(item, at);
        std::size_t letters = item.size();
        while (letters > 0 && is_letter(item[letters - 1])) --letters;
        const std::string code = code_of(std::string_view(item).substr(letters));
        if (!code.empty()) {
            codes->push_back(code);
            if (first_code == std::string::npos) first_code = at + letters;
        } else if (std::any_of(item.begin(), item.end(), is_letter) &&
                   std::all_of(item.begin(), item.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; })) {
            bad->push_back(item);  // "l1"; anything else ("E䒑", ".") belongs to the hint
        }
        at += item.size();
    }
    if (first_code != std::string::npos) *hint = std::string(trim(std::string_view(cell).substr(0, first_code)));
}

std::string file_stem(std::string_view file_name) {
    std::string stem(file_name);
    const std::size_t dot = stem.rfind('.');
    if (dot != std::string::npos && dot > 0) stem.erase(dot);
    if (stem.size() > 5 && stem.compare(stem.size() - 5, 5, ".dict") == 0) stem.erase(stem.size() - 5);
    return stem;
}

// "ZRM Moran" -> "zrm-moran"; empty when nothing of it fits an id. A name with characters that do
// not fit gets a part of its hash, so 小鹤 v1 and 自然码 v1 are not both "v1".
std::string id_of(std::string_view stem) {
    std::string id;
    bool lost = false;
    for (const char c : stem) {
        if (c >= 'A' && c <= 'Z') id += static_cast<char>(c - 'A' + 'a');
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-') id += c;
        else if (c == ' ') id += '-';
        else if (static_cast<unsigned char>(c) >= 0x80) lost = true;
    }
    while (!id.empty() && (id.front() == '.' || id.front() == '-' || id.front() == '_')) id.erase(0, 1);
    if (id.size() > 48) id.resize(48);
    while (!id.empty() && (id.back() == '.' || id.back() == '-')) id.pop_back();
    if (lost && !id.empty()) id += "-" + sha256_hex(stem).substr(0, 6);
    return valid_scheme_id(id) ? id : std::string();
}

std::string utf8_prefix(std::string_view text, std::size_t max_chars) {
    std::size_t at = 0;
    for (std::size_t chars = 0; at < text.size() && chars < max_chars; ++chars) utf8_code_point_at(text, &at);
    return std::string(text.substr(0, at));
}

std::string utf8_of(char32_t c) {
    std::string out;
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
    return out;
}

// The characters read so far, in the order they first appear.
struct Collected {
    struct Entry {
        char32_t character = 0;
        std::vector<std::string> codes;
        std::string hint;
    };
    std::vector<Entry> entries;
    std::unordered_map<char32_t, std::size_t> index;

    void add(char32_t character, const std::vector<std::string>& codes, std::string_view hint) {
        auto found = index.find(character);
        if (found == index.end()) {
            found = index.emplace(character, entries.size()).first;
            entries.push_back({character, {}, {}});
        }
        Entry& entry = entries[found->second];
        for (const std::string& code : codes) {
            if (std::find(entry.codes.begin(), entry.codes.end(), code) == entry.codes.end()) entry.codes.push_back(code);
        }
        if (entry.hint.empty() && !hint.empty() && utf8_length(hint) <= kMaxHintChars &&
            hint.find_first_of("\t\r\n") == std::string_view::npos) {
            entry.hint = strip_invisible_characters(hint);
        }
    }
};

AuxTableImport fail(AuxTableImport out, std::string key, std::vector<std::string> args = {}) {
    out.ok = false;
    out.error_key = std::move(key);
    out.error_args = std::move(args);
    return out;
}

void add_example(std::vector<std::string>* examples, std::size_t number, std::string_view text) {
    if (examples->size() < kMaxExamples) examples->push_back(std::to_string(number) + ": " + utf8_prefix(text, 40));
}

// A code or character of a line that is used otherwise: not imported, but told.
void drop(AuxTableImport* out, const Row& row, const std::vector<std::string>& items) {
    if (items.empty()) return;
    out->dropped += items.size();
    add_example(&out->dropped_examples, row.number, row.text);
}

void skip(AuxTableImport* out, const Row& row) {
    ++out->skipped;
    add_example(&out->skipped_examples, row.number, row.text);
}

// ---- CSV ----

bool is_csv_row(const std::vector<std::string>& cells) { return cells.size() >= 2 && one_code_point(trim(cells[0])); }

// Whether the lines are a CSV: its first line has a comma and no tab or '=', and the next one starts
// with one character and a comma. `header`: whether the first line is a header ("字,码", "#,万象,墨奇")
// and not a character with its codes.
bool is_csv(const std::vector<std::string_view>& lines, std::size_t* first, bool* header) {
    for (std::size_t i = *first; i < lines.size(); ++i) {
        const std::string_view t = trim(lines[i]);
        if (t.empty()) continue;
        const std::vector<std::string> cells = csv_cells(t);
        std::vector<std::string> next;
        for (std::size_t j = i + 1; j < lines.size() && next.empty(); ++j) {
            const std::string_view row = trim(lines[j]);
            if (!row.empty() && row.front() != '#') next = csv_cells(row);
        }
        // A line with '#' is a header only when it has the columns of the next one, else a comment.
        if (t.front() == '#' && (cells.size() < 2 || cells.size() != next.size())) continue;
        if (cells.size() < 2 || t.find_first_of("\t=") != std::string_view::npos) return false;
        *first = i;
        *header = !is_csv_row(cells) || trim(cells[0]) == "字" ||
                  std::none_of(cells.begin() + 1, cells.end(), [](const std::string& cell) {
                      const std::string_view value = trim(cell);
                      return !value.empty() && is_letter(value.back());  // "gc", "弓长gc"
                  });
        return *header ? is_csv_row(next) : next.empty() || is_csv_row(next);
    }
    return false;
}

// Reads column `column` of the rows after the header (cells[column + 1] of each).
void read_csv(const std::vector<Row>& rows, std::size_t column, AuxTableImport* out, Collected* collected) {
    for (const Row& row : rows) {
        const std::vector<std::string> cells = csv_cells(row.text);
        if (column + 1 >= cells.size() || trim(cells[column + 1]).empty()) continue;  // not in this scheme
        ++out->lines;
        const char32_t character = han_of(trim(cells[0]));
        std::vector<std::string> codes, bad;
        std::string hint;
        read_cell(cells[column + 1], &codes, &hint, &bad);
        if (!character || codes.empty()) {
            skip(out, row);
            continue;
        }
        drop(out, row, bad);
        collected->add(character, codes, hint);
    }
}

// ---- Rime dictionaries with "pinyin;aux" or "shuangpin[aux" as the code ----

bool has_mark(const Row& row) {
    return row.separator == '\t' && one_code_point(row.fields[0]) &&
           row.fields[1].find_first_of(";[") != std::string_view::npos;
}

// "zhāng;gi;gi" -> "gi", "gi": the aux codes after the reading, one scheme each.
std::vector<std::string_view> marked_codes(const Row& row) {
    std::vector<std::string_view> parts;
    if (!has_mark(row)) return parts;
    std::string_view rest = row.fields[1];
    for (std::size_t at; (at = rest.find_first_of(";[")) != std::string_view::npos;) {
        rest.remove_prefix(at + 1);
        parts.push_back(trim(rest.substr(0, rest.find_first_of(";["))));
    }
    while (!parts.empty() && parts.back().empty()) parts.pop_back();  // "gi;" ends with a mark
    return parts;
}

void read_marked(const std::vector<Row>& rows, std::size_t column, AuxTableImport* out, Collected* collected) {
    for (const Row& row : rows) {
        const std::vector<std::string_view> parts = marked_codes(row);
        const std::string_view part = column < parts.size() ? parts[column] : std::string_view();
        if (part.empty() && has_mark(row)) continue;  // not in this scheme
        ++out->lines;
        const char32_t character = han_of(row.fields[0]);
        std::vector<std::string> codes, bad;
        read_codes(part, &codes, &bad);
        if (!character || codes.empty()) {
            skip(out, row);
            continue;
        }
        drop(out, row, bad);
        collected->add(character, codes, {});
    }
}

// ---- Readings (issue #97's audit: tables whose codes carry the pinyin) ----

// One way to type a reading: full pinyin (no scheme) or a shuangpin scheme.
struct ReadingWay {
    std::string label;
    const SchemeCodeMap* scheme = nullptr;
};
std::vector<ReadingWay> reading_ways(const AuxReadings& readings) {
    std::vector<ReadingWay> ways = {{"general.full_pinyin", nullptr}};
    for (const auto& [label, codes] : readings.shuangpin) ways.push_back({label, &codes});
    return ways;
}

// What `character` is typed with that way; empty when its reading is not known.
std::vector<std::string> spellings_of(char32_t character, const AuxReadings& readings, const ReadingWay& way) {
    const auto found = readings.syllables.find(character);
    if (found == readings.syllables.end()) return {};
    if (!way.scheme) return found->second;
    std::vector<std::string> spellings;
    for (const std::string& syllable : found->second) {
        const auto codes = way.scheme->find(syllable);
        if (codes != way.scheme->end()) spellings.insert(spellings.end(), codes->second.begin(), codes->second.end());
    }
    return spellings;
}

// How many letters of `code` are the reading: the longest spelling it starts with, or all of them
// when it is only the start of one (the short codes of 小鹤音形: 我 = w); 0: it does not carry it.
std::size_t reading_length(const std::string& code, const std::vector<std::string>& spellings) {
    std::size_t length = 0;
    for (const std::string& spelling : spellings) {
        const std::size_t common = (std::min)(code.size(), spelling.size());
        if (code.compare(0, common, spelling, 0, common) == 0) length = (std::max)(length, common);
    }
    return length;
}

// ---- Lines ----

// Whether field `k` of the rows is a pinyin column: most of its codes are a reading of the character.
bool is_reading_column(const std::vector<Row>& rows, std::size_t k, const AuxReadings& readings) {
    for (const ReadingWay& way : reading_ways(readings)) {
        std::size_t known = 0, same = 0;
        for (const Row& row : rows) {
            if (k >= row.fields.size() || row.fields[k].empty()) continue;
            const std::vector<std::string> spellings = spellings_of(han_of(row.fields[0]), readings, way);
            if (spellings.empty()) continue;
            ++known;
            const std::string code = code_of(row.fields[k]);
            if (std::find(spellings.begin(), spellings.end(), code) != spellings.end()) ++same;
        }
        if (same * 2 > known) return true;
    }
    return false;
}

// Character first: which fields hold the codes, and which one the hint (how the character splits; 0: none).
struct Columns {
    std::vector<std::size_t> codes;
    std::size_t hint = 0;
};
Columns find_columns(const std::vector<Row>& rows, const AuxReadings& readings) {
    Columns columns;
    std::size_t width = 0;
    for (const Row& row : rows) width = (std::max)(width, row.fields.size());
    std::vector<std::size_t> reading;
    for (std::size_t k = 1; k < width; ++k) {
        std::size_t filled = 0, codes = 0, numbers = 0;
        for (const Row& row : rows) {
            if (k >= row.fields.size() || row.fields[k].empty()) continue;
            ++filled;
            if (is_number(row.fields[k])) ++numbers;
            else if (has_code(row.fields[k])) ++codes;
        }
        if (codes * 2 > filled) {
            if (is_reading_column(rows, k, readings)) reading.push_back(k);
            else columns.codes.push_back(k);
        } else if (!columns.codes.empty()) {
            // The codes end here: a later column of letters is a note ("auto" of rime-moran).
            if (numbers * 2 <= filled) columns.hint = k;
            break;
        }
    }
    if (columns.codes.empty()) columns.codes = reading;  // nothing but the reading: refused later
    if (columns.codes.empty()) columns.codes.push_back(1);
    return columns;
}

void read_characters_first(const std::vector<Row>& rows, const AuxReadings& readings, AuxTableImport* out,
                           Collected* collected) {
    const Columns columns = find_columns(rows, readings);
    for (const Row& row : rows) {
        ++out->lines;
        std::vector<std::string> codes, bad;
        for (const std::size_t k : columns.codes) {
            if (k < row.fields.size()) read_codes(row.fields[k], &codes, &bad);
        }
        const char32_t character = han_of(row.fields[0]);
        if (!character || codes.empty()) {
            skip(out, row);
            continue;
        }
        drop(out, row, bad);
        const bool hint = columns.hint > 0 && columns.hint < row.fields.size();
        collected->add(character, codes, hint ? row.fields[columns.hint] : std::string_view());
    }
}

// Code first: every other field holds characters ("lz 〇 㓯 㚹"); a number is a weight.
void read_codes_first(const std::vector<Row>& rows, AuxTableImport* out, Collected* collected) {
    for (const Row& row : rows) {
        ++out->lines;
        std::vector<std::string> codes, bad;
        read_codes(row.fields[0], &codes, &bad);
        std::vector<char32_t> characters;
        for (std::size_t k = 1; k < row.fields.size(); ++k) {
            for (const std::string& item : items_in(row.fields[k])) {
                if (const char32_t character = han_of(item)) characters.push_back(character);
                else if (!is_number(item)) bad.push_back(item);
            }
        }
        if (codes.empty() || characters.empty()) {
            skip(out, row);
            continue;
        }
        drop(out, row, bad);
        for (const char32_t character : characters) collected->add(character, codes, {});
    }
}

// ---- Codes that start with the reading ----

// When the codes start with the character's reading (小鹤音形 vhgi = vh + gi), keeps what follows it.
// Only when all but `max_bad_ratio` of them do; when only most do it is not clear what the codes
// are: false, `out` holds the error.
bool remove_readings(const AuxReadings& readings, double max_bad_ratio, AuxTableImport* out, Collected* collected) {
    ReadingWay best;
    std::size_t best_fit = 0, total = 0;
    for (const ReadingWay& way : reading_ways(readings)) {
        std::size_t fit = 0, known = 0;
        for (const Collected::Entry& entry : collected->entries) {
            const std::vector<std::string> spellings = spellings_of(entry.character, readings, way);
            if (spellings.empty()) continue;
            known += entry.codes.size();
            for (const std::string& code : entry.codes) fit += reading_length(code, spellings) > 0 ? 1 : 0;
        }
        if (fit > best_fit) {
            best = way;
            best_fit = fit;
            total = known;
        }
    }
    if (best_fit * 2 <= total) return true;  // an ordinary table

    std::vector<Collected::Entry> kept;
    std::string odd, only;  // an example of a code without the reading, and of one with nothing else
    std::size_t lost = 0;
    for (const Collected::Entry& entry : collected->entries) {
        const std::vector<std::string> spellings = spellings_of(entry.character, readings, best);
        Collected::Entry left = {entry.character, {}, entry.hint};
        for (const std::string& code : entry.codes) {
            const std::size_t length = reading_length(code, spellings);
            if (length == 0) {
                ++lost;
                if (odd.empty()) odd = utf8_of(entry.character) + "=" + code;
            } else if (length < code.size()) {
                const std::string rest = code.substr(length);
                if (std::find(left.codes.begin(), left.codes.end(), rest) == left.codes.end()) left.codes.push_back(rest);
            } else if (only.empty()) {
                only = utf8_of(entry.character) + "=" + code;
            }
        }
        if (!left.codes.empty()) kept.push_back(std::move(left));
    }
    if (static_cast<double>(total - best_fit) > static_cast<double>(total) * max_bad_ratio) {
        *out = fail(std::move(*out), "aux_import.err_part_reading",
                    {std::to_string(best_fit), std::to_string(total), odd});
        return false;
    }
    if (kept.empty()) {
        *out = fail(std::move(*out), "aux_import.err_only_reading", {only});
        return false;
    }
    if (lost > 0) {
        out->dropped += lost;
        if (out->dropped_examples.size() < kMaxExamples) out->dropped_examples.push_back(odd);
    }
    out->no_aux = collected->entries.size() - kept.size();
    out->reading = best.label;
    collected->entries = std::move(kept);
    return true;
}

}  // namespace

AuxTableImport convert_aux_table(std::string_view bytes, std::string_view file_name, int column, double max_bad_ratio,
                                 const AuxReadings& readings) {
    AuxTableImport out;
    TextEncoding encoding = TextEncoding::kUtf8;
    const std::string text = decode_cjk_text(bytes, &encoding);
    out.encoding = text_encoding_name(encoding);
    const std::vector<std::string_view> lines = lines_of(text);

    // A Rime dictionary: comments, then the YAML header between "---" and "...".
    std::size_t first = 0;
    bool rime = false;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view t = trim(lines[i]);
        if (t.empty() || t.front() == '#') continue;
        if (t == "---") {
            for (std::size_t j = i + 1; j < lines.size(); ++j) {
                if (trim(lines[j]) == "...") {
                    first = j + 1;
                    rime = true;
                    break;
                }
            }
        }
        break;
    }

    bool header = false;
    const bool csv = !rime && is_csv(lines, &first, &header);
    const std::size_t first_row = first + (csv && header ? 1 : 0);
    std::vector<Row> rows;
    for (std::size_t i = first_row; i < lines.size(); ++i) {
        const std::string_view t = trim(lines[i]);
        if (!t.empty() && t.front() != '#') rows.push_back(read_row(i + 1, lines[i]));
    }

    // Several aux schemes side by side: a CSV's columns, or the codes after "pinyin;".
    std::size_t marked = 0, characters = 0, schemes = 0;
    for (const Row& row : rows) {
        if (!one_code_point(row.fields[0])) continue;
        ++characters;
        if (!has_mark(row)) continue;
        const std::vector<std::string_view> parts = marked_codes(row);
        if (!parts.empty() && std::none_of(parts.begin(), parts.end(), has_code)) continue;  // "&nbsp;"
        ++marked;
        schemes = (std::max)(schemes, parts.size());
    }
    const bool with_reading = !csv && schemes > 0 && marked * 2 > characters;
    std::vector<std::string> labels;  // of the columns, for the pack's name
    if (csv) {
        const std::vector<std::string> cells = csv_cells(trim(lines[first]));
        for (std::size_t k = 1; k < cells.size(); ++k) {
            const std::string name = header ? strip_invisible_characters(trim(cells[k])) : std::string();
            labels.push_back(name.empty() ? std::to_string(k) : name);
        }
        out.columns = labels;
    } else if (with_reading) {
        // The file does not name them: a number, with a code to tell them apart ("2 (张 gi)").
        for (std::size_t k = 0; k < schemes; ++k) {
            labels.push_back(std::to_string(k + 1));
            out.columns.push_back(labels.back());
            for (const Row& row : rows) {
                const std::vector<std::string_view> parts = marked_codes(row);
                if (k >= parts.size() || parts[k].empty()) continue;
                out.columns.back() += " (" + std::string(row.fields[0]) + " " + std::string(parts[k]) + ")";
                break;
            }
        }
    }
    if (column < 0 && out.columns.size() == 1) column = 0;
    if (column < 0 && !out.columns.empty()) {
        out.needs_column = true;
        return out;
    }
    if (!out.columns.empty() && static_cast<std::size_t>(column) >= out.columns.size()) {
        return fail(std::move(out), "aux_import.err_no_codes",
                    {std::to_string(first + 1), utf8_prefix(trim(lines[first]), 40)});
    }

    Collected collected;
    std::string format;
    if (csv) {
        format = utf8_prefix("csv " + labels[static_cast<std::size_t>(column)], 32);
        read_csv(rows, static_cast<std::size_t>(column), &out, &collected);
    } else if (with_reading) {
        format = std::string(rime ? "rime " : "") + "char<Tab>pinyin;code";
        read_marked(rows, static_cast<std::size_t>(column), &out, &collected);
    } else {
        // Lines: which way round (character first or code first) by most lines.
        std::size_t char_first = 0, code_first = 0;
        std::vector<const Row*> sogou;
        std::map<char, std::size_t> separators;
        for (const Row& row : rows) {
            if (!row.separator) continue;
            if (sogou_code(row.fields[0])) {
                sogou.push_back(&row);
            } else if (one_code_point(row.fields[0]) && std::any_of(row.fields.begin() + 1, row.fields.end(), has_code)) {
                ++char_first;
                ++separators[row.separator];
            } else if (has_code(row.fields[0]) && std::any_of(row.fields.begin() + 1, row.fields.end(), has_character)) {
                ++code_first;
                ++separators[row.separator];
            }
        }
        if (sogou.size() > char_first && sogou.size() > code_first) {
            return fail(std::move(out), "aux_import.err_phrase_table", {utf8_prefix(sogou.front()->text, 40)});
        }
        const bool reversed = code_first > char_first;
        char separator = '\t';
        std::size_t most = 0;
        for (const auto& [c, n] : separators) {
            if (n > most) {
                most = n;
                separator = c;
            }
        }
        const std::string sep = separator == '\t' ? "<Tab>" : separator == '=' ? "=" : " ";
        format = (rime ? "rime " : "") + (reversed ? "code" + sep + "char" : "char" + sep + "code");
        if (reversed) {
            read_codes_first(rows, &out, &collected);
        } else {
            read_characters_first(rows, readings, &out, &collected);
        }
    }

    if (collected.entries.empty()) {
        if (rows.empty()) return fail(std::move(out), "aux_import.err_empty");
        return fail(std::move(out), "aux_import.err_no_codes",
                    {std::to_string(rows.front().number), utf8_prefix(rows.front().text, 40)});
    }

    if (static_cast<double>(out.skipped) > static_cast<double>(out.lines) * max_bad_ratio) {
        return fail(std::move(out), "aux_import.err_bad_lines",
                    {std::to_string(out.skipped), std::to_string(out.lines), out.skipped_examples.front()});
    }

    if (!remove_readings(readings, max_bad_ratio, &out, &collected)) return out;

    // A code that starts another code of the character is dropped ("e" beside "ek"); 16 at most.
    std::set<char> letters;
    std::size_t longest = 1;
    bool any_hint = false;
    std::string chars = "# " + std::string(file_name) + " (" + format + ", " + out.encoding + ")\n";
    for (Collected::Entry& entry : collected.entries) {
        std::vector<std::string> kept;
        for (const std::string& code : entry.codes) {
            const bool prefix = std::any_of(entry.codes.begin(), entry.codes.end(), [&](const std::string& other) {
                return other.size() > code.size() && other.compare(0, code.size(), code) == 0;
            });
            if (prefix) continue;
            if (kept.size() < kMaxCodesPerChar) kept.push_back(code);
            else ++out.over_limit;
        }
        chars += utf8_of(entry.character) + "\t";
        for (std::size_t k = 0; k < kept.size(); ++k) {
            chars += (k ? "," : "") + kept[k];
            letters.insert(kept[k].begin(), kept[k].end());
            longest = std::max(longest, kept[k].size());
        }
        if (!entry.hint.empty()) {
            chars += "\t" + entry.hint;
            any_hint = true;
        }
        chars += "\n";
        out.codes += kept.size();
    }
    out.chars = collected.entries.size();
    out.chars_tsv = std::move(chars);
    out.format = format;

    const std::string stem = file_stem(file_name);
    const std::string hash = sha256_hex(bytes);
    out.id = id_of(stem);
    if (out.id.empty()) out.id = "aux-" + hash.substr(0, 8);
    std::string name = strip_invisible_characters(stem);
    if (out.columns.size() > 1) {
        out.id += "-" + std::to_string(column + 1);
        name = labels[static_cast<std::size_t>(column)] + " (" + name + ")";
    }
    if (trim(name).empty()) name = out.id;
    out.name = utf8_prefix(name, kNameChars);

    nlohmann::ordered_json options = {{"encoding", out.encoding}};
    if (!labels.empty()) options["column"] = labels[static_cast<std::size_t>(column)];
    nlohmann::ordered_json aux = {{"alphabet", std::string(letters.begin(), letters.end())},
                                  {"max_code_len", longest},
                                  {"data", "chars.tsv"}};
    if (any_hint) aux["hint_column"] = true;
    const nlohmann::ordered_json manifest = {
        {"schema_version", kSchemeFormatVersion},
        {"kind", "aux_code"},
        {"id", out.id},
        {"name", out.name},
        {"converted_from", {{"format", format}, {"file", std::string(file_name)}, {"sha256", hash}, {"options", options}}},
        {"aux_code", aux},
    };
    out.scheme_json = manifest.dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace) + "\n";
    out.ok = true;
    return out;
}

}  // namespace cxxime
