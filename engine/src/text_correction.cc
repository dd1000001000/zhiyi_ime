// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The rules were measured in Python (re, difflib, unicodedata); test/engine/correction_cases.json holds its results, and
// this file gives the same ones. So the classes, the order of the token kinds and the way of comparing are Python's.
// Only here: the later rules for contrasts, rare characters, columns and texts with too little in them.
#include <cxxime/text_correction.h>

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <set>
#include <unordered_map>
#include <utility>

#include <cxxime/kept_signs.h>
#include <cxxime/script_convert.h>

#include "candidate_tiers.h"

namespace cxxime {
namespace {

struct CharRange {
    char32_t first, last;
};
#include "correction_chars.inc"

template <std::size_t N>
bool in(const CharRange (&table)[N], char32_t c) {
    const CharRange* after = std::upper_bound(std::begin(table), std::end(table), c,
                                              [](char32_t value, const CharRange& range) { return value < range.first; });
    return after != std::begin(table) && c <= std::prev(after)->last;
}

bool one_of(char32_t c, std::u32string_view set) { return set.find(c) != std::u32string_view::npos; }
bool is_digit(char32_t c) { return in(kDigits, c); }
bool is_symbol(char32_t c) { return in(kSymbols, c); }
bool is_word_char(char32_t c) { return c == U'_' || in(kWordChars, c); }        // \w
bool is_chinese(char32_t c) { return c >= 0x4E00 && c <= 0x9FFF; }
bool is_ascii_letter(char32_t c) { return (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z'); }
bool is_latin(char32_t c) { return is_ascii_letter(c) || (c >= 0xC0 && c <= 0x24F); }
bool is_space(char32_t c) {                                                      // \s
    return (c >= 9 && c <= 13) || (c >= 0x1C && c <= 0x20) || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}
bool is_line_break(char32_t c) {
    return (c >= 10 && c <= 13) || c == 0x85 || c == 0x2028 || c == 0x2029 || c == 0xFFFC;
}

// ---- code points and UTF-16 ----

std::u32string code_points(std::wstring_view text) {
    std::u32string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool pair = IS_HIGH_SURROGATE(text[i]) && i + 1 < text.size() && IS_LOW_SURROGATE(text[i + 1]);
        out += pair ? 0x10000 + ((char32_t{text[i]} - 0xD800) << 10) + (char32_t{text[i + 1]} - 0xDC00) : char32_t{text[i]};
        i += pair;
    }
    return out;
}

std::size_t units(std::u32string_view text) {
    return text.size() + static_cast<std::size_t>(std::count_if(text.begin(), text.end(), [](char32_t c) { return c > 0xFFFF; }));
}

std::wstring wide(std::u32string_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (const char32_t c : text) {
        if (c > 0xFFFF) {
            out += static_cast<wchar_t>(0xD800 + ((c - 0x10000) >> 10));
            out += static_cast<wchar_t>(0xDC00 + ((c - 0x10000) & 0x3FF));
        } else {
            out += static_cast<wchar_t>(c);
        }
    }
    return out;
}

std::string utf8(std::u32string_view text) {
    const std::wstring from = wide(text);
    if (from.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, from.data(), static_cast<int>(from.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, from.data(), static_cast<int>(from.size()), out.data(), length, nullptr, nullptr);
    return out;
}

std::u32string lower(std::u32string_view text) {
    std::wstring out = wide(text);
    if (!out.empty()) {
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, out.data(), static_cast<int>(out.size()), out.data(),
                      static_cast<int>(out.size()), nullptr, nullptr, 0);
    }
    return code_points(out);
}

// Without spaces and full or half width: what is left of a change when only those differ is nothing.
std::u32string plain(std::u32string_view text) {
    std::wstring from = wide(text), to;
    if (!from.empty()) {
        const int room = NormalizeString(NormalizationKC, from.data(), static_cast<int>(from.size()), nullptr, 0);
        to.resize(room > 0 ? static_cast<std::size_t>(room) : 0);
        const int length = NormalizeString(NormalizationKC, from.data(), static_cast<int>(from.size()), to.data(), room);
        if (length > 0) {
            to.resize(static_cast<std::size_t>(length));
        } else {
            to = from;  // not valid UTF-16
        }
    }
    std::u32string out = code_points(to);
    out.erase(std::remove_if(out.begin(), out.end(), is_space), out.end());
    return out;
}

// ---- words and phrases ----

// Whether `word` (lowercase) stands at `at`, with no \w character on either side of it.
bool word_at(std::u32string_view text, std::size_t at, std::u32string_view word) {
    return text.substr(at, word.size()) == word && (at == 0 || !is_word_char(text[at - 1])) &&
           (at + word.size() == text.size() || !is_word_char(text[at + word.size()]));
}

// The speaker takes something back: 整理 may then drop a number or a name.
bool has_correction_phrase(std::u32string_view text) {
    static constexpr std::u32string_view kChinese[] = {
        U"不对", U"不對", U"说错", U"說錯", U"讲错", U"講錯", U"打错", U"打錯", U"写错", U"寫錯", U"看错", U"看錯", U"记错",
        U"記錯", U"搞错", U"搞錯", U"口误", U"口誤", U"反了", U"更正", U"纠正", U"糾正", U"改成", U"算了", U"不是", U"等等",
        U"等一下", U"等下", U"应该是", U"應該是", U"哦不", U"啊不", U"还是", U"還是", U"哦是", U"我是说", U"我是說", U"呸", U"不不", U"改口"};
    static constexpr std::u32string_view kEnglish[] = {U"no", U"wait", U"sorry", U"actually", U"i mean", U"scratch that",
                                                       U"rather", U"correction", U"oops", U"mistake", U"make that"};
    for (const std::u32string_view phrase : kChinese) {
        if (text.find(phrase) != std::u32string_view::npos) return true;
    }
    const std::u32string low = lower(text);
    for (const std::u32string_view phrase : kEnglish) {
        for (std::size_t at = low.find(phrase); at != std::u32string::npos; at = low.find(phrase, at + 1)) {
            if (word_at(low, at, phrase)) return true;
        }
    }
    return false;
}

// `text` with every English filler replaced by a space.
std::u32string without_fillers(std::u32string_view text) {
    static constexpr std::u32string_view kFillers[] = {U"um", U"uh", U"er", U"ah", U"oh", U"like", U"you know", U"i mean",
                                                       U"so", U"well", U"basically", U"okay", U"anyway"};
    const std::u32string low = lower(text);
    if (low.size() != text.size()) return std::u32string(text);
    std::u32string out;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t length = 0;
        for (const std::u32string_view filler : kFillers) {
            std::u32string word(filler);
            if (filler == U"um" || filler == U"uh" || filler == U"er") {  // ummm
                while (at + word.size() < low.size() && low[at + word.size()] == word.back()) word += word.back();
            }
            if (word_at(low, at, word)) {
                length = word.size();
                break;
            }
        }
        out += length ? U' ' : text[at];
        at += length ? length : 1;
    }
    return out;
}

// `text` is some words said again and again: the length of those words, else 0.
std::size_t repeated_length(std::u32string_view text) {
    for (std::size_t length = 1; 2 * length <= text.size(); ++length) {
        if (text.size() % length == 0 && text.substr(length) == text.substr(0, text.size() - length)) return length;
    }
    return 0;
}

// What `end - start` characters at `start` say stands beside them too, as in 我|我想, 那个那个|那个人 and 他|他说|说.
bool said_twice(std::u32string_view text, std::size_t start, std::size_t end) {
    const std::u32string_view cut = text.substr(start, end - start);
    if (cut.empty()) return false;
    const std::size_t repeated = repeated_length(cut), length = repeated ? repeated : cut.size();
    std::size_t before = 0, after = 0;
    while (before < length && before < start && text[start - 1 - before] == text[start - 1 - before + length]) ++before;
    while (after < length && end + after < text.size() && text[end + after] == text[end + after - length]) ++after;
    return before + after >= length;
}

bool has_chinese_filler(std::u32string_view text) {
    static constexpr std::u32string_view kFillers[] = {
        U"呃", U"嗯", U"额", U"啊", U"唉", U"诶", U"誒", U"欸", U"哎", U"嗐", U"哦", U"噢", U"那个", U"那個", U"这个", U"這個", U"就是", U"怎么说",
        U"怎麼說", U"然后", U"然後", U"反正", U"对吧", U"對吧", U"其实", U"其實", U"你知道", U"的话", U"的話", U"那什么", U"那什麼", U"呢", U"嘛",
        U"吧", U"呀"};
    return std::any_of(std::begin(kFillers), std::end(kFillers), [&](std::u32string_view filler) { return text.find(filler) != text.npos; });
}

std::ptrdiff_t negatives(std::u32string_view text) {
    return std::count_if(text.begin(), text.end(), [](char32_t c) { return one_of(c, U"不没沒未无無"); });
}

// 不是 at `at` denies what comes next (不是蓝的), and is no slip of the tongue (啊不是; 不是，; 不是不是; 不是是).
bool denies_next(std::u32string_view text, std::size_t at) {
    constexpr std::u32string_view kNot = U"不是";
    const std::size_t next = at + kNot.size();
    if (text.substr(at, kNot.size()) != kNot || next >= text.size() || is_space(text[next]) || one_of(text[next], U"，,。.！!？?…、；;：:是")) return false;
    if (text.substr(next, kNot.size()) == kNot || (at >= kNot.size() && text.substr(at - kNot.size(), kNot.size()) == kNot)) return false;
    return at == 0 || !one_of(text[at - 1], U"不啊阿哦喔噢哎唉呃额嗯诶欸呀");
}

// ---- tokens: link | number | word | operator of code | spaces | one character ----

enum class Kind { kPlain, kLink, kNumber, kWord, kSymbol };  // all but kPlain may neither appear nor vanish
struct Token {
    std::u32string text;
    Kind kind = Kind::kPlain;
    // The model cannot write it (kept_signs.h).
    bool sign() const { return kind != Kind::kLink && (text.size() == 2 ? is_code_operator(text[0], text[1]) : is_kept_sign(text[0])); }
};

template <typename Test>
std::size_t run(std::u32string_view text, std::size_t at, Test test) {
    std::size_t end = at;
    while (end < text.size() && test(text[end])) ++end;
    return end - at;
}

// Chinese characters after a link are taken for a part of it, as \w does.
std::size_t link_at(std::u32string_view text, std::size_t at) {
    for (const std::u32string_view start : {std::u32string_view(U"http://"), std::u32string_view(U"https://"), std::u32string_view(U"www.")}) {
        if (text.substr(at, start.size()) != start) continue;
        const std::size_t rest = run(text, at + start.size(), [](char32_t c) { return is_word_char(c) || one_of(c, U"./:@%#&=+?~-"); });
        if (rest) return start.size() + rest;
    }
    // name@host.domain
    std::size_t end = at + run(text, at, [](char32_t c) { return is_word_char(c) || one_of(c, U".+-"); });
    if (end == at || end >= text.size() || text[end] != U'@') return 0;
    ++end;
    const std::size_t host = run(text, end, [](char32_t c) { return is_word_char(c) || c == U'-'; });
    end += host;
    if (!host || end >= text.size() || text[end] != U'.') return 0;
    ++end;
    const std::size_t domain = run(text, end, [](char32_t c) { return is_word_char(c) || c == U'.'; });
    return domain ? end + domain - at : 0;
}

std::size_t number_at(std::u32string_view text, std::size_t at) {
    std::size_t end = at + run(text, at, is_digit);
    if (end == at) return 0;
    while (end + 1 < text.size() && one_of(text[end], U".,:/-") && is_digit(text[end + 1])) end += 1 + run(text, end + 1, is_digit);
    return end + (end < text.size() && text[end] == U'%') - at;
}

std::size_t word_length(std::u32string_view text, std::size_t at) {
    if (at >= text.size() || !is_latin(text[at])) return 0;
    std::size_t end = at + run(text, at, [](char32_t c) { return is_latin(c) || (c >= U'0' && c <= U'9') || c == U'_'; });
    while (end + 1 < text.size() && one_of(text[end], U"'’") && is_ascii_letter(text[end + 1])) {  // don't
        end += 1 + run(text, end + 1, is_ascii_letter);
    }
    return end - at;
}

std::vector<Token> tokens(std::u32string_view text) {
    std::vector<Token> out;
    for (std::size_t at = 0; at < text.size();) {
        Token token;
        std::size_t length = 0;
        if ((length = link_at(text, at)) != 0) {
            token.kind = Kind::kLink;
        } else if ((length = number_at(text, at)) != 0) {
            token.kind = Kind::kNumber;
        } else if ((length = word_length(text, at)) != 0) {
            token.kind = Kind::kWord;
        } else if (at + 1 < text.size() && is_code_operator(text[at], text[at + 1])) {
            length = 2;
            token.kind = Kind::kSymbol;
        } else {
            length = (std::max)(run(text, at, is_space), std::size_t{1});
            if (length == 1 && (is_symbol(text[at]) || is_kept_sign(text[at]))) token.kind = Kind::kSymbol;
        }
        token.text = text.substr(at, length);
        at += length;
        out.push_back(std::move(token));
    }
    return out;
}

std::u32string join(const std::vector<Token>& tokens, std::size_t first, std::size_t last) {
    std::u32string out;
    for (std::size_t i = first; i < last; ++i) out += tokens[i].text;
    return out;
}

// ---- the differences: Python's difflib.SequenceMatcher without its junk rules. Another way of comparing finds other
// places, and the checks were measured on these. ----

struct Edit {
    std::size_t a, a_end, b, b_end;  // tokens a..a_end of the text became tokens b..b_end of the answer
};

class Matcher {
public:
    Matcher(const std::vector<Token>& a, const std::vector<Token>& b) : a_(a), size_(b.size()) {
        for (std::size_t j = 0; j < b.size(); ++j) places_[b[j].text].push_back(j);
    }
    std::vector<Edit> edits() {
        match(0, a_.size(), 0, size_);
        differ(a_.size(), size_);
        return std::move(edits_);
    }

private:
    // The longest common run inside the two stretches, then the same on its left and on its right.
    void match(std::size_t a, std::size_t a_end, std::size_t b, std::size_t b_end) {
        std::size_t best_a = a, best_b = b, best = 0;
        std::unordered_map<std::size_t, std::size_t> before;  // the run that ends at this place of b and the last one of a
        for (std::size_t i = a; i < a_end; ++i) {
            std::unordered_map<std::size_t, std::size_t> now;
            const auto found = places_.find(a_[i].text);
            if (found != places_.end()) {
                for (const std::size_t j : found->second) {
                    if (j < b || j >= b_end) continue;
                    const auto last = j > 0 ? before.find(j - 1) : before.end();
                    const std::size_t length = now[j] = (last == before.end() ? 0 : last->second) + 1;
                    if (length > best) {
                        best = length;
                        best_a = i + 1 - length;
                        best_b = j + 1 - length;
                    }
                }
            }
            before = std::move(now);
        }
        if (best == 0) return;
        match(a, best_a, b, best_b);
        differ(best_a, best_b);
        done_a_ = best_a + best;
        done_b_ = best_b + best;
        match(best_a + best, a_end, best_b + best, b_end);
    }
    void differ(std::size_t a, std::size_t b) {
        if (a > done_a_ || b > done_b_) edits_.push_back({done_a_, a, done_b_, b});
    }

