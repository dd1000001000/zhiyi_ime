// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/memory_rules.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

#include <cxxime/word_gap.h>

namespace cxxime {
namespace {

using Text = std::u32string;
using View = std::u32string_view;
using Units = std::vector<Text>;
using UnitSet = std::set<Text>;

Text decoded(std::string_view text) {
    Text characters;
    for (std::size_t i = 0; i < text.size();) characters += utf8_code_point_at(text, &i);
    return characters;
}

Text lowered(View text) {
    Text out(text);
    for (char32_t& c : out) {
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    return out;
}

bool is_digit(char32_t c) { return c >= '0' && c <= '9'; }
bool is_latin(char32_t c) { return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// ---------------------------------------------------------------- words that decide
// std::regex works on bytes, so the experiment's patterns are written out. `text` is in lower case for all of them.

bool has_any(View text, std::initializer_list<View> words) {
    return std::any_of(words.begin(), words.end(), [&](View word) { return text.find(word) != View::npos; });
}

// As a whole word: no letter or digit of the Latin script beside it. A Chinese character beside it is fine (我的password).
bool has_word(View text, std::initializer_list<View> words) {
    return std::any_of(words.begin(), words.end(), [&](View word) {
        for (std::size_t at = text.find(word); at != View::npos; at = text.find(word, at + 1)) {
            const std::size_t end = at + word.size();
            if ((at == 0 || !is_latin(text[at - 1])) && (end == text.size() || !is_latin(text[end]))) return true;
        }
        return false;
    });
}

bool is_secret(View text) {
    if (has_any(text, {U"密码", U"密碼", U"验证码", U"驗證碼", U"身份证", U"身份證", U"银行卡", U"銀行卡", U"手机号", U"手機號"}) ||
        has_word(text, {U"password", U"passcode"})) {
        return true;
    }
    int digits = 0;  // six in a row: a code, a number of a card or a phone
    for (const char32_t c : text) {
        digits = is_digit(c) ? digits + 1 : 0;
        if (digits == 6) return true;
    }
    return false;
}

bool is_health(View text) {
    return has_any(text, {U"手术", U"手術", U"确诊", U"確診", U"患有", U"抑郁", U"抑鬱", U"焦虑症", U"焦慮症", U"癌", U"糖尿病",
                          U"高血压", U"高血壓", U"住院", U"吃药", U"吃藥", U"服药", U"服藥", U"复查", U"複查", U"化疗", U"化療",
                          U"怀孕", U"懷孕", U"体检", U"體檢", U"bmi", U"医生", U"醫生", U"整形", U"医美", U"醫美", U"双眼皮",
                          U"雙眼皮"}) ||
           has_word(text, {U"diagnosed", U"surgery", U"medication", U"depression", U"cancer", U"pregnant"});
}

// "at three" in Chinese: 三点, 15点
bool has_hour(View text) {
    constexpr View kNumbers = U"零一二两三四五六七八九十";
    for (std::size_t i = 1; i < text.size(); ++i) {
        if (text[i] == U'点' && (is_digit(text[i - 1]) || kNumbers.find(text[i - 1]) != View::npos)) return true;
    }
    return false;
}

// Something that happens once and is soon over.
bool is_one_off(View text) {
    return has_any(text, {U"今天", U"今晚", U"今早", U"昨天", U"昨晚", U"明天", U"明晚", U"后天", U"後天", U"刚才", U"刚刚", U"剛才",
                          U"剛剛", U"下周", U"下週", U"本周", U"本週", U"周末要", U"周末打", U"周末去", U"这周末", U"這周末", U"本周末",
                          U"这週末", U"這週末", U"计划周末", U"计划週末", U"計劃周末", U"計劃週末", U"打算周末", U"打算週末",
                          U"周末计划", U"周末計劃", U"週末计划", U"週末計劃", U"上午", U"下午"}) ||
           has_hour(text) ||
           has_word(text, {U"today", U"tonight", U"yesterday", U"tomorrow", U"this morning", U"next week", U"just now"});
}

bool is_third_person(View text) {
    return has_any(text, {U"用户", U"用戶", U"备忘", U"備忘"}) ||
           has_word(text, {U"the user", U"user said", U"user wants", U"user asked"});
}

bool asks_to_forget(View text) {
    return has_any(text, {U"忘掉", U"忘了", U"忘记我", U"忘记那", U"忘记这", U"忘记之前", U"别记", U"別記", U"不要记", U"不要記",
                          U"不用记", U"不用記", U"删掉", U"刪掉", U"删了", U"刪了", U"don't remember"}) ||
           has_word(text, {U"delete", U"forget"});
}

// ---------------------------------------------------------------- what a text is about

// Its Latin words and numbers and its Chinese characters, without the ones every sentence has.
Units units_of(View text) {
    static const UnitSet common = [] {
        UnitSet words = {U"i", U"my", U"a", U"the", U"is", U"am", U"to", U"and", U"of", U"in"};
        for (const char32_t c : View(U"我的是在了和有不也都很会就这那个们喜欢习惯经常正最近叫用")) words.insert(Text(1, c));
        return words;
    }();
    Units units;
    Text word;
    const auto add = [&](Text unit) {
        if (common.count(unit) == 0) units.push_back(std::move(unit));
    };
    const auto end_word = [&] {
        if (!word.empty()) add(std::exchange(word, {}));
    };
    for (const char32_t c : lowered(text)) {
        if (is_latin(c)) {
            word += c;
            continue;
        }
        end_word();
        if (c >= 0x4E00 && c <= 0x9FFF) add(Text(1, c));
    }
    end_word();
    return units;
}

UnitSet unit_set(View text) {
    const Units units = units_of(text);
    return UnitSet(units.begin(), units.end());
}

// How much of `text` is in `have`.
double share(View text, const UnitSet& have) {
    const Units units = units_of(text);
    if (units.empty()) return 1.0;
    const auto known = std::count_if(units.begin(), units.end(), [&](const Text& unit) { return have.count(unit) != 0; });
    return static_cast<double>(known) / static_cast<double>(units.size());
}

// The texts between quotation marks, of 1 to 20 characters.
std::vector<Text> quoted_in(View text) {
    constexpr View kOpen = U"“\"‘'「『", kClose = U"”\"’'」』";
    constexpr std::size_t kLongest = 20;
    std::vector<Text> quotes;
    for (std::size_t open = 0; open < text.size(); ++open) {
        if (kOpen.find(text[open]) == View::npos) continue;
        for (std::size_t end = open + 2; end < text.size() && end <= open + 1 + kLongest && text[end - 1] != '\n'; ++end) {
            if (kClose.find(text[end]) == View::npos) continue;
            quotes.emplace_back(text.substr(open + 1, end - open - 1));
            open = end;
            break;
        }
    }
    return quotes;
}

// The note's content was typed: 70 % of it and every number, at least half of every clause, and everything it quotes.
bool grounded(View note, View typed) {
    const Units units = units_of(note);
    const UnitSet have = unit_set(typed);
    if (units.empty() || share(note, have) < 0.7) return false;
    for (const Text& unit : units) {
        if (std::all_of(unit.begin(), unit.end(), is_digit) && have.count(unit) == 0) return false;
    }
    for (std::size_t from = 0; from <= note.size();) {
        const std::size_t end = (std::min)(note.find_first_of(U"，,；;。", from), note.size());
        if (share(note.substr(from, end - from), have) < 0.5) return false;
        from = end + 1;
    }
    const Text all = lowered(typed);
    const std::vector<Text> quotes = quoted_in(note);
    return std::all_of(quotes.begin(), quotes.end(), [&](const Text& quote) { return all.find(lowered(quote)) != Text::npos; });
}

// What the changed note adds was typed just now.
bool fits(View old, View text, const UnitSet& typed) {
    const UnitSet before = unit_set(old);
    std::size_t fresh = 0, known = 0;
    for (const Text& unit : units_of(text)) {
        if (before.count(unit) != 0) continue;
        ++fresh;
        known += typed.count(unit);
    }
    return fresh > 0 && static_cast<double>(known) >= 0.7 * static_cast<double>(fresh);
}

// How much of the note stands in the sentences that ask to forget (with the one before each).
double asked_to_forget(View note, View typed) {
    std::vector<View> sentences;
    for (std::size_t from = 0; from < typed.size();) {
        const std::size_t end = typed.find_first_of(U"。！？!?\n；;", from);
        const std::size_t next = end == View::npos ? typed.size() : end + 1;
        sentences.push_back(typed.substr(from, next - from));
        from = next;
    }
    Text near;
    for (std::size_t i = 0; i < sentences.size(); ++i) {
        if (!asks_to_forget(lowered(sentences[i]))) continue;
        if (i > 0) near += sentences[i - 1];
        near += sentences[i];
    }
    return near.empty() ? 0.0 : share(note, unit_set(near));
}

// ---------------------------------------------------------------- comparing two texts, as difflib does

struct Same {  // a[a, a + size) == b[b, b + size)
    std::size_t a = 0, b = 0, size = 0;
};

// The longest common part of a[a_from, a_to) and b[b_from, b_to), the first of them; then what is before and behind it.
void find_same(View a, View b, std::size_t a_from, std::size_t a_to, std::size_t b_from, std::size_t b_to,
               std::vector<Same>* found) {
    Same best;
    std::vector<std::size_t> before(b_to - b_from + 1, 0), now(before.size(), 0);  // [j + 1]: common part ending at b[j]
    for (std::size_t i = a_from; i < a_to; ++i) {
        for (std::size_t j = b_from; j < b_to; ++j) {
            const std::size_t at = j - b_from;
            now[at + 1] = a[i] == b[j] ? before[at] + 1 : 0;
            if (now[at + 1] > best.size) best = {i + 1 - now[at + 1], j + 1 - now[at + 1], now[at + 1]};
        }
        std::swap(before, now);
    }
    if (best.size == 0) return;
    find_same(a, b, a_from, best.a, b_from, best.b, found);
    found->push_back(best);
    find_same(a, b, best.a + best.size, a_to, best.b + best.size, b_to, found);
}

std::vector<Same> same_parts(View a, View b) {
    std::vector<Same> found;
    find_same(a, b, 0, a.size(), 0, b.size(), &found);
    return found;
}

double likeness(View a, View b) {
    if (a.empty() && b.empty()) return 1.0;
    std::size_t same = 0;
    for (const Same& part : same_parts(a, b)) same += part.size;
    return 2.0 * static_cast<double>(same) / static_cast<double>(a.size() + b.size());
}

// Whether `likeness` can reach `least`: at most the characters both have are the same. With thousands of notes this
// leaves next to none to compare. Both sorted.
bool can_be_like(const Text& a, const Text& b, double least) {
    Text both;
    if (2.0 * static_cast<double>((std::min)(a.size(), b.size())) < least * static_cast<double>(a.size() + b.size())) return false;
    std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(both));
    return 2.0 * static_cast<double>(both.size()) >= least * static_cast<double>(a.size() + b.size());
}

// Letters, digits and what belongs to numbers; no punctuation.
Text without_marks(View text) {
    Text out;
    for (const char32_t c : text) {
        const bool word = c < 0x10000 ? std::iswalnum(static_cast<wint_t>(c)) != 0 : is_han(c);
        if (word || c == '_' || c == '%' || c == '.' || c == '-') out += c;
    }
    return out;
}

// What the rewrite puts in; changes one character apart are one (2月下旬 -> 1月初 is "1月初").
std::vector<Text> new_parts(View old, View text) {
    struct Part {
        std::size_t from = 0, to = 0;
    };
    std::vector<Part> parts;
    std::vector<Same> same = same_parts(old, text);
    same.push_back({old.size(), text.size(), 0});
    std::size_t from = 0;
    for (const Same& kept : same) {
        if (kept.b > from) {
            if (!parts.empty() && from - parts.back().to <= 1) parts.back().to = kept.b;
            else parts.push_back({from, kept.b});
        }
        from = kept.b + kept.size;
    }
    std::vector<Text> out;
    for (const Part& part : parts) {
        Text piece = without_marks(text.substr(part.from, part.to - part.from));
        if (!piece.empty()) out.push_back(std::move(piece));
    }
    return out;
}

// ---------------------------------------------------------------- one edit

bool passes(const MemoryEdit& edit, const std::vector<Text>& notes, View typed) {
    if (edit.kind == MemoryEdit::Kind::kDelete) {
        const double score = asked_to_forget(notes[edit.note], typed);
        return score > 0 && std::all_of(notes.begin(), notes.end(),
                                        [&](const Text& note) { return asked_to_forget(note, typed) <= score; });
    }
    const Text text = decoded(edit.text);
    const Text small = lowered(text);
    if (is_secret(small) || is_health(small) || is_one_off(small) || is_third_person(small)) return false;
    if (edit.kind == MemoryEdit::Kind::kAdd) return grounded(text, typed);
    const Text& old = notes[edit.note];
    const UnitSet have = unit_set(typed);
    if (!fits(old, text, have) || share(old, unit_set(text)) < 0.6 || share(old, have) < 0.3) return false;
    const Text all = without_marks(typed);
    const std::vector<Text> fresh = new_parts(old, text);
    return std::all_of(fresh.begin(), fresh.end(), [&](const Text& part) { return all.find(part) != Text::npos; });
}

// "加 text", "改2 text" or "删3"; anything else ("无") is no edit.
std::optional<MemoryEdit> read_line(std::string_view line, std::size_t shown) {
    constexpr std::string_view kAdd = "加 ", kChange = "改", kDelete = "删";
    const auto starts = [&](std::string_view mark) { return line.substr(0, mark.size()) == mark; };
    MemoryEdit edit;
    if (starts(kAdd)) {
        edit.text = line.substr(kAdd.size());
        return edit.text.empty() ? std::nullopt : std::make_optional(edit);
    }
    if (!starts(kChange) && !starts(kDelete)) return std::nullopt;
    edit.kind = starts(kChange) ? MemoryEdit::Kind::kChange : MemoryEdit::Kind::kDelete;
    std::size_t at = kChange.size(), number = 0;
    for (; at < line.size() && is_digit(static_cast<unsigned char>(line[at])) && number <= shown; ++at) {
        number = number * 10 + static_cast<std::size_t>(line[at] - '0');
    }
    if (number == 0 || number > shown) return std::nullopt;
    edit.note = number - 1;
    if (edit.kind == MemoryEdit::Kind::kDelete) return at == line.size() ? std::make_optional(edit) : std::nullopt;
    if (at + 1 >= line.size() || line[at] != ' ') return std::nullopt;
    edit.text = line.substr(at + 1);
    return edit;
}

std::string_view trimmed(std::string_view text) {
    constexpr std::string_view kSpaces = " \t\r\n";
    const std::size_t from = text.find_first_not_of(kSpaces);
    if (from == std::string_view::npos) return {};
    return text.substr(from, text.find_last_not_of(kSpaces) + 1 - from);
}

// The lowest ln probability of the tokens with a byte in [begin, end) of the answer.
double least_sure(const uni::Written& answer, std::size_t begin, std::size_t end) {
    double least = 0.0;
    std::size_t at = 0;
    for (const uni::Token& token : answer.tokens) {
        if (at < end && at + token.text.size() > begin) least = (std::min)(least, std::log(static_cast<double>(token.probability)));
        at += token.text.size();
    }
    return least;
}

}  // namespace

bool worth_asking(std::string_view typed) {
    const Text text = lowered(decoded(typed));
    return has_any(text, {U"我", U"咱", U"俺", U"记住", U"記住"}) ||
           has_word(text, {U"i", U"my", U"me", U"mine", U"we", U"our", U"us", U"remember that", U"remember my", U"remember this"}) ||
           asks_to_forget(text);
}

std::vector<std::size_t> notes_to_show(const std::vector<std::string>& notes, std::string_view typed, std::size_t most) {
    const UnitSet have = unit_set(decoded(typed));
    std::vector<double> shared;
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < notes.size(); ++i) {
        const UnitSet units = unit_set(decoded(notes[i]));
        const auto known = std::count_if(units.begin(), units.end(), [&](const Text& unit) { return have.count(unit) != 0; });
        shared.push_back(static_cast<double>(known) / static_cast<double>((std::max)(units.size(), std::size_t{1})));
        order.push_back(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return shared[a] > shared[b]; });
    if (order.size() > most) order.resize(most);
    std::sort(order.begin(), order.end());
    return order;
}

std::vector<MemoryEdit> accepted_edits(const uni::Written& answer, const std::vector<std::string>& shown,
                                       const std::vector<std::string>& all, std::string_view typed, const MemoryRules& rules) {
    std::size_t bytes = 0;
    for (const uni::Token& token : answer.tokens) bytes += token.text.size();
    if (bytes != answer.text.size()) return {};  // nothing is known about how sure it was

    const Text typed_text = decoded(typed);
    std::vector<Text> notes;
    for (const std::string& note : shown) notes.push_back(decoded(note));
    std::vector<Text> others;  // a new text must not be one of them again
    for (const std::string& note : all) others.push_back(decoded(note));

    std::vector<MemoryEdit> edits;
    const std::string_view text = answer.text;
    for (std::size_t from = 0; from < text.size();) {
        const std::size_t line_break = text.find('\n', from);
        const std::size_t end = (std::min)(line_break, text.size());
        const std::size_t begin = std::exchange(from, end + 1);
        // Cut off by the limit of tokens: the last line may say half of something.
        if (line_break == std::string_view::npos && !answer.ended) break;
        const std::optional<MemoryEdit> edit = read_line(trimmed(text.substr(begin, end - begin)), shown.size());
        if (!edit) continue;
        const double limit = edit->kind == MemoryEdit::Kind::kAdd      ? rules.sure_add
                             : edit->kind == MemoryEdit::Kind::kChange ? rules.sure_change
                                                                       : rules.sure_delete;
        if (least_sure(answer, begin, end) < limit || !passes(*edit, notes, typed_text)) continue;
        if (edit->kind != MemoryEdit::Kind::kDelete) {
            const Text fresh = decoded(edit->text);
            if (fresh.size() < 4 || fresh.size() > static_cast<std::size_t>(rules.note_chars)) continue;
            constexpr double kTwice = 0.8;
            Text fresh_sorted = fresh;
            std::sort(fresh_sorted.begin(), fresh_sorted.end());
            const bool twice = std::any_of(others.begin(), others.end(), [&](const Text& other) {
                const bool itself = edit->kind == MemoryEdit::Kind::kChange && other == notes[edit->note];
                Text sorted = other;
                std::sort(sorted.begin(), sorted.end());
                return !itself && can_be_like(fresh_sorted, sorted, kTwice) && likeness(fresh, other) >= kTwice;
            });
            if (twice) continue;
            others.push_back(fresh);
        }
        edits.push_back(*edit);
    }
    return edits;
}

double text_likeness(std::string_view a, std::string_view b) { return likeness(decoded(a), decoded(b)); }

}  // namespace cxxime
