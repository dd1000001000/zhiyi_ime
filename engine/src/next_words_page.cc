// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The page of 高级联想 (word_scores.h). In a file of its own: place_marks is in the 64-bit build only.

#include <cxxime/word_scores.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include <cxxime/config.h>

#include "laya/next_words.h"

namespace cxxime {

std::vector<std::string> next_words_page(const Config& config, const std::vector<ProposedWord>& pool,
                                         const std::vector<Score>& second, std::size_t count) {
    std::vector<Score> first;
    std::vector<Score> other;  // `second` over the whole pool: nothing at the marks
    std::size_t next = 0;
    for (const ProposedWord& word : pool) {
        first.push_back(word.ln_p);
        other.push_back(word.mark || next >= second.size() ? Score() : second[next++]);
    }
    const std::vector<Score> merged = average_scores(first, other, config.uni.predict.weight);

    // The cut-off of LayaRerank::next_words (laya/next_words.h predict_mixed), here for the merged p.
    const auto ln = [](double p) { return p > 0.0 ? std::log(p) : -std::numeric_limits<double>::infinity(); };
    double top = -std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < pool.size(); ++i) {
        if (!pool[i].mark && merged[i]) top = (std::max)(top, *merged[i]);
    }
    double limit = ln(config.laya.next_min_probability);
    if (config.laya.next_relative_probability > 0.0) {
        limit = (std::min)(limit, top + ln(config.laya.next_relative_probability));
    }

    std::vector<laya::RankedWord> words;
    std::vector<laya::RankedWord> marks;
    for (const std::size_t i : order_by_score(merged)) {
        if (!merged[i]) break;
        const double value = *merged[i];
        if (pool[i].mark) {
            marks.push_back({{pool[i].text, value, true}, value});
        } else if (words.size() < count && value >= limit) {
            words.push_back({{pool[i].text, value, false}, value});
        }
    }
    std::vector<std::string> page;
    for (laya::NextWord& word :
         laya::place_marks(std::move(words), std::move(marks), count,
                           static_cast<std::size_t>((std::max)(1, config.page_size)),
                           static_cast<std::size_t>((std::max)(0, config.laya.next_marks_per_page)))) {
        page.push_back(std::move(word.text));
    }
    return page;
}

}  // namespace cxxime