    const std::vector<Token>& a_;
    const std::size_t size_;
    std::unordered_map<std::u32string, std::vector<std::size_t>> places_;
    std::size_t done_a_ = 0, done_b_ = 0;  // everything before is compared
    std::vector<Edit> edits_;
};

std::size_t letters_apart(std::u32string_view a, std::u32string_view b) {
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j < row.size(); ++j) row[j] = j;
    for (std::size_t i = 0; i < a.size(); ++i) {
        std::size_t diagonal = row[0];
        row[0] = i + 1;
        for (std::size_t j = 0; j < b.size(); ++j) {
            const std::size_t changed = diagonal + (a[i] != b[j]);
            diagonal = row[j + 1];
            row[j + 1] = (std::min)({row[j + 1] + 1, row[j] + 1, changed});
        }
    }
    return row.back();
}

// Between a text and its converted form, whose characters are as many and as long.
std::size_t different_bytes(std::string_view a, std::string_view b) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < (std::min)(a.size(), b.size()); ++i) count += a[i] != b[i];
    return count;
}

bool has_chinese(std::u32string_view text) { return std::any_of(text.begin(), text.end(), is_chinese); }

// The tokens that may neither appear nor vanish.
std::vector<Token> kept_tokens(const std::vector<Token>& from, std::size_t first, std::size_t last) {
    std::vector<Token> out;
    std::copy_if(from.begin() + first, from.begin() + last, std::back_inserter(out), [](const Token& token) { return token.kind != Kind::kPlain; });
    return out;
}

