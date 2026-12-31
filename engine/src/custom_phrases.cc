// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/custom_phrases.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <unordered_set>

#include <cxxime/import_text.h>
#include <json.hpp>

#include "phrase_calendar.h"

namespace cxxime {

namespace {

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::size_t begin = 0;
    while (begin <= text.size()) {
        std::size_t end = text.find('\n', begin);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(begin, end - begin);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        if (end == text.size()) break;
        begin = end + 1;
    }
    return lines;
}

std::string lower_ascii(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

constexpr char kPhraseFileHeading[] = "; 知意输入法快捷短语";

// Letters in either case, then at most one kGatherCodeMark (a code of any length).
bool is_letter_code(std::string_view code) {
    if (!code.empty() && code.back() == kGatherCodeMark) code.remove_suffix(1);
    return !code.empty() && std::all_of(code.begin(), code.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    });
}

std::string trim_spaces(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    return std::string(text);
}

// "code,place=rest": the code (lowercase), the place and the rest; false for any other line.
// `any_code`: the code may be one we cannot have (ab1, ab;, ;b) and spaces may stand around the
// "," and the "=".
bool parse_header(const std::string& line, bool any_code, std::string* code, int* position, std::string* rest) {
    const std::size_t comma = line.find(',');
    const std::size_t equals = line.find('=');
    if (comma == std::string::npos || equals == std::string::npos || equals < comma) return false;
    std::string written = line.substr(0, comma);
    std::string place = line.substr(comma + 1, equals - comma - 1);
    *rest = line.substr(equals + 1);
    if (any_code) {
        written = trim_spaces(written);
        if (!place.empty() && place.back() == ' ') *rest = rest->substr((std::min)(rest->find_first_not_of(' '), rest->size()));
        place = trim_spaces(place);
        if (written.empty() || !std::all_of(written.begin(), written.end(), [](char c) { return c > ' ' && c <= '~'; })) {
            return false;
        }
    } else if (!is_letter_code(written)) {
        return false;
    }
    if (place.empty() || place.find_first_not_of("0123456789") != std::string::npos) return false;
    const long number = std::strtol(place.c_str(), nullptr, 10);
    *code = lower_ascii(written);
    *position = static_cast<int>((std::clamp)(number, 1L, static_cast<long>(kMaxCustomPhrasePosition)));
    return true;
}

// A line inside a phrase that would not be read back as one.
bool needs_escape(const std::string& line, bool first) {
    std::string code, rest;
    int position = 0;
    return line.empty() ? first
                        : line[0] == ';' || line[0] == '\\' || line == kUnreadableText ||
                              parse_header(line, true, &code, &position, &rest);
}

// The same phrase: code and text.
std::string phrase_key(const CustomPhrase& phrase) {
    if (phrase.is_template()) return phrase.code + '\t' + nlohmann::json::array({phrase.text, phrase.outputs}).dump();
    return phrase.code + '\n' + phrase.text;
}

// A native-only, versioned comment preserves Sogou compatibility. Ordinary text, including
// literal dollar expressions, is never upgraded. Read only with the native file heading.
constexpr char kTemplateRecord[] = "; zhiyi-template-v1=";

bool parse_template_record(std::string_view bytes, CustomPhrase& item) {
    if (bytes.size() > kMaxPhraseTemplateSourceBytes * 6 + 512) return false;
    const auto value = nlohmann::json::parse(bytes, nullptr, false);
    if (!value.is_object() || !value.contains("code") || !value["code"].is_string() ||
        !value.contains("position") || !value["position"].is_number_integer() ||
        value["position"] < 1 || value["position"] > kMaxCustomPhrasePosition ||
        !value.contains("text") || !value["text"].is_string() ||
        !value.contains("outputs") || !value["outputs"].is_array() || value["outputs"].empty() ||
        value["outputs"].size() > kMaxPhraseTemplateOutputs) return false;
    item.code = value["code"].get<std::string>();
    item.position = value["position"].get<int>();
    item.text = value["text"].get<std::string>();
    for (const auto& output : value["outputs"]) {
        if (!output.is_string()) return false;
        item.outputs.push_back(output.get<std::string>());
    }
    item.program = compile_phrase_template(item.text, item.outputs);
    return item.program != nullptr;
}

// Adds the phrase to `out`; false (counted in `skips`) when it is not one.
bool finish_phrase(CustomPhrase& phrase, std::vector<CustomPhrase>& out, PhraseSkips& skips) {
    // Empty lines at the end only separate entries; a space there belongs to the phrase ("o(≧∩≦)o ").
    while (!phrase.text.empty() && phrase.text.back() == '\n') phrase.text.pop_back();
    if (!is_valid_custom_phrase_code(phrase.code)) {
        ++skips.bad_code;
    } else if (is_blank_custom_phrase(phrase.text) || phrase.text.size() > kMaxCustomPhraseBytes) {
        ++skips.bad_text;
    } else if (out.size() >= kMaxCustomPhrases) {
        ++skips.over_limit;
    } else {
        out.push_back(std::move(phrase));
        return true;
    }
    return false;
}

// Chinese numerals for the time: 0 零, 3 三, 10 十, 13 十三, 22 二十二.
const char* const kDigits[] = {"〇", "一", "二", "三", "四", "五", "六", "七", "八", "九"};

std::string chinese_number(int n) {
    if (n == 0) return "零";
    if (n < 10) return kDigits[n];
    std::string out = n / 10 == 1 ? "" : kDigits[n / 10];
    out += "十";
    if (n % 10) out += kDigits[n % 10];
    return out;
}

// Minutes and seconds as Sogou writes them: 02 零二, 15 十五.
std::string chinese_two_digits(int n) {
    return n < 10 ? std::string("零") + (n == 0 ? "零" : kDigits[n]) : chinese_number(n);
}

// Each digit: 2026 二〇二六, "06" 〇六.
std::string chinese_digits(const std::string& digits) {
    std::string out;
    for (char ch : digits) out += kDigits[ch - '0'];
    return out;
}

std::string two(int n) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02d", n % 100);
    return buf;
}

