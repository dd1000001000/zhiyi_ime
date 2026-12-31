// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Reading user word lists (word_list.h): the supported formats, as written by the programs
// that make them.

#include <cxxime/word_list.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <list>
#include <map>
#include <set>
#include <string_view>

#include <windows.h>

#include <cxxime/import_text.h>
#include <cxxime/segmentor.h>
#include <cxxime/table_source.h>
#include <cxxime/utf8_path.h>

#include "mixed_word_list_internal.h"

namespace cxxime {

namespace {

// ─── Text encodings ──────────────────────────────────────────────────────────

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

std::string utf16le_to_utf8(const char* data, std::size_t bytes) {
    std::wstring wide(bytes / 2, L'\0');
    for (std::size_t i = 0; i < wide.size(); ++i) {
        wide[i] = static_cast<wchar_t>(static_cast<unsigned char>(data[2 * i]) |
                                       (static_cast<unsigned char>(data[2 * i + 1]) << 8));
    }
    return wide_to_utf8(wide.data(), wide.size());
}

// ─── Small text helpers ──────────────────────────────────────────────────────

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        lines.push_back(line);
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    return lines;
}

std::vector<std::string_view> split(std::string_view s, char separator) {
    std::vector<std::string_view> parts;
    while (true) {
        const std::size_t end = s.find(separator);
        parts.push_back(s.substr(0, end));
        if (end == std::string_view::npos) break;
        s.remove_prefix(end + 1);
    }
    return parts;
}

// Whitespace-separated tokens (spaces, tabs, the ideographic space U+3000).
std::vector<std::string_view> tokens(std::string_view s) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < s.size()) {
        if (s[i] == ' ' || s[i] == '\t') {
            ++i;
            continue;
        }
        if (s.compare(i, 3, "\xE3\x80\x80") == 0) {
            i += 3;
            continue;
        }
        std::size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t' && s.compare(j, 3, "\xE3\x80\x80") != 0) ++j;
        out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

bool is_ascii(std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

bool has_letter(std::string_view s) {
    return std::any_of(s.begin(), s.end(),
                       [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; });
}

// Digits with an optional sign, point and exponent; strtod alone also reads "nan", the pinyin of 南.
bool parse_number(std::string_view s, double* value) {
    if (s.size() > 24 || s.find_first_of("0123456789") == std::string_view::npos ||
        s.find_first_not_of("0123456789+-.eE") != std::string_view::npos) {
        return false;
    }
    const std::string text(s);
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(v)) return false;
    *value = v;
    return true;
}

std::size_t codepoint_count(std::string_view s) {
    std::size_t n = 0;
    for (char c : s) n += (static_cast<unsigned char>(c) & 0xC0) != 0x80 ? 1 : 0;
    return n;
}

const PinyinSegmentor& segmentor() {
    static const PinyinSegmentor instance;
    return instance;
}

// ─── Pinyin ──────────────────────────────────────────────────────────────────

// The ':' of "lu:4" and "nu:e4", where u: is ü (CC-CEDICT), not a separator ("lu:se").
bool is_umlaut_colon(std::string_view code, std::size_t i) {
    if (code[i] != ':' || i < 2 || (code[i - 1] | 0x20) != 'u') return false;
    const char initial = static_cast<char>(code[i - 2] | 0x20);
    if (initial != 'l' && initial != 'n') return false;
    std::size_t next = i + 1;
    if (next < code.size() && (code[next] | 0x20) == 'e') ++next;
    return next == code.size() || !std::isalpha(static_cast<unsigned char>(code[next]));
}

// Pinyin as people and programs write it -> plain lowercase letters, with a space between the
// syllables that were written apart: separators ' - : and spaces, tone marks (zhāng, lǜ), tone
// digits (zhang1; the neutral tone is 5 or 0), ü, and Wanxiang's aux letters after a syllable (zhī;pd,
// left out). False when it holds anything else or no letter.
bool pinyin_letters(std::string_view written, std::string* letters) {
    static const struct {
        const char* marked;
        char letter;
    } kMarks[] = {
        {"\xC4\x81", 'a'}, {"\xC3\xA1", 'a'}, {"\xC7\x8E", 'a'}, {"\xC3\xA0", 'a'},  // ā á ǎ à
        {"\xC4\x93", 'e'}, {"\xC3\xA9", 'e'}, {"\xC4\x9B", 'e'}, {"\xC3\xA8", 'e'},  // ē é ě è
        {"\xC4\x80", 'a'}, {"\xC3\x81", 'a'}, {"\xC7\x8D", 'a'}, {"\xC3\x80", 'a'},  // Ā Á Ǎ À (names)
        {"\xC4\x92", 'e'}, {"\xC3\x89", 'e'}, {"\xC4\x9A", 'e'}, {"\xC3\x88", 'e'},  // Ē É Ě È
        {"\xC5\x8C", 'o'}, {"\xC3\x93", 'o'}, {"\xC7\x91", 'o'}, {"\xC3\x92", 'o'},  // Ō Ó Ǒ Ò
        {"\xC4\xAB", 'i'}, {"\xC3\xAD", 'i'}, {"\xC7\x90", 'i'}, {"\xC3\xAC", 'i'},  // ī í ǐ ì
        {"\xC5\x8D", 'o'}, {"\xC3\xB3", 'o'}, {"\xC7\x92", 'o'}, {"\xC3\xB2", 'o'},  // ō ó ǒ ò
        {"\xC5\xAB", 'u'}, {"\xC3\xBA", 'u'}, {"\xC7\x94", 'u'}, {"\xC3\xB9", 'u'},  // ū ú ǔ ù
        {"\xC7\x96", 'v'}, {"\xC7\x98", 'v'}, {"\xC7\x9A", 'v'}, {"\xC7\x9C", 'v'},  // ǖ ǘ ǚ ǜ
        {"\xC3\xBC", 'v'},                                                           // ü
        {"\xC5\x84", 'n'}, {"\xC5\x88", 'n'}, {"\xC7\xB9", 'n'},                     // ń ň ǹ
        {"\xE1\xB8\xBF", 'm'},                                                       // ḿ
    };
    letters->clear();
    bool letter = false;
    for (std::size_t i = 0; i < written.size();) {
        const unsigned char c = static_cast<unsigned char>(written[i]);
        if (c < 0x80) {
            if (std::isalpha(c)) {
                *letters += static_cast<char>(std::tolower(c));
                letter = true;
            } else if (is_umlaut_colon(written, i)) {
                letters->back() = 'v';
            } else if (c == '\'' || c == '-' || c == ':' || c == ' ' || c == '\t') {
                *letters += ' ';
            } else if (c >= '0' && c <= '5' && !letters->empty() && letters->back() != ' ') {
                *letters += ' ';  // a tone digit ends its syllable
            } else if (c == ';' && letter) {
                i = (std::min)(written.find_first_of(" \t'", i), written.size());
                continue;
            } else {
                return false;
            }
            ++i;
            continue;
        }
        const auto mark = std::find_if(std::begin(kMarks), std::end(kMarks), [&](const auto& m) {
            return written.compare(i, std::strlen(m.marked), m.marked) == 0;
        });
        if (mark == std::end(kMarks)) return false;
        *letters += mark->letter;
        letter = true;
        i += std::strlen(mark->marked);
    }
    return letter;
}

// "lue" and "nue" are lüe and nüe, "lve" and "nve" in the dictionary; the r of huār (花儿) is "er".
std::string dictionary_spelling(std::string syllable) {
    if (syllable == "r") return "er";
    if (syllable == "lue" || syllable == "nue") syllable[1] = 'v';
    return syllable;
}

constexpr std::size_t kMaxRunLetters = 256;  // a longer run is no word's pinyin: not split

// The pinyin of a word of `expected` characters: "a'li'ba'ba", "ā lǐ bā bā", "lü" -> "a:li:ba:ba",
// "lv"; empty when it is not pinyin. A run without separators ("alibaba", "ali-baba") is split into syllables
// when exactly `expected` of them spell it (the longest syllable first, as most programs write
// them) and reported in `one_run`.
std::string pinyin_syllables(std::string_view code, std::size_t expected, bool* one_run = nullptr) {
    std::string letters;
    if (!pinyin_letters(code, &letters)) return {};
    std::vector<std::string> parts;
    for (std::string_view part : tokens(letters)) {
        parts.push_back(dictionary_spelling(std::string(part)));
    }
    if (parts.size() < expected) {
        // Too few parts: split the run into `expected` syllables (longest first, then backtracking).
        std::string run;
        for (std::string_view part : tokens(letters)) run += part;
        if (run.size() > kMaxRunLetters) return {};
        std::vector<std::string> split_run;
        // (position, syllables before it) that lead nowhere: tried once, else the ways to split a
        // long run double with every few letters.
        std::set<std::pair<std::size_t, std::size_t>> failed;
        std::function<bool(std::size_t)> walk = [&](std::size_t position) -> bool {
            if (position == run.size()) return split_run.size() == expected;
            if (split_run.size() == expected || failed.count({position, split_run.size()})) return false;
            for (std::size_t length = (std::min<std::size_t>)(6, run.size() - position); length >= 1; --length) {
                const std::string syllable = dictionary_spelling(run.substr(position, length));
                if (!segmentor().is_syllable(syllable) && syllable != "yo") continue;
                split_run.push_back(syllable);
                if (walk(position + length)) return true;
                split_run.pop_back();
            }
            failed.insert({position, split_run.size()});
            return false;
        };
        if (!walk(0)) return {};
        parts = std::move(split_run);
        if (one_run) *one_run = true;
    }
    std::string out;
    for (const std::string& syllable : parts) {
        if (syllable.empty() || syllable.size() > 6) return {};
        if (!out.empty()) out += ':';
        out += syllable;
    }
    return out;
}

std::size_t syllables_in(const std::string& syllables) {
    return syllables.empty() ? 0 : 1 + static_cast<std::size_t>(std::count(syllables.begin(), syllables.end(), ':'));
}

// Every part is a syllable there is.
bool real_syllables(const std::string& syllables) {
    if (syllables.empty()) return false;
    for (std::string_view part : split(syllables, ':')) {
        if (!segmentor().is_syllable(std::string(part)) && part != "yo") return false;
    }
    return true;
}

// `code` can be the pinyin of `text`: "zhi yi" of 知意, not "look up" of 查阅.
bool is_reading_of(std::string_view code, std::string_view text) {
    const std::size_t characters = codepoint_count(spoken_characters(std::string(text)));
    const std::string syllables = pinyin_syllables(code, characters);
    return syllables_in(syllables) == characters && real_syllables(syllables);
}

bool is_unreadable(std::string_view line) { return line.find(kUnreadableText) != std::string_view::npos; }

bool is_wubi_code(std::string_view code) {
    return !code.empty() && code.size() <= 4 &&
           std::all_of(code.begin(), code.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

std::string lowercase_extension(const std::string& file_name) {
    std::string name = file_name;
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return name;
}

bool ends_with(const std::string& s, const char* suffix) {
    const std::size_t n = std::strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

// ─── Sogou cell dictionary (.scel) ───────────────────────────────────────────
//
// Little-endian, text in UTF-16LE. At 0x120 the number of pinyin groups and of words, at 0x130
// the name; the pinyin table at 0x1540 (count, then index, byte length, syllable); the words from
// 0x2628 (0x26C4 when byte 4 is 'E'): per group the number of words, the byte length of the
// pinyin indexes and the indexes, then per word its byte length, the word, and extra data
// (its first two bytes are a serial number, not a frequency).

constexpr char kScelMagic[] = "\x40\x15\x00\x00";

bool is_scel(const std::string& bytes) {
    return bytes.size() > 0x2628 && std::memcmp(bytes.data(), kScelMagic, 4) == 0 &&
           (bytes[4] == 'D' || bytes[4] == 'E') && bytes[5] == 'C' && bytes[6] == 'S';
}

std::uint16_t u16(const std::string& b, std::size_t p) {
    return static_cast<std::uint16_t>(static_cast<unsigned char>(b[p]) |
                                      (static_cast<unsigned char>(b[p + 1]) << 8));
}

std::uint32_t u32(const std::string& b, std::size_t p) {
    return static_cast<std::uint32_t>(u16(b, p)) | (static_cast<std::uint32_t>(u16(b, p + 2)) << 16);
}

std::string utf16_field(const std::string& b, std::size_t offset, std::size_t bytes) {
    if (offset + bytes > b.size()) return {};
    std::size_t length = 0;
    while (length + 1 < bytes && (b[offset + length] != '\0' || b[offset + length + 1] != '\0')) length += 2;
    return utf16le_to_utf8(b.data() + offset, length);
}

WordListReadError parse_scel(const std::string& b, WordListSource* source) {
    source->format = WordListFormat::kSogouCell;
    source->language = WordListLanguage::kChinese;
    source->name = std::string(trim(utf16_field(b, 0x130, 0x338 - 0x130)));
    const std::size_t words_offset = b[4] == 'E' ? 0x26C4 : 0x2628;
    const std::uint32_t declared_groups = u32(b, 0x120);
    const std::uint32_t declared_words = u32(b, 0x124);

    std::map<std::uint16_t, std::string> syllables;
    std::size_t p = 0x1544;
    while (p + 4 <= words_offset) {
        const std::uint16_t index = u16(b, p);
        const std::uint16_t length = u16(b, p + 2);
        p += 4;
        if (length == 0 || p + length > words_offset) break;
        std::string syllable = utf16le_to_utf8(b.data() + p, length);
        p += length;
        // Spelled as the dictionary does (lü -> lv); a letter or digit of a mixed word as it is.
        const std::string spelled = pinyin_syllables(syllable, 1);
        syllables[index] = spelled.empty() ? syllable : spelled;
    }
    if (syllables.empty()) return WordListReadError::kFormat;

    p = words_offset;
    std::uint32_t groups = 0;
    while (p + 4 <= b.size() && (declared_groups == 0 || groups < declared_groups)) {
        const std::uint16_t same = u16(b, p);
        const std::uint16_t pinyin_bytes = u16(b, p + 2);
        p += 4;
        if (same == 0 || pinyin_bytes == 0 || pinyin_bytes % 2 != 0 || p + pinyin_bytes > b.size()) break;
        std::string reading;
        bool known = true;
        for (std::size_t i = 0; i < pinyin_bytes; i += 2) {
            const auto it = syllables.find(u16(b, p + i));
            if (it == syllables.end()) {
                known = false;
                continue;
            }
            if (!reading.empty()) reading += ':';
            reading += it->second;
        }
        p += pinyin_bytes;
        bool broken = false;
        for (std::uint16_t w = 0; w < same; ++w) {
            if (p + 2 > b.size()) {
                broken = true;
                break;
            }
            const std::uint16_t text_bytes = u16(b, p);
            p += 2;
            if (p + text_bytes + 2 > b.size()) {
                broken = true;
                break;
            }
            std::string text = utf16le_to_utf8(b.data() + p, text_bytes);
            p += text_bytes;
            const std::uint16_t extra = u16(b, p);
            p += 2 + extra;
            if (p > b.size()) {
                broken = true;
                break;
            }
            if (!known || codepoint_count(spoken_characters(text)) != pinyin_bytes / 2) {
                source->skips.add(WordSkipReason::kCode, text);
                continue;
            }
            source->words.push_back({std::move(text), reading});
        }
        if (broken) break;
        ++groups;
        if (declared_words != 0 && source->words.size() + source->skips.total() >= declared_words) break;
    }
    return source->words.empty() ? WordListReadError::kNoWords : WordListReadError::kNone;
}

// ─── Rime dictionary (.dict.yaml) ────────────────────────────────────────────

struct RimeRow {
    std::string_view line, text, code;
    double weight = -1.0;
};

// The rows of a dictionary and of its import_tables.
struct RimeFiles {
    std::list<std::string> texts;  // what the rows point into
    std::set<std::string> paths;   // the files read
    std::uint64_t bytes = 0;
    std::vector<RimeRow> rows;
};

// The path of an import_tables name: beside `path` or in a sub-folder (cn_dicts/base), as the
// shape-table import reads it (table_source.cc); empty for a name that leads elsewhere.
std::string rime_table_path(const std::string& path, const std::string& table) {
    const std::size_t slash = path.find_last_of("\\/");
    if (slash == std::string::npos || table.empty() || table.find("..") != std::string::npos ||
        table.find(':') != std::string::npos || table[0] == '/' || table[0] == '\\') {
        return {};
    }
    std::string file = path.substr(0, slash + 1) + table + ".dict.yaml";
    std::replace(file.begin(), file.end(), '/', '\\');
    return file;
}

// The tables a dictionary imports first, then its own rows, as Rime merges them.
WordListReadError read_rime_rows(const std::string& path, std::string contents, RimeFiles* files,
                                 WordListSource* source) {
    files->texts.push_back(std::move(contents));
    const std::string& text = files->texts.back();
    const RimeDictHeader header = read_rime_dict_header(text);
    if (source->name.empty()) source->name = header.name;  // the chosen file's: it is read first
    for (const std::string& table : header.import_tables) {
        const std::string file = rime_table_path(path, table);
        std::uint64_t size = 0;
        std::string bytes;
        if (file.empty() || !file_size_utf8(file, &size)) {
            source->missing_tables.push_back(table);
            continue;
        }
        if (!files->paths.insert(file).second) continue;
        files->bytes += size;
        if (files->bytes > kMaxWordListBytes) return WordListReadError::kTooLarge;
        if (!read_text_file_utf8(file, &bytes, kMaxWordListBytes)) return WordListReadError::kOpen;
        source->table_files.push_back(file);
        const WordListReadError error = read_rime_rows(file, decode_import_text(bytes), files, source);
        if (error != WordListReadError::kNone) return error;
    }

    const auto column = [&](const char* name) {
        const auto it = std::find(header.columns.begin(), header.columns.end(), name);
        return it == header.columns.end() ? std::string::npos
                                          : static_cast<std::size_t>(it - header.columns.begin());
    };
    const std::size_t text_column = column("text");
    const std::size_t code_column = column("code");
    const std::size_t weight_column = column("weight");
    if (text_column == std::string::npos) return WordListReadError::kFormat;
    const std::vector<std::string_view> lines = split_lines(text);
    bool comments = true;  // until a "# no comment" line: # is text from there on
    for (std::size_t i = header.body_start; i < lines.size(); ++i) {
        const std::string_view line = lines[i];
        if (line == "# no comment") {
            comments = false;
            continue;
        }
        if (trim(line).empty() || (comments && line[0] == '#')) continue;
        if (is_unreadable(line)) {
            source->skips.add(WordSkipReason::kUnreadable, line);
            continue;
        }
        const std::vector<std::string_view> fields = split(line, '\t');
        RimeRow row;
        row.line = line;
        row.text = text_column < fields.size() ? trim(fields[text_column]) : std::string_view{};
        if (row.text.empty()) {
            source->skips.add(WordSkipReason::kFormat, line);
            continue;
        }
        if (code_column < fields.size()) row.code = trim(fields[code_column]);
        if (weight_column < fields.size()) {
            std::string_view field = trim(fields[weight_column]);
            if (!field.empty() && field.back() == '%') field.remove_suffix(1);
            parse_number(field, &row.weight);
        }
        files->rows.push_back(row);
    }
    return WordListReadError::kNone;
}

// `path`: the file (UTF-8), or "" when only its text is there.
WordListReadError parse_rime(const std::string& path, std::string text, WordListSource* source) {
    source->format = WordListFormat::kRime;
    RimeFiles files;
    files.paths.insert(path);
    files.bytes = text.size();
    const WordListReadError error = read_rime_rows(path, std::move(text), &files, source);
    if (error != WordListReadError::kNone) return error;

    std::size_t english = 0, chinese = 0, pinyin_votes = 0, wubi_votes = 0;
    for (const RimeRow& row : files.rows) {
        if (is_ascii(row.text)) {
            english += has_letter(row.text) ? 1 : 0;
            continue;
        }
        ++chinese;
        if (row.code.find(' ') != std::string_view::npos ||
            (codepoint_count(row.text) == 1 && is_reading_of(row.code, row.text))) {
            ++pinyin_votes;
        } else if (is_wubi_code(row.code)) {
            ++wubi_votes;
        }
    }
    source->language = english > chinese ? WordListLanguage::kEnglish : WordListLanguage::kChinese;
    const bool wubi = wubi_votes > pinyin_votes;
    for (const RimeRow& row : files.rows) {
        if (is_ascii(row.text) != (source->language == WordListLanguage::kEnglish)) {
            source->skips.add(WordSkipReason::kLanguage, row.line);
            continue;
        }
        WordListWord word;
        word.text = std::string(row.text);
        word.weight = row.weight;
        if (source->language == WordListLanguage::kEnglish) {
            if (!has_letter(row.text)) {
                source->skips.add(WordSkipReason::kText, row.line);
                continue;
            }
        } else if (wubi) {
            if (!is_wubi_code(row.code)) {
                source->skips.add(WordSkipReason::kCode, row.line);
                continue;
            }
            word.wubi = std::string(row.code);
        } else if (!row.code.empty()) {
            word.syllables =
                pinyin_syllables(row.code, codepoint_count(spoken_characters(word.text)), &word.one_run);
            if (word.syllables.empty()) {
                source->skips.add(WordSkipReason::kCode, row.line);
                continue;
            }
        }
        // A pinyin dictionary may leave a word's code out (Rime works it out): the reading
        // is then worked out from the characters (resolve_word_list).
        source->words.push_back(std::move(word));
    }
    return source->words.empty() ? WordListReadError::kNoWords : WordListReadError::kNone;
}

// ─── Text lists ──────────────────────────────────────────────────────────────
//
// Chinese: the word and its pinyin in any order, separated by spaces, tabs or commas, the pinyin
// with apostrophes or spaces between the syllables, an optional number (weight):
//   'a'li'ba'ba 阿里巴巴        (Sogou)
//   a'li'ba'ba 阿里巴巴 1       (QQ)
//   阿里巴巴	a li ba ba	100
//   阿里巴巴,a li ba ba,100     (CSV; after the pinyin there may be the meaning)
//   阿里巴巴: ā lǐ bā bā
//   行 123 hang xing            (several readings, maybe with their shares: hang:80%)
// English: a word or phrase per line, optionally a weight after a tab, comma or space, or before it.
// A first line that names the columns says where the word and its pinyin are.

// A line's fields: at its tabs, or without one at its commas. A field may be in quotes (CSV: "" is
// a quote, commas inside are text).
std::vector<std::string> split_fields(std::string_view line) {
    const char separator = line.find('\t') != std::string_view::npos ? '\t' : ',';
    std::vector<std::string> fields;
    std::size_t start = 0;
    while (true) {
        std::size_t end = (std::min)(line.find(separator, start), line.size());
        std::string field(trim(line.substr(start, end - start)));
        if (start < line.size() && line[start] == '"') {
            std::string quoted;
            std::size_t i = start + 1;
            while (i < line.size() && (line[i] != '"' || (i + 1 < line.size() && line[i + 1] == '"'))) {
                i += line[i] == '"' ? 2 : 1;
                quoted += line[i - 1];
            }
            // Else a quote that is part of the text.
            if (i < line.size() && (i + 1 == line.size() || line[i + 1] == separator)) {
                field = std::string(trim(quoted));
                end = i + 1;
            }
        }
        fields.push_back(std::move(field));
        if (end >= line.size()) return fields;
        start = end + 1;
    }
}

// The first line of a table when it names the columns: the word's and another one we know.
using word_list_detail::Heading;
Heading read_heading(const std::vector<std::string>& fields) {
    static const std::set<std::string> kWord = {"词", "词语", "词条", "词组", "单词", "汉字", "简体", "中文",
                                                "英文", "word", "words", "text", "simplified"};
    static const std::set<std::string> kPinyin = {"拼音", "读音", "pinyin"};
    static const std::set<std::string> kWeight = {"词频", "频率", "权重", "weight", "frequency", "freq"};
    static const std::set<std::string> kTranslation = {"释义", "翻译", "translation", "meaning"};
    std::vector<std::size_t> word, pinyin, weight;
    std::size_t known = 0;
    Heading heading;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        std::string name = fields[i];
        for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (kWord.count(name)) word.push_back(i);
        if (kPinyin.count(name)) pinyin.push_back(i);
        if (kWeight.count(name)) weight.push_back(i);
        if (kTranslation.count(name)) heading.translations = true;
        known += kWord.count(name) + kPinyin.count(name) + kWeight.count(name) + kTranslation.count(name) +
                 (name == "编码" || name == "code");
    }
    heading.found = !word.empty() && known > 1;
    heading.weights = heading.found && !weight.empty();
    if (heading.found && !pinyin.empty()) {
        heading.columns = {word[0], pinyin[0]};
        if (!weight.empty()) heading.columns.push_back(weight[0]);
    }
    return heading;
}

std::vector<std::string> text_fields(std::string_view line, const Heading& heading) {
    auto all = split_fields(line);
    if (heading.columns.empty()) return all;
    std::vector<std::string> fields;
    for (const std::size_t column : heading.columns) fields.push_back(column < all.size() ? all[column] : "");
    return fields;
}

// An English word, alone or with a weight or its meaning ("abandon,放弃").
bool is_english_line(const std::vector<std::string>& fields) {
    if (!is_ascii(fields[0]) || !has_letter(fields[0])) return false;
    // "zhi'yi<TAB>知意" is the pinyin of a Chinese word, not an English word and its meaning.
    for (std::size_t i = 1; i < fields.size(); ++i) {
        for (std::string_view token : tokens(fields[i])) {
            if (!is_ascii(token)) return !is_reading_of(fields[0], token);
        }
    }
    return true;
}

// The weight of an English line: its last field, or a number in its only one, after the word
// ("Los Angeles 30") or before it ("30 Los Angeles"); `word` is then the rest.
bool english_weight(const std::vector<std::string>& fields, std::string* word, double* weight) {
    *word = fields[0];
    if (fields.size() > 1) return parse_number(fields.back(), weight);
    const std::string_view line = fields[0];
    const std::size_t last = line.rfind(' ');
    if (last == std::string_view::npos) return false;
    if (parse_number(line.substr(last + 1), weight)) {
        *word = std::string(trim(line.substr(0, last)));
        return true;
    }
    const std::size_t first = line.find(' ');
    if (!parse_number(line.substr(0, first), weight)) return false;
    *word = std::string(trim(line.substr(first)));
    return true;
}

void read_english_line(std::string_view line, const std::vector<std::string>& fields, bool weighted,
                       WordListSource* source) {
    if (!is_ascii(fields[0]) || !has_letter(fields[0])) {
        source->skips.add(is_ascii(fields[0]) ? WordSkipReason::kFormat : WordSkipReason::kLanguage, line);
        return;
    }
    WordListWord word;
    const bool has_weight = english_weight(fields, &word.text, &word.weight);
    // In a list without weights the number is part of the name (iPhone 15).
    if (has_weight && !weighted && fields.size() == 1) {
        word.text = fields[0];
        word.weight = -1.0;
    }
    if (!has_letter(word.text)) return source->skips.add(WordSkipReason::kFormat, line);
    source->words.push_back(std::move(word));
}

// "hang:92.06%" -> "hang": a reading with its share.
std::string_view without_share(std::string_view token) {
    const std::size_t colon = token.rfind(':');
    double share = 0;
    const bool shared = colon != std::string_view::npos && token.back() == '%' &&
                        parse_number(token.substr(colon + 1, token.size() - colon - 2), &share);
    return shared ? token.substr(0, colon) : token;
}

void read_chinese_line(std::string_view line, const std::vector<std::string>& fields, WordListSource* source) {
    WordListWord word;
    std::string code;
    std::size_t texts = 0;
    for (const std::string& field : fields) {
        // After the word and its reading: a weight, or a note such as the meaning.
        if (fields.size() > 2 && texts == 1 && is_reading_of(code, word.text)) {
            parse_number(field, &word.weight);
            continue;
        }
        for (std::string_view token : tokens(field)) {
            std::string letters;
            if (parse_number(token, &word.weight)) continue;
            token = without_share(token);
            if (is_ascii(token) || pinyin_letters(token, &letters)) {
                if (!code.empty()) code += ' ';
                code += std::string(token);
            } else {
                if (token.back() == ':') token.remove_suffix(1);  // "阿里巴巴: ā lǐ bā bā"
                word.text = std::string(token);
                ++texts;
            }
        }
    }
    if (texts != 1) {
        const bool english = texts == 0 && is_ascii(line) && has_letter(line);
        return source->skips.add(english ? WordSkipReason::kLanguage : WordSkipReason::kFormat, line);
    }
    if (code.empty()) return source->skips.add(WordSkipReason::kNoPinyin, line);
    const std::size_t characters = codepoint_count(spoken_characters(word.text));
    word.syllables = pinyin_syllables(code, characters, &word.one_run);
    // Several readings of the word ("行 hang xing", "便便 bian'bian pian'pian"): the word with each.
    const std::vector<std::string_view> readings = tokens(code);
    if (syllables_in(word.syllables) > characters &&
        std::all_of(readings.begin(), readings.end(), [&](std::string_view r) { return is_reading_of(r, word.text); })) {
        for (const std::string_view reading : readings) {
            word.syllables = pinyin_syllables(reading, characters, &word.one_run);
            source->words.push_back(word);
        }
        return;
    }
    if (word.syllables.empty()) return source->skips.add(WordSkipReason::kCode, line);
    source->words.push_back(std::move(word));
}

WordListReadError parse_text(std::string_view text, WordListSource* source) {
    std::vector<std::string_view> lines;
    for (std::string_view line : split_lines(text)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (is_unreadable(line)) {
            source->skips.add(WordSkipReason::kUnreadable, line);
        } else {
            lines.push_back(line);
        }
    }
    Heading heading;
    if (!lines.empty()) heading = read_heading(split_fields(lines.front()));
    if (heading.found) lines.erase(lines.begin());
    const auto fields_of = [&heading](std::string_view line) { return text_fields(line, heading); };

    std::size_t english = 0, chinese = 0, weighted = 0;
    for (std::string_view line : lines) {
        const std::vector<std::string> fields = fields_of(line);
        if (is_english_line(fields)) {
            std::string word;
            double weight = 0;
            ++english;
            weighted += english_weight(fields, &word, &weight) ? 1 : 0;
        } else if (!is_ascii(line)) {
            ++chinese;
        }
    }
    const bool is_english = english > chinese;
    source->format = is_english ? WordListFormat::kEnglishText : WordListFormat::kPinyinText;
    source->language = is_english ? WordListLanguage::kEnglish : WordListLanguage::kChinese;
    for (std::string_view line : lines) {
        if (is_english) {
            read_english_line(line, fields_of(line), weighted * 2 > english, source);
        } else {
            read_chinese_line(line, fields_of(line), source);
        }
    }
    if (!source->words.empty()) return WordListReadError::kNone;
    // A plain list of Chinese words, not a few such lines among others.
    return source->skips.count(WordSkipReason::kNoPinyin) * 2 > source->skips.total() ? WordListReadError::kNoPinyin
                                                                                    : WordListReadError::kNoWords;
}

WordListReadError parse_bytes(const std::string& path, const std::string& bytes, const std::string& file_name,
                              WordListSource* source) {
    *source = WordListSource{};
    if (!word_list_extension_supported(file_name)) return WordListReadError::kExtension;
    if (bytes.size() > kMaxWordListBytes) return WordListReadError::kTooLarge;
    const std::string name = lowercase_extension(file_name);
    if (is_scel(bytes)) return parse_scel(bytes, source);
    if (ends_with(name, ".scel")) return WordListReadError::kFormat;
    std::string text = decode_import_text(bytes);
    if (ends_with(name, ".yaml") || ends_with(name, ".yml")) return parse_rime(path, std::move(text), source);
    // A Rime dictionary saved under another name still starts with its header.
    for (std::string_view line : split_lines(std::string_view(text).substr(0, 4096))) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line == "---") return parse_rime(path, std::move(text), source);
        break;
    }
    return parse_text(text, source);
}

}  // namespace