std::vector<std::u32string> without_blanks(const std::vector<Token>& from, std::size_t first, std::size_t last) {
    std::vector<std::u32string> out;
    for (std::size_t i = first; i < last; ++i) {
        if (!is_space(from[i].text.front())) out.push_back(from[i].text);
    }
    return out;
}

// The tabs and the runs of blanks, which set columns apart.
std::vector<std::u32string> columns(const std::vector<Token>& from, std::size_t first, std::size_t last) {
    std::vector<std::u32string> out;
    for (std::size_t i = first; i < last; ++i) {
        const std::u32string& text = from[i].text;
        if (is_space(text.front()) && (text.size() > 1 || text == U"\t")) out.push_back(text);
    }
    return out;
}

class Checker {
public:
    Checker(const std::u32string& piece, const std::u32string& answer, bool tidy, const CorrectionRules& rules)
        : tidy_(tidy), rules_(rules), piece_(piece), written_(answer), a_(tokens(piece)), b_(tokens(answer)), takes_back_(has_correction_phrase(piece)) {
        for (const Token& token : a_) in_piece_.insert(lower(token.text));
        for (const Token& token : b_) in_answer_.insert(lower(token.text));
        const std::vector<Token> behind = tokens(code_points(rules.follows));
        follows_ = without_blanks(behind, 0, behind.size());
    }

