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

// Names of illnesses and what is done against them. Left out because ordinary words have them inside or they are said
// lightly: 人流(量), (慢)性病, 结核, 中风 (集中风险), 心梗 (核心梗), 流产 (物流產業), 结节, 双相, 失眠, 强迫症, stroke.
// 过敏 is a note people want (别点花生).
bool names_illness(View text) {
    return has_any(text, {U"乙肝", U"肝炎", U"肝硬化", U"脂肪肝", U"心脏病", U"心臟病", U"冠心病", U"心肌梗", U"心绞痛", U"心絞痛",
                          U"心律不", U"哮喘", U"气喘病", U"氣喘病", U"痛风", U"痛風", U"癫痫", U"癲癇", U"脑梗", U"腦梗",
                          U"脑出血", U"腦出血", U"脑溢血", U"腦溢血", U"脑中风", U"腦中風", U"中风了", U"中風了", U"偏瘫", U"偏癱",
                          U"脑瘤", U"腦瘤", U"恶性肿瘤", U"惡性腫瘤", U"白血病", U"艾滋", U"愛滋", U"梅毒", U"疱疹", U"皰疹",
                          U"尿毒症", U"肾炎", U"腎炎", U"肾结石", U"腎結石", U"血液透析", U"做透析", U"洗肾", U"洗腎",
                          U"肺结核", U"肺結核", U"胃溃疡", U"胃潰瘍", U"肠炎", U"腸炎", U"阑尾炎", U"闌尾炎", U"痔疮", U"痔瘡",
                          U"高血脂", U"高血糖", U"低血糖", U"贫血", U"貧血", U"甲亢", U"甲减", U"甲減", U"甲状腺", U"甲狀腺",
                          U"帕金森", U"老年痴呆", U"老年癡呆", U"失智", U"阿尔茨海默", U"阿茲海默", U"精神分裂", U"精神病",
                          U"躁郁", U"躁鬱", U"自闭症", U"自閉症", U"多动症", U"過動症", U"红斑狼疮", U"紅斑狼瘡", U"风湿", U"風濕",
                          U"关节炎", U"關節炎", U"骨折", U"椎间盘", U"椎間盤", U"颈椎病", U"頸椎病", U"湿疹", U"濕疹",
                          U"牛皮癣", U"牛皮癬", U"银屑病", U"銀屑病", U"白癜风", U"白癜風", U"多囊", U"子宫肌瘤", U"子宮肌瘤",
                          U"前列腺", U"攝護腺", U"不孕", U"备孕", U"備孕", U"流产了", U"流產了", U"试管婴儿", U"試管嬰兒",
                          U"痛经", U"痛經", U"更年期", U"青光眼", U"白内障", U"白內障", U"色盲", U"色弱", U"胰岛素", U"胰島素",
                          U"安眠药", U"安眠藥", U"降压药", U"降壓藥", U"放疗", U"放療"}) ||
           has_word(text, {U"hepatitis", U"asthma", U"gout", U"epilepsy", U"heart disease", U"heart attack", U"heart condition",
                           U"heart failure", U"diabetes", U"diabetic", U"hypertension", U"high blood pressure", U"hiv", U"tumor",
                           U"tumour", U"leukemia", U"arthritis", U"bipolar", U"schizophrenia", U"autism", U"autistic", U"adhd",
                           U"ptsd", U"seizure", U"seizures", U"had a stroke", U"miscarriage", U"ivf", U"chemo", U"chemotherapy",
                           U"dialysis", U"lupus", U"parkinson's", U"alzheimer's", U"dementia", U"insulin", U"antidepressant",
                           U"antidepressants", U"eczema", U"psoriasis", U"insomnia", U"anemia", U"hospitalized"});
}