int half_hour(const std::tm& t) { return t.tm_hour % 12 == 0 ? 12 : t.tm_hour % 12; }

const char* const kWeekdays[] = {"日", "一", "二", "三", "四", "五", "六"};

using phrase_calendar::shift_days;

// A day offset "[+N]" / "[-N]" at `pos` (N up to kMaxCustomPhraseDayOffset): its length, the
// days in `days`; 0 when the text there is no such offset.
std::size_t parse_day_offset(const std::string& text, std::size_t pos, int* days) {
    if (pos + 3 >= text.size() || text[pos] != '[' || (text[pos + 1] != '+' && text[pos + 1] != '-')) return 0;
    std::size_t i = pos + 2;
    int n = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9' && i - pos - 2 < 5) n = n * 10 + (text[i++] - '0');
    if (i == pos + 2 || i >= text.size() || text[i] != ']' || n > kMaxCustomPhraseDayOffset) return 0;
    *days = text[pos + 1] == '-' ? -n : n;
    return i + 1 - pos;
}

// ISO 8601: weeks begin on Monday and belong to the year of their Thursday.
int iso_week(const std::tm& t) {
    const int monday_first = (shift_days(t, 0).tm_wday + 6) % 7;
    return shift_days(t, 3 - monday_first).tm_yday / 7 + 1;
}

}  // namespace

bool is_valid_custom_phrase_code(std::string_view code) {
    if (code.size() > kMaxCustomPhraseCodeBytes) return false;
    if (!code.empty() && code.back() == kGatherCodeMark) code.remove_suffix(1);
    return !code.empty() && std::all_of(code.begin(), code.end(), [](char ch) { return ch >= 'a' && ch <= 'z'; });
}

bool phrase_preview_day(std::string_view iso, std::tm& local) {
    if (iso.empty()) return true;
    if (iso.size() != 10 || iso[4] != '-' || iso[7] != '-') return false;
    int parts[3] = {};
    for (std::size_t i = 0; i < iso.size(); ++i) {
        if (i == 4 || i == 7) continue;
        if (iso[i] < '0' || iso[i] > '9') return false;
        int& n = parts[i < 4 ? 0 : i < 7 ? 1 : 2];
        n = n * 10 + iso[i] - '0';
    }
    const int y = parts[0], m = parts[1], d = parts[2];
    if (y < 1 || m < 1 || m > 12 || d < 1 || d > 31) return false;
    const auto days = phrase_calendar::days_from_civil(y, m, d) -
                      phrase_calendar::days_from_civil(local.tm_year + 1900LL, local.tm_mon + 1, local.tm_mday);
    const std::tm shifted = shift_days(local, static_cast<int>(days));
    if (shifted.tm_year + 1900 != y || shifted.tm_mon + 1 != m || shifted.tm_mday != d) return false;
    local = shifted;
    return true;
}

bool is_blank_custom_phrase(std::string_view text) {
    return text.find_first_not_of(" \r\n") == std::string_view::npos;
}

