// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/word_scores.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <utility>

#include <cxxime/config.h>
#include <cxxime/dict.h>
#include <cxxime/segmentor.h>

namespace cxxime {

std::vector<Score> average_scores(const std::vector<Score>& a, const std::vector<Score>& b, double weight_b) {
    const bool same_length = a.size() == b.size();
    const auto has = [](const Score& score) { return score && std::isfinite(*score); };
    const auto in_a = [&](std::size_t i) { return has(a[i]); };
    const auto in_b = [&](std::size_t i) { return same_length && has(b[i]); };
    const auto in_both = [&](std::size_t i) { return in_a(i) && in_b(i); };
    // ln of the sum of p over the words `use` names; 0 when there are none.
    const auto ln_sum = [](const std::vector<Score>& scores, const auto& use) {
        double top = -std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < scores.size(); ++i) {
            if (use(i)) top = (std::max)(top, *scores[i]);
        }
        double sum = 0.0;
        for (std::size_t i = 0; i < scores.size(); ++i) {
            if (use(i)) sum += std::exp(*scores[i] - top);
        }
        return sum > 0.0 ? top + std::log(sum) : 0.0;
    };
    const double sum_a = ln_sum(a, in_both);
    const double sum_b = same_length ? ln_sum(b, in_both) : 0.0;
    std::vector<Score> out(a.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (in_both(i)) {
            const double p = (1.0 - weight_b) * std::exp(*a[i] - sum_a) + weight_b * std::exp(*b[i] - sum_b);
            out[i] = std::log((std::max)(p, 1e-300));
        } else if (in_a(i)) {
            out[i] = *a[i] - sum_a;
        } else if (in_b(i)) {
            out[i] = *b[i] - sum_b;
        }
    }
    const double all = ln_sum(out, [&](std::size_t i) { return out[i].has_value(); });
    for (Score& score : out) {
        if (score) *score -= all;
    }
    return out;
}

std::vector<Score> join_proposed(std::vector<ProposedWord>* pool, const std::vector<ProposedWord>& other) {
    constexpr double kNotProposed = -1000.0;  // ln p; finite, or it would be no opinion
    std::vector<Score> scores;
    for (const ProposedWord& word : *pool) {
        if (word.mark) continue;
        const auto same = std::find_if(other.begin(), other.end(), [&](const ProposedWord& one) { return one.text == word.text; });
        scores.push_back(same == other.end() ? Score(kNotProposed) : same->ln_p);
    }
    const std::size_t proposed = pool->size();
    for (const ProposedWord& word : other) {
        const auto end = pool->begin() + static_cast<std::ptrdiff_t>(proposed);
        if (std::any_of(pool->begin(), end, [&](const ProposedWord& one) { return one.text == word.text; })) continue;
        pool->push_back({word.text, kNotProposed, false});
        scores.push_back(word.ln_p);
    }
    return scores;
}

std::vector<std::size_t> order_by_score(const std::vector<Score>& scores) {
    std::vector<std::size_t> order(scores.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (!scores[a] || !scores[b]) return scores[a].has_value() && !scores[b].has_value();
        return *scores[a] > *scores[b];
    });
    return order;
}

