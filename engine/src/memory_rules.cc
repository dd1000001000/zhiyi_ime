// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/memory_rules.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <set>
#include <utility>

#include <cxxime/word_gap.h>

namespace cxxime {
namespace {

using Text = std::u32string;
using View = std::u32string_view;
using Units = std::set<Text>;
using Words = std::initializer_list<View>;

bool is_digit(char32_t c) { return c >= '0' && c <= '9'; }
bool is_latin(char32_t c) { return is_digit(c) || (c >= 'a' && c <= 'z'); }
bool is_chinese(char32_t c) { return c >= 0x4E00 && c <= 0x9FFF; }

Text lowered(std::string_view text) {
    Text out;
    for (std::size_t i = 0; i < text.size();) {
        const char32_t c = utf8_code_point_at(text, &i);
        out += c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
    }
    return out;
}

// To look for words in it: small letters, ' for ’, and Simplified for the Traditional characters of the lists below.
Text readable(std::string_view text) {
    constexpr View kFrom = U"’刪別記動著舊還無條這個確診術懷憂鬱臟壓療醫藥癲癇銀碼驗證號機", kTo = U"'删别记动着旧还无条这个确诊术怀忧郁脏压疗医药癫痫银码验证号机";
    static_assert(kFrom.size() == kTo.size());
    Text out = lowered(text);
    for (char32_t& c : out) {
        if (const std::size_t at = kFrom.find(c); at != View::npos) c = kTo[at];
    }
    return out;
}

// One of `words` is in the text; an English one as a whole word (我的password, but not passwords).
bool has(View text, Words words) {
    return std::any_of(words.begin(), words.end(), [&](View word) {
        for (std::size_t at = text.find(word); at != View::npos; at = text.find(word, at + 1)) {
            const std::size_t end = at + word.size();
            if (!is_latin(word[0]) || ((at == 0 || !is_latin(text[at - 1])) && (end == text.size() || !is_latin(text[end])))) return true;
        }
        return false;
    });
}

const Words kForget = {U"忘掉", U"忘了", U"忘记我", U"忘记那", U"忘记这", U"忘记之前", U"忘记吧", U"别记", U"别再记", U"不要记", U"不要再记", U"不用记",
                       U"不用再记", U"删掉", U"删了", U"删除", U"delete", U"forget", U"don't remember"};

// One of `verbs` with one of `nos` shortly before it (`with`), or with none: 别再删, don't ever delete; 留着, but not 不想留了.
bool says(View clause, Words verbs, Words nos, bool with) {
    return std::any_of(verbs.begin(), verbs.end(), [&](View verb) {
        const std::size_t at = clause.find(verb), near = is_latin(verb[0]) ? 16 : 4;
        if (at == View::npos) return false;
        const View before = clause.substr(at - (std::min)(at, near), (std::min)(at, near));
        return with == std::any_of(nos.begin(), nos.end(), [&](View no) { return before.find(no) != View::npos; });
    });
}

// 爬山那条别删, 跑步的留着, 除了爬山那条 (but not 删除了)
bool says_to_keep(View clause) {
    return clause.substr((std::min)(clause.find_first_not_of(U' '), clause.size()), 2) == U"除了" ||
           says(clause, {U"删", U"忘", U"动", U"碰", U"丢", U"delete", U"forget", U"remove", U"touch"}, {U"别", U"不", U"not", U"n't", U"never"}, true) ||
           says(clause, {U"留", U"keep", U"leave"}, {U"不", U"没", U"not", U"n't", U"no "}, false) ||
           has(clause, {U"照旧", U"还要", U"继续记", U"别把", U"不要把", U"不能把", U"except", U"apart from", U"other than"});
}

bool is_secret(View text) {
    int digits = 0;  // six in a row: a code, a number of a card or a phone
    for (const char32_t c : text) {
        digits = is_digit(c) ? digits + 1 : 0;
        if (digits == 6) return true;
    }
    return has(text, {U"密码", U"验证码", U"身份证", U"身分证", U"银行卡", U"手机号", U"password", U"passcode"});
}

bool is_health(View text) {
    return has(text, {U"确诊", U"患有", U"手术", U"住院", U"怀孕", U"抑郁", U"忧郁症", U"癌", U"糖尿病", U"高血压", U"心脏病", U"乙肝", U"艾滋", U"癫痫", U"化疗", U"吃药",
                      U"服药", U"diagnosed", U"surgery", U"medication", U"pregnant", U"depression", U"cancer", U"diabetes", U"hiv"});
}

bool is_allergy(View text) { return has(text, {U"过敏", U"過敏", U"allergic", U"allergy", U"allergies"}); }

// Its Latin words and numbers and its Chinese characters, without the ones every sentence has.
std::vector<Text> words_of(View text) {
    static const Units common = [] {
        Units words = {U"i", U"my", U"a", U"the", U"is", U"am", U"to", U"and", U"of", U"in"};
        for (const char32_t c : View(U"我的是在了和有不也都很会就这那个们喜欢习惯经常正最近叫用")) words.insert(Text(1, c));
        return words;
    }();
    std::vector<Text> found;
    for (std::size_t i = 0; i < text.size();) {
        std::size_t end = i;
        while (end < text.size() && is_latin(text[end])) ++end;
        if (end == i) ++end;
        Text word(text.substr(i, end - i));
        if ((is_latin(word[0]) || is_chinese(word[0])) && common.count(word) == 0) found.push_back(std::move(word));
        i = end;
    }
    return found;
}

Units units_of(View text) {
    const std::vector<Text> words = words_of(text);
    return Units(words.begin(), words.end());
}

// How much of `units` is in `have`.
double share(const Units& units, const Units& have) {
    const auto known = std::count_if(units.begin(), units.end(), [&](const Text& unit) { return have.count(unit) != 0; });
    return units.empty() ? 0.0 : static_cast<double>(known) / static_cast<double>(units.size());
}

Units without(const Units& units, const Units& less) {
    Units out;
    std::set_difference(units.begin(), units.end(), less.begin(), less.end(), std::inserter(out, out.end()));
    return out;
}

// What a new text says was typed, or was in the note before (`old`); every new number was. Saying nothing new, it shortens the note.
bool was_typed(const Units& text, const Units& old, const Units& typed) {
    const Units fresh = without(text, old);
    if (fresh.empty()) return !text.empty() && text != old;
    const bool numbers = std::all_of(fresh.begin(), fresh.end(), [&](const Text& unit) { return !is_digit(unit[0]) || typed.count(unit) != 0; });
    return numbers && share(fresh, typed) >= 0.7;
}

// What the text says to keep and what to forget. In a sentence that asks to forget something, that is every clause but those
// that say to keep. If it names no note, it means what stands before it: 我不跑步了。那条删掉。
struct Said {
    Units keep, forget;
    bool asks = false;  // to forget something
    double most = 0;    // how much `forget` has of the note it names best
};

std::vector<Text> parts_of(View text, View marks) {
    std::vector<Text> parts(1);
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool stop = text[i] == '.' && (i + 1 == text.size() || !is_latin(text[i + 1]));  // not in 98.4
        if (stop || marks.find(text[i]) != View::npos) parts.emplace_back();
        else parts.back() += text[i];
    }
    return parts;
}

// 如果我戒了咖啡，再把那条删掉 / 怎么删掉那条 / 那条被我删掉了: no request to forget, and nothing to delete.
bool only_talks(View sentence) {
    return has(sentence, {U"如果", U"要是", U"等我", U"怎么", U"怎麼", U"如何", U"为什么", U"為什麼", U"被删", U"被我", U"被你", U"不小心", U"if", U"when", U"how", U"why"});
}

Said said_in(View typed, const std::vector<Units>& notes) {
    const auto names_a_note = [&](const Units& words) {
        return std::any_of(notes.begin(), notes.end(), [&](const Units& note) { return share(note, words) > 0; });
    };
    const auto put = [](const Units& words, Units* to) { to->insert(words.begin(), words.end()); };
    Said said;
    Units before;
    for (const Text& sentence : parts_of(typed, U"。！？!?\n；;")) {
        bool forget = false;
        Units goes;
        for (const Text& clause : parts_of(sentence, U"，,但")) {
            Units words = units_of(clause);
            if (says_to_keep(clause)) {
                if (!names_a_note(words)) put(goes.empty() ? before : goes, &words);
                put(words, &said.keep);
            } else {
                forget = forget || has(clause, kForget);
                put(words, &goes);
            }
        }
        if (forget && only_talks(sentence)) {
            put(goes, &said.keep);
            forget = false;
        }
        if (forget && !names_a_note(goes)) put(before, &goes);
        said.asks = said.asks || forget;
        if (forget) put(goes, &said.forget);
        before = std::move(goes);
    }
    for (const Units& note : notes) said.most = (std::max)(said.most, share(note, said.forget));
    return said;
}

// Asked for: the words to forget something name the note (no other one far better: one character in common is chance),
// and those to keep something do not name it more.
// Not asked for (the user has stopped doing it): only when nothing is to be kept, and never an allergy.
bool may_delete(View text, const Units& note, const Said& said, const MemoryRules& rules) {
    const double keep = share(note, said.keep), forget = share(note, said.forget);
    if (said.asks) return forget > 0 && 4 * forget >= said.most && keep <= forget;
    return rules.delete_unasked && said.keep.empty() && !is_allergy(text);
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
    const Text text = readable(typed);
    return has(text, {U"我", U"咱", U"俺", U"记住", U"i", U"my", U"me", U"mine", U"we", U"our", U"us", U"remember that", U"remember my", U"remember this"}) ||
           has(text, kForget);
}

std::vector<std::size_t> notes_to_show(const std::vector<std::string>& notes, std::string_view typed, std::size_t most,
                                       const MemoryIndex::Options& options) {
    // By the words themselves, not by their readings: the index only compares them, so their bytes will do.
    const auto read = [](std::string_view text) {
        std::vector<MemoryUnit> units;
        for (const Text& unit : words_of(lowered(text))) {
            units.push_back({std::string(reinterpret_cast<const char*>(unit.data()), unit.size() * sizeof(char32_t)), false, true});
        }
        return units;
    };
    std::vector<std::vector<MemoryUnit>> words;
    for (const std::string& note : notes) words.push_back(read(note));
    std::vector<const std::vector<MemoryUnit>*> all;
    for (const std::vector<MemoryUnit>& of_note : words) all.push_back(&of_note);
    std::vector<std::size_t> order;
    for (const MemoryIndex::Hit& hit : MemoryIndex(all, options).find_text(read(typed), 0)) order.push_back(hit.note);
    std::vector<bool> like(notes.size(), false);
    for (const std::size_t note : order) like[note] = true;
    for (std::size_t i = 0; i < notes.size(); ++i) {
        if (!like[i]) order.push_back(i);
    }
    if (order.size() > most) order.resize(most);
    return order;
}

std::vector<MemoryEdit> sure_edits(const uni::Written& answer, std::size_t shown, const MemoryRules& rules) {
    std::size_t bytes = 0;
    for (const uni::Token& token : answer.tokens) bytes += token.text.size();
    if (bytes != answer.text.size()) return {};  // nothing is known about how sure it was

    std::vector<MemoryEdit> edits;
    const std::string_view text = answer.text;
    for (std::size_t from = 0; from < text.size();) {
        const std::size_t line_break = text.find('\n', from);
        const std::size_t end = (std::min)(line_break, text.size());
        const std::size_t begin = std::exchange(from, end + 1);
        // Cut off by the limit of tokens: the last line may say half of something.
        if (line_break == std::string_view::npos && !answer.ended) break;
        const std::optional<MemoryEdit> edit = read_line(trimmed(text.substr(begin, end - begin)), shown);
        if (!edit) continue;
        const double limit = edit->kind == MemoryEdit::Kind::kAdd      ? rules.sure_add
                             : edit->kind == MemoryEdit::Kind::kChange ? rules.sure_change
                                                                       : rules.sure_delete;
        if (least_sure(answer, begin, end) >= limit) edits.push_back(*edit);
    }
    return edits;
}

std::vector<MemoryEdit> checked_edits(const std::vector<MemoryEdit>& edits, const std::vector<std::string>& shown,
                                      const std::vector<std::string>& all, std::string_view typed, const MemoryRules& rules) {
    const Text typed_text = readable(typed);
    const Units typed_units = units_of(typed_text);
    std::vector<Text> notes;
    std::vector<Units> units, others;  // others: a new text must not be one of them again
    for (const std::string& note : shown) {
        notes.push_back(readable(note));
        units.push_back(units_of(notes.back()));
    }
    const Said said = said_in(typed_text, units);
    for (const std::string& note : all) others.push_back(units_of(readable(note)));

    std::vector<MemoryEdit> passed;
    for (const MemoryEdit& edit : edits) {
        if (edit.kind == MemoryEdit::Kind::kDelete) {
            if (may_delete(notes[edit.note], units[edit.note], said, rules)) passed.push_back(edit);
            continue;
        }
        const Text text = readable(edit.text);
        const Units fresh = units_of(text), old = edit.kind == MemoryEdit::Kind::kChange ? units[edit.note] : Units();
        if (text.size() < 4 || text.size() > static_cast<std::size_t>(rules.note_chars)) continue;
        if (edit.kind == MemoryEdit::Kind::kChange && is_allergy(notes[edit.note]) && !is_allergy(text)) continue;
        if (is_secret(text) || is_health(text) || !was_typed(fresh, old, typed_units)) continue;
        const bool twice = std::any_of(others.begin(), others.end(), [&](const Units& other) {
            return other != old && share(fresh, other) >= 0.8 && share(other, fresh) >= 0.8;
        });
        if (twice) continue;
        others.push_back(fresh);
        passed.push_back(edit);
    }
    return passed;
}

}  // namespace cxxime