std::vector<CustomPhrase> parse_custom_phrases(std::string_view bytes, PhraseSkips* skips, bool imported) {
    PhraseSkips skipped;
    std::vector<CustomPhrase> out;
    std::optional<CustomPhrase> open;
    bool native = false;
    bool escaped = false;         // the file has kPhraseEscapeLine
    std::size_t open_lines = 0;   // lines of `open` so far
    for (std::string line : split_lines(decode_import_text(bytes))) {
        escaped = escaped || line == kPhraseEscapeLine;
        if (line.rfind(kPhraseFileHeading, 0) == 0) {
            native = true;
            imported = false;
        }
        if (native && line.rfind(kTemplateRecord, 0) == 0) {
            if (open) finish_phrase(*open, out, skipped);
            open.reset();
            CustomPhrase item;
            if (out.size() >= kMaxCustomPhrases) ++skipped.over_limit;
            else if (!parse_template_record(std::string_view(line).substr(sizeof(kTemplateRecord) - 1), item))
                ++skipped.bad_text;
            else if (!is_valid_custom_phrase_code(item.code)) ++skipped.bad_code;
            else out.push_back(std::move(item));
            continue;
        }
        CustomPhrase header;
        std::string rest;
        const bool is_header = parse_header(line, imported && !escaped, &header.code, &header.position, &rest);
        if (!is_header && !line.empty() && line[0] == ';') continue;  // a comment
        if (is_header) {
            if (open) finish_phrase(*open, out, skipped);
            open_lines = rest.empty() ? 0 : 1;
            header.text = std::move(rest);
            open = std::move(header);
            continue;
        }
        if (line == kUnreadableText) {  // it may have been an entry: what follows is not this phrase's
            if (open) finish_phrase(*open, out, skipped);
            open.reset();
        }
        if (!open) {  // before any entry
            if (!line.empty()) ++skipped.bad_row;
            continue;
        }
        // A line of a phrase written on several: after "code,place=" or the lines before it.
        if (line.empty() && open_lines == 0) continue;
        if (escaped && !line.empty() && line[0] == '\\') line.erase(0, 1);
        if (open_lines++ > 0) open->text += '\n';
        open->text += line;
    }
    if (open) finish_phrase(*open, out, skipped);
    if (skips) *skips = skipped;
    return out;
}

std::vector<CustomPhrase> parse_rime_custom_phrases(std::string_view bytes, PhraseSkips* skips) {
    PhraseSkips skipped;
    // Each code's rows, codes in the order they first come.
    std::vector<std::string> codes;
    std::map<std::string, std::vector<std::pair<double, std::string>>> rows;
    for (const std::string& line : split_lines(decode_import_text(bytes))) {
        // Blank lines, comments and YAML's document marks are no rows.
        if (line.empty() || line[0] == '#' || line == "---" || line == "...") continue;
        const std::size_t tab = line.find('\t');
        if (tab == std::string::npos) {
            ++skipped.bad_row;
            continue;
        }
        const std::size_t tab2 = line.find('\t', tab + 1);
        std::string code = line.substr(tab + 1, tab2 == std::string::npos ? std::string::npos : tab2 - tab - 1);
        code.erase(std::remove(code.begin(), code.end(), ' '), code.end());
        code = lower_ascii(code);
        if (!is_valid_custom_phrase_code(code)) {
            ++skipped.bad_code;
            continue;
        }
        double weight = tab2 == std::string::npos ? 0 : std::strtod(line.c_str() + tab2 + 1, nullptr);
        if (std::isnan(weight)) weight = 0;  // sorting needs numbers
        if (rows.find(code) == rows.end()) codes.push_back(code);
        rows[code].emplace_back(weight, line.substr(0, tab));
    }
    std::vector<CustomPhrase> out;
    for (const std::string& code : codes) {
        auto& list = rows[code];
        std::stable_sort(list.begin(), list.end(),
                         [](const auto& a, const auto& b) { return a.first > b.first; });
        int place = 0;
        for (auto& [weight, text] : list) {
            CustomPhrase phrase;
            phrase.code = code;
            phrase.position = (std::min)(place + 1, kMaxCustomPhrasePosition);
            phrase.text = std::move(text);
            if (finish_phrase(phrase, out, skipped)) ++place;  // a skipped row takes no place
        }
    }
    if (skips) *skips = skipped;
    return out;
}

