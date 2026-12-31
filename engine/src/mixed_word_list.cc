// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/mixed_word_list.h>

#include <algorithm>
#include <windows.h>

#include <cxxime/input_limits.h>
#include <cxxime/ordinary_candidate.h>
#include <cxxime/word_followers.h>
#include <cxxime/word_list.h>

#include "mixed_word_list_internal.h"

namespace cxxime {
namespace {

using word_list_detail::Heading;
using word_list_detail::PlainRow;

// Defer the ordinary rows until a follower really requires a preview. Large ordinary
// files should not be copied into a second list of strings just to discard it again.
enum class Row : unsigned char { kPlain, kHeading, kFollower, kEmoji, kSelf, kChoose, kEnglish,
                                 kPossibleReading, kInvalid, kBareContact };

struct Lines {
    std::string_view bytes;
    std::size_t number = 0;
    std::string_view line;

    bool next() {
        while (!bytes.empty()) {
            ++number;
            const auto eol = bytes.find('\n');
            line = bytes.substr(0, eol);
            bytes.remove_prefix(eol == bytes.npos ? bytes.size() : eol + 1);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            const auto first = line.find_first_not_of(" \t");
            if (first == line.npos) continue;
            if (line[first] == '#' &&
                !(line.find('\t') == line.npos && (line.rfind("#\ufe0f\u20e3", 0) == 0 ||
                                                    line.rfind("#\u20e3", 0) == 0))) continue;
            return true;
        }
        return false;
    }
};

bool contact(std::string_view word, std::string_view value, bool allow_weight = false) {
    if (value.find('@') != value.npos || value.find("://") != value.npos) return true;
    // Numeric alternatives can be frequencies. Do not lose phone numbers, IDs or
    // short service numbers to the reader's permissive numeric weight field.
    if (value.find_first_not_of(" +0123456789-()") != value.npos) return false;
    const auto digits = std::count_if(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; });
    if (digits == 0) return false;
    for (const char* name : {"电话", "手机", "联系", "号码", "热线", "客服", "微信", "QQ"}) {
        if (word.find(name) != word.npos) return true;
    }
    if (allow_weight && value.find_first_not_of(" 0123456789") == value.npos && digits < 11) return false;
    return digits >= 7;
}

// An English line can end in a weight or contain a number as part of the name.
// Require a separate phone-like suffix, allowing CSV quotes and grouped digits.
bool trailing_phone(std::string_view line) {
    const auto end = line.find_last_not_of(" \"");
    if (end == line.npos) return false;
    const auto prefix = line.find_last_not_of(" +0123456789-()\"", end);
    if (prefix == line.npos) return false;
    const auto separator = line.find_first_of(" ,", prefix);
    if (separator >= end) return false;
    const auto start = line.find_first_not_of(" \"", separator + 1);
    return contact({}, line.substr(start, end - start + 1), true);
}

Row inspect(std::string_view line, const Heading& heading) {
    if (std::any_of(line.begin(), line.end(), [](unsigned char c) {
            return (c < ' ' && c != '\t') || c == 0x7f;
        })) return Row::kInvalid;
    const auto tab = line.find('\t');
    if (tab == line.npos || line.find('\t', tab + 1) != line.npos) {
        // An address on its own has no key to follow. In an English file it would
        // otherwise be treated as a word and copied into a regular dictionary.
        if (contact({}, line)) return Row::kBareContact;
        if (tab != line.npos) return Row::kPlain;
        if (!heading.weights && trailing_phone(line) &&
            word_list_detail::plain_row(line, heading) != PlainRow::kPinyin) return Row::kBareContact;
        if (line.size() < kCandidateTextCapacity && line.find(' ') == line.npos &&
            !emoji_candidate_word(std::string(line)).empty()) return Row::kEmoji;
        return Row::kPlain;
    }
    const auto word = line.substr(0, tab);
    const auto values = line.substr(tab + 1);
    if (word == values && !word.empty() && word.size() < kCandidateTextCapacity &&
        word.find(' ') == word.npos && !contact({}, word)) return Row::kSelf;
    const bool private_row = contact(word, values, heading.weights) || contact({}, word);
    if (!private_row && !word.empty() && !values.empty()) {
        const auto plain = word_list_detail::plain_row(line, heading);
        if (plain == PlainRow::kPinyin || plain == PlainRow::kWeight) return Row::kChoose;
        if (plain == PlainRow::kEnglish) {
            // OpenCC often repeats the key before a symbol ("copyright<Tab>copyright ©").
            const auto rest = values.substr(0, word.size()) == word ? values.substr(word.size()) : values;
            if (!contains_emoji(rest)) return Row::kEnglish;
        }
    }
    // Validate actual OpenCC grammar, including self-only rows, byte limits and
    // control characters. Preserve the original text (and duplicates) for import.
    WordFollowerTable table;
    WordFollowerReport report;
    if (parse_word_followers(line, &table, &report) && !report.too_long && !report.over_limit) {
        // A rare syllable or a mixed-script word can fail the strict pinyin check.
        if (!private_row && values.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ ") ==
                                values.npos) return Row::kPossibleReading;
        return Row::kFollower;
    }
    return private_row ? Row::kBareContact : Row::kInvalid;
}

const char* kind(Row row, std::string_view line, const Heading& heading) {
    switch (row) {
    case Row::kHeading: return "word";
    case Row::kFollower: return "follower";
    case Row::kEmoji: return "emoji";
    case Row::kSelf: return "self";
    case Row::kEnglish:
    case Row::kChoose: return "choose";
    case Row::kPossibleReading: return "follower";
    case Row::kBareContact:
    case Row::kInvalid: return "invalid";
    case Row::kPlain:
        const auto plain = word_list_detail::plain_row(line, heading);
        if (plain == PlainRow::kPinyin || plain == PlainRow::kEnglish) return "word";
        if (plain == PlainRow::kWeight && line.find('\t') == line.npos) return "word";
        return "invalid";
    }
    return "invalid";
}

}  // namespace