    std::vector<Edit> allowed() {
        std::vector<Edit> kept;
        for (const Edit& edit : Matcher(a_, b_).edits()) {
            if (allows(edit)) kept.push_back(edit);
        }
        if (!tidy_ && rules_.max_changed_ratio > 0) {
            std::size_t changed = 0;
            for (const Edit& edit : kept) changed += (std::max)(edit.a_end - edit.a, edit.b_end - edit.b);
            if (static_cast<double>(changed) > rules_.max_changed_ratio * static_cast<double>((std::max)(a_.size(), std::size_t{10}))) kept.clear();
        }
        return kept;
    }
    const std::vector<Token>& piece() const { return a_; }
    const std::vector<Token>& answer() const { return b_; }

private:
    bool spelling(const std::vector<Token>& old_ones, const std::vector<Token>& new_ones) const {
        if (old_ones.empty() || old_ones.size() != new_ones.size() || !rules_.known_english) return false;
        for (std::size_t i = 0; i < old_ones.size(); ++i) {
            if (old_ones[i].kind != Kind::kWord || new_ones[i].kind != Kind::kWord) return false;
            if (std::any_of(old_ones[i].text.begin(), old_ones[i].text.end(), is_kept_sign)) return false;  // naïve, café
            const std::u32string word = lower(new_ones[i].text);
            if (!rules_.known_english(utf8(word)) || letters_apart(lower(old_ones[i].text), word) > 2) return false;
        }
        return true;
    }

