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
constexpr char kFullWidthBar[] = "\xEF\xBD\x9C";  // ｜, between codes in a wanxiang cell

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

// "张" is the key, "gc,zh" or "gc zh" the codes: the ones that are codes.
std::vector<std::string> codes_in(std::string_view field) {
    std::vector<std::string> codes;
    std::size_t start = 0;
    while (start <= field.size()) {
        std::size_t end = field.find_first_of(", ", start);
        if (end == std::string_view::npos) end = field.size();
        const std::string code = code_of(trim(field.substr(start, end - start)));
        if (!code.empty()) codes.push_back(code);
        start = end + 1;
    }
    return codes;
}

// A line cut at its separator: tab, else '=', else the first space. `third` is the third column, or
// all that follows the second word of a line split by spaces.
struct Split {
    char separator = 0;
    std::string_view left, right, third;
};
Split split_line(std::string_view line) {
    Split split;
    std::size_t at = line.find('\t');
    if (at != std::string_view::npos) {
        split.separator = '\t';
        split.left = trim(line.substr(0, at));
        std::string_view rest = line.substr(at + 1);
        const std::size_t next = rest.find('\t');
        split.right = trim(rest.substr(0, next));
        if (next != std::string_view::npos) {
            rest = rest.substr(next + 1);
            split.third = trim(rest.substr(0, rest.find('\t')));
        }
        return split;
    }
    const std::string_view t = trim(line);
    at = t.find('=');
    if (at == std::string_view::npos) at = t.find(' ');
    if (at == std::string_view::npos) return split;
    split.separator = t[at];
    split.left = trim(t.substr(0, at));
    split.right = trim(t.substr(at + 1));
    if (split.separator == ' ') {
        const std::size_t space = split.right.find(' ');
        if (space != std::string_view::npos) {
            split.third = split.right.substr(space + 1);
            split.right = split.right.substr(0, space);
        }
    }
    return split;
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

// A wanxiang cell: "口可 kk", "口可kk", "爫夊vw｜心夊xw", "wp,wy": the trailing letters of each part
// are its code, what is before the first one its hint.
void read_cell(std::string cell, std::vector<std::string>* codes, std::string* hint) {
    for (std::size_t at; (at = cell.find(kFullWidthBar)) != std::string::npos;) cell.replace(at, 3, ",");
    std::replace(cell.begin(), cell.end(), '|', ',');
    std::size_t start = 0;
    while (start <= cell.size()) {
        std::size_t end = cell.find(',', start);
        if (end == std::string::npos) end = cell.size();
        const std::string_view part = trim(std::string_view(cell).substr(start, end - start));
        std::size_t letters = part.size();
        while (letters > 0 && is_letter(part[letters - 1])) --letters;
        const std::string code = code_of(part.substr(letters));
        if (!code.empty()) {
            codes->push_back(code);
            if (hint->empty()) *hint = std::string(trim(part.substr(0, letters)));
        }
        start = end + 1;
    }
}

std::string file_stem(std::string_view file_name) {
    std::string stem(file_name);
    const std::size_t dot = stem.rfind('.');
    if (dot != std::string::npos && dot > 0) stem.erase(dot);
    if (stem.size() > 5 && stem.compare(stem.size() - 5, 5, ".dict") == 0) stem.erase(stem.size() - 5);
    return stem;
}

// "ZRM Moran" -> "zrm-moran"; empty when nothing of it fits an id.
std::string id_of(std::string_view stem) {
    std::string id;
    for (const char c : stem) {
        if (c >= 'A' && c <= 'Z') id += static_cast<char>(c - 'A' + 'a');
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-') id += c;
        else if (c == ' ') id += '-';
    }
    while (!id.empty() && (id.front() == '.' || id.front() == '-' || id.front() == '_')) id.erase(0, 1);
    if (id.size() > 56) id.resize(56);
    while (!id.empty() && (id.back() == '.' || id.back() == '-')) id.pop_back();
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

}  // namespace

AuxTableImport convert_aux_table(std::string_view bytes, std::string_view file_name, int column, double max_bad_ratio) {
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

    Collected collected;
    std::string format;
    const auto skip = [&](std::size_t number, std::string_view line) {
        ++out.skipped;
        if (out.skipped_examples.size() < 3) {
            out.skipped_examples.push_back(std::to_string(number) + ": " + utf8_prefix(line, 40));
        }
    };

    // A CSV with a header row: its first line has two commas or more and no tab or '=', and the
    // next line starts with one character and a comma.
    std::size_t header = lines.size();
    for (std::size_t i = first; i < lines.size(); ++i) {
        if (trim(lines[i]).empty()) continue;
        const std::string_view t = trim(lines[i]);
        if (!rime && t.find_first_of("\t=") == std::string_view::npos && std::count(t.begin(), t.end(), ',') >= 2) {
            for (std::size_t j = i + 1; j < lines.size(); ++j) {
                const std::string_view row = trim(lines[j]);
                if (row.empty() || row.front() == '#') continue;
                if (row.find(',') != std::string_view::npos && one_code_point(row.substr(0, row.find(',')))) header = i;
                break;
            }
        }
        break;
    }
    if (header < lines.size()) {
        const std::vector<std::string> names = csv_cells(trim(lines[header]));
        for (std::size_t k = 1; k < names.size(); ++k) {
            const std::string name(trim(names[k]));
            out.columns.push_back(name.empty() ? std::to_string(k) : strip_invisible_characters(name));
        }
        if (column < 0 && out.columns.size() == 1) column = 0;
        if (column < 0) {
            out.needs_column = true;
            return out;
        }
        if (static_cast<std::size_t>(column) >= out.columns.size()) {
            return fail(std::move(out), "aux_import.err_no_codes",
                        {std::to_string(header + 1), utf8_prefix(trim(lines[header]), 40)});
        }
        format = utf8_prefix("csv " + out.columns[static_cast<std::size_t>(column)], 32);
        for (std::size_t i = header + 1; i < lines.size(); ++i) {
            const std::string_view t = trim(lines[i]);
            if (t.empty() || t.front() == '#') continue;
            const std::vector<std::string> cells = csv_cells(t);
            const std::size_t at = static_cast<std::size_t>(column) + 1;
            if (at >= cells.size() || trim(cells[at]).empty()) continue;  // not in this scheme
            ++out.lines;
            const char32_t character = han_of(trim(cells[0]));
            std::vector<std::string> codes;
            std::string hint;
            if (character) read_cell(cells[at], &codes, &hint);
            if (!character || codes.empty()) {
                skip(i + 1, t);
                continue;
            }
            collected.add(character, codes, hint);
        }
    } else {
        // Lines: which way round (character first or code first) by most lines.
        std::size_t char_first = 0, code_first = 0, sogou = 0;
        std::map<char, std::size_t> separators;
        for (std::size_t i = first; i < lines.size(); ++i) {
            const std::string_view t = trim(lines[i]);
            if (t.empty() || t.front() == '#') continue;
            const Split split = split_line(lines[i]);
            if (!split.separator) continue;
            if (sogou_code(split.left)) ++sogou;
            if (one_code_point(split.left) && !codes_in(split.right).empty()) {
                ++char_first;
                ++separators[split.separator];
            } else if (one_code_point(split.right) && !code_of(split.left).empty()) {
                ++code_first;
                ++separators[split.separator];
            }
        }
        if (sogou > char_first && sogou > code_first) {
            for (std::size_t i = first; i < lines.size(); ++i) {
                const std::string_view t = trim(lines[i]);
                if (sogou_code(split_line(t).left)) {
                    return fail(std::move(out), "aux_import.err_phrase_table", {utf8_prefix(t, 40)});
                }
            }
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

        // A third column that is mostly not a number (Rime's weight) is the hint: how the character splits.
        std::size_t thirds = 0, hints = 0;
        for (std::size_t i = first; i < lines.size(); ++i) {
            const Split split = split_line(lines[i]);
            if (split.separator != '\t' || split.third.empty()) continue;
            ++thirds;
            if (!is_number(split.third)) ++hints;
        }
        const bool hint_column = !reversed && hints * 2 > thirds && thirds > 0;

        for (std::size_t i = first; i < lines.size(); ++i) {
            const std::string_view t = trim(lines[i]);
            if (t.empty() || t.front() == '#') continue;
            ++out.lines;
            const Split split = split_line(lines[i]);
            const char32_t character = han_of(reversed ? split.right : split.left);
            std::vector<std::string> codes = codes_in(reversed ? split.left : split.right);
            if (!reversed && split.separator == ' ') {  // "张 gc zh": more codes
                for (std::string& code : codes_in(split.third)) codes.push_back(std::move(code));
            }
            if (!split.separator || !character || codes.empty()) {
                skip(i + 1, t);
                continue;
            }
            collected.add(character, codes, hint_column ? split.third : std::string_view());
        }
    }

    if (collected.entries.empty()) {
        std::size_t number = 0;
        std::string_view example;
        for (std::size_t i = first; i < lines.size() && example.empty(); ++i) {
            const std::string_view t = trim(lines[i]);
            if (!t.empty() && t.front() != '#') {
                number = i + 1;
                example = t;
            }
        }
        if (example.empty()) return fail(std::move(out), "aux_import.err_empty");
        return fail(std::move(out), "aux_import.err_no_codes", {std::to_string(number), utf8_prefix(example, 40)});
    }

    if (static_cast<double>(out.skipped) > static_cast<double>(out.lines) * max_bad_ratio) {
        return fail(std::move(out), "aux_import.err_bad_lines",
                    {std::to_string(out.skipped), std::to_string(out.lines), out.skipped_examples.front()});
    }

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
            if (!prefix && kept.size() < kMaxCodesPerChar) kept.push_back(code);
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
    if (column >= 0) {
        out.id += "-" + std::to_string(column + 1);
        name = out.columns[static_cast<std::size_t>(column)] + " (" + name + ")";
    }
    if (trim(name).empty()) name = out.id;
    out.name = utf8_prefix(name, kNameChars);

    nlohmann::ordered_json options = {{"encoding", out.encoding}};
    if (column >= 0) options["column"] = out.columns[static_cast<std::size_t>(column)];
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
