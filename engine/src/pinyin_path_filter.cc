// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "pinyin_path_filter.h"

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <unordered_map>

#include <cxxime/dict.h>
#include <cxxime/letter_units.h>
#include <cxxime/query_budget.h>

namespace cxxime {

namespace {

bool has_consistent_metadata(const SegmentedPath& path) {
    return !path.syllables.empty() && path.syllables.size() == path.spelling_types.size() &&
           path.syllables.size() == path.input_lengths.size();
}

} // namespace

bool path_consumes_entire_input(const std::string& input, const SegmentedPath& path) {
    if (!has_consistent_metadata(path)) {
        return false;
    }
    size_t consumed = 0;
    for (uint16_t length : path.input_lengths) {
        if (length == 0 || length > input.size() - consumed) {
            return false;
        }
        consumed += length;
    }
    return consumed == input.size();
}

bool path_has_letter_unit(const SegmentedPath& path) {
    return std::any_of(path.syllables.begin(), path.syllables.end(),
                       [](const std::string& syllable) { return is_letter_unit(syllable); });
}

bool keep_letter_word_readings(Dict& dict, std::vector<SegmentedPath>& paths, const QueryDeadline* deadline) {
    if (std::none_of(paths.begin(), paths.end(), path_has_letter_unit)) return true;
    // Whether syllables [begin, end) of a path are a letter word, by the run ("u:pan"), looked up once.
    std::unordered_map<std::string, bool> letter_words;
    const auto is_letter_word = [&](const SegmentedPath& path, std::size_t begin, std::size_t end) {
        std::string key;
        std::vector<uint32_t> ids;
        for (std::size_t i = begin; i < end; ++i) {
            key += path.syllables[i] + ":";
            ids.push_back(dict.syllable_to_id(path.syllables[i]));
        }
        const auto [found, added] = letter_words.try_emplace(key, false);
        if (added && std::find(ids.begin(), ids.end(), UINT32_MAX) == ids.end()) {
            // Only letter words have a letter unit among their syllables: any exact word is one.
            found->second = !dict.lookup_by_ids(ids, 1, nullptr, nullptr, true).empty();
        }
        return found->second;
    };
    // Every letter unit in such a run (letter words have at most 9 units; 12 leaves room).
    constexpr std::size_t kMaxLetterWordUnits = 12;
    const auto letters_in_words = [&](const SegmentedPath& path) {
        const std::size_t n = path.syllables.size();
        std::vector<bool> covered(n, false);
        for (std::size_t begin = 0; begin < n; ++begin) {
            for (std::size_t end = begin + 1; end <= n && end - begin <= kMaxLetterWordUnits; ++end) {
                bool uncovered_letter = false;
                for (std::size_t i = begin; i < end; ++i) {
                    uncovered_letter = uncovered_letter || (!covered[i] && is_letter_unit(path.syllables[i]));
                }
                if (!uncovered_letter || !is_letter_word(path, begin, end)) continue;
                std::fill(covered.begin() + static_cast<std::ptrdiff_t>(begin),
                          covered.begin() + static_cast<std::ptrdiff_t>(end), true);
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (!covered[i] && is_letter_unit(path.syllables[i])) return false;
        }
        return true;
    };
    const auto reach = [](const SegmentedPath& path) {
        return std::accumulate(path.input_lengths.begin(), path.input_lengths.end(), std::size_t{0});
    };
    std::size_t letter_word_reach = 0;  // how far the kept readings with a letter read
    bool expired = false;
    paths.erase(std::remove_if(paths.begin(), paths.end(),
                               [&](const SegmentedPath& path) {
                                   if (!path_has_letter_unit(path)) return false;
                                   expired = expired || (deadline && deadline->expired());
                                   if (expired) return false;
                                   if (!letters_in_words(path)) return true;
                                   letter_word_reach = (std::max)(letter_word_reach, reach(path));
                                   return false;
                               }),
                paths.end());
    paths.erase(std::remove_if(paths.begin(), paths.end(),
                               [&](const SegmentedPath& path) { return reach(path) < letter_word_reach; }),
                paths.end());
    return !expired;
}

// The typed span is the syllable itself, or its ü written as v (jv / qv / xv / yv for ju / qu /
// xu / yu, lve / nve for lue / nue), with the separators typed after it (xi'an).
static bool typed_as_syllable(const std::string& input, size_t position, size_t length,
                              const std::string& syllable) {
    while (length > syllable.size() && input[position + length - 1] == '\'') {
        --length;
    }
    if (length != syllable.size()) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        const char typed = input[position + i];
        if (typed != syllable[i] && !(typed == 'v' && syllable[i] == 'u')) {
            return false;
        }
    }
    return true;
}

bool is_normal_composition_path(const std::string& input, const SegmentedPath& path) {
    if (!path_consumes_entire_input(input, path) || path.syllables.size() < 2) {
        return false;
    }

    size_t input_position = 0;
    for (size_t i = 0; i < path.syllables.size(); ++i) {
        // A whole syllable by a fuzzy spelling composes too (only with fuzzy pinyin on; the
        // translator lowers such sentences by their penalty, fuzzy_pinyin.h).
        if (path.spelling_types[i] == kFuzzySpelling) {
            input_position += path.input_lengths[i];
            continue;
        }
        if (path.spelling_types[i] != kNormalSpelling ||
            !typed_as_syllable(input, input_position, path.input_lengths[i], path.syllables[i])) {
            return false;
        }
        input_position += path.input_lengths[i];
    }
    return true;
}

bool is_complete_normal_path(const std::string& input, const SegmentedPath& path) {
    return path_consumes_entire_input(input, path) && path.syllables.size() >= 2 &&
           std::all_of(path.spelling_types.begin(), path.spelling_types.end(),
                       [](uint8_t type) { return type == kNormalSpelling; });
}

std::string without_separators(const std::string& input) {
    std::string letters = input;
    letters.erase(std::remove(letters.begin(), letters.end(), '\''), letters.end());
    return letters;
}

MarkedInput with_mark_separators(const std::string& input, const std::vector<std::size_t>& marks) {
    MarkedInput marked;
    std::size_t begin = 0;
    for (const std::size_t at : marks) {
        if (at == 0 || at >= input.size() || input[at - 1] == '\'' || input[at] == '\'') continue;
        marked.text.append(input, begin, at - begin);
        marked.inserted.push_back(marked.text.size());
        marked.text += '\'';
        begin = at;
    }
    marked.text.append(input, begin, std::string::npos);
    return marked;
}

std::size_t MarkedInput::from_plain(std::size_t at) const {
    for (const std::size_t separator : inserted) {
        if (separator <= at) ++at;
    }
    return at;
}

std::size_t MarkedInput::to_plain(std::size_t at) const {
    return at - static_cast<std::size_t>(std::lower_bound(inserted.begin(), inserted.end(), at) - inserted.begin());
}

bool respects_separators(const std::string& input, const std::string& syllables) {
    if (syllables.empty() || input.find('\'') == std::string::npos) {
        return true;
    }
    std::vector<std::string> parts;
    for (std::size_t begin = 0;;) {
        const std::size_t end = syllables.find(':', begin);
        parts.push_back(syllables.substr(begin, end - begin));
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    auto skip_separators = [&](std::size_t p) {
        while (p < input.size() && input[p] == '\'') ++p;
        return p;
    };
    // reached[i]: the input positions where syllable i can start.
    std::vector<std::vector<uint8_t>> reached(parts.size() + 1,
                                              std::vector<uint8_t>(input.size() + 1, 0));
    reached[0][0] = 1;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const std::string& s = parts[i];
        for (std::size_t p = 0; p <= input.size(); ++p) {
            if (!reached[i][p] || p == input.size() || input[p] == '\'') continue;
            std::vector<std::size_t> lengths;
            if (s.size() <= input.size() - p &&
                std::equal(s.begin(), s.end(), input.begin() + static_cast<std::ptrdiff_t>(p),
                           [](char syllable, char typed) {
                               return typed == syllable || (typed == 'v' && syllable == 'u');
                           })) {
                lengths.push_back(s.size());
            }
            if (!s.empty() && input[p] == s[0]) lengths.push_back(1);  // an initial
            if (s.size() > 2 && s[1] == 'h' && p + 1 < input.size() && input[p] == s[0] &&
                input[p + 1] == 'h') {
                lengths.push_back(2);  // zh, ch, sh
            }
            if (s == "er" && input[p] == 'r') lengths.push_back(1);  // 儿 typed as r
            for (std::size_t length : lengths) {
                reached[i + 1][skip_separators(p + length)] = 1;
            }
        }
    }
    return reached[parts.size()][input.size()] != 0;
}

void keep_separator_matches(const std::string& input, std::vector<Candidate>& candidates) {
    if (input.find('\'') == std::string::npos) {
        return;
    }
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                    [&](const Candidate& candidate) {
                                        return !respects_separators(input, candidate.syllables);
                                    }),
                     candidates.end());
}