    // 整理 cut something out of `text` that is neither a filler nor said again elsewhere.
    bool loses_something(const std::u32string& text) const {
        const std::vector<Token> left = tokens(without_fillers(text));
        return std::any_of(left.begin(), left.end(),
                           [this](const Token& token) { return token.kind != Kind::kPlain && !in_answer_.count(lower(token.text)); });
    }

    // 整理 cut out one side of "A，不是 B", which the speaker meant, or the 不是 itself. In English loses_something sees it.
    bool loses_contrast(const Edit& edit, const std::u32string& old_text) const {
        const std::size_t start = join(a_, 0, edit.a).size(), end = start + old_text.size();
        for (std::size_t at = start; at + 2 <= end; ++at) {
            if (denies_next(piece_, at) && written_.find(piece_.substr(at, 3)) == std::u32string::npos) return true;
        }
        return false;
    }

    // 改错 took out or put in a negative word. One written for another character (周未, 下无) is a typo it may correct.
    bool changes_negation(const Edit& edit, const std::u32string& old_text, const std::u32string& new_text) const {
        if (old_text.size() == new_text.size() || negatives(old_text) == negatives(new_text) || negatives(piece_) == negatives(written_)) return false;
        const std::size_t start = join(a_, 0, edit.a).size();
        return !said_twice(piece_, start, start + old_text.size());  // 不不
    }

    // The model hardly knows the rare characters and writes others for them.
    static bool loses_rare_character(const std::u32string& old_text, const std::u32string& new_text) {
        return std::any_of(old_text.begin(), old_text.end(), [&](char32_t c) {
            const std::string character = utf8(std::u32string_view(&c, 1));
            return is_chinese(c) && !one_of(c, new_text) && !is_common_character(character) && !is_common_character(character, true);
        });
    }

    // The answer goes on with the text behind the piece, which then would stand there twice. The model may have corrected
    // it on the way: one token in three may differ.
    bool repeats_what_follows(const Edit& edit) const {
        const std::vector<std::u32string> old_ones = without_blanks(a_, edit.a, edit.a_end), new_ones = without_blanks(b_, edit.b, edit.b_end);
        if (edit.a_end != a_.size() || new_ones.size() <= old_ones.size() || follows_.empty()) return false;
        for (std::size_t at = 0; at < new_ones.size(); ++at) {
            const std::size_t both = (std::min)(new_ones.size() - at, follows_.size());
            std::size_t different = 0;
            for (std::size_t i = 0; i < both; ++i) different += new_ones[at + i] != follows_[i];
            if (different * 3 <= both) return true;
        }
        return false;
    }

    // Nothing but signs would go: that is no filler, and nothing the speaker took back.
    bool only_signs(const Edit& edit) const {
        bool sign = false;
        for (std::size_t i = edit.a; i < edit.a_end; ++i) {
            if (!a_[i].sign() && !is_space(a_[i].text.front())) return false;
            sign = sign || a_[i].sign();
        }
        return sign;
    }

    bool allows(const Edit& edit) const {
        if (repeats_what_follows(edit) || only_signs(edit)) return false;
        const std::u32string old_text = join(a_, edit.a, edit.a_end), new_text = join(b_, edit.b, edit.b_end);
        if (std::any_of(new_text.begin(), new_text.end(), is_line_break)) return false;  // a piece is within one line
        if (columns(a_, edit.a, edit.a_end) != columns(b_, edit.b, edit.b_end)) return false;
        if (tidy_ ? loses_contrast(edit, old_text)
                  : loses_rare_character(old_text, new_text) || changes_negation(edit, old_text, new_text)) return false;
        const std::vector<Token> old_ones = kept_tokens(a_, edit.a, edit.a_end), new_ones = kept_tokens(b_, edit.b, edit.b_end);
        if (spelling(old_ones, new_ones)) return true;
        const bool becomes_chinese = has_chinese(new_text) && !has_chinese(old_text);
        for (const Token& token : new_ones) {
            if (!in_piece_.count(lower(token.text))) return false;
        }
        if (tidy_) {
            if ((!takes_back_ || becomes_chinese) && loses_something(old_text)) return false;
        } else if (!std::equal(old_ones.begin(), old_ones.end(), new_ones.begin(), new_ones.end(),
                               [](const Token& x, const Token& y) { return x.text == y.text; })) {
            return false;
        }
        if (!old_ones.empty() && new_ones.empty() && becomes_chinese) return false;
        if (plain(old_text) == plain(new_text)) return false;
        const std::size_t longest = (std::max)(old_text.size(), new_text.size());
        return tidy_ || !old_ones.empty() || longest <= static_cast<std::size_t>((std::max)(rules_.max_change_chars, 0));
    }

