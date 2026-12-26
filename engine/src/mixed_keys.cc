// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 混输: reading the typed line (mixed_keys.h).
//
// The line is cut at its spaces into chunks, a chunk into links, pieces (letters and digits with . + # _ / & - between
// them) and symbols. A piece that spells syllables is Chinese when its best path of dictionary words is more likely
// than the letters as English; a piece that is neither syllables nor a word was typed without spaces and is cut by a
// path over both. All probabilities are log10.

#include <cxxime/mixed_keys.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <cxxime/data_path.h>
#include <cxxime/dict.h>
#include <cxxime/english_lexicon.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/query_budget.h>
#include <cxxime/segmentor.h>
#include <cxxime/utf8_path.h>
#include <cxxime/zhuyin_input.h>

#include "key_segments.h"
#include "zhuyin_layout.h"

namespace cxxime {
namespace {

constexpr double kNone = -std::numeric_limits<double>::infinity();
constexpr double kUnknownSyllable = -9.0;  // a syllable the dictionary has no character for
constexpr double kLoneKey = -6.0;          // a key no word claims, in keys typed without spaces
constexpr double kLoneNumber = -4.0;       // 注音: digits standing alone there
constexpr double kNoTone = -0.5;           // 注音: a syllable without its tone, more keys behind it (few people type so)
// Keys that read as nothing whole are cut when that is so much likelier than one word nobody listed (people type a space
// beside English), or when they are more than such a word ever has.
constexpr double kCutMargin = 1.0;
constexpr std::size_t kMaxUnlistedLetters = 11;
constexpr std::size_t kMaxWordSyllables = 6;
constexpr std::size_t kMaxEnglishLetters = 24;
constexpr std::string_view kJoiners = ".+#_/&-";
// What the model reads for a number of 注音 that would spell a syllable (204 = ㄉㄢˋ); align_mixed puts the number back.
constexpr const char* kNumberStandIn = "222";
constexpr std::size_t kMaxCachedChunks = 512;
constexpr std::size_t kMaxCachedWords = 20000;

bool is_upper(char c) { return c >= 'A' && c <= 'Z'; }
bool is_letter(char c) { return (c >= 'a' && c <= 'z') || is_upper(c); }
bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_alnum(char c) { return is_letter(c) || is_digit(c); }
bool is_joiner(char c) { return kJoiners.find(c) != std::string_view::npos; }
bool is_printable(char c) { return c > ' ' && c <= '~'; }

std::string to_lower(std::string text) {
    for (char& c : text) {
        if (is_upper(c)) c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

bool is_number(std::string_view text) {
    return std::any_of(text.begin(), text.end(), is_digit) && std::none_of(text.begin(), text.end(), is_letter);
}

std::size_t character_length(std::string_view text, std::size_t at) {
    std::size_t end = at + 1;
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;
    return end - at;
}

// 32gb, 3.5mm: the letters of a unit are never pinyin (mm, kg spell 双拼 syllables); but 2026nm may be 2026年.
bool number_with_unit(const std::string& lower) {
    static constexpr std::string_view kUnits[] = {"mb", "gb", "kb", "tb", "nm", "mm", "cm", "km", "kg", "mg", "ml",
                                                  "hz", "kw", "kv", "db", "kbps", "mbps", "ghz", "mhz", "mah", "ppm",
                                                  "fps", "rpm"};
    const std::size_t at = lower.find_first_not_of("0123456789.");
    if (at == 0 || at == std::string::npos) return false;
    const std::string_view unit = std::string_view(lower).substr(at);
    if (unit == "nm" && at == 4 && (lower[0] == '1' || lower[0] == '2') && lower.find('.') == std::string::npos) return false;
    return std::find(std::begin(kUnits), std::end(kUnits), unit) != std::end(kUnits);
}

// Links, e-mail addresses, @names, `code`, =SUM(A1), paths: the length of the one that starts at text[at], 0 = none.
// The model was trained with them kept whole (the pattern SPAN of its data scripts). A path needs / between its
// parts: \ alone types 、. `paths` false: none are looked for (/ is a symbol of 注音).
std::size_t raw_length(std::string_view text, std::size_t at, bool paths = true) {
    const std::string_view rest = text.substr(at);
    const auto run = [&](std::size_t from, auto&& accepts) {
        while (from < rest.size() && accepts(rest[from])) ++from;
        return from;
    };
    const auto starts = [&](std::string_view prefix) { return rest.substr(0, prefix.size()) == prefix; };
    const auto name = [](char c) { return is_alnum(c) || c == '_' || c == '.' || c == '-'; };
    for (const std::string_view prefix : {"http://", "https://", "www."}) {
        if (!starts(prefix)) continue;
        const std::size_t end = run(prefix.size(), is_printable);
        if (end > prefix.size()) return end;
    }
    // a@b.com
    std::size_t end = run(0, [&](char c) { return name(c) || c == '%' || c == '+'; });
    if (end > 0 && end < rest.size() && rest[end] == '@') {
        const std::size_t dot = run(end + 1, [](char c) { return is_alnum(c) || c == '-'; });
        if (dot > end + 1 && dot < rest.size() && rest[dot] == '.') {
            std::size_t last = run(dot + 1, [](char c) { return is_alnum(c) || c == '.' || c == '-'; });
            while (last > dot + 1 && !is_letter(rest[last - 1])) --last;
            if (last > dot + 1) return last;
        }
    }
    // baidu.com, and what follows its /
    end = run(0, [](char c) { return is_alnum(c) || c == '.' || c == '-'; });
    while (end > 0 && rest[end - 1] == '.') --end;
    const std::size_t dot = rest.substr(0, end).rfind('.');
    if (dot != std::string_view::npos && dot > 0) {
        static constexpr std::string_view kDomains[] = {"com", "cn", "net", "org", "io",  "dev", "ai",
                                                        "me",  "tv", "cc",  "edu", "gov"};
        const std::string_view domain = rest.substr(dot + 1, end - dot - 1);
        if (std::find(std::begin(kDomains), std::end(kDomains), domain) != std::end(kDomains)) {
            return end < rest.size() && rest[end] == '/' ? run(end, is_printable) : end;
        }
    }
    if (rest[0] == '@') {
        end = run(1, [](char c) { return is_alnum(c) || c == '_'; });
        if (end > 1) return end;
    }
    // Not the second · of a name typed with ` (luosi`weilian`kalike).
    if (rest[0] == '`' && (at == 0 || !is_alnum(text[at - 1]))) {
        end = rest.find('`', 1);
        if (end != std::string_view::npos && end > 1) return end + 1;
    }
    if (rest[0] == '=') {
        end = run(1, is_upper);
        if (end > 1 && end < rest.size() && rest[end] == '(') {
            end = rest.find(')', end);
            if (end != std::string_view::npos) return end + 1;
        }
    }
    if (!paths) return 0;
    // C:\a\b, ~/a/b, /a/b; then src/main.cc, a/b/c (not A/B)
    const auto slash = [](char c) { return c == '/' || c == '\\'; };
    std::size_t root = 0;
    if (rest.size() > 2 && is_letter(rest[0]) && rest[1] == ':' && slash(rest[2])) root = 2;
    if (rest.size() > 1 && rest[0] == '~' && slash(rest[1])) root = 1;
    if (root > 0 || rest[0] == '/') {
        std::size_t parts = 0;
        end = root + 1;
        for (std::size_t next = run(end, name); next > end && next < rest.size() && slash(rest[next]);
             next = run(end, name)) {
            end = next + 1;
            ++parts;
        }
        if (parts > 0) return run(end, name);
    } else {
        const std::size_t first = run(0, name);
        if (first > 0 && first < rest.size() && rest[first] == '/') {
            const std::size_t second = run(first + 1, name);
            if (second > first + 1 && second < rest.size() && rest[second] == '/') {
                return run(second, [&](char c) { return name(c) || c == '/'; });
            }
            const std::string_view file = rest.substr(first + 1, second - first - 1);
            const std::size_t point = file.rfind('.');
            if (point != std::string_view::npos && point > 0 && file.size() - point > 1 && file.size() - point <= 6 &&
                std::all_of(file.begin() + static_cast<std::ptrdiff_t>(point) + 1, file.end(), is_alnum)) {
                return second;
            }
        }
    }
    return 0;
}

// 大千 keys of a syllable's symbols and tone: how the model reads 注音 whatever layout typed it.
std::string dachen_keys(const std::string& symbols, int tone) {
    static constexpr std::string_view kSymbols = "ㄅㄆㄇㄈㄉㄊㄋㄌㄍㄎㄏㄐㄑㄒㄓㄔㄕㄖㄗㄘㄙㄧㄨㄩㄚㄛㄜㄝㄞㄟㄠㄡㄢㄣㄤㄥㄦ";
    static constexpr std::string_view kKeys = "1qaz2wsxedcrfv5tgbyhnujm8ik,9ol.0p;/-";
    std::string keys;
    for (std::size_t i = 0; i + 3 <= symbols.size(); i += 3) {
        const std::size_t at = kSymbols.find(std::string_view(symbols).substr(i, 3));
        if (at != std::string_view::npos) keys += kKeys[at / 3];
    }
    static constexpr const char* kToneKeys[] = {"", "", "6", "3", "4", "7"};
    return keys + kToneKeys[tone];
}

// Which of its three places the last symbol of a zhuyin syllable fills (0 = none).
int last_place(const ZhuyinSyllable& syllable) {
    return !syllable.rime.empty() ? 3 : !syllable.medial.empty() ? 2 : !syllable.initial.empty() ? 1 : 0;
}

// How often a word is written inside Chinese text, log10 P (data/mixed_english.tsv: word TAB count). Empty without the
// file: then the English word list alone decides.
std::unordered_map<std::string, double> load_mixed_english() {
    std::unordered_map<std::string, double> words;
    std::ifstream file(utf8_fs_path(data_path("mixed_english.tsv")));
    double total = 0.0;
    for (std::string line; std::getline(file, line);) {
        const std::size_t tab = line.find('\t');
        const double count = tab == std::string::npos ? 0.0 : std::strtod(line.c_str() + tab, nullptr);
        if (count <= 0.0) continue;
        words[line.substr(0, tab)] = count;
        total += count;
    }
    for (auto& [word, count] : words) count = std::log10(count / total);
    return words;
}

struct Syllable {  // typed at some place of a run of keys
    std::size_t length = 0;
    std::string reading;
    std::uint32_t id = 0;
    std::uint8_t tone = 0;
    std::string model;
};

struct Path {
    struct Step {
        std::size_t begin = 0, end = 0;
        MixedUnit::Kind kind = MixedUnit::Kind::kEnglish;
        Syllable syllable;  // kSyllable
    };
    double score = kNone;
    std::vector<Step> steps;
};

struct Chunk {
    std::vector<MixedUnit> units;  // places counted from the chunk's start
    std::optional<double> margin;  // it reads both ways: MixedDoubt::margin
};

}  // namespace

class MixedKeyReader::Impl {
public:
    Impl(MixedScheme scheme, const PinyinResourceSet* resources, Dict* dict, const EnglishLexicon* english,
         const ZhuyinLayout* layout, const ZhuyinTones* tones, const MixedOptions& options)
        : scheme_(scheme), resources_(resources), dict_(dict), english_(english), layout_(layout), tones_(tones),
          options_(options) {
        limits_.max_range_queries = limits_.max_entry_scans = limits_.max_results = 1u << 30;
        if (dict_ != nullptr) {
            const CandidateStoreView store = dict_->candidate_store();
            double total = 0.0;
            for (std::uint32_t i = 0; i < store.entry_count; ++i) total += (std::max)(0, store.entries[i].frequency);
            if (total > 0.0) log_total_ = std::log10(total);
        }
        // Microsoft and Sogou type ing with ;.
        for (char c = 'a'; scheme_ == MixedScheme::kShuangpin && resources_ != nullptr && c <= 'z'; ++c) {
            for (const SpellingMatch& match : resources_->prefix_search(std::string{c, ';'}, false)) {
                semicolon_ = semicolon_ || (match.input_key_len == 2 && match.type == kNormalSpelling);
            }
        }
    }

    MixedReading read(const std::string& typed, const std::vector<bool>& number_pad,
                      const std::vector<std::size_t>& flipped) {
        if (const std::string letters = letters_apart(typed); !letters.empty()) {
            MixedReading reading = read(letters, {}, flipped);
            for (MixedUnit& unit : reading.units) {
                unit.begin *= 2;
                unit.end = unit.end * 2 - 1;
            }
            return reading;
        }
        const std::string line = capitals_are_pinyin(typed) ? to_lower(typed) : typed;
        MixedReading reading;
        std::size_t number = 0;
        for_chunks(line, [&](std::size_t begin, std::size_t end) {
            const bool flip = std::find(flipped.begin(), flipped.end(), number) != flipped.end();
            const Chunk& chunk = chunk_of(line, number_pad, begin, end, flip);
            for (MixedUnit unit : chunk.units) {
                unit.begin += begin;
                unit.end += begin;
                unit.chunk = number;
                reading.units.push_back(std::move(unit));
            }
            if (scheme_ == MixedScheme::kShuangpin && chunk.margin && std::abs(*chunk.margin) < options_.tie_band) {
                reading.doubts.push_back({number, *chunk.margin});
            }
            ++number;
        });
        std::stable_sort(reading.doubts.begin(), reading.doubts.end(), [](const MixedDoubt& a, const MixedDoubt& b) {
            return std::abs(a.margin) < std::abs(b.margin);
        });
        return reading;
    }

    std::string shown(const std::string& line, const std::vector<bool>& number_pad, std::vector<std::size_t>* map) {
        std::string text;
        std::vector<std::size_t> places(line.size() + 1, 0);
        std::size_t at = 0;  // of the line
        const auto as_typed = [&](std::size_t end) {
            for (; at < end; ++at) {
                places[at] = text.size();
                text += line[at];
            }
        };
        if (scheme_ == MixedScheme::kZhuyin && layout_ != nullptr) {
            for_chunks(line, [&](std::size_t begin, std::size_t end) {
                std::vector<std::pair<std::size_t, std::size_t>> syllables;
                std::size_t run = begin;  // after the last symbol or number
                bool english = false;
                for (const MixedUnit& unit : chunk_of(line, number_pad, begin, end, false).units) {
                    if (unit.kind == MixedUnit::Kind::kSyllable) {
                        syllables.emplace_back(begin + unit.begin, begin + unit.end);
                    } else if (unit.kind == MixedUnit::Kind::kEnglish) {
                        english = true;
                    } else {
                        run = begin + unit.end;
                        english = false;
                    }
                }
                // At the end of the line the last keys may be a syllable still being typed: its symbols show from the
                // first key on.
                if (end == line.size() && english && !listed(line.substr(run))) {
                    const std::vector<std::pair<std::size_t, std::size_t>> typing = syllables_being_typed(line, run);
                    if (!typing.empty()) {
                        while (!syllables.empty() && syllables.back().first >= run) syllables.pop_back();
                        syllables.insert(syllables.end(), typing.begin(), typing.end());
                    }
                }
                for (const auto& [from, to] : syllables) {
                    as_typed(from);
                    show_syllable(line.substr(from, to - from), to < line.size(), text, places, from);
                    at = to;
                }
            });
        }
        as_typed(line.size());
        places[line.size()] = text.size();
        if (map != nullptr) *map = std::move(places);
        return text;
    }

private:
    // 全拼: the letters of "n i h a o", small ones with a space between any two that are whole syllables; else empty.
    std::string letters_apart(const std::string& line) {
        std::string letters;
        if (scheme_ != MixedScheme::kPinyin || line.size() < 3 || line.size() % 2 == 0) return letters;
        for (std::size_t i = 0; i < line.size(); ++i) {
            if (i % 2 == 1 ? line[i] != ' ' : !(is_letter(line[i]) && !is_upper(line[i]))) return {};
            if (i % 2 == 0) letters += line[i];
        }
        return best_path(letters, false).score == kNone ? std::string() : letters;
    }

    // 全拼: "Jintian hen lei". Each word of the line is whole syllables, none with a capital is a word of the list, and the
    // line is not all capitals: the shift key was meant for the first letter of a word, if at all. A capital behind a small
    // letter (ronghuoAlibaba) begins a name, and one alone is a letter (wo xuan A).
    bool capitals_are_pinyin(const std::string& line) {
        if (scheme_ != MixedScheme::kPinyin || std::none_of(line.begin(), line.end(), is_upper)) return false;
        if (std::none_of(line.begin(), line.end(), [](char c) { return is_letter(c) && !is_upper(c); })) return false;
        for (std::size_t at = 0; at < line.size();) {
            if (raw_length(line, at) > 0) return false;  // a path, an address
            std::size_t end = at;
            while (end < line.size() && is_letter(line[end])) ++end;
            if (end == at) {
                if (is_digit(line[at])) return false;
                ++at;
                continue;
            }
            for (std::size_t i = at + 1; i < end; ++i) {
                if (is_upper(line[i]) && !is_upper(line[i - 1])) return false;
            }
            const std::string typed = line.substr(at, end - at), word = to_lower(typed);
            if ((typed != word && (listed(word) || word.size() == 1)) || best_path(word, false).score == kNone) return false;
            at = end;
        }
        return true;
    }

    template <class Visit>
    static void for_chunks(const std::string& line, Visit&& visit) {
        std::size_t begin = 0;
        while ((begin = line.find_first_not_of(' ', begin)) != std::string::npos) {
            const std::size_t end = (std::min)(line.find(' ', begin), line.size());
            visit(begin, end);
            begin = end;
        }
    }

    const Chunk& chunk_of(const std::string& line, const std::vector<bool>& number_pad, std::size_t begin,
                          std::size_t end, bool flip) {
        const bool space_before = begin > 0, space_after = end < line.size();
        std::vector<bool> pad(end - begin, false);
        std::string key = line.substr(begin, end - begin) + '\n';
        for (std::size_t i = begin; i < end && i < number_pad.size(); ++i) pad[i - begin] = number_pad[i];
        for (const bool typed_there : pad) key += typed_there ? '1' : '0';
        key += space_before ? '<' : '.';
        key += space_after ? '>' : '.';
        key += flip ? '!' : '.';
        if (const auto kept = chunks_.find(key); kept != chunks_.end()) return kept->second;
        const std::optional<double> margin = flip ? chunk_of(line, number_pad, begin, end, false).margin : std::nullopt;
        if (chunks_.size() >= kMaxCachedChunks) chunks_.clear();
        chunk_ = {};
        flip_ = margin;
        text_ = line.substr(begin, end - begin);
        space_before_ = space_before;
        space_after_ = space_after;
        if (scheme_ == MixedScheme::kZhuyin) read_zhuyin(pad);
        else read_letters();
        return chunks_.emplace(std::move(key), std::move(chunk_)).first->second;
    }

    // ---- 全拼, 双拼, 粵拼, 英文 ----

    void read_letters() {
        for (std::size_t at = 0; at < text_.size();) {
            std::size_t length = raw_length(text_, at);
            if (length > 0) {
                add(MixedUnit::Kind::kRaw, at, at + length);
            } else if (is_alnum(text_[at])) {
                length = piece_length(at);
                read_piece(at, at + length);
            } else {
                length = add_symbol(at);
            }
            at += length;
        }
    }

    // Letters and digits, joiners only between two of them, + # at the end, : between two digits. ; when it is the
    // second key of a pair (Microsoft, Sogou).
    std::size_t piece_length(std::size_t begin) const {
        std::size_t end = begin, letters = 0, i = begin;
        const auto digit_at = [&](std::size_t at) { return at < text_.size() && is_digit(text_[at]); };
        while (i < text_.size()) {
            const char c = text_[i];
            if (is_letter(c) || (c == ';' && semicolon_ && letters % 2 == 1)) {
                ++letters;
            } else if (is_digit(c)) {
                letters = 0;
            } else if (is_joiner(c) || (c == ':' && digit_at(i - 1) && digit_at(i + 1))) {
                letters = 0;
                if ((c == '+' || c == '#') && end == i) end = i + 1;  // c++
                ++i;
                continue;
            } else {
                break;
            }
            end = ++i;
        }
        return end - begin;
    }

    void read_piece(std::size_t begin, std::size_t end) {
        const std::string typed = text_.substr(begin, end - begin), lower = to_lower(typed);
        std::vector<std::pair<std::size_t, std::size_t>> runs;  // the letters
        for (std::size_t i = 0; i < typed.size();) {
            std::size_t j = i;
            while (j < typed.size() && (is_letter(typed[j]) || typed[j] == ';')) ++j;
            if (j > i) runs.emplace_back(i, j);
            i = (std::max)(j, i + 1);
        }
        if (runs.empty()) return add(MixedUnit::Kind::kNumber, begin, end);
        if (scheme_ == MixedScheme::kEnglish) return add(MixedUnit::Kind::kEnglish, begin, end);
        if (number_with_unit(lower)) return add(MixedUnit::Kind::kEnglish, begin, end);
        const bool capital = typed != lower;
        std::vector<Path> chinese;
        double chinese_score = kNone, english_score = options_.english_bias;
        bool differs = false;  // the model reads "li ke" or "like", but "wo" both ways
        for (const auto& [from, to] : runs) english_score += english(lower.substr(from, to - from));
        const auto as_syllables = [&](bool fuzzy) {
            chinese.clear();
            chinese_score = 0.0;
            for (const auto& [from, to] : runs) {
                const std::string run = lower.substr(from, to - from);
                chinese.push_back(best_path(run, false, fuzzy));
                const Path& path = chinese.back();
                chinese_score += path.score;
                differs = differs || path.steps.size() != 1 || path.steps[0].syllable.model != run;
            }
        };
        if (!capital) as_syllables(false);
        // A word of the list (ten) is no syllable of 模糊音: the model tells by what is around it.
        if (!capital && chinese_score == kNone && options_.fuzzy_groups != 0 && !listed(lower)) as_syllables(true);
        if (chinese_score != kNone) {
            if (!reads_chinese(chinese_score - english_score, differs)) return add(MixedUnit::Kind::kEnglish, begin, end);
            return add_runs(begin, runs, typed, chinese, true);
        }
        // Neither syllables nor a word: it was typed without spaces, or it is a word nobody listed (cotten, SiTime).
        if (runs.size() == 1 && runs[0].second - runs[0].first == typed.size()) {
            if (listed(lower)) return add(MixedUnit::Kind::kEnglish, begin, end);
            // 全拼: initials and half words are cut as in the model's training.
            if (scheme_ == MixedScheme::kPinyin && !capital) {
                add_segments(begin, end);
                return;
            }
        }
        std::vector<Path> cut;
        double cut_score = 0.0;
        std::size_t longest = 0;
        for (const auto& [from, to] : runs) {
            cut.push_back(best_path(typed.substr(from, to - from), true));
            cut_score += cut.back().score;
            longest = (std::max)(longest, to - from);
        }
        if (!is_cut(cut, cut_score, english_score, longest, is_upper(typed[0]))) return add(MixedUnit::Kind::kEnglish, begin, end);
        add_runs(begin, runs, typed, cut, false);
    }

    // Whether keys that read as nothing whole are read as `paths` cut them; `capital`: they begin with one, as a word.
    static bool is_cut(const std::vector<Path>& paths, double score, double english_score, std::size_t letters,
                       bool capital) {
        const bool syllables = std::any_of(paths.begin(), paths.end(), [](const Path& path) {
            return std::any_of(path.steps.begin(), path.steps.end(),
                               [](const Path::Step& step) { return step.kind == MixedUnit::Kind::kSyllable; });
        });
        return syllables && (letters > kMaxUnlistedLetters || (!capital && score > english_score + kCutMargin));
    }

    // The letter runs of a piece as `paths` read them, the digits and joiners between them.
    void add_runs(std::size_t begin, const std::vector<std::pair<std::size_t, std::size_t>>& runs,
                  const std::string& typed, const std::vector<Path>& paths, bool whole) {
        std::size_t at = 0;
        const auto between = [&](std::size_t to) {
            while (at < to) {
                std::size_t next = at + 1;
                if (is_digit(typed[at])) {
                    while (next < to && (is_digit(typed[next]) || (next + 1 < to && is_digit(typed[next + 1])))) ++next;
                    add(MixedUnit::Kind::kNumber, begin + at, begin + next);
                } else {
                    add_symbol(begin + at);
                }
                at = next;
            }
        };
        for (std::size_t i = 0; i < runs.size(); ++i) {
            between(runs[i].first);
            at = runs[i].second;
            // 全拼: the syllabifier's own cut, as in the training (xian, not xi an).
            if (scheme_ == MixedScheme::kPinyin && typed == to_lower(typed) &&
                add_segments(begin + runs[i].first, begin + at, whole)) {
                continue;
            }
            add_path(paths[i], begin + runs[i].first);
        }
        between(typed.size());
    }

    // key_segments.h over the letters; `syllables`: only when all of them are whole syllables.
    bool add_segments(std::size_t begin, std::size_t end, bool syllables = false) {
        if (resources_ == nullptr || dict_ == nullptr || english_ == nullptr) {
            if (!syllables) add(MixedUnit::Kind::kEnglish, begin, end);
            return !syllables;
        }
        const std::string front = space_before_ && begin == 0 ? " " : "";
        const std::vector<KeySegment> segments =
            segment_keys(front + text_.substr(begin, end - begin) + (space_after_ && end == text_.size() ? " " : ""),
                         *resources_, *dict_, *english_);
        if (syllables && std::any_of(segments.begin(), segments.end(), [](const KeySegment& s) { return s.type != 'f'; })) {
            return false;
        }
        for (const KeySegment& segment : segments) {
            const MixedUnit::Kind kind = segment.type == 'f'   ? MixedUnit::Kind::kSyllable
                                         : segment.type == 'p' ? MixedUnit::Kind::kInitial
                                                               : MixedUnit::Kind::kEnglish;
            const std::size_t from = begin + segment.begin - front.size();
            add(kind, from, from + segment.end - segment.begin);
            if (kind == MixedUnit::Kind::kEnglish) continue;
            MixedUnit& unit = chunk_.units.back();
            for (const Syllable& syllable : syllables_at(unit.model, 0, false, kind == MixedUnit::Kind::kInitial)) {
                if (syllable.length != segment.end - segment.begin) continue;
                unit.kind = MixedUnit::Kind::kSyllable;
                unit.reading = syllable.reading;
            }
        }
        return true;
    }

    // ---- 注音 ----

    void read_zhuyin(const std::vector<bool>& pad) {
        // Its own symbols are keys here, so links come after Chinese; full-width punctuation stands as itself.
        const auto in_run = [&](std::size_t at) {
            const char c = text_[at];
            return is_alnum(c) || is_joiner(c) || zhuyin_key(c) ||
                   (c == ':' && at > 0 && is_digit(text_[at - 1]) && at + 1 < text_.size() && is_digit(text_[at + 1]));
        };
        for (std::size_t at = 0; at < text_.size();) {
            std::size_t end = at;
            while (end < text_.size() && in_run(end)) ++end;
            const std::size_t length = raw_length(text_, at, false);
            if (length > end - at ||
                (length > 0 && length == end - at && best_path(text_.substr(at, length), false).score == kNone)) {
                add(MixedUnit::Kind::kRaw, at, at + length);
                at += length;
                continue;
            }
            if (end == at) {
                at += add_symbol(at);
                continue;
            }
            read_zhuyin_run(at, end, pad);
            at = end;
        }
    }

    void read_zhuyin_run(std::size_t begin, std::size_t end, const std::vector<bool>& pad) {
        const std::string run = text_.substr(begin, end - begin);
        const auto on_pad = [&](std::size_t from, std::size_t to) {
            return std::find(pad.begin() + static_cast<std::ptrdiff_t>(from), pad.begin() + static_cast<std::ptrdiff_t>(to),
                             true) != pad.begin() + static_cast<std::ptrdiff_t>(to);
        };
        if (on_pad(begin, end)) {
            // Digits of the number pad are a number, the keys beside them are read alone; a word with them (mp3) is a word.
            if (is_number(run)) return add_zhuyin_number(begin, end);
            std::vector<std::pair<std::size_t, std::size_t>> parts;
            bool readable = !listed(to_lower(run));
            for (std::size_t at = begin; at < end;) {
                std::size_t next = at + 1;
                while (next < end && pad[next] == pad[at]) ++next;
                readable = readable && (pad[at] || best_path(text_.substr(at, next - at), false).score != kNone);
                parts.emplace_back(at, next);
                at = next;
            }
            if (!readable) return add(MixedUnit::Kind::kEnglish, begin, end);
            for (const auto& [from, to] : parts) {
                if (pad[from]) add_zhuyin_number(from, to);
                else add_path(best_path(text_.substr(from, to - from), false), from);
            }
            return;
        }
        const Path chinese = best_path(run, false);
        const double english_score = english(run) + options_.english_bias;
        if (chinese.score != kNone) {
            const bool digits = std::all_of(run.begin(), run.end(), is_digit);
            const double margin = digits ? 1.0 : chinese.score - english_score;
            if (reads_chinese(margin, true)) return add_path(chinese, begin);
            if (is_number(run)) return add_zhuyin_number(begin, end);
            return add(MixedUnit::Kind::kEnglish, begin, end);
        }
        if (is_number(run)) return add(MixedUnit::Kind::kNumber, begin, end);
        const std::string word = to_lower(run.substr(0, run.find_last_not_of("0123456789") + 1));  // gpt4
        if (listed(to_lower(run)) || listed(word)) return add(MixedUnit::Kind::kEnglish, begin, end);
        // 340g, 5T: a number and one letter.
        const std::size_t letter = run.find_first_not_of("0123456789");
        const bool one_letter = letter > 0 && letter + 1 == run.size() && is_letter(run[letter]);
        const Path cut = best_path(run, true);
        // Nearly every key is a syllable by itself (- is ㄦ): without a tone, all of the run must be syllables, and likelier
        // than a word, however long it is.
        const bool toned = std::any_of(cut.steps.begin(), cut.steps.end(), [](const Path::Step& step) {
            return step.syllable.tone != 0 && step.syllable.tone != kSpaceTone;
        });
        const bool syllables = std::all_of(cut.steps.begin(), cut.steps.end(), [](const Path::Step& step) {
            return step.kind == MixedUnit::Kind::kSyllable;
        });
        if (one_letter || !(toned || syllables) ||
            !is_cut({cut}, cut.score, english_score, toned ? run.size() : 0, is_upper(run[0]))) {
            return add(MixedUnit::Kind::kEnglish, begin, end);
        }
        add_path(cut, begin);
    }

    void add_zhuyin_number(std::size_t begin, std::size_t end) {
        add(MixedUnit::Kind::kNumber, begin, end);
        if (best_path(chunk_.units.back().reading, false).score != kNone) chunk_.units.back().model = kNumberStandIn;
    }

    bool zhuyin_key(char key) const {
        if (layout_ == nullptr) return false;
        const auto typed_with = [&](const auto& entry) { return entry.key == key; };
        return std::any_of(layout_->keys.begin(), layout_->keys.end(), typed_with) ||
               std::any_of(layout_->tones.begin(), layout_->tones.end(),
                           [&](const std::pair<char, int>& tone) { return tone.first == key; });
    }

    // One key into `syllable`; false when it is not possible after the keys before it. A key that would take the
    // place of a symbol typed before (ㄋ after ㄧ) is not: such keys are English (hello).
    bool feed(ZhuyinSyllable& syllable, char key, bool* finished) const {
        const int place = last_place(syllable);
        if (!zhuyin_feed(*layout_, key, syllable, finished)) return false;
        return *finished || !syllable.letters.empty() || last_place(syllable) > place;
    }

    // The symbols of the keys of one syllable; `ended`: a space or a symbol follows it.
    void show_syllable(const std::string& keys, bool ended, std::string& text, std::vector<std::size_t>& places,
                       std::size_t line_at) const {
        std::vector<std::size_t> lengths;
        ZhuyinSyllable syllable;
        bool finished = false;
        for (const char key : keys) {
            lengths.push_back(syllable.text().size());
            feed(syllable, key, &finished);
        }
        if (!finished && ended) feed(syllable, ' ', &finished);
        const std::string whole = syllable.text();
        std::size_t place = 0;
        for (std::size_t i = 0; i < keys.size(); ++i) {
            // A key's place is where the symbols of the keys before it end, on a character's edge.
            const std::size_t length = (std::min)(lengths[i], whole.size());
            if (length == whole.size() || (static_cast<unsigned char>(whole[length]) & 0xC0) != 0x80) place = length;
            places[line_at + i] = text.size() + place;
        }
        text += whole;
    }

    // The syllables of line[from, ...) when it is toned syllables and the beginning of one more; else empty.
    std::vector<std::pair<std::size_t, std::size_t>> syllables_being_typed(const std::string& line, std::size_t from) const {
        std::vector<std::pair<std::size_t, std::size_t>> syllables;
        while (from < line.size()) {
            ZhuyinSyllable syllable;
            bool finished = false;
            std::size_t at = from;
            for (; at < line.size() && !finished; ++at) {
                if (!feed(syllable, line[at], &finished)) return {};
            }
            syllables.emplace_back(from, at);
            from = at;
        }
        return syllables;
    }

    // ---- paths ----

    // The best path over the dictionary's words of the syllables `keys` spell, with `mixed` over English words of the
    // list, numbers and syllables without a tone (注音) and lone keys too; `fuzzy`: syllables_at. kNone: nothing reads all
    // of them.
    Path best_path(const std::string& keys, bool mixed, bool fuzzy = false) {
        struct Edge {
            double score = kNone;
            std::size_t from = 0;
            std::vector<Path::Step> steps;
        };
        const std::string lower = to_lower(keys);
        std::vector<Edge> best(keys.size() + 1);
        best[0].score = 0.0;
        const auto offer = [&](std::size_t from, std::size_t to, double score, auto&& steps) {
            if (best[from].score + score > best[to].score) best[to] = {best[from].score + score, from, steps()};
        };
        std::vector<std::vector<Syllable>> syllables(keys.size());
        for (std::size_t i = 0; i < keys.size(); ++i) syllables[i] = syllables_at(keys, i, mixed, fuzzy);
        std::vector<std::uint32_t> ids;
        std::vector<Path::Step> steps;
        const auto words = [&](auto&& self, std::size_t from, std::size_t at, double no_tones) -> void {
            if (at >= keys.size() || ids.size() >= kMaxWordSyllables) return;
            for (const Syllable& syllable : syllables[at]) {
                const std::size_t to = at + syllable.length;
                ids.push_back(syllable.id);
                steps.push_back({at, to, MixedUnit::Kind::kSyllable, syllable});
                const Word& word = word_of(ids);
                const double score = word.score == kNone && ids.size() == 1 ? kUnknownSyllable : word.score;
                const bool no_tone = scheme_ == MixedScheme::kZhuyin && syllable.tone == 0 && to < keys.size();
                const double lost = no_tones + (no_tone ? kNoTone : 0.0);
                if (score != kNone) offer(from, to, score + lost, [&] { return steps; });
                if (word.longer) self(self, from, to, lost);
                steps.pop_back();
                ids.pop_back();
            }
        };
        const auto digits_end = [&](std::size_t at) {
            while (at < keys.size() && is_digit(keys[at])) ++at;
            return at;
        };
        for (std::size_t i = 0; i < keys.size(); ++i) {
            if (best[i].score == kNone) continue;
            words(words, i, i, 0.0);
            if (!mixed) continue;
            const auto as = [&](std::size_t to, MixedUnit::Kind kind) {
                return [i, to, kind] { return std::vector<Path::Step>{{i, to, kind, {}}}; };
            };
            for (std::size_t to = i + 1; to <= keys.size() && to - i <= kMaxEnglishLetters && is_letter(keys[to - 1]); ++to) {
                const std::string word = lower.substr(i, to - i);
                if (listed(word)) offer(i, to, english(word) + options_.english_bias, as(to, MixedUnit::Kind::kEnglish));
            }
            // PR, IMAX among small letters.
            std::size_t capitals = i;
            while (capitals < keys.size() && is_upper(keys[capitals])) ++capitals;
            if (capitals > i + 1 && (i == 0 || !is_upper(keys[i - 1]))) {
                offer(i, capitals, english(lower.substr(i, capitals - i)) + options_.english_bias,
                      as(capitals, MixedUnit::Kind::kEnglish));
            }
            if (is_digit(keys[i]) && (i == 0 || !is_digit(keys[i - 1]))) {
                offer(i, digits_end(i), kLoneNumber, as(digits_end(i), MixedUnit::Kind::kNumber));
            }
            const MixedUnit::Kind lone = is_letter(keys[i])  ? MixedUnit::Kind::kEnglish
                                         : is_digit(keys[i]) ? MixedUnit::Kind::kNumber
                                                             : MixedUnit::Kind::kSymbol;
            offer(i, i + 1, kLoneKey, as(i + 1, lone));
        }
        Path path;
        path.score = best.back().score;
        if (keys.empty() || path.score == kNone) return {};
        for (std::size_t at = keys.size(); at > 0; at = best[at].from) {
            path.steps.insert(path.steps.begin(), best[at].steps.begin(), best[at].steps.end());
        }
        // Lone letters beside each other are one word the list does not have.
        const auto lone = [](const Path::Step& step) {
            return step.kind == MixedUnit::Kind::kEnglish && step.end - step.begin == 1;
        };
        std::vector<Path::Step> joined;
        bool open = false;
        for (const Path::Step& step : path.steps) {
            if (open && lone(step)) joined.back().end = step.end;
            else joined.push_back(step);
            open = lone(step);
        }
        path.steps = std::move(joined);
        return path;
    }

    // The syllables typed from keys[at] on (a capital letter types none). `no_tones`: zhuyin_syllable. `fuzzy`: those too
    // that are syllables by 模糊音 only.
    std::vector<Syllable> syllables_at(const std::string& keys, std::size_t at, bool no_tones = false, bool fuzzy = false) {
        std::vector<Syllable> found;
        if (dict_ == nullptr) return found;
        if (scheme_ == MixedScheme::kZhuyin) {
            if (layout_ != nullptr) zhuyin_syllable(keys, at, no_tones, found);
            return found;
        }
        if (resources_ == nullptr) return found;
        static const PinyinSegmentor pinyin;
        for (const SpellingMatch& match : resources_->prefix_search(std::string_view(keys).substr(at), false)) {
            const std::string typed = keys.substr(at, match.input_key_len);
            if (match.type != kNormalSpelling) continue;
            if (scheme_ == MixedScheme::kShuangpin && typed.size() != 2) continue;
            // Sounds nobody types as a syllable (嗯, 哼), and the letters of U盘.
            if (scheme_ == MixedScheme::kPinyin &&
                (!pinyin.is_typed_syllable(typed) || typed.find_first_of("aeiouv") == std::string::npos)) {
                continue;
            }
            if (scheme_ == MixedScheme::kJyutping && typed != match.syllable) continue;
            const std::uint32_t id = dict_->syllable_to_id(match.syllable);
            if (id == UINT32_MAX) continue;
            found.push_back({typed.size(), match.syllable, id, 0,
                             scheme_ == MixedScheme::kPinyin ? typed : match.syllable});
        }
        if (!fuzzy || options_.fuzzy_groups == 0) return found;
        const std::size_t normal = found.size();
        for (const SpellingMatch& match :
             resources_->prefix_search(std::string_view(keys).substr(at), true, options_.fuzzy_groups)) {
            const std::string typed = keys.substr(at, match.input_key_len);
            const bool syllable = std::any_of(found.begin(), found.begin() + static_cast<std::ptrdiff_t>(normal),
                                              [&](const Syllable& known) { return known.length == typed.size(); });
            const std::uint32_t id = dict_->syllable_to_id(match.syllable);
            if (match.type != kFuzzySpelling || syllable || id == UINT32_MAX) continue;
            if (scheme_ == MixedScheme::kShuangpin && typed.size() != 2) continue;
            const std::string& reading = scheme_ == MixedScheme::kPinyin ? typed : match.syllable;
            found.push_back({typed.size(), reading, id, 0, reading});
        }
        return found;
    }

    // Only the last syllable of a run may stand without a tone: the space or the end is its first tone. `no_tones`: any.
    void zhuyin_syllable(const std::string& keys, std::size_t at, bool no_tones, std::vector<Syllable>& found) {
        ZhuyinSyllable syllable;
        bool finished = false;
        for (std::size_t end = at; end < keys.size() && !finished;) {
            if (!feed(syllable, keys[end], &finished)) return;
            ++end;
            if (finished || end == keys.size() || no_tones) add_zhuyin(syllable, finished, end == keys.size(), no_tones, end - at, found);
        }
    }

    void add_zhuyin(ZhuyinSyllable syllable, bool toned, bool last, bool no_tones, std::size_t length,
                    std::vector<Syllable>& found) {
        bool finished = toned;
        if (!toned && !feed(syllable, ' ', &finished)) return;
        const std::optional<std::string> pinyin = zhuyin_to_pinyin(syllable.symbols());
        const std::uint32_t id = pinyin ? dict_->syllable_to_id(*pinyin) : UINT32_MAX;
        if (id == UINT32_MAX) return;
        // Any syllable may be neutral (個 ㄍㄜ˙), another tone must exist (ㄋㄩ has no first).
        const bool exists = syllable.tone == 5 || (tones_of(*pinyin, id) & (1u << (syllable.tone - 1)));
        if (!exists && (toned || !no_tones)) return;
        const std::uint8_t tone = toned                            ? static_cast<std::uint8_t>(syllable.tone)
                                  : exists && last && space_after_ ? kSpaceTone
                                                                   : 0;
        found.push_back({length, *pinyin, id, tone, dachen_keys(syllable.symbols(), syllable.tone)});
    }

    // The tones some character of the syllable takes (ZhuyinTones' bits).
    std::uint8_t tones_of(const std::string& pinyin, std::uint32_t id) {
        if (tones_ == nullptr) return 0xFF;
        const auto [kept, added] = syllable_tones_.emplace(id, std::uint8_t{0});
        if (added) {
            SpanLookupLimits limits = limits_;
            limits.max_candidates_per_range = 512;
            for (const Candidate& character : lookup({id}, limits).second) {
                kept->second |= tones_->tones(character.text, pinyin);
            }
        }
        return kept->second;
    }

    struct Word {
        double score = kNone;  // of the most frequent word of the syllables
        bool longer = false;   // some word begins with them
    };
    const Word& word_of(const std::vector<std::uint32_t>& ids) {
        const std::string key(reinterpret_cast<const char*>(ids.data()), ids.size() * sizeof(std::uint32_t));
        if (const auto kept = words_.find(key); kept != words_.end()) return kept->second;
        if (words_.size() >= kMaxCachedWords) words_.clear();
        const auto [longer, found] = lookup(ids, limits_);
        Word word;
        word.longer = longer;
        for (const Candidate& candidate : found) {
            const int frequency = candidate.source_frequency > 0 ? candidate.source_frequency : candidate.frequency;
            if (frequency > 0) word.score = (std::max)(word.score, std::log10(frequency) - log_total_);
        }
        return words_.emplace(key, word).first->second;
    }

    std::pair<bool, std::vector<Candidate>> lookup(const std::vector<std::uint32_t>& ids, const SpanLookupLimits& limits) const {
        std::vector<Candidate> found;
        SpanLookupStats stats;
        const bool longer = dict_->lookup_exact_span(ids, 0, ids.size(), limits, QueryDeadline{}, found, stats);
        return {longer, std::move(found)};
    }

    // ---- English ----

    bool listed(const std::string& word) const {
        return (english_ != nullptr && english_->contains(word)) || mixed_english_.count(word) > 0;
    }

    // log10 P of the letters as an English word.
    double english(const std::string& word) {
        const double unknown = options_.unknown_english + options_.unknown_english_letter * static_cast<double>(word.size());
        if (!listed(word)) return unknown;
        if (english_scores_.size() >= kMaxCachedWords) english_scores_.clear();
        const auto [kept, added] = english_scores_.emplace(word, 0.0);
        if (added) {
            kept->second = unknown;
            if (const auto mixed = mixed_english_.find(word); mixed != mixed_english_.end()) {
                kept->second = (std::max)(kept->second, mixed->second);
            }
            if (english_ != nullptr && english_->contains(word)) {
                const std::vector<EnglishWord> found = english_->lookup(word, 1, std::numeric_limits<int>::max());
                if (!found.empty()) kept->second = (std::max)(kept->second, found.front().score / 100.0 - 9.0);
            }
        }
        return kept->second;
    }

    // ---- units ----

    // Whether a piece that reads both ways is Chinese; `differs`: the model would see a difference. The closest piece is
    // the chunk's doubt, and the one a flipped chunk reads the other way.
    bool reads_chinese(double margin, bool differs) {
        if (differs && (!chunk_.margin || std::abs(margin) < std::abs(*chunk_.margin))) chunk_.margin = margin;
        return (margin > 0.0) != (differs && flip_ && *flip_ == margin);
    }

    void add_path(const Path& path, std::size_t begin) {
        for (const Path::Step& step : path.steps) {
            add(step.kind, begin + step.begin, begin + step.end);
            if (step.kind != MixedUnit::Kind::kSyllable) continue;
            MixedUnit& unit = chunk_.units.back();
            unit.reading = step.syllable.reading;
            unit.tone = step.syllable.tone;
            unit.model = step.syllable.model;
            if (scheme_ == MixedScheme::kZhuyin) unit.engine = unit.reading;
        }
    }

    std::size_t add_symbol(std::size_t at) {
        const std::size_t length = character_length(text_, at);
        add(MixedUnit::Kind::kSymbol, at, at + length);
        // 注音 rows were trained with the punctuation itself: its keys are symbols there.
        if (scheme_ != MixedScheme::kZhuyin) chunk_.units.back().model = mixed_punctuation_key(chunk_.units.back().reading);
        return length;
    }

    void add(MixedUnit::Kind kind, std::size_t begin, std::size_t end) {
        MixedUnit unit;
        unit.kind = kind;
        unit.begin = begin;
        unit.end = end;
        unit.reading = unit.engine = text_.substr(begin, end - begin);
        unit.model = kind == MixedUnit::Kind::kEnglish || kind == MixedUnit::Kind::kNumber ? model_text(unit.reading)
                                                                                           : unit.reading;
        chunk_.units.push_back(std::move(unit));
    }

    // Letters, digits and marks apart, as the model's training rows have them; 注音 and 粵拼 rows have them whole, only
    // 10:30 is cut there (英文 rows are as 全拼's).
    std::string model_text(const std::string& typed) const {
        const bool apart = scheme_ != MixedScheme::kZhuyin && scheme_ != MixedScheme::kJyutping;
        const auto sort_of = [](char c) { return is_letter(c) ? 1 : is_digit(c) ? 2 : 0; };
        std::string out;
        for (std::size_t i = 0; i < typed.size(); ++i) {
            const bool edge = apart ? sort_of(typed[i]) == 0 || sort_of(typed[i]) != sort_of(typed[i - (i > 0)])
                                    : typed[i] == ':' || typed[i - (i > 0)] == ':';
            if (i > 0 && edge) out += ' ';
            out += typed[i];
        }
        return out;
    }

    const MixedScheme scheme_;
    const PinyinResourceSet* const resources_;
    const Dict* const dict_;
    const EnglishLexicon* const english_;
    const std::unordered_map<std::string, double> mixed_english_ = load_mixed_english();
    const ZhuyinLayout* const layout_;
    const ZhuyinTones* const tones_;
    const MixedOptions options_;
    SpanLookupLimits limits_{0, 0, 0, 1};
    double log_total_ = 0.0;
    bool semicolon_ = false;

    // The chunk being read.
    Chunk chunk_;
    std::optional<double> flip_;  // the margin of the piece to read the other way
    std::string text_;
    bool space_before_ = false, space_after_ = false;

    // A key changes one chunk of the line: the others are not read again.
    std::unordered_map<std::string, Chunk> chunks_;
    std::unordered_map<std::string, Word> words_;
    std::unordered_map<std::string, double> english_scores_;
    std::unordered_map<std::uint32_t, std::uint8_t> syllable_tones_;
};

MixedKeyReader::MixedKeyReader(MixedScheme scheme, const PinyinResourceSet* resources, Dict* dict,
                               const EnglishLexicon* english, const ZhuyinLayout* layout, const ZhuyinTones* tones,
                               const MixedOptions& options)
    : impl_(std::make_unique<Impl>(scheme, resources, dict, english, layout, tones, options)) {}
MixedKeyReader::~MixedKeyReader() = default;
MixedKeyReader::MixedKeyReader(MixedKeyReader&&) noexcept = default;
MixedKeyReader& MixedKeyReader::operator=(MixedKeyReader&&) noexcept = default;

MixedReading MixedKeyReader::read(const std::string& line, const std::vector<bool>& number_pad,
                                  const std::vector<std::size_t>& flipped) const {
    return impl_->read(line, number_pad, flipped);
}

std::string MixedKeyReader::shown(const std::string& line, const std::vector<bool>& number_pad,
                                  std::vector<std::size_t>* map) const {
    return impl_->shown(line, number_pad, map);
}

bool has_chinese(const MixedReading& reading) {
    return std::any_of(reading.units.begin(), reading.units.end(), [](const MixedUnit& unit) {
        return unit.kind == MixedUnit::Kind::kSyllable || unit.kind == MixedUnit::Kind::kInitial;
    });
}

namespace {

// The units as `written` gives them, joined as in the model's training.
template <typename Written>
std::string join_units(const MixedReading& reading, MixedScheme scheme, Written written) {
    const bool apart = scheme == MixedScheme::kPinyin || scheme == MixedScheme::kShuangpin || !has_chinese(reading);
    const auto syllable = [](const MixedUnit& unit) { return unit.kind == MixedUnit::Kind::kSyllable; };
    // It parts two syllables (xi'an): they are parted already, and the model takes it for an r (儿). Not in you're.
    const auto only_parts = [&](std::size_t i) {
        return scheme != MixedScheme::kZhuyin && reading.units[i].reading == "'" && i > 0 && i + 1 < reading.units.size() &&
               syllable(reading.units[i - 1]) && syllable(reading.units[i + 1]) && reading.units[i + 1].reading != "re" &&
               reading.units[i - 1].chunk == reading.units[i + 1].chunk;
    };
    std::string input;
    for (std::size_t i = 0; i < reading.units.size(); ++i) {
        const MixedUnit& unit = reading.units[i];
        if (only_parts(i)) continue;
        if (i > 0) {
            const MixedUnit& last = reading.units[i - 1];
            const bool wide = unit.chunk != last.chunk && (apart || (!syllable(last) && !syllable(unit)));
            input += wide ? "  " : " ";
        }
        input += written(unit);
    }
    return input;
}

}  // namespace

std::string mixed_model_input(const MixedReading& reading, MixedScheme scheme) {
    return join_units(reading, scheme, [](const MixedUnit& unit) { return unit.model; });
}

std::string mixed_plugin_input(const MixedReading& reading, MixedScheme scheme) {
    return join_units(reading, scheme, [](const MixedUnit& unit) {
        const bool chinese = unit.kind == MixedUnit::Kind::kSyllable || unit.kind == MixedUnit::Kind::kInitial;
        if (!chinese || unit.tone == 0) return unit.reading;
        return unit.reading + std::to_string(unit.tone == kSpaceTone ? 1 : static_cast<int>(unit.tone));
    });
}

std::string mixed_punctuation_key(const std::string& character) {
    static const std::unordered_map<std::string, std::string> keys = {
        {"，", ","}, {"。", "."}, {"？", "?"}, {"！", "!"}, {"：", ":"}, {"；", ";"}, {"、", "\\"}, {"“", "\""},
        {"”", "\""}, {"（", "("}, {"）", ")"}, {"《", "<"}, {"》", ">"}, {"【", "["}, {"】", "]"}, {"…", "^"},
        {"‘", "'"}, {"’", "'"}, {"—", "_"}, {"～", "~"}, {"·", "`"}, {"「", "["}, {"」", "]"}};
    const auto found = keys.find(character);
    return found == keys.end() ? character : found->second;
}

}  // namespace cxxime
