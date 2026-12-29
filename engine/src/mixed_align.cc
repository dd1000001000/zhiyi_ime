// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 混输: the model's sentence beside the typed keys (mixed_align.h).
//
// The cheapest way to give every character of the sentence its keys: a Chinese character takes the letters of one
// syllable (whole, its beginning, or with a slip), any other character its own key. Characters that share a unit stay
// together, and Chinese that was typed without spaces is cut into the likeliest words (word_counts.h).

#include <cxxime/mixed_align.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <tuple>

#include <cxxime/dict.h>
#include <cxxime/hant_forms.h>
#include <cxxime/kept_signs.h>
#include <cxxime/query_budget.h>
#include <cxxime/word_gap.h>

namespace cxxime {
namespace {

using Kind = MixedUnit::Kind;

constexpr double kBeginning = 0.1;       // the keys are the beginning of the character's syllable
constexpr double kFuzzy = 0.01;          // 模糊音: another syllable the keys stand for; the typed one goes first
constexpr double kSlip = 0.5;            // and one more for each letter that differs
constexpr double kNoKeys = 1.5;          // a Chinese character nobody typed
constexpr double kOtherKey = 1.2;        // a character on the key of another
constexpr double kOneMissing = 1.0;      // a key that made nothing, any other character nobody typed
constexpr double kLink = 0.1;            // what the model changed in a link, an address or a path: that is put back as typed
constexpr double kUnknownWord = -9.0;    // log10 P of a character the dictionary does not have
constexpr double kListedWord = -6.0;     // at least that of a word of the user's lists that the dictionary has
constexpr std::size_t kMaxSyllable = 6;  // letters
constexpr std::ptrdiff_t kShortLine = 4;  // Chinese characters, as many as a word has
constexpr std::size_t kMaxWordCharacters = 8;       // of the list
constexpr std::size_t kMaxOwnWordCharacters = 32;  // the user's own: a sentence of 我的词表

bool is_digit(char32_t c) { return c >= '0' && c <= '9'; }
bool is_letter(char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool is_syllable(const MixedUnit& unit) { return unit.kind == Kind::kSyllable || unit.kind == Kind::kInitial; }
bool is_apostrophe(const MixedUnit& unit) { return unit.kind == Kind::kSymbol && unit.reading == "'"; }
// Put back as typed, whatever the model made of it.
bool is_kept(const MixedUnit& unit) {
    return unit.kind == Kind::kNumber || unit.kind == Kind::kRaw || (unit.kind == Kind::kSymbol && !is_apostrophe(unit));
}

// The key a character is typed with: small letters, half width, , for ，.
char32_t key_of(const std::string& character) {
    const std::string key = mixed_punctuation_key(character);
    std::size_t at = 0;
    char32_t c = key.empty() ? 0 : utf8_code_point_at(key, &at);
    if (c >= 0xFF01 && c <= 0xFF5E) c -= 0xFEE0;
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

struct Character {  // of the sentence
    std::string text;
    std::size_t begin = 0, end = 0;  // bytes of the sentence
    bool han = false;
    bool space_before = false;
    char32_t key = 0;
    std::size_t first = 0, last = 0;  // the keys it took, [first, last)
    bool plain = false;               // 注音: one of the keys of a syllable, written as they are (T3)
    bool link = false;                // in the place of a link, with a key of it or without
    std::string reading;              // han: the syllable it was typed as
};

std::vector<Character> characters_of(const std::string& text) {
    std::vector<Character> characters;
    bool space = false;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t begin = at;
        const char32_t c = utf8_code_point_at(text, &at);
        if (c <= ' ' || c == 0x3000) {
            space = true;
            continue;
        }
        std::string character = text.substr(begin, at - begin);
        const char32_t key = key_of(character);
        characters.push_back({std::move(character), begin, at, is_han(c), space, key});
        space = false;
    }
    return characters;
}

struct Keys {
    std::vector<char32_t> keys;
    std::vector<std::size_t> unit;   // of each key
    std::vector<std::size_t> begin;  // the first key of each unit, and the end
};

Keys keys_of(const MixedReading& reading) {
    Keys keys;
    for (std::size_t i = 0; i < reading.units.size(); ++i) {
        const MixedUnit& unit = reading.units[i];
        keys.begin.push_back(keys.keys.size());
        // The model was shown another number where the typed one spells 注音 (mixed_keys.cc).
        const std::string& typed = unit.kind == Kind::kNumber ? unit.model : unit.reading;
        for (std::size_t at = 0; at < typed.size();) {
            const std::size_t from = at;
            utf8_code_point_at(typed, &at);
            if (typed[from] == ' ') continue;
            keys.keys.push_back(key_of(typed.substr(from, at - from)));
            keys.unit.push_back(i);
        }
    }
    keys.begin.push_back(keys.keys.size());
    return keys;
}

// The letters to change, add or leave out to make one of the other.
std::size_t letters_apart(std::string_view a, std::string_view b) {
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t before = row[0]++;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t changed = before + (a[i - 1] != b[j - 1]);
            before = row[j];
            row[j] = (std::min)({row[j] + 1, row[j - 1] + 1, changed});
        }
    }
    return row.back();
}

class Aligner {
public:
    Aligner(const MixedReading& reading, const std::string& line, const Keys& keys, MixedScheme scheme,
            const CharReadings& readings)
        : reading_(reading), keys_(keys), scheme_(scheme), readings_(readings) {
        if (scheme != MixedScheme::kZhuyin) return;
        // The digits are keys of 注音, so T3 may have been read as ㄔˇ. The model saw the keys and can tell; not where
        // another layout typed them (it saw 大千's).
        for (const MixedUnit& unit : reading.units) {
            const std::string typed = line.substr(unit.begin, unit.end - unit.begin);
            plain_.push_back(is_syllable(unit) && typed == unit.model ? characters_of(typed) : std::vector<Character>());
        }
    }