bool split_mixed_word_list(std::string_view bytes, std::vector<MixedWordRow>* rows) {
    if (!rows) return false;
    rows->clear();
    if (bytes.empty() || bytes.size() > kMaxWordListBytes || bytes.find('\0') != bytes.npos ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()),
                             nullptr, 0)) return false;
    if (bytes.substr(0, 3) == "\xEF\xBB\xBF") bytes.remove_prefix(3);
    Heading heading;
    bool mixed = false;
    std::size_t readings = 0, possible = 0;
    std::vector<Row> kinds;
    for (Lines input{bytes}; input.next();) {
        const auto line = input.line;
        if (kinds.empty()) {
            const auto first = line.find_first_not_of(" \t");
            if (line.substr(first, line.find_last_not_of(" \t") - first + 1) == "---") return false;
            heading = word_list_detail::text_heading(line);
            if (heading.found) {
                kinds.push_back(Row::kHeading);
                continue;
            }
        }
        const auto row = inspect(line, heading);
        kinds.push_back(row);
        if (row == Row::kChoose) ++readings;
        if (row == Row::kPossibleReading) ++possible;
        if (row == Row::kFollower || row == Row::kEmoji || row == Row::kSelf || row == Row::kBareContact) mixed = true;
    }
    // Count only the two-column readings/weights and their possible outliers.
    // Genuine OpenCC and emoji rows still go to the mixed importer.
    if (possible && readings > possible)
        std::replace(kinds.begin(), kinds.end(), Row::kPossibleReading, Row::kChoose);
    else if (possible)
        mixed = true;
    if (kinds.empty() || !mixed) return false;
    rows->reserve(kinds.size());
    for (Lines input{bytes}; input.next();) {
        const auto row = kinds[rows->size()];
        rows->push_back({input.number, std::string(input.line), kind(row, input.line, heading), row == Row::kHeading});
    }
    return true;
}

}  // namespace cxxime