namespace word_list_detail {

Heading text_heading(std::string_view line) { return read_heading(split_fields(trim(line))); }

PlainRow plain_row(std::string_view line, const Heading& heading) {
    if (line.empty() || is_unreadable(line)) return PlainRow::kInvalid;
    const auto fields = text_fields(line, heading);
    if (fields.front().empty()) return PlainRow::kInvalid;
    double weight = 0;
    if ((fields.size() == 2 || (fields.size() == 3 && fields[2].empty())) && parse_number(fields[1], &weight)) {
        return PlainRow::kWeight;
    }
    if (is_english_line(fields)) {
        if (fields.size() > 2 && !heading.found && !parse_number(fields.back(), &weight)) {
            return PlainRow::kInvalid;
        }
        return PlainRow::kEnglish;
    }

    // read_chinese_line permits some unverifiable spellings for the later dictionary
    // resolution step. Require real syllables here: "EMS" is a valid literal follower.
    WordListSource source;
    read_chinese_line(line, fields, &source);
    for (const auto& word : source.words) {
        if (syllables_in(word.syllables) == codepoint_count(spoken_characters(word.text)) &&
            real_syllables(word.syllables)) return PlainRow::kPinyin;
    }
    return PlainRow::kInvalid;
}

}  // namespace word_list_detail