    // Gives each character its keys; the cost.
    double align(std::vector<Character>& characters) {
        const std::size_t width = keys_.keys.size() + 1;
        steps_.assign((characters.size() + 1) * width, {});
        steps_[0].cost = 0.0;
        for (std::size_t j = 0; j <= characters.size(); ++j) {
            row_ = j * width;
            next_ = row_ + width;
            for (std::size_t i = 0; i < width; ++i) {
                if (steps_[row_ + i].cost == kFar) continue;
                if (i + 1 < width) {  // a key that made nothing; ' only parts syllables
                    const bool nothing = is_apostrophe(reading_.units[keys_.unit[i]]);
                    offer(row_ + i + 1, row_ + i, nothing ? 0.0 : in_link(i) ? kLink : kOneMissing, nullptr);
                }
                if (j == characters.size()) continue;
                if (in_link(i)) {
                    const bool same = keys_.keys[i] == characters[j].key;
                    offer(next_ + i + 1, row_ + i, same ? 0.0 : kLink, nullptr, true);
                }
                if (in_link(i) || (i > 0 && in_link(i - 1))) offer(next_ + i, row_ + i, kLink, nullptr, true);
                if (!plain_.empty()) plain(characters, j, i);
                if (characters[j].han) han(characters[j], i);
                else other(characters[j], i);
            }
        }
        std::size_t at = steps_.size() - 1;
        const double cost = steps_[at].cost;
        while (at > 0) {
            const Step& step = steps_[at];
            for (std::size_t j = step.from / width; j < at / width; ++j) {
                Character& character = characters[j];
                character.first = step.from % width;
                character.last = at % width;
                character.plain = step.plain;
                character.link = step.link;
                if (step.reading != nullptr) character.reading = *step.reading;
            }
            at = step.from;
        }
        return cost;
    }

private:
    static constexpr double kFar = std::numeric_limits<double>::infinity();
    struct Step {
        double cost = kFar;
        std::size_t from = 0;
        const std::string* reading = nullptr;
        bool plain = false, link = false;
    };

    bool in_link(std::size_t key) const { return key < keys_.keys.size() && reading_.units[keys_.unit[key]].kind == Kind::kRaw; }

    // The characters from j on are the keys of the syllable that begins at key i.
    void plain(const std::vector<Character>& characters, std::size_t j, std::size_t i) {
        if (i >= keys_.keys.size() || i != keys_.begin[keys_.unit[i]]) return;
        const std::vector<Character>& typed = plain_[keys_.unit[i]];
        if (typed.empty() || typed.size() > characters.size() - j) return;
        const bool same = std::equal(typed.begin(), typed.end(), characters.begin() + static_cast<std::ptrdiff_t>(j),
                                     [](const Character& a, const Character& b) { return !b.han && a.key == b.key; });
        if (!same) return;
        const std::size_t width = keys_.keys.size() + 1;
        const std::size_t to = (j + typed.size()) * width + keys_.begin[keys_.unit[i] + 1];
        offer(to, row_ + i, 0.0, nullptr);
        if (steps_[to].from == row_ + i) steps_[to].plain = true;
    }

    void offer(std::size_t to, std::size_t from, double cost, const std::string* reading, bool link = false) {
        if (steps_[from].cost + cost < steps_[to].cost) steps_[to] = {steps_[from].cost + cost, from, reading, false, link};
    }

    void other(const Character& character, std::size_t i) {
        offer(next_ + i, row_ + i, kOneMissing, nullptr);
        if (i < keys_.keys.size()) {
            offer(next_ + i + 1, row_ + i, keys_.keys[i] == character.key ? 0.0 : kOtherKey, nullptr);
        }
    }

    void han(const Character& character, std::size_t i) {
        const std::vector<std::string>* readings = readings_.find(character.text);
        offer(next_ + i, row_ + i, kNoKeys, readings != nullptr ? &readings->front() : nullptr);
        if (i >= keys_.keys.size()) return;
        const std::size_t first = keys_.unit[i], rest = keys_.begin[first + 1] - i;
        const MixedUnit& unit = reading_.units[first];
        if (!is_syllable(unit) && unit.kind != Kind::kEnglish) return;
        const std::string letters = letters_from(i);
        if (readings == nullptr) {  // a character the dictionary does not have reads as anything
            if (i == keys_.begin[first] && rest <= kMaxSyllable) {
                offer(next_ + i + rest, row_ + i, kSlip, unit.kind == Kind::kSyllable ? &unit.reading : nullptr);
            }
            return;
        }
        for (const std::string& reading : *readings) {
            if (i == keys_.begin[first] && std::find(unit.fuzzy.begin(), unit.fuzzy.end(), reading) != unit.fuzzy.end()) {
                offer(next_ + i + rest, row_ + i, kFuzzy, &reading);
            }
            // The syllable itself, also where the letters were cut in another way (xi an, xian).
            if (letters.compare(0, reading.size(), reading) == 0) {
                offer(next_ + i + reading.size(), row_ + i, 0.0, &reading);
                continue;
            }
            // Several initials are often one unit (gd); a syllable is taken whole.
            const bool whole = unit.kind == Kind::kSyllable;
            const std::size_t most = scheme_ == MixedScheme::kZhuyin ? kMaxSyllable : letters.size();  // its keys are digits too
            if (whole && i != keys_.begin[first]) continue;
            for (std::size_t length = whole ? rest : 1; length <= (std::min)(rest, most); ++length) {
                const std::string typed = letters.substr(0, length);
                const bool begins = reading.compare(0, length, typed) == 0;
                if (!begins && length < rest) continue;
                offer(next_ + i + length, row_ + i,
                      begins ? kBeginning : kSlip + static_cast<double>(letters_apart(reading, typed)), &reading);
            }
        }
    }

