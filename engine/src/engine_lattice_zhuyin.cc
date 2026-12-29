// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Zhuyin in the candidate search. The processor (zhuyin_processor.h) cuts the keys into syllables as they come and writes
// them as pinyin; each keeps the keys typed for it. The search reads those keys, and its readings get their places in
// the pinyin (place_in_pinyin), so the pages, the picks and the sentence shown are full pinyin's.
#include <cxxime/engine.h>

#include <algorithm>

#include "lattice/lattice.h"
#include "lattice_page.h"
#include "lattice_session.h"
#include "zhuyin_processor.h"

namespace cxxime {

using lattice::ReadSyllable;

std::vector<std::string> Engine::zhuyin_typed_keys(const CompositionState& state) const {
    if (zhuyin_span_tones_) return zhuyin_span_keys_ ? *zhuyin_span_keys_ : std::vector<std::string>();
    const ZhuyinComposition& zhuyin = context_.zhuyin;
    if (zhuyin.by_char) return {};
    const std::size_t count = zhuyin_active_count(zhuyin, state);
    return zhuyin_typed(zhuyin, zhuyin.syllables.size() - count, count);
}

void Engine::recut_zhuyin() {
    const ZhuyinComposition& zhuyin = context_.zhuyin;
    const CompositionState& state = context_.composition();
    if (zhuyin.by_char || !reads_by_lattice(state.active().scheme)) return;
    // The free syllables before the caret: behind what is confirmed, the words picked and the breaks.
    const std::size_t caret = zhuyin.caret;
    const std::size_t active = zhuyin.syllables.size() - zhuyin_active_count(zhuyin, state);
    std::size_t first = active;
    for (const auto& lock : zhuyin.locks) {
        if (lock.first + lock.count <= caret) first = (std::max)(first, lock.first + lock.count);
    }
    for (const std::size_t cut : zhuyin.breaks) {
        if (cut <= caret) first = (std::max)(first, cut);
    }
    if (first > caret) return;
    std::string keys;
    std::vector<std::size_t> ends;
    const std::vector<std::string> typed = zhuyin_typed(zhuyin, first, caret - first);
    if (typed.size() != caret - first) return;
    for (const std::string& syllable : typed) ends.push_back((keys += syllable).size());
    if (!zhuyin.typing_keys.empty()) ends.push_back((keys += zhuyin.typing_keys + zhuyin.loose_tone).size());
    if (keys.empty()) return;

    std::string before = laya_context(state);
    const std::vector<std::string> cells = zhuyin_cells(zhuyin);
    for (std::size_t i = active; i < first; ++i) before += cells[i];
    lattice::Lattice& search = lattice_search();
    search.update(before, keys);
    LatticeFound found;
    found.whole = search.sentences();
    set_rare_apart(found, *lattice_->words);
    if (found.whole.empty() || found.whole.front().consumed != keys.size()) return;
    const std::vector<ReadSyllable>& read = found.whole.front().syllables;
    const bool same = std::equal(read.begin(), read.end(), ends.begin(), ends.end(),
                                 [](const ReadSyllable& syllable, std::size_t end) { return syllable.end == end; });
    if (same && zhuyin.loose_tone.empty()) return;
    std::vector<ZhuyinComposition::Syllable> syllables;
    std::size_t begin = 0;
    for (const ReadSyllable& syllable : read) {
        lattice::Reading one;
        one.syllables = {syllable};
        syllables.push_back({zhuyin_meant(syllable), pinyin_meant(one), static_cast<std::uint8_t>(syllable.mark),
                             keys.substr(begin, syllable.end - begin)});
        begin = syllable.end;
    }
    static_cast<ZhuyinProcessor&>(*processor_).replace_syllables(context_, first, std::move(syllables));
}

}  // namespace cxxime