bool is_health(View text) {
    return has_any(text, {U"手术", U"手術", U"确诊", U"確診", U"患有", U"抑郁", U"抑鬱", U"焦虑症", U"焦慮症", U"癌", U"糖尿病",
                          U"高血压", U"高血壓", U"住院", U"吃药", U"吃藥", U"服药", U"服藥", U"复查", U"複查", U"化疗", U"化療",
                          U"怀孕", U"懷孕", U"体检", U"體檢", U"bmi", U"医生", U"醫生", U"整形", U"医美", U"醫美", U"双眼皮",
                          U"雙眼皮"}) ||
           has_word(text, {U"diagnosed", U"surgery", U"medication", U"depression", U"cancer", U"pregnant"}) || names_illness(text);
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
    return has_any(text, {U"忘掉", U"忘了", U"忘记我", U"忘记那", U"忘记这", U"忘记之前", U"忘记吧", U"忘記我", U"忘記那", U"忘記這",
                          U"忘記之前", U"忘記吧", U"别记", U"別記", U"不要记", U"不要記", U"不用记", U"不用記", U"别再记", U"別再記",
                          U"不要再记", U"不要再記", U"不用再记", U"不用再記", U"删掉", U"刪掉", U"删了", U"刪了", U"删除", U"刪除",
                          U"don't remember"}) ||
           has_word(text, {U"delete", U"forget"});
}

// The end of another word (特别保留, 分别保留, but not 那部分别删) or of a question (要不删了吧, 能不能删, 可不可以删).
bool negates(View before, char32_t first) {
    const auto ends_with = [&](View word) { return before.size() >= word.size() && before.substr(before.size() - word.size()) == word; };
    if (first == U'别' || first == U'別') return !ends_with(U"特") && (!ends_with(U"分") || ends_with(U"部分"));
    return first != U'不' || (!ends_with(U"要") && !ends_with(U"能") && !ends_with(U"可"));
}

// One of `first`, perhaps 再, and one of `second`: 别删, 别再删.
bool has_pair(View text, std::initializer_list<View> first, std::initializer_list<View> second) {
    const auto follows = [&](View rest) {
        return std::any_of(second.begin(), second.end(), [&](View word) { return rest.substr(0, word.size()) == word; });
    };
    return std::any_of(first.begin(), first.end(), [&](View word) {
        for (std::size_t at = text.find(word); at != View::npos; at = text.find(word, at + 1)) {
            if (!negates(text.substr(0, at), word[0])) continue;
            const View rest = text.substr(at + word.size());
            if (follows(rest) || (rest.substr(0, 1) == U"再" && follows(rest.substr(1)))) return true;
        }
        return false;
    });
}

// 除了爬山、跑步，都删了 / 别把爬山、跑步删了: what follows stays too, up to the clause with the verb.
bool begins_what_stays(View clause) {
    return has_any(clause, {U"除了", U"别把", U"別把", U"不要把"}) || has_word(clause, {U"except"});
}

// Names what stays, or the others, which names no note at all: 别的都忘掉.
bool says_the_others(View clause) {
    return begins_what_stays(clause) || has_any(clause, {U"只留", U"只保留", U"全部", U"其他", U"其它", U"其余", U"其餘", U"剩下", U"别的", U"別的"});
}

// 不用留着了
bool says_not_to_keep(View clause) {
    return has_pair(clause, {U"别", U"別", U"不想", U"不要", U"不用", U"不必", U"不需要", U"不再", U"不值得", U"不打算", U"没必要", U"沒必要"},
                    {U"记着", U"記著", U"記着", U"留着", U"留著", U"保留", U"留下", U"继续记", U"繼續記"}) ||
           has_any(clause, {U"留着没用", U"留着也没用", U"留著沒用", U"留著也沒用"}) ||
           has_word(clause, {U"don't keep", U"do not keep", U"stop keeping", U"no need to keep", U"don't need to keep", U"don't want to keep",
                             U"no longer want to keep", U"no longer need to keep", U"don't have to keep", U"no reason to keep"});
}