bool is_repeated_short_code_path(const std::string& input, const SegmentedPath& path) {
    if (!path_consumes_entire_input(input, path) || path.syllables.size() < 2) {
        return false;
    }

    size_t suffix_begin = path.syllables.size();
    while (suffix_begin > 0 && path.spelling_types[suffix_begin - 1] == kAbbreviation) {
        --suffix_begin;
    }
    if (path.syllables.size() - suffix_begin < 2) {
        return false;
    }
    if (!std::all_of(path.spelling_types.begin(), path.spelling_types.begin() + suffix_begin,
                     [](uint8_t type) { return type == kNormalSpelling; })) {
        return false;
    }

    size_t suffix_input_position = 0;
    for (size_t i = 0; i < suffix_begin; ++i) {
        if (path.input_lengths[i] != path.syllables[i].size() ||
            input.compare(suffix_input_position, path.input_lengths[i], path.syllables[i]) != 0) {
            return false;
        }
        suffix_input_position += path.input_lengths[i];
    }
    if (suffix_input_position >= input.size()) {
        return false;
    }

    const std::string& repeated_syllable = path.syllables[suffix_begin];
    const char repeated_key = input[suffix_input_position];
    for (size_t i = suffix_begin; i < path.syllables.size(); ++i) {
        if (path.input_lengths[i] != 1 || path.syllables[i] != repeated_syllable ||
            suffix_input_position >= input.size() || input[suffix_input_position] != repeated_key) {
            return false;
        }
        ++suffix_input_position;
    }
    return suffix_input_position == input.size();
}

} // namespace cxxime