std::size_t merge_custom_phrases(std::vector<CustomPhrase>& into, const std::vector<CustomPhrase>& read,
                                 std::size_t* over_limit) {
    std::unordered_set<std::string> known;
    for (const CustomPhrase& phrase : into) known.insert(phrase_key(phrase));
    std::size_t added = 0;
    for (const CustomPhrase& phrase : read) {
        if (known.count(phrase_key(phrase))) continue;
        if (into.size() >= kMaxCustomPhrases) {
            if (over_limit) ++*over_limit;
            continue;
        }
        known.insert(phrase_key(phrase));
        into.push_back(phrase);
        ++added;
    }
    return added;
}

std::string serialize_custom_phrases(const std::vector<CustomPhrase>& phrases) {
    bool escape = false;
    std::string entries;
    for (const CustomPhrase& phrase : phrases) {
        if (phrase.is_template()) {
            const nlohmann::json record = {{"code", phrase.code}, {"position", phrase.position},
                                           {"text", phrase.text}, {"outputs", phrase.outputs}};
            entries += kTemplateRecord + record.dump() + "\r\n";
            continue;
        }
        entries += phrase.code + "," + std::to_string(phrase.position) + "=";
        const std::vector<std::string> lines = split_lines(phrase.text);
        if (lines.size() == 1) {
            entries += phrase.text + "\r\n";
            continue;
        }
        entries += "\r\n";
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (needs_escape(lines[i], i == 0)) {
                escape = true;
                entries += '\\';
            }
            entries += lines[i] + "\r\n";
        }
    }
    std::string out =
        std::string(kPhraseFileHeading) +
        "，格式同搜狗输入法：编码,位置=短语\r\n"
        "; 位置 1-9；短语写在多行时，等号后换行；# 开头的短语填入日期时间，如 #$year年$month月$day日\r\n";
    if (escape) out += std::string(kPhraseEscapeLine) + "\r\n";
    return out + entries;
}

std::string serialize_rime_custom_phrases(const std::vector<CustomPhrase>& phrases,
                                          std::size_t* skipped) {
    std::string out =
        "# Rime table\n"
        "# coding: utf-8\n"
        "#@/db_name\tcustom_phrase.txt\n"
        "#@/db_type\ttabledb\n"
        "#\n"
        "# 知意输入法导出的快捷短语：短语<Tab>编码<Tab>权重\n";
    std::size_t left_out = 0;
    for (const CustomPhrase& phrase : phrases) {
        if (phrase.is_template() || phrase.text.find('\n') != std::string::npos || phrase.text.find('\t') != std::string::npos ||
            (!phrase.text.empty() && phrase.text[0] == '#')) {
            ++left_out;
            continue;
        }
        out += phrase.text + "\t" + phrase.code + "\t" + std::to_string(10 - phrase.position) + "\n";
    }
    if (skipped) *skipped = left_out;
    return out;
}

std::string expand_custom_phrase(const std::string& text, const std::tm& now, bool* filled) {
    if (filled) *filled = false;
    if (text.empty() || text[0] != '#') return text;
    // "#[+1]...": every variable is filled for today + 1 day (#92); anything else after # is text.
    int days = 0;
    const std::size_t offset_length = parse_day_offset(text, 1, &days);
    const std::tm t = offset_length ? shift_days(now, days) : now;
    // Longer names first ($year_yy_cn before $year_yy before $year).
    const std::pair<const char*, std::string> variables[] = {
        {"$year_yy_cn", chinese_digits(two(t.tm_year % 100))},
        {"$year_cn", chinese_digits(std::to_string(t.tm_year + 1900))},
        {"$year_yy", two(t.tm_year % 100)},
        {"$year", std::to_string(t.tm_year + 1900)},
        {"$month_mm", two(t.tm_mon + 1)},
        {"$month_cn", chinese_number(t.tm_mon + 1)},
        {"$month", std::to_string(t.tm_mon + 1)},
        {"$day_dd", two(t.tm_mday)},
        {"$day_cn", chinese_number(t.tm_mday)},
        {"$day", std::to_string(t.tm_mday)},
        {"$weekday_cn", kWeekdays[t.tm_wday % 7]},
        {"$weekday", std::to_string(t.tm_wday)},
        {"$week_cn", chinese_number(iso_week(t))},
        {"$week", two(iso_week(t))},
        {"$fullhour_cn", chinese_number(t.tm_hour)},
        {"$fullhour", two(t.tm_hour)},
        {"$halfhour_cn", chinese_number(half_hour(t))},
        {"$halfhour", two(half_hour(t))},
        {"$ampm_cn", t.tm_hour < 12 ? "上午" : "下午"},
        {"$ampm", t.tm_hour < 12 ? "AM" : "PM"},
        {"$minute_cn", chinese_two_digits(t.tm_min)},
        {"$minute", two(t.tm_min)},
        {"$second_cn", chinese_two_digits(t.tm_sec)},
        {"$second", two(t.tm_sec)},
    };
    std::string out;
    for (std::size_t i = 1 + offset_length; i < text.size();) {
        bool replaced = false;
        if (text[i] == '$') {
            for (const auto& [name, value] : variables) {
                const std::size_t length = std::char_traits<char>::length(name);
                if (text.compare(i, length, name) == 0) {
                    out += value;
                    i += length;
                    replaced = true;
                    if (filled) *filled = true;
                    break;
                }
            }
        }
        if (!replaced) out += text[i++];
    }
    return out;
}