    // The letters a syllable can be made of from key i on: not over a space, but 注音's is a tone.
    std::string letters_from(std::size_t i) const {
        std::string letters;
        const std::size_t chunk = reading_.units[keys_.unit[i]].chunk;
        for (; i < keys_.keys.size() && letters.size() < kMaxSyllable; ++i) {
            const MixedUnit& unit = reading_.units[keys_.unit[i]];
            if (!is_letter(keys_.keys[i]) || (unit.chunk != chunk && scheme_ != MixedScheme::kZhuyin)) break;
            letters += static_cast<char>(keys_.keys[i]);
        }
        return letters;
    }

    const MixedReading& reading_;
    const Keys& keys_;
    const MixedScheme scheme_;
    const CharReadings& readings_;
    std::vector<std::vector<Character>> plain_;  // of each unit: a syllable's keys as they are; empty: not to be taken so
    std::vector<Step> steps_;                    // characters x keys
    std::size_t row_ = 0, next_ = 0;
};

// The links the model wrote with a space between them and the Chinese beside them.
std::vector<std::string> links_apart(const std::string& text) {
    std::vector<std::string> links;
    bool after_han = false;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = at;
        while (end < text.size() && text[end] > ' ' && text[end] <= '~') ++end;
        const std::string run = text.substr(at, end - at);
        at = end;
        const char32_t next = at < text.size() ? utf8_code_point_at(text, &at) : 0;
        if (!after_han && !is_han(next) && is_link(run)) links.push_back(run);
        after_han = is_han(next);
    }
    return links;
}

// The bytes [from, to) of a unit of letters or a link.
MixedUnit unit_part(const MixedUnit& unit, Kind kind, std::size_t from, std::size_t to) {
    MixedUnit part;
    part.kind = kind;
    part.begin = unit.begin + from;
    part.end = unit.begin + to;
    part.chunk = unit.chunk;
    part.reading = part.model = part.engine = unit.reading.substr(from, to - from);
    return part;
}

// Chinese typed right before or behind a link (shieric@outlook.com) was read as part of it, and Chinese with letters no list
// has (zaiagvkongzhi) as one word. The model's sentence tells where they part: the reading cut there, when every key is in
// the sentence and its Chinese is spelled by the keys.
std::optional<MixedReading> read_by_sentence(const MixedReading& reading, const std::string& line, const std::string& text,
                                             MixedScheme scheme, const CharReadings& readings) {
    const bool spelled = scheme == MixedScheme::kPinyin || scheme == MixedScheme::kJyutping;
    const bool link = std::any_of(reading.units.begin(), reading.units.end(), [](const MixedUnit& u) { return u.kind == Kind::kRaw; });
    std::vector<Character> characters = characters_of(text);
    const bool han = std::any_of(characters.begin(), characters.end(), [](const Character& c) { return c.han; });
    if (!spelled || !han || (has_chinese(reading) && !link)) return std::nullopt;

    const std::vector<std::string> links = links_apart(text);
    MixedReading apart;
    for (const MixedUnit& unit : reading.units) {
        const auto held = std::find_if(links.begin(), links.end(), [&](const std::string& written) {
            const std::size_t at = unit.kind == Kind::kRaw ? unit.reading.find(written) : std::string::npos;
            if (at == std::string::npos) return false;
            const std::string rest = unit.reading.substr(0, at) + unit.reading.substr(at + written.size());
            return rest.find('/') == std::string::npos;  // else it is a path the model broke apart
        });
        if (held == links.end()) {
            apart.units.push_back(unit);
            continue;
        }
        const std::size_t begin = unit.reading.find(*held), end = begin + held->size();
        if (begin > 0) apart.units.push_back(unit_part(unit, Kind::kEnglish, 0, begin));
        apart.units.push_back(unit_part(unit, Kind::kRaw, begin, end));
        if (end < unit.reading.size()) apart.units.push_back(unit_part(unit, Kind::kEnglish, end, unit.reading.size()));
    }
    const Keys keys = keys_of(apart);
    if (Aligner(apart, line, keys, scheme, readings).align(characters) >= kOneMissing) return std::nullopt;

    MixedReading cut;
    cut.doubts = reading.doubts;
    for (std::size_t i = 0; i < apart.units.size(); ++i) {
        const MixedUnit& unit = apart.units[i];
        const std::size_t first = keys.begin[i], last = keys.begin[i + 1];
        std::size_t at = first;
        for (const Character& c : characters) {
            if (unit.kind != Kind::kEnglish || !c.han || c.first == c.last || c.first < first || c.last > last) continue;
            if (c.first > at) cut.units.push_back(unit_part(unit, Kind::kEnglish, at - first, c.first - first));
            MixedUnit typed = unit_part(unit, Kind::kInitial, c.first - first, c.last - first);
            if (typed.reading == c.reading) typed.kind = Kind::kSyllable;
            cut.units.push_back(std::move(typed));
            at = c.last;
        }
        if (at == first) cut.units.push_back(unit);
        else if (at < last) cut.units.push_back(unit_part(unit, Kind::kEnglish, at - first, last - first));
    }
    return cut;
}