namespace {

const PinyinSegmentor& segmentor() {
    static const PinyinSegmentor kSegmentor;
    return kSegmentor;
}

constexpr std::size_t kMaxSyllable = 6;  // letters

// The longest syllable at each place, as PinyinSegmentor::segment_best takes them; else one letter, but an unfinished zh, ch
// or sh is one unit, as the LoRA learned it.
std::vector<std::string> longest_syllables(const std::string& letters) {
    std::vector<std::string> units;
    for (std::size_t at = 0; at < letters.size();) {
        std::size_t length = (std::min)(letters.size() - at, kMaxSyllable);
        while (length > 1 && !segmentor().is_typed_syllable(letters.substr(at, length))) --length;
        const std::string unit = letters.substr(at, length);
        if (unit == "h" && !units.empty() && (units.back() == "z" || units.back() == "c" || units.back() == "s")) {
            units.back() += unit;
        } else {
            units.push_back(unit);
        }
        at += length;
    }
    return units;
}

// The dictionary's syllable for the letters typed: ü is v only after l and n there.
std::uint32_t syllable_id(const Dict& dict, std::string letters) {
    if (letters == "lue" || letters == "nue") {
        letters[1] = 'v';
    } else if (letters.size() > 1 && letters[1] == 'v' && letters[0] != 'l' && letters[0] != 'n') {
        letters[1] = 'u';
    }
    return dict.syllable_to_id(letters);
}

// Costs are -1000 log10 P in whole numbers, so that two paths of the same words cost exactly the same.
constexpr long kUnknownSyllable = 9000;  // a syllable the dictionary has no word for
constexpr long kLastInitial = 3000;      // an initial at the end: the next syllable has begun
constexpr long kInitial = 4000;          // one in the middle, typed alone
constexpr long kLoneLetter = 9000;       // i, u, v
constexpr long kUnreached = (std::numeric_limits<long>::max)();

// The cheapest path of dictionary words, initials and lone letters over `letters`. At the same cost: fewer units, then the
// path found first (words that begin earlier, longer syllables first).
std::vector<std::string> likeliest_words(const std::string& letters, const Dict& dict) {
    struct Place {
        long cost = kUnreached;
        std::size_t units = 0;
        std::size_t from = 0;
        std::vector<std::size_t> ends;  // of the units after `from`
    };
    std::vector<Place> places(letters.size() + 1);
    places[0].cost = 0;
    std::vector<std::size_t> ends;
    const auto offer = [&](std::size_t from, long cost) {
        Place& to = places[ends.back()];
        cost += places[from].cost;
        const std::size_t units = places[from].units + ends.size();
        if (cost < to.cost || (cost == to.cost && units < to.units)) to = {cost, units, from, ends};
    };
    const auto words = [&](auto&& self, std::size_t from, std::size_t at, const Dict::WordRange& range) -> void {
        for (std::size_t length = (std::min)(letters.size() - at, kMaxSyllable); length > 0; --length) {
            const std::string typed = letters.substr(at, length);
            if (!segmentor().is_typed_syllable(typed)) continue;
            const std::uint32_t id = syllable_id(dict, typed);
            const Dict::WordRange next = id == UINT32_MAX ? Dict::WordRange{} : dict.narrowed(range, id);
            const double frequency = next.empty() ? 0.0 : dict.frequency_of(next);
            ends.push_back(at + length);
            if (frequency > 0.0) {
                offer(from, std::lround(-1000.0 * std::log10(frequency / dict.total_frequency())));
            } else if (from == at) {
                offer(from, kUnknownSyllable);
            }
            if (!next.empty()) self(self, from, at + length, next);
            ends.pop_back();
        }
    };
    for (std::size_t at = 0; at < letters.size(); ++at) {
        if (places[at].cost == kUnreached) continue;  // within zh, ch, sh
        words(words, at, at, dict.all_words());
        const bool two = at + 1 < letters.size() && letters[at + 1] == 'h' && std::strchr("zcs", letters[at]);
        ends = {at + (two ? 2 : 1)};
        const long initial = ends.back() == letters.size() ? kLastInitial : kInitial;
        offer(at, std::strchr("aeiouv", letters[at]) ? kLoneLetter : initial);
        ends.clear();
    }
    std::vector<std::size_t> cuts;  // from the end
    for (std::size_t at = letters.size(); at > 0; at = places[at].from) {
        cuts.insert(cuts.end(), places[at].ends.rbegin(), places[at].ends.rend());
    }
    std::vector<std::string> units;
    std::size_t begin = 0;
    for (auto end = cuts.rbegin(); end != cuts.rend(); ++end) {
        units.push_back(letters.substr(begin, *end - begin));
        begin = *end;
    }
    return units;
}

// The letters between two ' are cut alone; anything else typed is left out.
template <class Cut>
std::string units_of(const std::string& keys, const Cut& cut) {
    std::string out;
    std::string letters;
    const auto flush = [&] {
        for (const std::string& unit : cut(letters)) {
            if (!out.empty()) out += ' ';
            out += unit;
        }
        letters.clear();
    };
    for (const char c : keys) {
        if (c >= 'a' && c <= 'z') {
            letters += c;
        } else if (c == '\'') {
            flush();
        }
    }
    flush();
    return out;
}

}  // namespace

