// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Reading shape table files for import (table_source.h; issue #76, impl_shape.md §2.3 and R2).

#include <cxxime/table_source.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <regex>
#include <tuple>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include <windows.h>

#include <cxxime/config.h>
#include <cxxime/scheme_chars.h>
#include <cxxime/segmentor.h>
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
    std::size_t lines = 0;   // lines that are not empty
};

bool private_use(wchar_t c) { return c >= 0xE000 && c <= 0xF8FF; }

// no_private_use: a line read to a private-use character fails (code page 950 reads Big5-HKSCS's
// Hong Kong characters so; they would show as blanks).
CodePageReading read_code_page(std::string_view bytes, UINT code_page, bool no_private_use = false) {
    CodePageReading reading;
    const char line_end = bytes.find('\n') == std::string_view::npos ? '\r' : '\n';  // old Mac files: only CR
    std::size_t start = 0;
    while (start <= bytes.size()) {
        std::size_t end = bytes.find(line_end, start);
        const bool last = end == std::string_view::npos;
        if (last) end = bytes.size();
        const std::string_view line = bytes.substr(start, end - start);
        if (!line.empty()) {
            ++reading.lines;
            const int size = MultiByteToWideChar(code_page, MB_ERR_INVALID_CHARS, line.data(),
                                                 static_cast<int>(line.size()), nullptr, 0);
            std::wstring wide(static_cast<std::size_t>(size > 0 ? size : 0), L'\0');
            if (size > 0) {
                MultiByteToWideChar(code_page, MB_ERR_INVALID_CHARS, line.data(),
                                    static_cast<int>(line.size()), wide.data(), size);
            }
            if (size > 0 && !(no_private_use && std::any_of(wide.begin(), wide.end(), private_use))) {
                for (const wchar_t c : wide) {
                    const auto point = static_cast<std::uint32_t>(c);
                    if (common_hans(point) || common_hant(point)) ++reading.common;
                }
                reading.text += wide;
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

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string unquote(std::string_view value) {
    value = trim(value);
    if (value.size() >= 2 && value.front() == value.back() &&
        (value.front() == '"' || value.front() == '\'')) {
        return std::string(value.substr(1, value.size() - 2));
    }
    return std::string(value);
}

// A YAML scalar after "key:" or "- ": quotes removed ("..." with \\ and \" read), a trailing
// " # comment" dropped (also after a quoted value).
std::string yaml_value(std::string_view value) {
    value = trim(value);
    if (value.empty()) return {};
    const char quote = value.front();
    if (quote != '"' && quote != '\'') {
        const std::size_t comment = value.find(" #");
        if (comment != std::string_view::npos) value = trim(value.substr(0, comment));
        if (starts_with(value, "#")) return {};  // only a comment
        return std::string(value);
    }
    std::string out;
    for (std::size_t i = 1; i < value.size(); ++i) {
        if (value[i] == quote) return out;
        if (quote == '"' && value[i] == '\\' && i + 1 < value.size()) ++i;
        out.push_back(value[i]);
    }
    return std::string(value);  // no closing quote: as written
}

// A YAML comment line, or an empty one.
bool yaml_blank(std::string_view line) {
    line = trim(line);
    return line.empty() || line.front() == '#';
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

// ─── Rime speller/algebra ────────────────────────────────────────────────────

// One rule of speller/algebra, as Rime's calculus reads it: "xform/pattern/replacement/" (the
// character after the name splits the parts). xform rewrites a code, derive (abbrev, fuzz) adds the
// rewritten code, erase drops a matching code, xlit maps characters one to one.
struct AlgebraRule {
    std::string kind;
    std::regex pattern;
    std::string replacement;  // xlit: the characters to map from in `from`, to in `replacement`
    std::string from;
};

// The rules that can be applied; *skipped when one cannot (another kind, a pattern std::regex
// cannot read).
std::vector<AlgebraRule> parse_algebra(const std::vector<std::string>& items, bool* skipped) {
    std::vector<AlgebraRule> rules;
    for (const std::string& item : items) {
        const std::size_t sep = item.find_first_not_of("abcdefghijklmnopqrstuvwxyz");
        std::vector<std::string> parts;
        if (sep != std::string::npos && sep > 0) {
            std::size_t start = sep + 1;
            while (start <= item.size()) {
                std::size_t end = item.find(item[sep], start);
                if (end == std::string::npos) end = item.size();
                parts.push_back(item.substr(start, end - start));
                start = end + 1;
            }
        }
        AlgebraRule rule;
        rule.kind = sep == std::string::npos ? item : item.substr(0, sep);
        if (rule.kind == "abbrev" || rule.kind == "fuzz") rule.kind = "derive";
        const bool rewrite = rule.kind == "xform" || rule.kind == "derive";
        const bool usable = (rewrite && parts.size() >= 2) || (rule.kind == "erase" && !parts.empty()) ||
                            (rule.kind == "xlit" && parts.size() >= 2 && parts[0].size() == parts[1].size());
        if (!usable) {
            *skipped = true;
            continue;
        }
        if (rule.kind == "xlit") {
            rule.from = parts[0];
            rule.replacement = parts[1];
        } else {
            try {
                rule.pattern = std::regex(parts[0]);
            } catch (const std::regex_error&) {
                *skipped = true;
                continue;
            }
            if (rewrite) rule.replacement = parts[1];
        }
        rules.push_back(std::move(rule));
    }
    return rules;
}

// The codes a dictionary code stands for after the rules (none when erased).
std::vector<std::string> apply_algebra(const std::vector<AlgebraRule>& rules, std::string code) {
    std::vector<std::string> codes = {std::move(code)};
    for (const AlgebraRule& rule : rules) {
        std::vector<std::string> next;
        for (std::string& current : codes) {
            if (rule.kind == "erase") {
                if (!std::regex_match(current, rule.pattern)) next.push_back(std::move(current));
                continue;
            }
            std::string changed = current;
            if (rule.kind == "xlit") {
                for (char& c : changed) {
                    const std::size_t at = rule.from.find(c);
                    if (at != std::string::npos) c = rule.replacement[at];
                }
            } else if (std::regex_search(current, rule.pattern)) {
                changed = std::regex_replace(current, rule.pattern, rule.replacement);
            }
            if (rule.kind == "derive") next.push_back(current);
            if (!changed.empty() && (rule.kind != "derive" || changed != current)) next.push_back(std::move(changed));
        }
        codes = std::move(next);
    }
    return codes;
}

// ─── Collecting entries ──────────────────────────────────────────────────────

bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// Characters typed with Shift: with nothing composed they type punctuation, never start a code
// (Engine::process_key takes them as code keys inside a code only).
bool needs_shift(char key) { return std::string_view("~!@#$%^&*()_+{}|:\"<>?").find(key) != std::string_view::npos; }

// 多多's "$ddcmd(乡,乡)" types the first and shows the second: a plain text when both are the same.
std::string_view command_text(std::string_view text) {
    constexpr std::string_view kCommand = "$ddcmd(";
    if (!starts_with(text, kCommand) || text.back() != ')') return text;
    const std::string_view inner = text.substr(kCommand.size(), text.size() - kCommand.size() - 1);
    const std::size_t half = inner.size() / 2;
    const bool same = inner.size() > 2 && inner[half] == ',' && inner.substr(0, half) == inner.substr(half + 1);
    // "<date.yyyy>年" is filled in when typed, "\n" is a key.
    return same && inner.find_first_of("<\\") == std::string_view::npos ? inner.substr(0, half) : text;
}

// A command of the program the table was made for, not a text: it types the date, opens a file or
// repeats the last word ("$ddcmd(...)" of 多多, "$yyyy年$mon月", "农历$RIQI", "$LAST" of 小小 and 极点).
// Any other "$name" is text (小鹤's "$ofku`u(括号数字)").
bool is_command(std::string_view text) {
    static const std::set<std::string> kNames = {"ddcmd", "x", "last", "riqi", "week", "w", "yyyy", "y", "mon", "m",
                                                 "day", "d", "hour", "h", "min", "mi", "sec", "s"};
    for (std::size_t at = text.find('$'); at != std::string_view::npos; at = text.find('$', at + 1)) {
        std::string name;
        for (std::size_t i = at + 1; i < text.size() && is_letter(text[i]); ++i) name.push_back(static_cast<char>(text[i] | 0x20));
        if (kNames.count(name)) return true;
    }
    return false;
}

using Fields = std::vector<std::string_view>;

class Collector {
public:
    explicit Collector(TableSource* source) : source_(source) {}

    void set_declared_alphabet(const std::string& alphabet) {
        declared_ = !alphabet.empty();
        source_->alphabet = alphabet;
    }
    // A code longer than this is a bad line (fcitx Length, 小小 len, ibus MAX_KEY_LENGTH); 0: none.
    void set_declared_length(int length) { declared_length_ = length > 0 ? static_cast<std::size_t>(length) : 0; }
    void set_algebra(std::vector<AlgebraRule> rules) { algebra_ = std::move(rules); }

    void bad(const std::string& file, std::size_t line, const char* reason) {
        ++source_->bad_line_count;
        if (source_->bad_lines.size() < kTableBadLinesKept) {
            source_->bad_lines.push_back({file, line, reason});
        }
    }

    // One data line: its codes (nearly always one) and their texts in order (one, or several as
    // "code text text ..." has). A code or text that cannot be used is left out and the line counted
    // as a bad one; the rest of the line is kept.
    void add(const std::string& file, std::size_t line, const Fields& raw_codes, const Fields& raw_texts,
             std::string_view weight) {
        ++source_->data_lines;
        const char* problem = nullptr;  // the first one
        const auto leave_out = [&](const char* reason) {
            if (problem == nullptr) problem = reason;
        };
        Fields texts;
        bool command = false;
        for (const std::string_view raw : raw_texts) {
            const std::string_view text = command_text(trim(raw));
            if (is_command(text)) {
                command = true;
            } else if (text.find(kReplacementUtf8) != std::string_view::npos) {
                leave_out("unreadable");
            } else if (text.size() > kTableMaxTextBytes) {
                leave_out("text");
            } else if (!text.empty()) {
                texts.push_back(text);
            }
        }
        if (command) {
            ++source_->command_rows;
            if (texts.empty() && problem == nullptr) return;
        }
        const std::size_t entries_before = source_->entries.size();
        bool partial = false;  // read under one of the codes, as it should be
        bool outside = false;
        std::size_t too_long = 0;
        for (const std::string_view raw : raw_codes) {
            const std::string_view code = trim(raw);
            if (code.empty()) {
                leave_out("columns");
            } else if (code.find(kReplacementUtf8) != std::string_view::npos) {
                leave_out("unreadable");
            } else if (texts.empty()) {
                leave_out("text");
            } else {
                if (code.find(' ') != std::string_view::npos) ++pinyin_like_;
                const char* reason = add_code(file, line, code, texts, weight, &outside, &too_long);
                if (reason != nullptr) leave_out(reason);
                else partial = partial || source_->entries.size() > entries_before;
            }
        }
        const bool added = source_->entries.size() > entries_before;
        if (problem != nullptr) {
            bad(file, line, problem);
            if (partial) {
                ++partial_lines_;
            } else if (too_long > 0) {
                ++too_long_;
                longest_ = (std::max)(longest_, too_long);
            }
        } else if (!added && outside) {
            const std::string_view code = trim(raw_codes.front());
            if (raw_codes.size() == 1 && code.size() == 1 && !is_letter(code[0])) {
                ++source_->punctuation_rows;  // ", ，" of a .cin, a key %keyname does not list (finish, 3)
            } else if (source_->outside_rows++ == 0) {
                first_outside_ = file + ":" + std::to_string(line);
            }
        }
    }

    void add(const std::string& file, std::size_t line, std::string_view code, std::string_view text,
             std::string_view weight) {
        add(file, line, Fields(1, code), Fields(1, text), weight);
    }

    // A line with a later column that is not read (TextFirstLines).
    void add_extra_column_row() { ++source_->extra_column_rows; }

    // After the last line, the codes are final:
    // 1. Codes that differ only by case keep one spelling (all lower case if the table has it, else
    //    the first); the others are bad lines ("case").
    // 2. Codes that start with a key that needs Shift ("?a") cannot be typed: bad lines ("shift").
    // 3. A key that is not a letter and only one-key codes use (or that needs Shift) maps a
    //    punctuation key (.cin's ", ，"): those rows are left out, the key stays punctuation.
    // 4. Over 31 code keys, and a few codes use select keys (行列's w0-w9 symbol groups): those rows
    //    are bad lines ("selkey") and the keys select. When more than max_bad_ratio of them do, the
    //    keys are code keys (大易's digits).
    // 5. A key that is not a letter and no code uses is no code key (an alphabet or %keyname may
    //    list more than the codes use).
    // 6. key_binder's select keys against the codes (code keys win): a key that codes use after
    //    their first key is dropped; one that only starts codes (;q quick symbols) is both: it picks
    //    while candidates show.
    void finish(double max_bad_ratio) {
        if (case_clash_) {
            drop_entries([&](std::size_t i) {
                const auto mixed = mixed_.find(i);
                if (mixed == mixed_.end()) return false;
                const std::string& code = source_->entries[i].code;
                return mixed->second != (lower_seen_.count(code) ? code : spellings_[code]);
            }, "case", &case_rows_);
        }
        drop_entries([&](std::size_t i) {
            const std::string& code = source_->entries[i].code;
            return code.size() > 1 && needs_shift(code[0]);
        }, "shift", &shift_rows_);
        std::string& alphabet = source_->alphabet;
        KeyUse use = key_use();
        bool dropped = false;
        for (const char key : alphabet) {
            const auto k = static_cast<unsigned char>(key);
            if (!is_letter(key) && use.any[k] && (!use.long_code[k] || needs_shift(key))) {
                drop_entries([&](std::size_t i) { return source_->entries[i].code.size() == 1 &&
                                                         source_->entries[i].code[0] == key; }, nullptr,
                             &source_->punctuation_rows);
                dropped = true;
            }
        }
        if (dropped) use = key_use();
        const std::string& select = source_->select_keys;
        const auto used_keys = static_cast<std::size_t>(std::count_if(alphabet.begin(), alphabet.end(), [&](char key) {
            return use.any[static_cast<unsigned char>(key)];
        }));
        const auto uses_select_key = [&](const TableSourceEntry& entry) {
            return entry.code.find_first_of(select) != std::string::npos;
        };
        if (used_keys > kTableNarrowAlphabet &&
            static_cast<double>(std::count_if(source_->entries.begin(), source_->entries.end(), uses_select_key)) <=
                max_bad_ratio * static_cast<double>(source_->entries.size())) {
            drop_entries([&](std::size_t i) { return uses_select_key(source_->entries[i]); }, "selkey", nullptr);
            use = key_use();
        }
        alphabet.erase(std::remove_if(alphabet.begin(), alphabet.end(), [&](char key) {
            return !is_letter(key) && !use.any[static_cast<unsigned char>(key)];
        }), alphabet.end());
        for (auto it = source_->extra_select_keys.begin(); it != source_->extra_select_keys.end();) {
            it = use.inside[static_cast<unsigned char>(it->first)] ? source_->extra_select_keys.erase(it) : std::next(it);
        }
        source_->max_code_length = 0;
        for (const auto& entry : source_->entries) {
            source_->max_code_length = (std::max)(source_->max_code_length, static_cast<int>(entry.code.size()));
        }
    }

    std::size_t pinyin_like() const { return pinyin_like_; }
    std::size_t too_long() const { return too_long_; }
    std::size_t longest() const { return longest_; }
    std::size_t case_rows() const { return case_rows_; }
    std::size_t shift_rows() const { return shift_rows_; }
    std::size_t partial_lines() const { return partial_lines_; }  // bad lines of which something was read
    const std::string& first_outside() const { return first_outside_; }

private:
    // One code of a line with the line's texts, in each spelling speller/algebra makes of it. Returns
    // why a spelling was left out (nullptr: none was); *outside: it uses a key the table does not declare.
    const char* add_code(const std::string& file, std::size_t line, std::string_view code_view, const Fields& texts,
                         std::string_view weight, bool* outside, std::size_t* too_long) {
        const std::vector<std::string> spellings =
            algebra_.empty() ? std::vector<std::string>{std::string(code_view)} : apply_algebra(algebra_, std::string(code_view));
        const char* problem = nullptr;
        for (const std::string& spelling : spellings) {
            if (std::any_of(spelling.begin(), spelling.end(), [](char c) { return c < '!' || c > '~'; })) {
                problem = "code_chars";
                continue;
            }
            std::string code = spelling;
            for (char& c : code) {
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            }
            if (code.size() > kTableMaxCodeLength) {
                *too_long = (std::max)(*too_long, code.size());
                problem = "code_length";
            } else if (declared_length_ > 0 && code.size() > declared_length_) {  // 二笔's pinyin helper rows
                problem = "code_length";
            } else if (!fits_alphabet(code)) {  // a key the table does not declare: Rime cannot type it either
                *outside = true;
            } else {
                add_entry(file, line, std::move(code), spelling, texts, weight);
            }
        }
        return problem;
    }

    bool fits_alphabet(const std::string& code) {
        for (char key : code) {
            if (source_->alphabet.find(key) != std::string::npos) continue;
            if (declared_) return false;
            source_->alphabet.push_back(key);
        }
        return true;
    }

    // Codes that differ only by case ("Ab" and "ab") are one code here: finish() keeps one spelling.
    void add_entry(const std::string& file, std::size_t line, std::string code, const std::string& spelling,
                   const Fields& texts, std::string_view weight) {
        const auto [place, inserted] = spellings_.emplace(code, spelling);
        const bool lowered = spelling != code;
        if (!inserted && place->second != spelling) {
            case_clash_ = true;
            if (!lowered) lower_seen_.insert(code);
        }
        if (lowered) ++source_->lowered_codes;
        if (files_.empty() || files_.back() != file) files_.push_back(file);
        for (const std::string_view text : texts) {
            if (lowered) mixed_[source_->entries.size()] = spelling;
            origins_.push_back({files_.size() - 1, line});
            source_->entries.push_back({code, std::string(text), parse_weight(weight)});
        }
    }

    // Which keys the codes use: at all, in codes of two keys or more, after the first key.
    struct KeyUse {
        bool any[128] = {};
        bool long_code[128] = {};
        bool inside[128] = {};
    };
    KeyUse key_use() const {
        KeyUse use;
        for (const auto& entry : source_->entries) {
            for (std::size_t i = 0; i < entry.code.size(); ++i) {
                const auto k = static_cast<unsigned char>(entry.code[i]) & 0x7F;
                use.any[k] = true;
                use.long_code[k] = use.long_code[k] || entry.code.size() > 1;
                use.inside[k] = use.inside[k] || i > 0;
            }
        }
        return use;
    }

    // Leaves out the entries `drop` picks (by index) and counts their lines; with a reason, each of
    // those is a bad line.
    template <class Pick>
    void drop_entries(Pick drop, const char* reason, std::size_t* count) {
        std::vector<TableSourceEntry> kept;
        std::vector<std::pair<std::size_t, std::size_t>> kept_origins;
        std::pair<std::size_t, std::size_t> last_dropped = {SIZE_MAX, 0};
        std::unordered_map<std::size_t, std::string> kept_mixed;
        for (std::size_t i = 0; i < source_->entries.size(); ++i) {
            if (!drop(i)) {
                const auto mixed = mixed_.find(i);
                if (mixed != mixed_.end()) kept_mixed[kept.size()] = mixed->second;
                kept.push_back(std::move(source_->entries[i]));
                kept_origins.push_back(origins_[i]);
                continue;
            }
            if (origins_[i] == last_dropped) continue;
            last_dropped = origins_[i];
            if (reason != nullptr) bad(files_[origins_[i].first], origins_[i].second, reason);
            if (count != nullptr) ++*count;
        }
        source_->entries = std::move(kept);
        origins_ = std::move(kept_origins);
        mixed_ = std::move(kept_mixed);
    }

    TableSource* source_;
    bool declared_ = false;
    std::size_t declared_length_ = 0;
    std::vector<AlgebraRule> algebra_;
    std::size_t pinyin_like_ = 0;
    std::size_t too_long_ = 0;
    std::size_t longest_ = 0;
    std::size_t case_rows_ = 0;
    std::size_t shift_rows_ = 0;
    std::size_t partial_lines_ = 0;
    std::string first_outside_;
    bool case_clash_ = false;
    std::unordered_map<std::string, std::string> spellings_;  // code -> its first spelling
    std::unordered_set<std::string> lower_seen_;  // codes also spelled in lower case after another spelling
    std::unordered_map<std::size_t, std::string> mixed_;  // entry -> its code's spelling, when it had capitals
    std::vector<std::string> files_;  // the file names entries come from
    std::vector<std::pair<std::size_t, std::size_t>> origins_;  // per entry: index in files_, line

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
    *text = decode_cjk_text(bytes, encoding, &unreadable, context->limits->utf8_bad_ratio);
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

// Digits only (a weight, or a code of 四角号码).
bool is_number(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// The words of a line split by spaces and tabs.
std::vector<std::string_view> split_words(std::string_view line) {
    std::vector<std::string_view> words;
    while (true) {
        line = trim(line);
        if (line.empty()) return words;
        const std::size_t space = line.find_first_of(" \t");
        words.push_back(line.substr(0, space));
        if (space == std::string_view::npos) return words;
        line.remove_prefix(space);
    }
}

// A weight column: a number, maybe with a decimal part or a % (Rime).
bool looks_like_weight(std::string_view text) {
    if (!text.empty() && text.back() == '%') text.remove_suffix(1);
    if (!text.empty() && text.front() == '-') text.remove_prefix(1);
    const std::size_t dot = text.find('.');
    const std::string_view whole = text.substr(0, dot);
    return is_number(whole) && (dot == std::string_view::npos || is_number(text.substr(dot + 1)));
}

// A plain or sectioned table's line: "code text", "code text weight", "code text text ..." (several
// words of one code, in order: 小小输入法 and 极点 write them so), tab or space separated. A text
// with only ASCII words ("ny New York") stays one text.
void add_code_line(Collector* collector, const std::string& name, std::size_t line_number, std::string_view line) {
    const bool tabs = line.find('\t') != std::string_view::npos;
    std::vector<std::string_view> fields = tabs ? split_tabs(line) : split_words(line);
    for (auto& field : fields) field = trim(field);
    std::string_view weight;
    if (fields.size() > 2 && looks_like_weight(fields.back())) {
        weight = fields.back();
        fields.pop_back();
    }
    std::vector<std::string_view> texts(fields.begin() + (fields.empty() ? 0 : 1), fields.end());
    const bool all_ascii_words = std::all_of(texts.begin(), texts.end(), all_ascii);
    if (!tabs && texts.size() > 1 && all_ascii_words) {  // one text with spaces
        const std::size_t start = texts.front().data() - line.data();
        texts = {line.substr(start, texts.back().data() + texts.back().size() - line.data() - start)};
    }
    collector->add(name, line_number, Fields(1, fields.empty() ? std::string_view() : fields.front()), texts, weight);
}

// The parts of a field between commas.
Fields split_commas(std::string_view field) {
    Fields parts;
    while (true) {
        const std::size_t comma = field.find(',');
        parts.push_back(field.substr(0, comma));
        if (comma == std::string_view::npos) return parts;
        field.remove_prefix(comma + 1);
    }
}

// `code` is written as the pinyin of `text`: a syllable per character, without tones ("gong", "zhongguo").
bool looks_like_pinyin_of(std::string_view text, std::string_view code) {
    static PinyinSegmentor segmentor;
    const auto characters = std::count_if(
        text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; });
    const std::vector<std::string> syllables = segmentor.segment_best(lower_ascii(std::string(code)));
    return static_cast<std::ptrdiff_t>(syllables.size()) == characters &&
           std::all_of(syllables.begin(), syllables.end(), [](const std::string& s) { return segmentor.is_syllable(s); });
}

// The lines of a file with the text first: "text code [code ...] [weight]" ("工 a aaaa"), tab or
// space separated; the codes may be joined by commas too ("a,aaaa"). A later column can also be the
// pinyin or an English note ("工 aaaa gong work"), made of the same letters as codes: the codes of one
// text mostly start with the same key (a short code and the full one) or have the same length (the
// codes of a character's other readings, "阿 aaek eeek"), so a column where neither holds, or where
// most are the pinyin, is not read.
class TextFirstLines {
public:
    // Before any line is read: the first code of each, and the keys those use.
    void see(std::string_view text, std::string_view first_code) {
        first_codes_.insert(std::string(text) + '\t' + std::string(first_code));
        for (const char key : first_code) {
            if (!is_letter(key) && mark_keys_.find(key) == std::string::npos) mark_keys_.push_back(key);
        }
        // A code that starts or ends with a comma: a code key (行列), not between codes.
        if (first_code.front() == ',' || first_code.back() == ',') comma_is_key_ = true;
    }
    // Then, still before any line is added: what the later columns hold.
    void count_columns(std::string_view line) {
        const Fields fields = fields_of(line);
        if (fields.size() < 3 || trim(fields[1]).empty()) return;
        const Fields first_codes = codes_of(trim(fields[1]));
        const std::string first_code = lower_ascii(std::string(first_codes.front()));
        for (std::size_t i = 2; i < fields.size(); ++i) {
            for (const std::string_view code : codes_of(trim(fields[i]))) {
                if (!looks_like_code(code)) continue;
                Column& column = columns_[i];
                ++column.values;
                if (lower_ascii(std::string(code)).front() == first_code.front()) ++column.same_key;
                if (code.size() == first_code.size()) ++column.same_length;
                if (looks_like_pinyin_of(trim(fields[0]), code)) ++column.pinyin;
            }
        }
    }
    void add(Collector* collector, const std::string& name, std::size_t line_number, std::string_view line) const {
        const Fields fields = fields_of(line);
        Fields codes = codes_of(fields.size() > 1 ? fields[1] : std::string_view());
        std::string_view weight;
        bool not_read = false;
        for (std::size_t i = 2; i < fields.size(); ++i) {
            const std::string_view field = trim(fields[i]);
            if (looks_like_weight(field)) {
                if (weight.empty()) weight = field;
                continue;
            }
            for (const std::string_view code : codes_of(field)) {
                if (code.empty()) continue;
                if (!looks_like_code(code) || !holds_codes(i)) {  // a note ("弓长", "U+5F20", "gong")
                    not_read = true;
                } else if (first_codes_.count(std::string(fields[0]) + '\t' + std::string(code)) == 0) {
                    codes.push_back(code);
                }  // else it has a line of its own, whose place in the file it keeps ("工 a aaaa" and
                   // "工 aaaa aaaa" in 98 五笔's files)
            }
        }
        if (not_read) collector->add_extra_column_row();
        collector->add(name, line_number, codes, Fields(1, fields[0]), weight);
    }

private:
    static Fields fields_of(std::string_view line) {
        return line.find('\t') != std::string_view::npos ? split_tabs(line) : split_words(line);
    }
    Fields codes_of(std::string_view field) const { return comma_is_key_ ? Fields(1, field) : split_commas(field); }
    bool looks_like_code(std::string_view field) const {
        return !field.empty() && std::all_of(field.begin(), field.end(), [&](char key) {
            return is_letter(key) || mark_keys_.find(key) != std::string::npos;
        });
    }

    bool holds_codes(std::size_t i) const {
        const auto found = columns_.find(i);
        if (found == columns_.end()) return false;
        const Column& column = found->second;
        const bool like_first = column.same_key * 2 >= column.values || column.same_length * 4 >= column.values * 3;
        return like_first && column.pinyin * 2 <= column.values;
    }

    struct Column {  // of the values made of code keys only
        std::size_t values = 0;
        std::size_t same_key = 0;  // start with the key the line's first code starts with
        std::size_t same_length = 0;  // as long as the line's first code
        std::size_t pinyin = 0;       // are the pinyin of the text
    };
    std::map<std::size_t, Column> columns_;
    std::unordered_set<std::string> first_codes_;  // "text<Tab>code"
    std::string mark_keys_;  // the keys that are not letters
    bool comma_is_key_ = false;
};

// "工<Tab>aaaa#类1" of a 多多 export: the code's group (#次, #辅, #用, #类1) follows it. Without it.
std::string_view without_group(std::string_view line) {
    const std::size_t tab = line.rfind('\t');
    if (tab == std::string_view::npos) return line;
    const std::size_t mark = line.find('#', tab);
    const bool group = mark != std::string_view::npos && mark + 1 < line.size() && !all_ascii(line.substr(mark + 1, 1));
    return group ? line.substr(0, mark) : line;
}

// A comment, or a setting of a 多多 export ("---config@码表别名=系统码表").
bool is_plain_comment(std::string_view line) { return line.front() == '#' || starts_with(line, "---config@"); }

// Plain text: code<Tab>text[<Tab>weight], code text [text ...] [weight] (add_code_line); the text
// first (TextFirstLines) when the file mostly has a non-ASCII first column and an ASCII second one.
void read_plain(const std::string& text, const std::string& name, Collector* collector) {
    const auto lines = split_lines(text);
    std::size_t code_first = 0;
    std::size_t text_first = 0;
    TextFirstLines text_first_lines;
    for (const std::string_view raw : lines) {
        const std::string_view line = without_group(trim(raw));
        if (line.empty() || is_plain_comment(line)) continue;
        const auto words = split_words(line);
        if (words.size() < 2) continue;
        if (all_ascii(words[0]) && !all_ascii(words[1])) ++code_first;
        if (!all_ascii(words[0]) && all_ascii(words[1])) {
            ++text_first;
            text_first_lines.see(words[0], words[1]);
        }
    }
    const bool text_before_code = text_first > code_first;
    if (text_before_code) {
        for (const std::string_view raw : lines) {
            const std::string_view line = without_group(trim(raw));
            if (!line.empty() && !is_plain_comment(line)) text_first_lines.count_columns(line);
        }
    }
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view line = trim(lines[i]);
        if (line.empty() || is_plain_comment(line)) continue;
        if (text_before_code) {
            text_first_lines.add(collector, name, i + 1, without_group(line));
        } else {
            add_code_line(collector, name, i + 1, line);
        }
    }
}

// One word-code rule of fcitx / 小小 / ibus / 极点 ("e2" or "ce2": words of 2 characters, "a4" or
// "ca4": 4 or more; "p11+p12+p21+p22": character 1 key 1, ...; "n11" or "p-11": the last character's
// key 1) as Rime's: "AaAbBaBb", Z for the last character. false when it is not such a rule.
bool word_rule(std::string_view name, std::string_view formula, TableEncoderRule* rule) {
    if (!name.empty() && name.front() == 'c') name.remove_prefix(1);  // ibus "ce2"
    if (name.size() < 2 || (name.front() != 'e' && name.front() != 'a') || !is_number(name.substr(1))) return false;
    rule->length_low = std::atoi(std::string(name.substr(1)).c_str());
    rule->range = name.front() == 'a';
    rule->length_high = rule->range ? 10 : rule->length_low;
    rule->formula.clear();
    std::size_t start = 0;
    while (start <= formula.size()) {
        std::size_t plus = formula.find('+', start);
        if (plus == std::string_view::npos) plus = formula.size();
        std::string_view part = trim(formula.substr(start, plus - start));
        start = plus + 1;
        if (part.size() < 3 || (part.front() != 'p' && part.front() != 'n')) return false;
        bool from_end = part.front() == 'n';
        part.remove_prefix(1);
        if (part.front() == '-') {
            from_end = true;
            part.remove_prefix(1);
        }
        if (part.size() < 2 || !is_number(part)) return false;
        const int character = part[0] - '0';
        const int key = std::atoi(std::string(part.substr(1)).c_str());
        if (character < 1 || key < 1 || key > 26) return false;
        rule->formula.push_back(static_cast<char>(from_end ? 'Z' - (character - 1) : 'A' + (character - 1)));
        rule->formula.push_back(static_cast<char>('a' + key - 1));
    }
    return !rule->formula.empty();
}

void add_word_rule(TableSource* source, std::string_view name, std::string_view formula) {
    TableEncoderRule rule;
    if (!word_rule(trim(name), trim(formula), &rule)) return;
    if (!source->encoder) source->encoder = TableEncoder{};
    source->encoder->rules.push_back(std::move(rule));
}

// A table with a header and a data section: fcitx ("KeyCode=", "Length=", "Prompt=&" key names,
// "ConstructPhrase=^" stems, "Pinyin=@" pinyin rows skipped, [Rule], then [Data]; or the Chinese
// 键码 / 码长 / 提示 / 构词 / 拼音 / [组词规则] / [数据]), 小小输入法 ("name=", "key=", "len=",
// "code_e2=" rules, [data]) and 极点 ([Description] Name / UsedCodes, [Text], words marked ~ ^ !).
// Header lines starting with # or ; are comments. Returns false when the file has no such section.
bool read_sectioned(const std::string& text, const std::string& name, TableSource* source, Collector* collector) {
    const auto lines = split_lines(text);
    const auto is_data_section = [](std::string_view line) {
        const std::string section = lower_ascii(std::string(trim(line)));
        return section == "[data]" || section == "[数据]" || section == "[text]";
    };
    if (std::none_of(lines.begin(), lines.end(), is_data_section)) return false;
    source->format = TableFormat::kYong;
    std::string section;
    char pinyin = 0, prompt = 0, construct = 0;
    std::string symbol_lead;  // 极点's 特殊符号引导符 (zz): its symbol rows are no table entries
    std::map<std::string, std::vector<std::string>> stems;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view line = trim(lines[i]);
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') {
            section = lower_ascii(std::string(line));
            if (section == "[text]") source->format = TableFormat::kJidian;
            continue;
        }
        if (section == "[data]" || section == "[数据]" || section == "[text]") {
            if (line.front() == '#') continue;
            const auto words = split_words(line);
            const std::string_view code = words.front();
            if (prompt != 0 && code.size() == 2 && code[0] == prompt && words.size() > 1) {
                source->key_names[static_cast<char>(std::tolower(static_cast<unsigned char>(code[1])))] = std::string(words[1]);
                continue;
            }
            if (construct != 0 && code.size() > 1 && code[0] == construct && words.size() > 1) {
                stems[std::string(words[1])].push_back(lower_ascii(std::string(code.substr(1))));
                continue;
            }
            if (pinyin != 0 && code[0] == pinyin) {
                ++source->lookup_rows;
                continue;
            }
            if (section != "[text]") {
                add_code_line(collector, name, i + 1, line);
                continue;
            }
            // 极点: "/hspn..." rows look characters up by strokes: no table entries. ~ ^ ! mark rare,
            // user and 联想 words.
            if (code.front() == '/' || (!symbol_lead.empty() && starts_with(code, symbol_lead))) {
                ++source->lookup_rows;
                continue;
            }
            std::vector<std::string_view> texts;
            for (std::string_view word : std::vector<std::string_view>(words.begin() + 1, words.end())) {
                if (word.size() > 1 && (word.front() == '~' || word.front() == '^' || word.front() == '!')) word.remove_prefix(1);
                texts.push_back(word);
            }
            collector->add(name, i + 1, Fields(1, code), texts, {});
            continue;
        }
        if (line.front() == '#' || line.front() == ';') continue;
        const std::size_t equal = line.find('=');
        if (equal == std::string_view::npos) continue;
        const std::string key = lower_ascii(std::string(trim(line.substr(0, equal))));
        const std::string value(trim(line.substr(equal + 1)));
        if (section == "[rule]" || section == "[组词规则]") {
            add_word_rule(source, key, value);
        } else if (starts_with(key, "code_")) {
            add_word_rule(source, std::string_view(key).substr(5), value);
        } else if (key == "keycode" || key == "键码" || key == "key" || key == "usedcodes") {
            collector->set_declared_alphabet(clean_alphabet(value));
            if (key == "keycode" || key == "键码") source->format = TableFormat::kFcitx;
        } else if (key == "length" || key == "码长" || key == "len") {
            source->schema_max_code_length = std::atoi(value.c_str());
            collector->set_declared_length(source->schema_max_code_length);
        } else if (key == "pinyin" || key == "拼音") {
            pinyin = value.empty() ? 0 : value[0];
        } else if (key == "prompt" || key == "提示") {
            prompt = value.empty() ? 0 : value[0];
        } else if (key == "constructphrase" || key == "构词") {
            construct = value.empty() ? 0 : value[0];
        } else if (key == "特殊符号引导符") {
            symbol_lead = value;
        } else if (key == "name" && source->name.empty()) {
            source->name = value;
        }
    }
    if (source->encoder && !stems.empty()) source->encoder->stems = std::move(stems);
    return true;
}

// ibus-table: BEGIN_DEFINITION (NAME / NAME.zh_CN, MAX_KEY_LENGTH, VALID_INPUT_CHARS, SELECT_KEYS,
// AUTO_COMMIT, RULES; BEGIN_CHAR_PROMPTS_DEFINITION key names) and BEGIN_TABLE: code<Tab>text<Tab>freq.
// Returns false when the file has no BEGIN_TABLE line.
bool read_ibus(const std::string& text, const std::string& name, TableSource* source, Collector* collector) {
    const auto lines = split_lines(text);
    if (std::none_of(lines.begin(), lines.end(), [](std::string_view line) { return trim(line) == "BEGIN_TABLE"; })) {
        return false;
    }
    source->format = TableFormat::kIbus;
    enum class Block { kNone, kDefinition, kPrompts, kTable } block = Block::kNone;
    std::string chinese_name;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view line = trim(lines[i]);
        if (line.empty() || line.front() == '#') continue;
        if (line == "BEGIN_DEFINITION" || line == "END_CHAR_PROMPTS_DEFINITION") {
            block = Block::kDefinition;
        } else if (line == "BEGIN_CHAR_PROMPTS_DEFINITION") {
            block = Block::kPrompts;
        } else if (line == "BEGIN_TABLE" || line == "BEGIN_TABLE_EXTRA") {
            block = Block::kTable;
        } else if (starts_with(line, "BEGIN_") || starts_with(line, "END_")) {
            block = Block::kNone;  // END_TABLE, END_DEFINITION, other blocks (GOUCI, ...) skipped
        } else if (block == Block::kTable) {
            const auto fields = split_tabs(line);
            collector->add(name, i + 1, fields[0], fields.size() > 1 ? fields[1] : std::string_view(),
                           fields.size() > 2 ? fields[2] : std::string_view());
        } else if (block == Block::kPrompts) {
            const auto words = split_words(line);
            if (words.size() > 1 && words[0].size() == 1) {
                source->key_names[static_cast<char>(std::tolower(static_cast<unsigned char>(words[0][0])))] = std::string(words[1]);
            }
        } else if (block == Block::kDefinition && line.find('=') != std::string_view::npos) {
            const std::string_view key = trim(line.substr(0, line.find('=')));
            const std::string value(trim(line.substr(line.find('=') + 1)));
            if (key == "NAME") {
                source->name = value;
            } else if (key == "NAME.zh_CN" || (key == "NAME.zh_TW" && chinese_name.empty())) {
                chinese_name = value;
            } else if (key == "MAX_KEY_LENGTH") {
                source->schema_max_code_length = std::atoi(value.c_str());
                collector->set_declared_length(source->schema_max_code_length);
            } else if (key == "VALID_INPUT_CHARS") {
                collector->set_declared_alphabet(clean_alphabet(value));
            } else if (key == "SELECT_KEYS") {  // "1,2,3,..."
                source->select_keys.clear();
                for (std::size_t start = 0; start <= value.size();) {
                    std::size_t comma = value.find(',', start);
                    if (comma == std::string::npos) comma = value.size();
                    const std::string_view item = trim(std::string_view(value).substr(start, comma - start));
                    if (item.size() == 1) source->select_keys.push_back(item[0]);
                    start = comma + 1;
                }
            } else if (key == "AUTO_COMMIT") {
                source->auto_select = value == "TRUE" || value == "True" || value == "true";
            } else if (key == "RULES") {  // "ce2:p11+p12+p21+p22;ce3:...;ca4:..."
                for (std::size_t start = 0; start <= value.size();) {
                    std::size_t semicolon = value.find(';', start);
                    if (semicolon == std::string::npos) semicolon = value.size();
                    const std::string_view item = std::string_view(value).substr(start, semicolon - start);
                    const std::size_t colon = item.find(':');
                    if (colon != std::string_view::npos) add_word_rule(source, item.substr(0, colon), item.substr(colon + 1));
                    start = semicolon + 1;
                }
            }
        }
    }
    if (!chinese_name.empty()) source->name = chinese_name;
    return true;
}

// Rime's encoder block, as build_builtin_tables.py read_encoder_rules reads it.
std::optional<TableEncoder> read_encoder(const std::vector<std::string_view>& header) {
    TableEncoder encoder;
    bool in_encoder = false;
    TableEncoderRule* rule = nullptr;
    for (const std::string_view line : header) {
        if (yaml_blank(line)) continue;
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
        const std::string value = colon == std::string_view::npos ? std::string() : yaml_value(text.substr(colon + 1));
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
            encoder.exclude_patterns.push_back(yaml_value(text.substr(2)));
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
        if (yaml_blank(line)) continue;  // a comment line does not end the list
        if (!starts_with(line, " ") && !starts_with(line, "-")) {
            in_list = false;
            if (starts_with(line, key) && line.size() > key.size() && line[key.size()] == ':') {
                const std::string scalar = yaml_value(line.substr(key.size() + 1));  // "key: # comment" is empty
                std::string_view value = scalar;
                if (!value.empty() && value.front() == '[') {
                    value = value.substr(1, value.find(']') == std::string_view::npos ? std::string_view::npos
                                                                                      : value.find(']') - 1);
                    std::size_t start = 0;
                    while (start <= value.size()) {
                        std::size_t comma = value.find(',', start);
                        if (comma == std::string_view::npos) comma = value.size();
                        const std::string item = yaml_value(value.substr(start, comma - start));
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

// The "- item" lines under "section/key" of a .schema.yaml (speller/algebra).
std::vector<std::string> yaml_child_list(const std::vector<std::string_view>& lines, std::string_view section,
                                         std::string_view key) {
    std::vector<std::string> items;
    bool in_section = false;
    bool in_list = false;
    std::size_t key_indent = 0;
    for (const std::string_view line : lines) {
        if (yaml_blank(line)) continue;
        const std::size_t indent = line.find_first_not_of(" \t");
        if (indent == 0) {
            in_section = starts_with(line, section) && line.size() > section.size() && line[section.size()] == ':';
            in_list = false;
            continue;
        }
        if (!in_section) continue;
        const std::string_view text = trim(line);
        if (in_list && indent >= key_indent && starts_with(text, "- ")) {
            items.push_back(yaml_value(text.substr(2)));
            continue;
        }
        in_list = starts_with(text, key) && text.size() > key.size() && text[key.size()] == ':' &&
                  yaml_value(text.substr(key.size() + 1)).empty();
        key_indent = indent;
    }
    return items;
}

struct RimeHeader {
    std::vector<std::string_view> lines;  // the YAML header: up to the "..." line
    std::size_t body_start = 0;           // line index of the first body line
};

// As Rime reads a .dict.yaml: the header ends at the "..." line and the body follows. The "---"
// line that starts it is optional (虎码's files start with "name:"). Without "...", a file that
// starts with "---" is all header; one that does not is all body.
RimeHeader split_rime_header(const std::vector<std::string_view>& lines) {
    RimeHeader header;
    std::size_t i = 0;
    while (i < lines.size() && (trim(lines[i]).empty() || lines[i].front() == '#')) ++i;
    const bool dashes = i < lines.size() && trim(lines[i]) == "---";
    const std::size_t start = dashes ? i + 1 : i;
    for (std::size_t j = start; j < lines.size(); ++j) {
        if (trim(lines[j]) == "...") {
            header.lines.assign(lines.begin() + static_cast<std::ptrdiff_t>(start),
                                lines.begin() + static_cast<std::ptrdiff_t>(j));
            header.body_start = j + 1;
            return header;
        }
    }
    if (!dashes) return header;  // no header
    header.lines.assign(lines.begin() + static_cast<std::ptrdiff_t>(start), lines.end());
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
        // A sub-folder is fine (小鹤's "flypy/flypy.primary"); outside the chosen file's folder is not.
        if (table.find("..") != std::string::npos || table.find(':') != std::string::npos ||
            starts_with(table, "/") || starts_with(table, "\\")) {
            return fail(TableSourceError::kRead, table);
        }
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
    std::size_t coded_rows = 0;
    std::size_t swapped_rows = 0;  // a number as the code and letters as the weight
    bool comments = true;          // until a "# no comment" line: # is text from there on
    for (std::size_t i = header.body_start; i < lines.size(); ++i) {
        const std::string_view line = lines[i];
        if (line == "# no comment") {
            comments = false;
            continue;
        }
        if (trim(line).empty() || (comments && line.front() == '#')) continue;
        any_row = true;
        if (code_column < 0 || text_column < 0) continue;
        const auto fields = split_tabs(line);
        const auto field = [&](int index) -> std::string_view {
            return index >= 0 && static_cast<std::size_t>(index) < fields.size() ? fields[static_cast<std::size_t>(index)]
                                                                                    : std::string_view();
        };
        const std::string_view row_text = trim(field(text_column));
        const std::string stem(trim(field(stem_column)));
        if (!stem.empty() && !row_text.empty()) {
            auto& stems = state->stems[std::string(row_text)];
            if (std::find(stems.begin(), stems.end(), stem) == stems.end()) stems.push_back(stem);
        }
        // A row without a code: only a stem (郑码's "中<Tab><Tab><Tab>jv"), or a word for Rime's
        // encoder to code; we use only coded rows (as build_builtin_tables.py does), so with an
        // encoder it is not a bad line.
        if (!row_text.empty() && trim(field(code_column)).empty() && (!stem.empty() || source->encoder)) {
            if (stem.empty()) ++source->uncoded_rows;
            continue;
        }
        if (static_cast<std::size_t>((std::max)(text_column, code_column)) >= fields.size()) {
            ++source->data_lines;
            state->collector->bad(name, i + 1, "columns");
            continue;
        }
        ++coded_rows;
        const std::string_view weight = field(weight_column);
        if (is_number(trim(field(code_column))) &&
            std::any_of(weight.begin(), weight.end(), [](char c) { return (c | 0x20) >= 'a' && (c | 0x20) <= 'z'; })) {
            ++swapped_rows;
        }
        state->collector->add(name, i + 1, field(code_column), field(text_column), field(weight_column));
    }
    if (any_row && (code_column < 0 || text_column < 0)) state->no_code_column = true;
    // Mostly numbers as codes and letters as weights: the columns are not what the header says;
    // importing it would make the weights codes. (A table of number codes, 四角号码, has no such weights.)
    if (swapped_rows * 2 > coded_rows) return fail(TableSourceError::kColumns, name);
    return {};
}

// speller/alphabet: the keys themselves, or a regular expression's character class as 虎码 writes
// it ("[;'a-z]"): the brackets dropped and ranges expanded.
std::string rime_alphabet(std::string_view value) {
    if (value.size() < 3 || value.front() != '[' || value.back() != ']') return std::string(value);
    const std::string_view inner = value.substr(1, value.size() - 2);
    std::string keys;
    for (std::size_t i = 0; i < inner.size(); ++i) {
        if (i + 2 < inner.size() && inner[i + 1] == '-' && inner[i] > ' ' && inner[i] < inner[i + 2] &&
            inner[i + 2] <= '~') {
            for (int key = inner[i]; key <= inner[i + 2]; ++key) keys.push_back(static_cast<char>(key));
            i += 2;
        } else {
            keys.push_back(inner[i]);
        }
    }
    return keys;
}

// A key_binder key name as one mark key ("semicolon" -> ';', or the mark itself); 0 for a letter,
// a digit or anything else.
char rime_mark_key(const std::string& name) {
    static const std::map<std::string, char> kNames = {
        {"semicolon", ';'}, {"apostrophe", '\''}, {"comma", ','}, {"period", '.'}, {"slash", '/'},
        {"backslash", '\\'}, {"bracketleft", '['}, {"bracketright", ']'}, {"minus", '-'},
        {"equal", '='}, {"grave", '`'}};
    const auto found = kNames.find(name);
    if (found != kNames.end()) return found->second;
    const bool mark = name.size() == 1 && std::ispunct(static_cast<unsigned char>(name[0]));
    return mark ? name[0] : 0;
}

// key_binder bindings that pick a candidate while composing, as 虎码 writes them (flow style):
// "- { accept: semicolon, send: 2, when: has_menu }" -> ';' picks the second (send 0: the tenth).
std::map<char, int> read_select_bindings(const std::vector<std::string_view>& lines) {
    std::map<char, int> keys;
    bool in_binder = false;
    for (const std::string_view line : lines) {
        if (trim(line).empty() || line.front() == '#') continue;
        if (line.front() != ' ' && line.front() != '\t' && line.front() != '-') {
            in_binder = starts_with(line, "key_binder:");
            continue;
        }
        std::string_view text = trim(line);
        const std::size_t close = text.find('}');
        if (!in_binder || !starts_with(text, "- {") || close == std::string_view::npos) continue;
        text = text.substr(3, close - 3);
        std::map<std::string, std::string> fields;  // accept, send, when
        std::size_t start = 0;
        while (start <= text.size()) {
            std::size_t comma = text.find(',', start);
            if (comma == std::string_view::npos) comma = text.size();
            const std::string_view part = text.substr(start, comma - start);
            const std::size_t colon = part.find(':');
            if (colon != std::string_view::npos) fields[unquote(part.substr(0, colon))] = unquote(part.substr(colon + 1));
            start = comma + 1;
        }
        const char key = rime_mark_key(fields["accept"]);
        const std::string& send = fields["send"];
        const std::string& when = fields["when"];
        if (key == 0 || send.size() != 1 || send[0] < '0' || send[0] > '9' ||
            (when != "composing" && when != "has_menu" && when != "paging")) {
            continue;
        }
        keys.emplace(key, send[0] == '0' ? 10 : send[0] - '0');
    }
    return keys;
}

// .schema.yaml: speller/alphabet, algebra, max_code_length, auto_select; menu/alternative_select_keys;
// key_binder's select bindings;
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
        collector->set_declared_alphabet(clean_alphabet(rime_alphabet(*alphabet)));
    }
    source->extra_select_keys = read_select_bindings(lines);
    collector->set_algebra(parse_algebra(yaml_child_list(lines, "speller", "algebra"), &source->algebra_skipped));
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
    case TableFormat::kFcitx: return "fcitx";
    case TableFormat::kIbus: return "ibus";
    case TableFormat::kYong: return "yong";
    case TableFormat::kJidian: return "jidian";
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
    case TableSourceError::kColumns: return "columns";
    }
    return "none";
}

TableLimits table_limits(const Config& config) {
    TableLimits limits;
    limits.max_entries = static_cast<std::size_t>((std::max)(config.tables_import_max_entries, 1));
    limits.max_bad_ratio = config.tables_import_max_bad_ratio;
    limits.utf8_bad_ratio = config.tables_import_utf8_bad_ratio;
    limits.full_code_share = config.tables_import_full_code_share;
    return limits;
}

RimeDictHeader read_rime_dict_header(std::string_view text) {
    const RimeHeader header = split_rime_header(split_lines(text));
    RimeDictHeader out;
    out.name = yaml_top_value(header.lines, "name").value_or("");
    out.columns = yaml_list(header.lines, "columns");
    if (out.columns.empty()) out.columns = {"text", "code", "weight"};
    out.import_tables = yaml_list(header.lines, "import_tables");
    out.body_start = header.body_start;
    return out;
}

namespace {

// decode_cjk_text without its line ends.
std::string decode_bytes(std::string_view bytes, TextEncoding* encoding, std::size_t* unreadable_lines,
                         double utf8_bad_ratio) {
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
    // UTF-8 with a few broken lines (under utf8_bad_ratio) stays UTF-8. Else GB18030 (GBK) or Big5: most Big5
    // bytes are valid GBK too, so the reading with more common characters wins (a wrong reading
    // gives rare ones); then fewer unreadable lines; then the first of UTF-8, GB18030, Big5.
    const struct {
        TextEncoding encoding;
        CodePageReading reading;
    } readings[] = {{TextEncoding::kUtf8, read_code_page(bytes, CP_UTF8)},
                    {TextEncoding::kGbk, read_code_page(bytes, 54936)},
                    {TextEncoding::kBig5, read_code_page(bytes, 950, true)}};
    const auto* chosen = &readings[0];
    const bool mostly_utf8 =
        static_cast<double>(readings[0].reading.failed) < readings[0].reading.lines * utf8_bad_ratio;
    for (const auto& candidate : readings) {
        if (mostly_utf8) break;
        if (candidate.reading.common > chosen->reading.common ||
            (candidate.reading.common == chosen->reading.common && candidate.reading.failed < chosen->reading.failed)) {
            chosen = &candidate;
        }
    }
    *encoding = chosen->encoding;
    if (unreadable_lines != nullptr) *unreadable_lines = chosen->reading.failed;
    return wide_to_utf8(chosen->reading.text.data(), chosen->reading.text.size());
}

}  // namespace

std::string decode_cjk_text(std::string_view bytes, TextEncoding* encoding, std::size_t* unreadable_lines,
                            double utf8_bad_ratio) {
    TextEncoding unused = TextEncoding::kUtf8;
    if (encoding == nullptr) encoding = &unused;
    if (unreadable_lines != nullptr) *unreadable_lines = 0;
    std::string text = decode_bytes(bytes, encoding, unreadable_lines, utf8_bad_ratio);
    // Old Mac files end their lines with CR alone.
    if (text.find('\n') == std::string::npos) std::replace(text.begin(), text.end(), '\r', '\n');
    return text;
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
            // <name>.schema.yaml, else the schema of the name's first part: 虎码's tiger.extended is
            // used by pointing tiger.schema.yaml's dictionary at it, 行列's array30_main is imported
            // by array30's.
            const std::string name = file_name(path);
            const std::string stem = name.substr(0, name.size() - std::string_view(".dict.yaml").size());
            for (const std::string& guess : {stem, stem.substr(0, stem.find('.')), stem.substr(0, stem.find('_'))}) {
                if (exists(directory_of(path) + guess + ".schema.yaml")) {
                    schema = directory_of(path) + guess + ".schema.yaml";
                    break;
                }
            }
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
        const std::string name = file_name(path);
        if (ends_with_lower(path, ".cin")) {
            source->format = TableFormat::kCin;
            read_cin(text, name, source, &collector);
        } else if (!read_ibus(text, name, source, &collector) && !read_sectioned(text, name, source, &collector)) {
            source->format = TableFormat::kPlain;
            read_plain(text, name, &collector);
        }
    }

    collector.finish(limits.max_bad_ratio);
    if (source->format == TableFormat::kCin) source->lowered_codes = 0;  // capitals are .cin's usual way
    source->select_keys = select_keys_without_codes(source->select_keys, source->alphabet);
    if (source->data_lines == 0) return fail(TableSourceError::kNotATable, file_name(path));
    if (collector.pinyin_like() * 2 > source->data_lines) return fail(TableSourceError::kPinyin, file_name(path));
    if (source->alphabet.size() > kTableMaxAlphabet ||
        (source->alphabet.size() > kTableNarrowAlphabet &&
         source->max_code_length > static_cast<int>(kTableWideCodeLength))) {
        return fail(TableSourceError::kTooManyKeys, std::to_string(source->alphabet.size()));
    }
    // Rows outside the declared code keys are skipped as Rime does (自然码's "hu,,og" lookups);
    // when they are most rows, the keys are not this table's.
    if (source->outside_rows * 2 > source->data_lines) {
        return fail(TableSourceError::kTooManyBadLines, collector.first_outside());
    }
    // Rows that differ from others only by case are skipped too (Rime cannot type capitals either:
    // 行列's Shift emoji, hime 簡易's capital codes); when they are most rows, the table is case-sensitive.
    if (collector.case_rows() * 2 > source->data_lines) return fail(TableSourceError::kCaseSensitive, file_name(path));
    // Lines read in part and rows whose code needs Shift do not count either: the rest of the table
    // is good, and the preview tells of them.
    const std::size_t bad_lines =
        source->bad_line_count - collector.case_rows() - collector.shift_rows() - collector.partial_lines();
    const double counted_lines = static_cast<double>(source->data_lines - source->outside_rows - collector.case_rows());
    if (static_cast<double>(bad_lines) > limits.max_bad_ratio * counted_lines) {
        if (collector.too_long() * 2 > bad_lines) {
            return fail(TableSourceError::kCodeTooLong, std::to_string(collector.longest()));
        }
        if (source->unreadable_lines * 2 > bad_lines) {  // "please save it as UTF-8"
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
    source->full_code_length = table_full_code_length(source->entries, limits.full_code_share);
    return {};
}

// Counted over single characters: word codes may be longer (郑码 gives many words 5 keys while
// every character fits in 4). A table without single characters counts all its rows.
int table_full_code_length(const std::vector<TableSourceEntry>& entries, double share) {
    std::size_t with_length[kTableMaxCodeLength + 1] = {};
    std::size_t counted = 0;
    for (const bool characters_only : {true, false}) {
        for (const auto& entry : entries) {
            std::uint32_t point = 0;
            if (characters_only && !single_code_point(entry.text, &point)) continue;
            ++with_length[(std::min)(entry.code.size(), kTableMaxCodeLength)];
            ++counted;
        }
        if (counted > 0) break;
    }
    const double wanted = share * static_cast<double>(counted);
    std::size_t fit = 0;
    for (std::size_t length = 1; length <= kTableMaxCodeLength; ++length) {
        fit += with_length[length];
        if (static_cast<double>(fit) >= wanted) return static_cast<int>(length);
    }
    return static_cast<int>(kTableMaxCodeLength);
}

TableScriptGuess guess_table_script(const std::vector<TableSourceEntry>& entries) {
    TableScriptGuess guess;
    int hans_only = 0;
    int hant_only = 0;
    for (const auto& entry : entries) {
        const std::string& text = entry.text;
        for (std::size_t i = 0; i < text.size();) {
            const auto lead = static_cast<unsigned char>(text[i]);
            const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
            std::uint32_t point = 0;
            const bool one = i + length <= text.size() && single_code_point(std::string_view(text).substr(i, length), &point);
            i += length;
            if (!one) continue;
            const bool hans = common_hans(point);
            const bool hant = common_hant(point);
            if (!hans && !hant) continue;
            ++guess.sampled;
            if (hans && !hant) ++hans_only;
            if (hant && !hans) ++hant_only;
        }
    }
    if (guess.sampled > 0) {
        guess.hans_percent = static_cast<int>(static_cast<std::int64_t>(hans_only) * 100 / guess.sampled);
        guess.hant_percent = static_cast<int>(static_cast<std::int64_t>(hant_only) * 100 / guess.sampled);
    }
    // A Simplified table lists Traditional characters too (and the other way round): only a clear lead counts.
    if (hans_only >= 2 * hant_only && guess.hans_percent >= 5) guess.lang = "zh_hans";
    if (hant_only >= 2 * hans_only && guess.hant_percent >= 5) guess.lang = "zh_hant";
    return guess;
}

std::string table_source_relative_path(const std::string& main, const std::string& file) {
    const std::string folder = directory_of(main);
    const bool inside = !folder.empty() && lower_ascii(file).compare(0, folder.size(), lower_ascii(folder)) == 0;
    return inside ? file.substr(folder.size()) : file_name(file);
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