// Every key of a short line stands in the sentence as it was typed, and there is still more: Chinese nobody typed (biao zhi ->
// 标志着), or letters added to the only syllable (le -> LED). Beside others these may finish an English word (BAO ho -> BAO
// house), and beside a wrong or a missing key what is added may put it right. In a longer line one character too many is
// better than the engine's sentence for all of it. `cost`: of the alignment.
bool adds_to_right_keys(const std::vector<Character>& characters, const std::vector<MixedUnit>& units, double cost) {
    const auto typed = [](const Character& c) { return c.han && c.first != c.last; };
    if (std::count_if(characters.begin(), characters.end(), typed) > kShortLine) return false;
    const bool one_syllable = units.size() == 1 && units[0].kind == Kind::kSyllable;
    bool adds = false;
    for (const Character& c : characters) {
        if (c.first != c.last || c.link) continue;
        cost -= c.han ? kNoKeys : kOneMissing;
        adds = adds || c.han || (one_syllable && is_letter(c.key));
    }
    return adds && cost < kBeginning;
}

// Units that cannot be told apart, and what they made.
struct Cell {
    enum class Sort { kLost, kHan, kEnglish, kNumber, kRaw, kSymbol };
    std::size_t first = 0, last = 0;  // units, [first, last)
    std::vector<const Character*> characters;
    Sort sort = Sort::kLost;
    bool is(Sort wanted) const { return sort == wanted; }
    bool word() const { return sort == Sort::kHan || sort == Sort::kEnglish; }
};

std::vector<Cell> cells_of(const MixedReading& reading, const Keys& keys, const std::vector<Character>& characters) {
    std::vector<Cell> cells;
    std::size_t unit = 0;  // the next one no cell has
    const auto skip_to = [&](std::size_t end) {
        for (; unit < end; ++unit) cells.push_back({unit, unit + 1});
    };
    for (const Character& character : characters) {
        if (character.first == character.last) continue;
        const std::size_t first = keys.unit[character.first], last = keys.unit[character.last - 1] + 1;
        skip_to(first);
        if (first < unit) cells.back().last = (std::max)(cells.back().last, last);
        else cells.push_back({first, last});
        cells.back().characters.push_back(&character);
        unit = (std::max)(unit, last);
    }
    skip_to(reading.units.size());

    for (Cell& cell : cells) {
        const Kind kind = reading.units[cell.first].kind;
        const bool han = std::any_of(cell.characters.begin(), cell.characters.end(), [](auto* c) { return c->han; });
        cell.sort = kind == Kind::kSymbol          ? Cell::Sort::kSymbol
                    : kind == Kind::kNumber        ? Cell::Sort::kNumber
                    : kind == Kind::kRaw           ? Cell::Sort::kRaw
                    : cell.characters.empty()      ? Cell::Sort::kLost
                    : han                          ? Cell::Sort::kHan
                                                   : Cell::Sort::kEnglish;
    }

    // What the model wrote without a key goes with the word before it, else with the one after it. A mark, or a word
    // between two numbers, that nobody typed is left out, and what stands in the place of a sign (20㎡ -> 20亩).
    for (std::size_t i = 0; i < characters.size(); ++i) {
        const Character& extra = characters[i];
        if (extra.first != extra.last || extra.link || (!extra.han && !is_letter(extra.key))) continue;
        std::size_t next = i + 1;
        while (next < characters.size() && characters[next].first == characters[next].last) ++next;
        std::size_t first = i;
        while (first > 0 && characters[first - 1].first == characters[first - 1].last) --first;
        // The keys around it that made nothing.
        const std::size_t from = first > 0 ? characters[first - 1].last : 0;
        const std::size_t to = next < characters.size() ? characters[next].first : keys.keys.size();
        const auto place = [&](std::size_t key) { return keys.unit.begin() + static_cast<std::ptrdiff_t>(key); };
        if (std::any_of(place(from), place(to), [&](std::size_t lost) { return is_kept(reading.units[lost]); })) continue;
        const auto holds = [&](const Character* neighbour) {
            return std::find_if(cells.begin(), cells.end(), [&](const Cell& cell) {
                return std::find(cell.characters.begin(), cell.characters.end(), neighbour) != cell.characters.end();
            });
        };
        if (i > 0) {
            const auto before = holds(&characters[i - 1]);
            if (before != cells.end() && before->word()) {
                before->characters.insert(std::find(before->characters.begin(), before->characters.end(), &characters[i - 1]) + 1,
                                          &extra);
                continue;
            }
        }
        const auto after = next < characters.size() ? holds(&characters[next]) : cells.end();
        if (after != cells.end() && after->word()) {
            after->characters.insert(std::find(after->characters.begin(), after->characters.end(), &characters[next]), &extra);
        }
    }
    return cells;
}

std::string text_of(const std::vector<const Character*>& characters) {
    std::string text;
    for (std::size_t i = 0; i < characters.size(); ++i) {
        // Between two Chinese characters there is never one.
        if (i > 0 && characters[i]->space_before && !(characters[i]->han && characters[i - 1]->han)) text += ' ';
        text += characters[i]->text;
    }
    return text;
}

// One of the user's own words.
bool is_own(const std::string& text, const std::vector<std::string>& syllables, const Dict& dict, bool learned) {
    const std::vector<Candidate> own = dict.own_words_read_as(syllables, learned);
    return std::any_of(own.begin(), own.end(), [&](const Candidate& word) { return word.text == text; });
}