    const bool tidy_;
    const CorrectionRules& rules_;
    const std::u32string piece_, written_;
    const std::vector<Token> a_, b_;
    const bool takes_back_;
    std::set<std::u32string> in_piece_, in_answer_;
    std::vector<std::u32string> follows_;  // the tokens behind the piece
};

// The change touches a word the user added. 整理 may cut it out where it is said twice (`result` still has it).
bool touches_user_word(const std::u32string& piece, std::size_t start, std::size_t end, bool tidy, const std::u32string& result,
                       const CorrectionRules& rules) {
    constexpr std::size_t kLongest = 32;  // a phrase of an English word list
    const auto inside_english_word = [&](std::size_t at) {
        return at > 0 && at < piece.size() && is_latin(piece[at - 1]) && is_latin(piece[at]);
    };
    for (std::size_t from = start > kLongest ? start - kLongest : 0; from < (std::max)(end, start); ++from) {
        for (std::size_t length = 2; length <= kLongest && from + length <= piece.size(); ++length) {
            const std::size_t to = from + length;
            const bool overlaps = start == end ? to > start : to > start && from < end;  // an insertion falls inside it
            if (!overlaps || inside_english_word(from) || inside_english_word(to)) continue;
            const std::u32string word = piece.substr(from, length);
            if (rules.user_word(utf8(word)) && !(tidy && result.find(word) != std::u32string::npos)) return true;
        }
    }
    return false;
}

// ---- sentences ----

bool closes_quote(char32_t c) { return one_of(c, U"”’」』）)\"'"); }

// The end of the sentence mark (with the closing quotes after it) that starts at `at`, or 0.
std::size_t sentence_end(std::u32string_view text, std::size_t at) {
    if (one_of(text[at], U"。！？…；")) {
        const std::size_t end = at + run(text, at, [](char32_t c) { return one_of(c, U"。！？…；"); });
        return end + run(text, end, closes_quote);
    }
    return one_of(text[at], U".!?;") && at + 1 < text.size() && is_space(text[at + 1]) ? at + 1 : 0;
}

std::size_t comma_end(std::u32string_view text, std::size_t at) {
    if (one_of(text[at], U"，、：")) return at + 1;
    return one_of(text[at], U",:") && at + 1 < text.size() && is_space(text[at + 1]) ? at + 1 : 0;
}

// The last end found by `end_at` that is not before `least`; 0: none.
template <typename EndAt>
std::size_t last_end(std::u32string_view text, std::size_t least, EndAt end_at) {
    std::size_t last = 0;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = end_at(text, at);
        if (end >= least) last = (std::max)(last, end);
        at = end ? end : at + 1;
    }
    return last;
}

// Each line break as one '\n', without embedded objects.
std::u32string with_plain_breaks(std::wstring_view text) {
    const std::u32string all = code_points(text);
    std::u32string out;
    for (std::size_t at = 0; at < all.size(); ++at) {
        const char32_t c = all[at];
        if (c == 0xFFFC || (c == U'\r' && at + 1 < all.size() && all[at + 1] == U'\n')) continue;
        out += is_line_break(c) ? U'\n' : c;
    }
    return out;
}

// Where to cut `text`, which begins with more than `most` characters.
std::size_t cut_place(std::u32string_view text, std::size_t most) {
    const std::u32string_view window = text.substr(0, most);
    const std::size_t least = (std::max)(most / 4, std::size_t{1});
    if (const std::size_t end = last_end(window, least, sentence_end)) return end;
    if (const std::size_t end = last_end(window, least, comma_end)) return end;
    for (std::size_t at = most; at >= least; --at) {
        const char32_t before = window[at - 1];
        if (is_chinese(before) || !(is_word_char(before) || one_of(before, U"./:@%#&=+-"))) return at;
        if (at < most && is_chinese(window[at])) return at;
    }
    return most;
}

// Fewer than two letters or Chinese characters, or one word again and again (加油加油加油): the model makes something up.
// A whole sentence said twice may still have a slip in it.
bool too_little_to_judge(std::u32string_view text) {
    constexpr std::size_t kLongestWord = 5;
    std::u32string said;
    std::copy_if(text.begin(), text.end(), std::back_inserter(said), [](char32_t c) { return in(kWordChars, c); });
    if (std::count_if(said.begin(), said.end(), [](char32_t c) { return !is_digit(c); }) < 2) return true;
    const std::size_t repeated = repeated_length(said);
    return repeated > 0 && repeated <= kLongestWord;
}