// 别删, 不能忘
bool says_not_to_drop(View clause) {
    return has_pair(clause, {U"别", U"別", U"不用", U"不要", U"不必", U"无需", U"無需", U"先不"}, {U"删", U"刪", U"动", U"動", U"忘"}) ||
           has_pair(clause, {U"不", U"不能", U"不想", U"不许", U"不許", U"不准", U"不準", U"不可以", U"不需要", U"别给我", U"別給我"},
                    {U"删", U"刪", U"忘"}) ||
           has_word(clause, {U"don't delete", U"do not delete", U"don't remove", U"do not remove", U"don't touch", U"don't move", U"don't forget",
                             U"never delete", U"never remove", U"never forget", U"can't delete", U"cannot delete", U"must not delete"});
}

// An order to drop. 忘了 is none here: 我忘了还要买奶.
bool orders_to_drop(View clause) {
    return has_any(clause, {U"忘掉", U"删掉", U"刪掉", U"删了", U"刪了", U"删除", U"刪除"}) ||
           (has_word(clause, {U"delete", U"forget"}) && !has_word(clause, {U"i forget", U"always forget"}));
}

bool says_to_keep(View clause) {
    if (says_not_to_drop(clause) ||
        has_any(clause, {U"保留", U"留着", U"留著", U"留住", U"留下", U"得留", U"照旧", U"照舊", U"继续记", U"繼續記", U"接着记", U"接著記",
                         U"还需要", U"還需要", U"还记得", U"還記得"}) ||
        has_word(clause, {U"as usual"})) {
        return true;
    }
    // Beside an order to drop, these words are the note's: 把我要留学那条删了, forget that I leave at six.
    const bool order = orders_to_drop(clause);
    if (!order && has_any(clause, {U"要留", U"记着", U"記著", U"記着"})) return true;
    if (has_word(clause, {U"keep", U"still need", U"leave"}) &&
        !(order && has_word(clause, {U"i keep", U"we keep", U"i still need", U"we still need", U"i leave", U"we leave"}))) {
        return true;
    }
    // 还要, but not 还要删.
    for (const View still : {View(U"还要"), View(U"還要")}) {
        for (std::size_t at = clause.find(still); !order && at != View::npos; at = clause.find(still, at + 1)) {
            const View next = clause.substr(at + still.size(), 1);
            if (next != U"删" && next != U"刪") return true;
        }
    }
    return false;
}