// log10 P of a word of the dictionary: without the list.
std::optional<double> dictionary_log_p(const std::string& text, const std::vector<std::string>& syllables, const Dict& dict,
                                       const CharReadings& readings) {
    std::vector<std::uint32_t> ids;
    for (const std::string& syllable : syllables) {
        ids.push_back(dict.syllable_to_id(syllable));
        if (ids.back() == UINT32_MAX) return std::nullopt;
    }
    SpanLookupLimits limits;
    limits.max_range_queries = limits.max_entry_scans = limits.max_results = std::numeric_limits<std::uint32_t>::max();
    limits.max_candidates_per_range = 1024;
    std::vector<Candidate> found;
    SpanLookupStats stats;
    dict.lookup_exact_span(ids, 0, ids.size(), limits, QueryDeadline{}, found, stats);
    const std::shared_ptr<const HantForms> forms = dict.hant_forms();
    const std::string shown = forms ? forms->shown(text) : text;
    std::optional<double> best;
    for (const Candidate& word : found) {
        if (word.text != text && word.text != shown) continue;
        best = (std::max)(best.value_or(kUnknownWord), std::log10((std::max)(1, word.source_frequency)) - readings.log_total());
    }
    return best;
}

// Where Chinese typed without spaces is cut: into the likeliest words, those only the user has whole. The pieces after
// which a word ends.
std::vector<std::size_t> word_ends(const std::vector<MixedPiece>& pieces, const Dict& dict, const CharReadings& readings,
                                   const MixedWords& words) {
    struct Best {
        double score = -std::numeric_limits<double>::infinity();
        std::size_t from = 0;
    };
    std::vector<Best> best(pieces.size() + 1);
    best[0].score = 0.0;
    for (std::size_t from = 0; from < pieces.size(); ++from) {
        std::string text, listed;  // as written, and in the forms of the list
        std::vector<std::string> syllables;
        for (std::size_t to = from + 1; to <= pieces.size(); ++to) {
            const MixedPiece& piece = pieces[to - 1];
            text += piece.text;
            if (words.list) listed += words.list->in_list_forms(piece.text);
            syllables.insert(syllables.end(), piece.syllables.begin(), piece.syllables.end());
            if (to > from + 1 && syllables.size() > kMaxOwnWordCharacters) break;
            std::optional<double> score;
            if (syllables.size() <= kMaxWordCharacters) {
                score = words.list ? words.list->log_p(listed) : dictionary_log_p(text, syllables, dict, readings);
            }
            // The list has no words with letters in them (U盘).
            if (!score && words.list && std::any_of(text.begin(), text.end(), [](char c) { return is_letter(c); })) {
                score = dictionary_log_p(text, syllables, dict, readings);
            }
            if (syllables.size() > 1 && is_own(text, syllables, dict, words.learned)) {
                // One the dictionary has too may be 我的: it stays whole unless its parts are far likelier.
                const bool known = dictionary_log_p(text, syllables, dict, readings).has_value();
                score = known ? (std::max)(score.value_or(kListedWord), kListedWord) : 0.0;
            }
            if (!score && (to == from + 1 || syllables.size() == 1)) score = kUnknownWord;
            if (score && best[from].score + *score > best[to].score) best[to] = {best[from].score + *score, from};
        }
    }
    std::vector<std::size_t> ends;
    for (std::size_t at = pieces.size(); at > 0; at = best[at].from) ends.push_back(at);
    std::reverse(ends.begin(), ends.end());
    return ends;
}

std::vector<MixedPiece> part_of(const std::vector<MixedPiece>& pieces, std::size_t first, std::size_t last) {
    return {pieces.begin() + static_cast<std::ptrdiff_t>(first), pieces.begin() + static_cast<std::ptrdiff_t>(last)};
}

// A mark as it was typed, in the width of the text before it.
std::string typed_mark(const std::string& typed, bool after_han) {
    if (!after_han || typed.size() != 1) return typed;
    static const std::unordered_map<char, const char*> marks = {{',', "，"}, {'.', "。"}, {'?', "？"}, {'!', "！"},
                                                                {':', "："}, {';', "；"}, {'\\', "、"}, {'(', "（"},
                                                                {')', "）"}, {'<', "《"}, {'>', "》"}, {'^', "…"},
                                                                {'_', "—"}, {'`', "·"}};
    const auto found = marks.find(typed[0]);
    return found == marks.end() ? typed : found->second;
}

bool same_letters(const std::string& text, const std::string& typed) {
    std::vector<char32_t> a, b;
    for (const Character& c : characters_of(text)) a.push_back(c.key);
    for (const Character& c : characters_of(typed)) b.push_back(c.key);
    return a == b;
}

// A letter or a digit.
bool is_word_end(const TextEdge& edge) { return is_letter(edge.ch) || is_digit(edge.ch); }

bool has_capital(const std::string& text) {
    return std::any_of(text.begin(), text.end(), [](char c) { return c >= 'A' && c <= 'Z'; });
}

// The typed word with the capitals of the model's, when the user typed none.
std::string with_capitals_of(const std::string& text, std::string typed) {
    const auto upper = [](char c) { return c >= 'A' && c <= 'Z'; };
    const auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
    if (has_capital(typed)) return typed;
    const bool all = std::count_if(text.begin(), text.end(), upper) > 1 && std::none_of(text.begin(), text.end(), lower);
    const std::size_t count = all ? typed.size() : !text.empty() && upper(text[0]) ? 1 : 0;
    for (std::size_t i = 0; i < count && i < typed.size(); ++i) {
        if (lower(typed[i])) typed[i] = static_cast<char>(typed[i] - 'a' + 'A');
    }
    return typed;
}