// The next blank at or after `at` that sets columns apart, a tab or a run of blanks, with text on both sides. text.size(): none.
std::size_t gap_after(std::u32string_view text, std::size_t at) {
    for (at += run(text, at, is_space); at < text.size();) {
        const std::size_t blanks = run(text, at, is_space);
        if (at + blanks < text.size() && (blanks > 1 || text[at] == U'\t')) return at;
        at += (std::max)(blanks, std::size_t{1});
    }
    return text.size();
}

// One run of blanks can be anything; a tab or two of them are a table, whose cells the model joins.
bool has_columns(std::u32string_view line) {
    const std::size_t first = gap_after(line, 0);
    return line.substr(first).find(U'\t') != std::u32string_view::npos || gap_after(line, first) < line.size();
}

}  // namespace

std::vector<CorrectionPiece> correction_pieces(std::wstring_view text, int most) {
    const std::u32string all = code_points(text);
    const std::size_t longest = static_cast<std::size_t>((std::max)(most, 4));
    std::vector<CorrectionPiece> pieces;
    std::size_t offset = 0;  // in units
    bool line_begins = true, cells = false;
    for (std::size_t at = 0; at < all.size();) {
        if (is_line_break(all[at])) {
            line_begins = true;
            ++at;
            ++offset;
            continue;
        }
        std::u32string_view line = std::u32string_view(all).substr(at, run(all, at, [](char32_t c) { return !is_line_break(c); }));
        if (std::exchange(line_begins, false)) cells = has_columns(line);
        if (cells) line = line.substr(0, gap_after(line, 0));
        // A line without Chinese holds far less in as many letters, and is judged badly in halves: twice as much.
        const std::size_t limit = has_chinese(line) ? longest : 2 * longest;
        const std::u32string_view piece = line.substr(0, line.size() > limit ? cut_place(line, limit) : line.size());
        if (!too_little_to_judge(piece)) {
            const std::size_t first = run(piece, 0, is_space);
            std::size_t last = piece.size();
            while (is_space(piece[last - 1])) --last;
            pieces.push_back({offset + units(piece.substr(0, first)), units(piece.substr(first, last - first))});
        }
        at += piece.size();
        offset += units(piece);
    }
    return pieces;
}

bool ends_sentence(std::wstring_view text, std::wstring_view follows) {
    const auto next = std::find_if(follows.begin(), follows.end(), [](wchar_t c) { return is_line_break(c) || !is_space(c); });
    if (next != follows.end() && is_line_break(*next) && *next != 0xFFFC) return true;
    const std::u32string all = code_points(text);
    std::size_t end = all.size();
    while (end > 0 && is_space(all[end - 1])) --end;
    while (end > 0 && closes_quote(all[end - 1])) --end;
    if (end == 0) return false;
    if (one_of(all[end - 1], U"。！？…；")) return true;
    return one_of(all[end - 1], U".!?;") && (end < all.size() || follows.empty() || is_space(follows.front()));
}

std::wstring text_that_precedes(std::wstring_view text, int most) {
    const std::size_t longest = static_cast<std::size_t>((std::max)(most, 0));
    std::u32string all = with_plain_breaks(text);
    while (!all.empty() && all.back() != U'\n' && is_space(all.back())) all.pop_back();
    if (std::all_of(all.begin(), all.end(), is_space) || longest == 0) return {};
    if (all.size() <= longest) return wide(all);
    const std::size_t from = all.size() - longest;
    for (std::size_t at = 0; at < all.size();) {
        const std::size_t end = all[at] == U'\n' ? at + 1 : sentence_end(all, at);
        if (end) {
            const std::size_t start = end + run(all, end, is_space);
            if (start >= from && start < all.size()) return wide(all.substr(start));
        }
        at = end ? end : at + 1;
    }
    return wide(all.substr(from));
}

std::wstring text_that_follows(std::wstring_view text, int most) {
    const std::u32string all = with_plain_breaks(text);
    const std::size_t from = run(all, 0, [](char32_t c) { return c != U'\n' && is_space(c); });
    const std::u32string out = all.substr(from, static_cast<std::size_t>((std::max)(most, 0)));
    return std::all_of(out.begin(), out.end(), is_space) ? std::wstring() : wide(out);
}

std::size_t last_sentence(std::wstring_view text) {
    const std::u32string all = code_points(text);
    std::size_t line = all.size();
    while (line > 0 && !is_line_break(all[line - 1])) --line;
    // The sentence's own end mark is not where it begins.
    std::size_t end = all.size();
    while (end > line && is_space(all[end - 1])) --end;
    if (end == line) return text.size();
    while (end > line && closes_quote(all[end - 1])) --end;
    while (end > line && one_of(all[end - 1], U"。！？…；.!?;")) --end;
    std::size_t start = line;
    for (std::size_t at = line; at < end;) {
        const std::size_t mark = sentence_end(all, at);
        if (mark && mark < end) start = mark;
        at = mark ? mark : at + 1;
    }
    while (start < end && is_space(all[start])) ++start;
    return units(std::u32string_view(all).substr(0, start));
}