BuiltinTime builtin_time_for(const std::string& code) {
    // Two syllables, each typed whole or begun: "shij" is shi + j, "sj" s + j.
    auto reads_as = [&](std::string_view first, std::string_view second) {
        for (std::size_t split = 1; split < code.size(); ++split) {
            const std::string_view a = std::string_view(code).substr(0, split);
            const std::string_view b = std::string_view(code).substr(split);
            if (a.size() <= first.size() && first.substr(0, a.size()) == a && b.size() <= second.size() &&
                second.substr(0, b.size()) == b) {
                return true;
            }
        }
        return false;
    };
    if (reads_as("ri", "qi")) return BuiltinTime::kDate;
    if (reads_as("shi", "jian")) return BuiltinTime::kTime;
    if (reads_as("xing", "qi")) return BuiltinTime::kWeek;
    return BuiltinTime::kNone;
}

std::vector<std::string> builtin_time_phrases(BuiltinTime kind, const std::tm& t) {
    const std::string y = std::to_string(t.tm_year + 1900);
    const std::string mm = two(t.tm_mon + 1);
    const std::string dd = two(t.tm_mday);
    if (kind == BuiltinTime::kDate) {
        return {y + "年" + std::to_string(t.tm_mon + 1) + "月" + std::to_string(t.tm_mday) + "日",
                y + "-" + mm + "-" + dd,
                y + "/" + mm + "/" + dd,
                y + "." + mm + "." + dd,
                y + mm + dd,
                chinese_digits(y) + "年" + chinese_number(t.tm_mon + 1) + "月" +
                    chinese_number(t.tm_mday) + "日"};
    }
    if (kind == BuiltinTime::kTime) {
        const std::string noon = t.tm_hour < 12 ? "上午" : "下午";
        return {two(t.tm_hour) + ":" + two(t.tm_min),
                two(t.tm_hour) + ":" + two(t.tm_min) + ":" + two(t.tm_sec),
                noon + std::to_string(half_hour(t)) + ":" + two(t.tm_min),
                noon + chinese_number(half_hour(t)) + "点" +
                    (t.tm_min == 0 ? std::string("整") : chinese_two_digits(t.tm_min) + "分")};
    }
    if (kind == BuiltinTime::kWeek) {
        const std::string day = kWeekdays[t.tm_wday % 7];
        return {"星期" + day, "周" + day, "礼拜" + day};
    }
    return {};
}

CustomPhraseTable::CustomPhraseTable(std::vector<CustomPhrase> phrases) {
    for (CustomPhrase& phrase : phrases) {
        if (!is_valid_custom_phrase_code(phrase.code)) continue;
        if (phrase.is_template()) {
            if (!phrase.program) phrase.program = compile_phrase_template(phrase.text, phrase.outputs);
            if (!phrase.program) continue;
        } else if (phrase.text.empty()) {
            continue;
        }
        by_code_[phrase.code].push_back(std::move(phrase));
        ++count_;
    }
}

const std::vector<CustomPhrase>* CustomPhraseTable::lookup(const std::string& code) const {
    const auto found = by_code_.find(code);
    return found == by_code_.end() ? nullptr : &found->second;
}

bool CustomPhraseTable::has_code_starting_with(const std::string& prefix) const {
    const auto next = by_code_.lower_bound(prefix);
    return next != by_code_.end() && next->first.compare(0, prefix.size(), prefix) == 0;
}

namespace {
std::mutex g_shared_mutex;
std::shared_ptr<const CustomPhraseTable> g_shared;
}  // namespace

std::shared_ptr<const CustomPhraseTable> CustomPhraseTable::shared() {
    std::lock_guard<std::mutex> lock(g_shared_mutex);
    return g_shared;
}

void CustomPhraseTable::set_shared(std::shared_ptr<const CustomPhraseTable> table) {
    std::lock_guard<std::mutex> lock(g_shared_mutex);
    g_shared = std::move(table);
}

}  // namespace cxxime