bool word_list_extension_supported(const std::string& file_name) {
    const std::string name = lowercase_extension(file_name);
    for (const char* extension : {".scel", ".yaml", ".yml", ".txt", ".csv", ".tsv"}) {
        if (ends_with(name, extension)) return true;
    }
    return false;
}

const char* word_skip_name(WordSkipReason reason) {
    switch (reason) {
    case WordSkipReason::kUnreadable: return "unreadable";
    case WordSkipReason::kLanguage: return "language";
    case WordSkipReason::kNoPinyin: return "no_pinyin";
    case WordSkipReason::kCode: return "code";
    case WordSkipReason::kText: return "text";
    case WordSkipReason::kRepeated: return "repeated";
    default: return "format";
    }
}

void WordSkips::add(WordSkipReason reason, std::string_view line) {
    for (WordSkip& skip : reasons_) {
        if (skip.reason == reason) {
            ++skip.count;
            return;
        }
    }
    constexpr std::size_t kExampleCharacters = 40;
    std::string example;
    std::size_t characters = 0;
    for (char c : trim(line)) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80 && ++characters > kExampleCharacters) break;
        example += c == '\t' ? ' ' : c;
    }
    reasons_.push_back({reason, 1, std::move(example)});
}

std::size_t WordSkips::count(WordSkipReason reason) const {
    for (const WordSkip& skip : reasons_) {
        if (skip.reason == reason) return skip.count;
    }
    return 0;
}

