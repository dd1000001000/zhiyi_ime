// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "reading_match.h"

#include <algorithm>
#include <utility>
#include <vector>

#include <cxxime/pinyin_resource.h>
#include <cxxime/spellings_index.h>

namespace cxxime {

TypedReadingMatcher::TypedReadingMatcher(const PinyinResourceSet& pinyin, std::string keys,
                                         const TypedReadingOptions& options)
    : keys_(std::move(keys)), still_typing_(options.still_typing) {
    SyllabifierOptions graph_options;
    graph_options.enable_fuzzy = options.enable_fuzzy;
    graph_options.fuzzy_groups = options.enable_fuzzy ? options.fuzzy_groups : 0;
    // The completions of the last keys are edges only while still typing.
    graph_options.enable_terminal_completion = options.still_typing;
    graph_ = pinyin.build_graph(keys_, graph_options);
}

bool TypedReadingMatcher::matches(std::string_view syllables) const {
    if (keys_.empty() || syllables.empty()) return false;
    // The key positions reachable after the reading's first k syllables.
    std::vector<std::size_t> positions = {0};
    std::size_t begin = 0;
    while (begin <= syllables.size()) {
        std::size_t end = syllables.find(':', begin);
        if (end == std::string_view::npos) end = syllables.size();
        const std::string_view syllable = syllables.substr(begin, end - begin);
        begin = end + 1;
        std::vector<std::size_t> next;
        for (const std::size_t position : positions) {
            if (still_typing_ && position == keys_.size()) {
                return true;  // the rest of the word continues past the keys typed
            }
            const auto edges = graph_.find(position);
            if (edges == graph_.end()) continue;
            for (const auto& [edge_end, group] : edges->second) {
                // Still typing: the last keys may spell the syllable any way (an initial, a completion).
                const bool last_keys = still_typing_ && edge_end == keys_.size();
                for (const SyllableEdge& edge : group) {
                    const bool whole = spelling_types_unit_in_full(edge.type, edge.syllable) ||
                                       edge.type == kFuzzySpelling || last_keys;
                    if (whole && edge.syllable == syllable &&
                        std::find(next.begin(), next.end(), edge_end) == next.end()) {
                        next.push_back(edge_end);
                    }
                }
            }
        }
        if (next.empty()) return false;
        positions = std::move(next);
    }
    return std::find(positions.begin(), positions.end(), keys_.size()) != positions.end();
}

}  // namespace cxxime