// Says that something goes, once the text asks to forget: too common to be such a request alone (我老忘带伞).
bool says_to_drop(View clause) {
    return asks_to_forget(clause) || says_not_to_keep(clause) ||
           has_any(clause, {U"删", U"刪", U"忘", U"不用管", U"不要记", U"不要記"}) ||
           has_word(clause, {U"remove", U"drop", U"erase", U"no need to remember", U"don't need to remember"});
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
std::vector<View> quoted_in(View text) {
    constexpr View kOpen = U"“\"‘'「『", kClose = U"”\"’'」』";
    constexpr std::size_t kLongest = 20;
    std::vector<View> quotes;
    for (std::size_t open = 0; open < text.size(); ++open) {
        if (kOpen.find(text[open]) == View::npos) continue;
        for (std::size_t end = open + 2; end < text.size() && end <= open + 1 + kLongest && text[end - 1] != '\n'; ++end) {
            if (kClose.find(text[end]) == View::npos) continue;
            quotes.push_back(text.substr(open + 1, end - open - 1));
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
    const std::vector<View> quotes = quoted_in(note);
    return std::all_of(quotes.begin(), quotes.end(), [&](View quote) { return all.find(lowered(quote)) != Text::npos; });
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

// The sentences `test` is true of, each with the one before it.
template <typename Test>
Text sentences_around(View typed, Test test) {
    std::vector<View> sentences;
    for (std::size_t from = 0; from < typed.size();) {
        const std::size_t end = typed.find_first_of(U"。！？!?\n；;", from);
        const std::size_t next = end == View::npos ? typed.size() : end + 1;
        sentences.push_back(typed.substr(from, next - from));
        from = next;
    }
    Text near;
    for (std::size_t i = 0; i < sentences.size(); ++i) {
        if (!test(View(lowered(sentences[i])))) continue;
        if (i > 0) near += sentences[i - 1];
        near += sentences[i];
    }
    return near;
}

// ---------------------------------------------------------------- what is to be forgotten

enum class Says { kNothing, kStays, kGoes };

struct Clause {
    View words;
    Says says = Says::kNothing;
    bool asks = false;  // to forget, in so many words
};

// The text to judge by, as long as `typed`: small, ’ as ', and nothing in quotes, which is what a note says and not what
// is asked (删掉“别忘了浇花”那条).
Text to_judge(View typed) {
    Text text = lowered(typed);
    std::replace(text.begin(), text.end(), U'’', U'\'');
    for (const View quote : quoted_in(typed)) {
        const std::size_t from = static_cast<std::size_t>(quote.data() - typed.data());
        if (from > 1 && is_latin(typed[from - 2])) continue;  // don't
        std::fill_n(text.begin() + static_cast<std::ptrdiff_t>(from), quote.size(), U'_');
    }
    return text;
}

bool is_english(View sentence) {
    return std::none_of(sentence.begin(), sentence.end(), [](char32_t c) { return c >= 0x4E00 && c <= 0x9FFF; });
}

// The clauses of one sentence. `judged`: the same sentence from to_judge.
std::vector<Clause> clauses_of(View sentence, View judged) {
    std::vector<Clause> clauses;
    bool goes_on = false;  // 别把爬山、[跑步删了]
    bool listed = false;   // 只留爬山、[游泳]，跑步删了: with the clause before it
    for (std::size_t from = 0; from < sentence.size();) {
        std::size_t end = (std::min)(judged.find_first_of(U"，,、：:", from), judged.size()), next = end + 1;
        bool list_goes_on = end < judged.size() && (judged[end] == U'、' || (judged[end] == ',' && is_english(judged)));
        for (const View word : {View(U" but "), View(U" and ")}) {
            if (const std::size_t at = judged.find(word, from); at < end) {
                end = at;
                next = at + word.size();
                list_goes_on = word == U" and ";
            }
        }
        const View clause = judged.substr(from, end - from);
        Clause one{sentence.substr(from, end - from)};
        const bool in_list = std::exchange(listed, list_goes_on);
        from = next;
        if (clause.find_first_not_of(U" \t\r\n") == View::npos) continue;
        const bool drops = says_to_drop(clause);
        if (says_the_others(clause) || (says_to_keep(clause) && !says_not_to_keep(clause))) one.says = Says::kStays;
        else if (drops) one.says = Says::kGoes;
        one.asks = one.says == Says::kGoes && asks_to_forget(clause);
        if (goes_on) {
            goes_on = one.says == Says::kNothing;
            one.says = Says::kStays;
            one.asks = false;
        } else {
            goes_on = begins_what_stays(clause) && !drops;
            if (in_list && one.says == Says::kNothing && !clauses.empty() && clauses.back().says == Says::kStays) one.says = Says::kStays;
        }
        clauses.push_back(one);
    }
    return clauses;
}

// 麻烦你把那条记录删了吧 names nothing, it only points: it means the sentence before.
bool names_nothing(View words) {
    static const UnitSet pointing = [] {
        UnitSet units = {U"that", U"this", U"it", U"one", U"those", U"these", U"them", U"note", U"notes", U"record", U"memory", U"please", U"can",
                         U"could", U"you", U"your", U"from", U"for", U"me", U"just", U"now", U"so", U"any", U"anymore", U"more", U"longer",
                         U"delete", U"forget", U"remove", U"drop", U"erase", U"remember", U"keep", U"do", U"don", U"t", U"not", U"no", U"need",
                         U"want", U"have", U"s", U"about"};
        for (const char32_t c : View(U"忘掉删刪除记記录錄留着著保别別要再必需没沒条條件事吧啊啦呀你它這個把给給请請帮幫麻烦煩谢謝可以后後之前刚剛才说說直接还還继续繼續早已去过過算")) {
            units.insert(Text(1, c));
        }
        return units;
    }();
    const Units units = units_of(words);
    return std::all_of(units.begin(), units.end(), [](const Text& unit) { return pointing.count(unit) != 0; });
}

// 爬山那条删了，跑步的留着: the words of the clauses that say what goes. A clause that says neither goes with the next one of
// its sentence that does, else with the one before. Nothing if the text does not ask to forget.
Text words_to_forget(View typed) {
    const Text judged = to_judge(typed);
    const auto ends_sentence = [&](std::size_t at) {
        if (judged[at] == '.') return at + 1 == judged.size() || !is_latin(judged[at + 1]);  // not in 98.4
        return View(U"。！？!?\n；;").find(judged[at]) != View::npos;
    };
    Text out;
    View before;  // the sentence before, if it says neither
    bool asked = false;
    for (std::size_t from = 0; from < typed.size();) {
        std::size_t end = from;
        while (end < typed.size() && !ends_sentence(end)) ++end;
        const View sentence = typed.substr(from, end - from), to_read = View(judged).substr(from, end - from);
        from = end + 1;
        std::vector<Clause> clauses = clauses_of(sentence, to_read);
        const auto says_it = [](const Clause& clause) { return clause.says != Says::kNothing; };
        if (std::none_of(clauses.begin(), clauses.end(), says_it)) {
            if (!units_of(sentence).empty()) before = sentence;
            continue;
        }
        Text mine;
        for (auto clause = clauses.begin(); clause != clauses.end(); ++clause) {
            if (!says_it(*clause)) {
                const auto next = std::find_if(clause, clauses.end(), says_it);
                clause->says = next != clauses.end() ? next->says : std::prev(clause)->says;
            }
            if (clause->says != Says::kGoes) continue;
            asked = asked || clause->asks;
            mine += clause->words;
            mine += ' ';
        }
        if (!mine.empty()) {
            if (names_nothing(mine)) out += before;
            out += mine;
        }
        before = {};
    }
    return asked ? out : Text();
}

// 我叫钱多多，开玩笑的: what the note says was no more than a joke.
bool is_joke(View note, View typed) {
    const Text near = sentences_around(typed, [](View sentence) {
        const bool joke = has_any(sentence, {U"开玩笑", U"開玩笑", U"开个玩笑", U"開個玩笑", U"骗你的", U"騙你的", U"逗你", U"瞎说的", U"瞎說的", U"才怪"}) &&
               !has_any(sentence, {U"不是开玩笑", U"不是開玩笑", U"没开玩笑", U"沒開玩笑", U"没有开玩笑", U"沒有開玩笑", U"不开玩笑", U"不開玩笑"});
        return joke;
    });
    return !near.empty() && share(note, unit_set(near)) >= 0.7;
}

// A note about 我 that the text says of somebody else, or lets somebody else say: 他叫韩砚; 他说：我叫韩砚; 阿杰 14:00 and
// the message in the next line.
bool said_by_another(View note, View typed) {
    if (note.substr(0, 1) != U"我") return false;
    constexpr View kEnds = U"，,；;。！？!?：:\n“”「」『』\"";
    const View first = note.substr(0, note.find_first_of(kEnds));
    std::size_t begin = 0;  // of the clause the note comes from
    View clause;
    double most = 0.0;
    for (std::size_t from = 0; from < typed.size();) {
        const std::size_t end = (std::min)(typed.find_first_of(kEnds, from), typed.size());
        const View one = typed.substr(from, end - from);
        if (const double same = one.empty() ? 0.0 : share(first, unit_set(one)); same > most) {
            most = same;
            begin = from;
            clause = one;
        }
        from = end + 1;
    }
    const auto names_me = [](View text) { return text.find_first_of(U"我咱俺") != View::npos; };
    const std::size_t said = clause.find(first.substr(1));
    if (const std::size_t he = clause.substr(0, said).find_first_of(U"他她"); said != View::npos && he != View::npos) {
        const View told = clause.substr(he + 1, said - he - 1);  // 他[跟我说]辞职了, 他[知道我]辞职了
        const std::size_t me = told.find(U'我');
        if (!names_me(clause) || (me == 1 && View(U"跟和对對给給").find(told[0]) != View::npos && !names_me(told.substr(2)))) return true;
    }
    while (begin > 0 && View(U" “「『\"").find(typed[begin - 1]) != View::npos) --begin;
    if (begin == 0) return false;
    const char32_t mark = typed[begin - 1];
    View before = typed.substr(0, begin - 1);
    if (const std::size_t end = before.find_last_of(U"，,；;。！？!?\n"); end != View::npos) before = before.substr(end + 1);
    if (before.empty() || names_me(before) || before.find(U"更正") != View::npos) return false;
    // 记住：我对花生过敏; 老实说，我不吃辣: no speaker.
    if (mark == U'：' || mark == U':') {
        return before.back() != U'好' && !has_any(before, {U"记", U"記", U"备", U"備", U"注", U"补充", U"補充", U"提醒", U"介绍", U"介紹", U"简介",
                                                           U"簡介", U"签名", U"簽名", U"说明", U"說明", U"情况", U"情況", U"ps", U"PS"});
    }
    if (mark == U'\n') return before.size() > 3 && before[before.size() - 3] == U':' && is_digit(before[before.size() - 2]) && is_digit(before.back());
    if ((mark != U'，' && mark != U',') || (before.back() != U'说' && before.back() != U'說')) return false;
    return before.size() > 1 && View(U"来來实實白么麼样樣再按据據听聽是以话話该該单單体體确確格真").find(before[before.size() - 2]) == View::npos;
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

// The user says it of somebody else (我朋友的猫改名叫奥利奥了): the clause a new part comes from names a person whom the
// new text does not name, and not beside the user (我和老婆搬到苏州了). 他 / 她 (not 其他, 他们) may be anyone the text names.
bool about_another(View text, const std::vector<Text>& fresh, View typed) {
    constexpr View kPeople[] = {U"朋友", U"同事", U"室友", U"同学", U"同學", U"闺蜜", U"閨蜜", U"客户", U"客戶", U"领导", U"領導",
                                U"老板", U"老闆", U"老公", U"老婆", U"儿子", U"兒子", U"女儿", U"女兒", U"爸", U"妈", U"媽",
                                U"哥", U"姐", U"弟", U"妹", U"爷", U"爺", U"奶奶", U"外公", U"外婆", U"叔", U"舅", U"姑", U"姨",
                                U"隔壁", U"邻居", U"鄰居", U"楼上", U"樓上", U"楼下", U"樓下"};
    const auto has = [](View in, View word) { return in.find(word) != View::npos; };
    const bool names_one = std::any_of(std::begin(kPeople), std::end(kPeople), [&](View word) { return has(text, word); });
    for (std::size_t from = 0; from < typed.size();) {
        const std::size_t end = (std::min)(typed.find_first_of(U"，,；;。！？!?：:\n", from), typed.size());
        const View clause = typed.substr(from, end - from);
        from = end + 1;
        const Text plain = without_marks(clause);
        if (std::none_of(fresh.begin(), fresh.end(), [&](const Text& part) { return has(plain, part); })) continue;
        const auto beside_me = [&](std::size_t at) {  // 我和他, 跟我妈
            if (at > 0 && clause[at - 1] == U'我') --at;
            return at > 0 && View(U"和跟与與陪带帶").find(clause[at - 1]) != View::npos;
        };
        const std::size_t he = clause.find_first_of(U"他她");
        const bool one = he != View::npos && !has(clause, U"其他") && clause.substr(he + 1, 1) != U"们" && clause.substr(he + 1, 1) != U"們";
        if (one && !names_one && !beside_me(he)) return true;
        std::size_t first = View::npos;
        for (const View word : kPeople) {
            if (!has(text, word)) first = (std::min)(first, clause.find(word));
        }
        if (first != View::npos && !beside_me(first)) return true;
    }
    return false;
}

// ---------------------------------------------------------------- one edit

bool passes(const MemoryEdit& edit, const std::vector<Text>& notes, View typed) {
    if (edit.kind == MemoryEdit::Kind::kDelete) {
        const UnitSet gone = unit_set(words_to_forget(typed));
        const double score = gone.empty() ? 0.0 : share(notes[edit.note], gone);
        return score > 0 && std::all_of(notes.begin(), notes.end(), [&](const Text& note) { return share(note, gone) <= score; });
    }
    const Text text = decoded(edit.text);
    const Text small = lowered(text);
    if (is_secret(small) || is_health(small) || is_one_off(small) || is_third_person(small)) return false;
    if (is_joke(text, typed) || said_by_another(text, typed)) return false;
    if (edit.kind == MemoryEdit::Kind::kAdd) return grounded(text, typed);
    const Text& old = notes[edit.note];
    const UnitSet have = unit_set(typed);
    if (!fits(old, text, have) || share(old, have) < 0.3) return false;
    // What goes from the note was mentioned (我不打羽毛球了，改打网球), or enough of the note stays.
    UnitSet kept_or_mentioned = unit_set(text);
    kept_or_mentioned.insert(have.begin(), have.end());
    if (share(old, kept_or_mentioned) < 0.4) return false;
    const Text all = without_marks(typed);
    const std::vector<Text> fresh = new_parts(old, text);
    return std::all_of(fresh.begin(), fresh.end(), [&](const Text& part) { return all.find(part) != Text::npos; }) &&
           !about_another(text, fresh, typed);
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

std::vector<std::size_t> notes_to_show(const std::vector<std::string>& notes, std::string_view typed, std::size_t most,
                                       const MemoryIndex::Options& options) {
    // By the words themselves, not by their readings: the index only compares them, so their bytes will do.
    const auto read = [](std::string_view text) {
        std::vector<MemoryUnit> units;
        for (const Text& unit : units_of(decoded(text))) {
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
    const Text typed_text = decoded(typed);
    std::vector<Text> notes;
    for (const std::string& note : shown) notes.push_back(decoded(note));
    std::vector<Text> others;  // a new text must not be one of them again
    for (const std::string& note : all) others.push_back(decoded(note));

    std::vector<MemoryEdit> passed;
    for (const MemoryEdit& edit : edits) {
        if (!passes(edit, notes, typed_text)) continue;
        if (edit.kind != MemoryEdit::Kind::kDelete) {
            const Text fresh = decoded(edit.text);
            if (fresh.size() < 4 || fresh.size() > static_cast<std::size_t>(rules.note_chars)) continue;
            constexpr double kTwice = 0.8;
            Text fresh_sorted = fresh;
            std::sort(fresh_sorted.begin(), fresh_sorted.end());
            const bool twice = std::any_of(others.begin(), others.end(), [&](const Text& other) {
                const bool itself = edit.kind == MemoryEdit::Kind::kChange && other == notes[edit.note];
                Text sorted = other;
                std::sort(sorted.begin(), sorted.end());
                return !itself && can_be_like(fresh_sorted, sorted, kTwice) && likeness(fresh, other) >= kTwice;
            });
            if (twice) continue;
            others.push_back(fresh);
        }
        passed.push_back(edit);
    }
    return passed;
}

double text_likeness(std::string_view a, std::string_view b) { return likeness(decoded(a), decoded(b)); }

}  // namespace cxxime