std::size_t WordSkips::total() const {
    std::size_t total = 0;
    for (const WordSkip& skip : reasons_) total += skip.count;
    return total;
}

std::string spoken_characters(const std::string& text) {
    static const char* const kMarks[] = {"·", "•", "・", "‧", "，", "、", "。", "！", "？", "：", "；", "—",
                                         "…", "“", "”", "‘", "’", "《", "》", "（", "）", "「", "」", ",", "-"};
    std::string out = text;
    for (const std::string_view mark : kMarks) {
        for (std::size_t at = out.find(mark); at != std::string::npos; at = out.find(mark, at)) {
            out.erase(at, mark.size());
        }
    }
    return out;
}

WordListReadError parse_word_list(const std::string& bytes, const std::string& file_name,
                                  WordListSource* source) {
    return parse_bytes({}, bytes, file_name, source);
}

namespace {

bool has_ascii_letter(std::string_view s) {
    return std::any_of(s.begin(), s.end(), [](char c) {
        const unsigned char u = static_cast<unsigned char>(c);
        return u < 0x80 && std::isalpha(u) != 0;
    });
}

MyWordLine parse_my_word_line(std::string_view line, std::size_t number) {
    MyWordLine word;
    word.line = number;
    if (is_ascii(line)) {
        // English: the word or phrase as written, its spaces made single.
        word.language = WordListLanguage::kEnglish;
        for (std::string_view token : tokens(line)) {
            if (!word.text.empty()) word.text += ' ';
            word.text.append(token.data(), token.size());
        }
        return word;
    }
    word.language = WordListLanguage::kChinese;
    std::string written;
    for (std::string_view token : tokens(line)) {
        double weight = 0;
        std::string plain;
        if (parse_number(token, &weight)) continue;  // a frequency: not used
        if (pinyin_letters(token, &plain)) {
            if (!written.empty()) written += ' ';
            written += plain;
            continue;
        }
        if (!word.text.empty()) {
            word.problem = MyWordProblem::kExtraText;
            continue;
        }
        word.text.assign(token.data(), token.size());
    }
    if (word.text.empty()) {  // pinyin alone ("nǐ hǎo"): no word
        word.text.assign(line.data(), line.size());
        word.problem = MyWordProblem::kNotText;
        return word;
    }
    if (word.problem != MyWordProblem::kNone) return word;
    if (has_ascii_letter(word.text)) {
        word.problem = MyWordProblem::kMixed;
        return word;
    }
    // Collapsed spaces between the syllables as written.
    for (std::string_view part : tokens(written)) {
        if (!word.written.empty()) word.written += ' ';
        word.written.append(part.data(), part.size());
    }
    if (word.written.empty()) return word;
    const std::size_t characters = codepoint_count(spoken_characters(word.text));
    word.syllables = pinyin_syllables(word.written, characters);
    if (!word.syllables.empty() && syllables_in(word.syllables) == characters) return word;
    word.syllables.clear();
    // Pinyin, of another number of syllables, or not pinyin at all.
    const std::string as_written = pinyin_syllables(word.written, 0);
    bool other_count = real_syllables(as_written) && syllables_in(as_written) != characters;
    const std::size_t most = (std::min)(2 * characters + 2, kMaxRunLetters);
    for (std::size_t n = 1; !other_count && n <= most; ++n) {
        other_count = n != characters && real_syllables(pinyin_syllables(word.written, n));
    }
    word.problem = other_count ? MyWordProblem::kSyllableCount : MyWordProblem::kNotPinyin;
    return word;
}

}  // namespace