// The model may take a rare or misspelt English word for a Chinese one: no Chinese goes into a text without any.
static bool writes_chinese(std::u32string_view text) {
    return has_chinese(text) || std::any_of(text.begin(), text.end(), [](char32_t c) {
        return (c >= 0x3000 && c <= 0x303F) || (c >= 0xFF00 && c <= 0xFFEF);  // its marks and full-width forms
    });
}

std::vector<CorrectionChange> checked_changes(std::wstring_view piece, std::wstring_view answer, bool tidy,
                                              const CorrectionRules& rules) {
    const std::u32string text = code_points(piece), written = code_points(answer);
    if (std::all_of(written.begin(), written.end(), is_space)) return {};
    Checker checker(text, written, tidy, rules);
    const bool chinese = has_chinese(text);

    struct Place {
        std::size_t start, end;  // characters
        std::wstring text;
    };
    std::vector<Place> places;
    std::u32string result;
    std::size_t token = 0, at = 0;
    for (const Edit& edit : checker.allowed()) {
        for (; token < edit.a; ++token) at += checker.piece()[token].text.size();
        const std::size_t start = at;
        for (; token < edit.a_end; ++token) at += checker.piece()[token].text.size();
        const std::u32string put = join(checker.answer(), edit.b, edit.b_end);
        if (!chinese && writes_chinese(put)) continue;
        result += text.substr(places.empty() ? 0 : places.back().end, start - (places.empty() ? 0 : places.back().end));
        result += put;
        places.push_back({start, at, wide(put)});
    }
    result += text.substr(places.empty() ? 0 : places.back().end);

    std::vector<CorrectionChange> changes;
    for (Place& place : places) {
        if (rules.user_word && touches_user_word(text, place.start, place.end, tidy, result, rules)) continue;
        const std::u32string_view all = text;
        changes.push_back({units(all.substr(0, place.start)), units(all.substr(place.start, place.end - place.start)), std::move(place.text)});
    }
    return changes;
}

std::vector<CorrectionChange> all_changes(std::wstring_view piece, std::wstring_view answer) {
    const std::vector<Token> old_ones = tokens(code_points(piece)), new_ones = tokens(code_points(answer));
    std::vector<CorrectionChange> changes;
    std::size_t token = 0, at = 0;
    for (const Edit& edit : Matcher(old_ones, new_ones).edits()) {
        for (; token < edit.a; ++token) at += units(old_ones[token].text);
        const std::size_t start = at;
        for (; token < edit.a_end; ++token) at += units(old_ones[token].text);
        changes.push_back({start, at - start, wide(join(new_ones, edit.b, edit.b_end))});
    }
    return changes;
}

bool tidy_wins(std::wstring_view piece, const std::vector<CorrectionChange>& changes, const CorrectionRules& rules) {
    const std::u32string text = lower(code_points(piece));
    const std::size_t after = code_points(apply_changes(piece, changes)).size();
    if (text.size() < after + static_cast<std::size_t>((std::max)(rules.tidy_shorter, 1))) return false;
    // Something was there to tidy: a filler, words said twice, or what the speaker takes back.
    return std::any_of(changes.begin(), changes.end(), [&](const CorrectionChange& change) {
        const std::u32string cut = code_points(piece.substr(change.start, change.length));
        const std::size_t start = code_points(piece.substr(0, change.start)).size();
        return cut.size() > code_points(change.text).size() && (has_correction_phrase(cut) || has_chinese_filler(cut) ||
               without_fillers(cut) != cut || said_twice(text, start, start + cut.size()));
    });
}

std::wstring apply_changes(std::wstring_view text, const std::vector<CorrectionChange>& changes) {
    std::wstring out;
    std::size_t at = 0;
    for (const CorrectionChange& change : changes) {
        out.append(text.substr(at, change.start - at)).append(change.text);
        at = change.start + change.length;
    }
    return out.append(text.substr(at));
}

bool reads_english(std::wstring_view text) {
    const std::u32string all = code_points(text);
    return std::any_of(all.begin(), all.end(), is_latin) &&
           std::all_of(all.begin(), all.end(), [](char32_t c) { return is_latin(c) || is_digit(c) || !in(kWordChars, c); });
}

bool reads_traditional(std::string_view text, bool session) {
    const std::shared_ptr<const ScriptConverter> converter = ScriptConverter::shared();
    if (!converter) return session;
    // Taiwan's forms: the standard ones have characters nobody types (喫 for 吃).
    const std::size_t simplified = different_bytes(text, converter->traditional_text(text, Variant::kTaiwan));
    const std::size_t traditional = different_bytes(text, converter->convert(text, ConvertDirection::kToSimplified));
    return simplified == traditional ? session : traditional > simplified;
}

}  // namespace cxxime