std::string pinyin_units(const std::string& keys) { return units_of(keys, longest_syllables); }

std::string pinyin_units(const std::string& keys, const Dict& dict) {
    if (dict.total_frequency() <= 0.0) return pinyin_units(keys);
    return units_of(keys, [&](const std::string& letters) {
        if (segmentor().is_typed_syllable(letters)) return std::vector<std::string>{letters};
        return likeliest_words(letters, dict);
    });
}

std::string zhuyin_units(const std::string& symbols) {
    static const std::vector<std::pair<std::string, char>> kKeys = {
        {"ㄅ", '1'}, {"ㄆ", 'q'}, {"ㄇ", 'a'}, {"ㄈ", 'z'}, {"ㄉ", '2'}, {"ㄊ", 'w'}, {"ㄋ", 's'}, {"ㄌ", 'x'},
        {"ㄍ", 'e'}, {"ㄎ", 'd'}, {"ㄏ", 'c'}, {"ㄐ", 'r'}, {"ㄑ", 'f'}, {"ㄒ", 'v'}, {"ㄓ", '5'}, {"ㄔ", 't'},
        {"ㄕ", 'g'}, {"ㄖ", 'b'}, {"ㄗ", 'y'}, {"ㄘ", 'h'}, {"ㄙ", 'n'}, {"ㄧ", 'u'}, {"ㄨ", 'j'}, {"ㄩ", 'm'},
        {"ㄚ", '8'}, {"ㄛ", 'i'}, {"ㄜ", 'k'}, {"ㄝ", ','}, {"ㄞ", '9'}, {"ㄟ", 'o'}, {"ㄠ", 'l'}, {"ㄡ", '.'},
        {"ㄢ", '0'}, {"ㄣ", 'p'}, {"ㄤ", ';'}, {"ㄥ", '/'}, {"ㄦ", '-'},
        {"ˊ", '6'}, {"ˇ", '3'}, {"ˋ", '4'}, {"˙", '7'}, {" ", ' '},
    };
    std::string out;
    for (std::size_t at = 0; at < symbols.size();) {
        const auto key = std::find_if(kKeys.begin(), kKeys.end(), [&](const auto& one) {
            return symbols.compare(at, one.first.size(), one.first) == 0;
        });
        if (key == kKeys.end()) {  // the first tone's mark: written without one
            ++at;
            continue;
        }
        out += key->second;
        at += key->first.size();
    }
    return out;
}

std::string jyutping_units(const std::string& keys, const std::string& syllables) {
    std::string typed;
    for (const char c : keys) {
        if (c >= 'a' && c <= 'z') typed += c;
    }
    std::string units;
    std::string full;
    std::size_t used = 0;
    bool begins_all = true;
    for (std::size_t at = 0; at < syllables.size();) {
        const std::size_t end = (std::min)(syllables.find_first_of(":'", at), syllables.size());
        const std::string syllable = syllables.substr(at, end - at);
        at = end + 1;
        if (syllable.empty()) continue;
        std::size_t common = 0;
        while (common < syllable.size() && used + common < typed.size() && typed[used + common] == syllable[common]) {
            ++common;
        }
        begins_all = begins_all && common > 0;
        if (!full.empty()) {
            full += ' ';
            units += ' ';
        }
        full += syllable;
        units += typed.substr(used, common);
        used += common;
    }
    return begins_all && used == typed.size() ? units : full;
}

std::string table_scheme(const Config& config) {
    if (config.script != Language::kHant) return config.method == "wubi" ? "wubi" : "";
    static const std::vector<std::pair<std::string, const char*>> kTables = {
        {"wubi", "hant_wubi"},
        {"table:cangjie3", "cangjie3"},
        {"table:cangjie5", "cangjie5"},
        {"table:quick3", "quick"},
        {"table:array30", "array"},
    };
    const auto table = std::find_if(kTables.begin(), kTables.end(), [&](const auto& one) { return one.first == config.method; });
    return table == kTables.end() ? "" : table->second;
}

}  // namespace cxxime