// The two brackets of a pair are of one width: that of the first.
void pair_brackets(std::vector<MixedGroup>* groups) {
    std::vector<std::string> closing;  // of the open ones
    for (MixedGroup& group : *groups) {
        if (!group.symbol) continue;
        if (group.text == "(" || group.text == "（") closing.push_back(group.text == "(" ? ")" : "）");
        if ((group.text == ")" || group.text == "）") && !closing.empty()) {
            group.text = closing.back();
            closing.pop_back();
        }
    }
}

struct LeastLikely {
    double probability = 1.0;
    std::size_t token = 0;
};

// The least likely token of the text at bytes [begin, end); 1 when the tokens are not of this text.
LeastLikely least_likely(const MixedWritten& written, std::size_t begin, std::size_t end) {
    LeastLikely least;
    std::size_t at = 0;
    for (std::size_t i = 0; i < written.tokens.size(); ++i) {
        const auto& [text, probability] = written.tokens[i];
        if (at < end && at + text.size() > begin && probability < least.probability) least = {probability, i};
        at += text.size();
    }
    return at == written.text.size() ? least : LeastLikely{};
}

}  // namespace

std::shared_ptr<const CharReadings> CharReadings::of(const Dict& dict, const PinyinResourceSet&) {
    const CandidateStoreView store = dict.candidate_store();
    const std::shared_ptr<const HantForms> forms = dict.hant_forms();
    struct Kept {
        std::uint64_t dictionary = 0;
        std::shared_ptr<const HantForms> forms;
        std::shared_ptr<const CharReadings> readings;
    };
    static std::mutex mutex;
    static std::vector<Kept> kept;  // the newest last; one for each script and method in use
    const std::lock_guard<std::mutex> lock(mutex);
    for (const Kept& entry : kept) {
        if (entry.dictionary == store.fingerprint && entry.forms == forms) return entry.readings;
    }

    auto made = std::make_shared<CharReadings>();
    double total = 0.0;
    for (std::uint32_t i = 0; i < store.entry_count; ++i) {
        const CandidateStoreEntry& entry = store.entries[i];
        total += (std::max)(0, entry.frequency);
        if (entry.text_len > 4 || !candidate_store_entry_valid(store, i)) continue;
        const std::string_view text(store.strings + entry.text_offset, entry.text_len);
        const std::string_view syllable(store.strings + entry.syllable_ids_offset, entry.syllable_ids_len);
        const auto add = [&](std::string_view shown) {
            std::size_t end = 0;
            const char32_t character = utf8_code_point_at(shown, &end);
            if (end != shown.size() || !is_han(character)) return;
            std::vector<std::string>& syllables = made->readings_[character];
            if (std::find(syllables.begin(), syllables.end(), syllable) == syllables.end()) syllables.emplace_back(syllable);
        };
        add(text);
        if (forms) add(forms->shown(text));
    }
    if (total > 0.0) made->log_total_ = std::log10(total);
    constexpr std::size_t kDictionaries = 4;
    if (kept.size() >= kDictionaries) kept.erase(kept.begin());
    kept.push_back({store.fingerprint, forms, made});
    return made;
}

const std::vector<std::string>* CharReadings::find(std::string_view character) const {
    if (character.empty()) return nullptr;
    std::size_t end = 0;
    const auto found = readings_.find(utf8_code_point_at(character, &end));
    return found != readings_.end() ? &found->second : nullptr;
}