bool is_my_word_list_id(const std::string& id) {
    return id == kMyChineseWordListId || id == kMyEnglishWordListId;
}

bool parse_my_words(const std::string& text, std::vector<MyWordLine>* lines) {
    lines->clear();
    if (text.size() > kMaxMyWordTextBytes) return false;
    std::size_t number = 0;
    for (std::string_view line : split_lines(text)) {
        ++number;
        line = trim(line);
        // The ideographic space around a line too.
        while (line.size() >= 3 && line.compare(0, 3, "\xE3\x80\x80") == 0) line = trim(line.substr(3));
        while (line.size() >= 3 && line.compare(line.size() - 3, 3, "\xE3\x80\x80") == 0) {
            line = trim(line.substr(0, line.size() - 3));
        }
        if (line.empty() || line[0] == '#') continue;
        if (lines->size() == kMaxMyWordLines) {
            lines->clear();
            return false;
        }
        lines->push_back(parse_my_word_line(line, number));
    }
    return true;
}

WordListReadError read_word_list(const std::wstring& path, WordListSource* source) {
    *source = WordListSource{};
    const std::size_t slash = path.find_last_of(L"\\/");
    const std::wstring file_name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    const std::string utf8_name = wide_to_utf8(file_name.data(), file_name.size());
    if (!word_list_extension_supported(utf8_name)) return WordListReadError::kExtension;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return WordListReadError::kOpen;
    const std::streamoff size = file.tellg();
    if (size < 0) return WordListReadError::kOpen;
    if (static_cast<std::uint64_t>(size) > kMaxWordListBytes) return WordListReadError::kTooLarge;
    std::string bytes(static_cast<std::size_t>(size), '\0');
    file.seekg(0);
    if (size > 0 && !file.read(bytes.data(), size)) return WordListReadError::kOpen;
    return parse_bytes(wide_to_utf8_path(path), bytes, utf8_name, source);
}

}  // namespace cxxime
