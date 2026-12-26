// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/word_scores.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

#include <cxxime/config.h>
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

std::string pinyin_units(const std::string& keys) {
    static const PinyinSegmentor segmentor;
    std::string out;
    std::string letters;
    const auto flush = [&] {
        if (letters.empty()) return;
        // The longest syllable at each place, as PinyinSegmentor::segment_best takes them; else one letter.
        std::vector<std::string> syllables;
        for (std::size_t at = 0; at < letters.size(); at += syllables.back().size()) {
            std::size_t length = (std::min)(letters.size() - at, std::size_t{6});
            while (length > 1 && !segmentor.is_typed_syllable(letters.substr(at, length))) --length;
            syllables.push_back(letters.substr(at, length));
        }
        for (std::size_t i = 0; i < syllables.size(); ++i) {
            // The segmentor gives an unfinished zh, ch or sh as two letters; the LoRA learned it as one unit.
            const bool initial = i > 0 && syllables[i] == "h" &&
                                 (syllables[i - 1] == "z" || syllables[i - 1] == "c" || syllables[i - 1] == "s");
            if (!out.empty() && !initial) out += ' ';
            out += syllables[i];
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