std::optional<MixedSentence> align_mixed(const MixedReading& keys_alone, const std::string& line, const MixedWritten& written,
                                         MixedScheme scheme, Dict& dict, const CharReadings& readings,
                                         const MixedWords& words, const MixedMarks& marks) {
    const std::optional<MixedReading> by_sentence = read_by_sentence(keys_alone, line, written.text, scheme, readings);
    const MixedReading& reading = by_sentence ? *by_sentence : keys_alone;
    const std::vector<MixedUnit>& units = reading.units;
    std::vector<Character> characters = characters_of(written.text);
    if (characters.empty() || units.empty()) return std::nullopt;
    const bool english = scheme == MixedScheme::kEnglish;  // words, marks and spaces are the keys, whatever the model wrote
    const Keys keys = keys_of(reading);
    const double cost = Aligner(reading, line, keys, scheme, readings).align(characters);
    if (cost > static_cast<double>(units.size())) return std::nullopt;
    // A unit of 注音 may hold the keys of two syllables (5u: 之一); in English the words are the keys anyway.
    if (scheme != MixedScheme::kZhuyin && !english && adds_to_right_keys(characters, units, cost)) return std::nullopt;
    // No number may be lost, added or changed; the digits of a syllable's keys were compared with these already, and a link
    // is put back as typed.
    std::u32string typed_digits, written_digits;
    for (std::size_t i = 0; i < keys.keys.size(); ++i) {
        if (is_digit(keys.keys[i]) && units[keys.unit[i]].kind != Kind::kRaw) typed_digits += keys.keys[i];
    }
    for (const Character& c : characters) {
        if (is_digit(c.key) && !c.plain && !c.link) written_digits += c.key;
    }
    if (typed_digits != written_digits) return std::nullopt;

    const std::vector<Cell> cells = cells_of(reading, keys, characters);
    using Sort = Cell::Sort;
    MixedSentence sentence;
    sentence.reading = reading;
    std::vector<MixedGroup>& groups = sentence.groups;
    std::vector<LeastLikely> sure;  // of each group
    std::size_t waiting = 0;        // units that made nothing before the next word
    bool open = false;              // the group before takes what made nothing, and an English word that goes on (don't)

    // The units [cells[first].first, cells[last - 1].last) and what they made; `text`: instead of the model's.
    const auto add = [&](std::size_t first, std::size_t last, const std::string* text) {
        MixedGroup group;
        group.first = cells[first].first - waiting;
        group.count = cells[last - 1].last - group.first;
        waiting = 0;
        std::vector<const Character*> made;
        for (std::size_t i = first; i < last; ++i) {
            made.insert(made.end(), cells[i].characters.begin(), cells[i].characters.end());
        }
        group.symbol = cells[first].is(Sort::kSymbol);
        group.text = text != nullptr ? *text : text_of(made);
        group.space_before = !made.empty() && made.front()->space_before;
        LeastLikely least;
        if (!made.empty() && text == nullptr) least = least_likely(written, made.front()->begin, made.back()->end);
        groups.push_back(std::move(group));
        sure.push_back(least);
    };
    const auto chunk = [&](std::size_t cell) { return units[cells[cell].first].chunk; };

    for (std::size_t i = 0; i < cells.size();) {
        const Cell& cell = cells[i];
        const MixedUnit& unit = units[cell.first];
        std::size_t end = i + 1;
        if (cell.is(Sort::kLost) && unit.kind == Kind::kEnglish) {  // a word is never left out
            const std::string typed = typed_text(units, cell.first - waiting, cell.first + 1, line, scheme);
            add(i, end, &typed);
            open = true;
        } else if (cell.is(Sort::kLost) || (is_apostrophe(unit) && cell.characters.empty() && !english)) {
            if (open) {
                groups.back().count = cell.last - groups.back().first;
            } else if (end < cells.size() && (cells[end].word() || cells[end].is(Sort::kLost))) {
                waiting += cell.last - cell.first;
            } else {
                std::string typed;
                for (std::size_t k = cell.first - waiting; k < cell.last; ++k) typed += units[k].engine;
                add(i, end, &typed);
            }
        } else if (cell.is(Sort::kSymbol)) {
            const bool han_before = !groups.empty() && !groups.back().text.empty() &&
                                    is_han(last_edge(groups.back().text, false).ch);
            const bool same = cell.characters.size() == 1 && cell.characters[0]->key == key_of(unit.reading);
            // && != >= are code, never ！ or 》.
            const auto beside = [&](std::size_t first) {
                return first + 2 <= line.size() && is_code_operator(line[first], line[first + 1]);
            };
            const bool code = beside(unit.begin) || (unit.begin > 0 && beside(unit.begin - 1));
            const std::string typed = english ? mixed_punctuation_key(unit.reading)
                                      : code  ? unit.reading
                                              : typed_mark(unit.reading, han_before);
            add(i, end, same && unit.reading.size() == 1 && !english && !code ? nullptr : &typed);
            open = false;
        } else if (cell.is(Sort::kNumber) || cell.is(Sort::kRaw)) {
            add(i, end, &unit.reading);
            open = false;
        } else if (cell.is(Sort::kEnglish)) {
            // Letters read one by one, and the two sides of an apostrophe, are one word when the model wrote them so.
            const auto joined = [&](std::size_t next) {
                const std::vector<const Character*>& wrote = cells[next].characters;
                return wrote.empty() ? english : !wrote.front()->space_before;
            };
            const auto goes_on = [&](std::size_t next) {
                return next < cells.size() && chunk(next) == chunk(i) && joined(next) &&
                       (cells[next].is(Sort::kEnglish) ||
                        (is_apostrophe(units[cells[next].first]) && next + 1 < cells.size() &&
                         cells[next + 1].is(Sort::kEnglish) && chunk(next + 1) == chunk(i) &&
                         joined(next + 1)));
            };
            while (goes_on(end)) ++end;
            // An English word keeps the letters and the capitals typed, unless the model made Chinese of it.
            std::vector<const Character*> made;
            for (std::size_t k = i; k < end; ++k) made.insert(made.end(), cells[k].characters.begin(), cells[k].characters.end());
            const bool letters = std::any_of(units.begin() + static_cast<std::ptrdiff_t>(cell.first),
                                             units.begin() + static_cast<std::ptrdiff_t>(cells[end - 1].last),
                                             [](const MixedUnit& u) { return u.kind == Kind::kEnglish; }) &&
                                 std::none_of(made.begin(), made.end(), [](const Character* c) { return c->han; });
            std::string typed = typed_text(units, cell.first, cells[end - 1].last, line, scheme);
            const std::string wrote = text_of(made);
            const bool changed = english ? wrote != typed : letters && (!same_letters(wrote, typed) || has_capital(typed));
            if (changed) typed = with_capitals_of(wrote, std::move(typed));
            add(i, end, changed ? &typed : nullptr);
            open = true;
        } else {
            const bool zhuyin = scheme == MixedScheme::kZhuyin;
            while (end < cells.size() && (cells[end].is(Sort::kHan) || cells[end].is(Sort::kLost)) &&
                   (zhuyin || chunk(end) == chunk(i))) {
                ++end;
            }
            std::vector<MixedPiece> pieces;
            std::vector<std::size_t> starts;  // the first cell of each; what made nothing goes with the one before it
            for (std::size_t k = i; k < end; ++k) {
                if (cells[k].is(Sort::kLost)) continue;
                MixedPiece piece;
                piece.space_before = cells[k].characters.front()->space_before;
                for (const Character* character : cells[k].characters) {
                    piece.text += character->text;
                    piece.syllables.push_back(character->reading);
                }
                piece.begin = units[cells[k].first].begin;
                pieces.push_back(std::move(piece));
                starts.push_back(k);
            }
            starts.push_back(end);
            for (std::size_t k = 0; k < pieces.size(); ++k) pieces[k].end = units[cells[starts[k + 1] - 1].last - 1].end;
            std::size_t from = 0;
            for (const std::size_t to : word_ends(pieces, dict, readings, words)) {
                add(starts[from], starts[to], nullptr);
                groups.back().pieces = part_of(pieces, from, to);
                from = to;
            }
            open = true;
        }
        i = end;
    }

    pair_brackets(&groups);
    std::vector<std::size_t> unsure;
    for (std::size_t i = 0; i < groups.size(); ++i) {
        MixedGroup& group = groups[i];
        group.begin = units[group.first].begin;
        group.end = units[group.first + group.count - 1].end;
        const bool typed_space = group.begin > 0 && line[group.begin - 1] == ' ';
        // Two words the user parted stay apart (INSERT INTO); beside Chinese and marks the model decides.
        const bool words = i > 0 && is_word_end(last_edge(groups[i - 1].text, true)) && is_word_end(first_edge(group.text, true));
        if (english || (typed_space && words)) group.space_before = typed_space;
        if (!group.pieces.empty()) {  // with what made nothing at its ends
            group.pieces.front().begin = group.begin;
            group.pieces.back().end = group.end;
        }
        const std::string typed = typed_text(units, group.first, group.first + group.count, line, scheme);
        // Letters as they were typed need no look.
        if (!group.symbol && sure[i].probability < marks.unsure && !same_letters(group.text, typed)) unsure.push_back(i);
    }
    std::stable_sort(unsure.begin(), unsure.end(), [&](std::size_t a, std::size_t b) {
        return std::tie(sure[a].probability, sure[a].token) < std::tie(sure[b].probability, sure[b].token);
    });
    // Words the model wrote as one token (我|的) are one doubt.
    int doubts = 0;
    for (std::size_t i = 0; i < unsure.size(); ++i) {
        if (i == 0 || sure[unsure[i]].token != sure[unsure[i - 1]].token) ++doubts;
        if (doubts > marks.max_marks) break;
        groups[unsure[i]].unsure = true;
        for (MixedPiece& piece : groups[unsure[i]].pieces) piece.unsure = true;
    }
    return sentence;
}

MixedGroup group_of(std::vector<MixedPiece> pieces) {
    MixedGroup group;
    group.begin = pieces.front().begin;
    group.end = pieces.back().end;
    group.space_before = pieces.front().space_before;
    group.fixed = true;
    for (const MixedPiece& piece : pieces) {
        group.text += piece.text;
        group.fixed = group.fixed && piece.fixed;
        group.unsure = group.unsure || (piece.unsure && !piece.fixed);
    }
    group.pieces = std::move(pieces);
    return group;
}

void cut_mixed(MixedSentence* sentence, const std::string& line, MixedScheme scheme, const Dict& dict,
               const CharReadings& readings, const MixedWords& words) {
    const auto chinese = [](const MixedGroup& group) {
        return !group.pieces.empty() && std::none_of(group.pieces.begin(), group.pieces.end(),
                                                     [](const MixedPiece& piece) { return piece.syllables.empty(); });
    };
    // A space or a ' typed there; 注音's space is a tone.
    const auto parted = [&](const MixedPiece& piece) {
        return words.typed_borders && scheme != MixedScheme::kZhuyin && piece.begin > 0 &&
               (line[piece.begin - 1] == ' ' || line[piece.begin - 1] == '\'');
    };
    std::vector<MixedGroup> groups;
    std::vector<MixedPiece> pieces;  // an unbroken run of Chinese
    const auto cut = [&] {
        std::size_t from = 0;
        for (const std::size_t to : word_ends(pieces, dict, readings, words)) {
            groups.push_back(group_of(part_of(pieces, from, to)));
            from = to;
        }
        pieces.clear();
    };
    for (MixedGroup& group : sentence->groups) {
        if (!chinese(group)) {
            cut();
            group.changed = false;
            groups.push_back(std::move(group));
            continue;
        }
        for (MixedPiece& piece : group.pieces) {
            if (parted(piece)) cut();
            pieces.push_back(std::move(piece));
        }
    }
    cut();
    std::size_t unit = 0;
    for (MixedGroup& group : groups) {
        group.first = unit;
        while (unit < sentence->reading.units.size() && sentence->reading.units[unit].end <= group.end) ++unit;
        group.count = unit - group.first;
    }
    sentence->groups = std::move(groups);
}

void fit_space(std::vector<MixedGroup>* groups, std::size_t right, const std::string& was, const std::string& is,
               const std::string& line) {
    if (right == 0 || right >= groups->size()) return;
    const auto chinese = [](const std::string& text) { return is_han(first_edge(text, false).ch); };
    MixedGroup& next = (*groups)[right];
    const TextEdge end = last_edge((*groups)[right - 1].text, true), start = first_edge(next.text, true);
    if (end.english && start.english) {
        if (next.begin > 0 && line[next.begin - 1] == ' ') next.space_before = true;
    } else if (chinese(was) != chinese(is)) {
        next.space_before = word_gap(end, start);
    }
    if (!next.pieces.empty()) next.pieces.front().space_before = next.space_before;
}

std::string join_mixed(const std::vector<MixedGroup>& groups, std::size_t first, std::size_t last, bool space) {
    std::string text;
    for (std::size_t i = first; i < last && i < groups.size(); ++i) {
        const MixedGroup& group = groups[i];
        if (i > first && group.space_before) {
            const bool chinese = is_han(last_edge(groups[i - 1].text, false).ch) || is_han(first_edge(group.text, false).ch);
            if (space || !chinese) text += ' ';
        }
        text += group.text;
    }
    return text;
}

}  // namespace cxxime
