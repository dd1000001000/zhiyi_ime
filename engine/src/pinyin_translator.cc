// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/translator.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <utility>

#include <cxxime/fuzzy_pinyin.h>
#include <cxxime/letter_units.h>
#include <cxxime/pinyin_composer.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/query_budget.h>
#include <cxxime/query_scratch.h>
#include <cxxime/query_trace.h>
#include <cxxime/reading_penalty.h>
#include <cxxime/short_code_cache.h>
#include <cxxime/topk_collector.h>

#include "candidate_tiers.h"
#include "pinyin_path_filter.h"
#include "pinyin_partial_candidates.h"
#include "pinyin_query_key.h"

namespace cxxime {

namespace {

constexpr int kDisabledTopnOverfetch = 16;
// Keep the ranking aligned with scripts/build_pinyin_topn.py (key_score), as Rime ranks phrases:
//   complete    every syllable matched, in full or by its initial;
//   completion  the last syllable completed ("ni" -> 年), or initials used although the input reads
//               as whole syllables ("zhou" -> 最后 as z+hou);
//   extension   the word is longer than the input (先占领 for "xianzhan").
// Within a group: ln(frequency) plus the path's spelling credibility (ln 0.5 for each abbreviated
// or completed syllable). User dictionary matches start at 120,000,000.
constexpr int kCompleteBase = 60000000;
constexpr int kCompletionBase = 45000000;
constexpr int kExtensionBase = 30000000;
// A character the dictionary has hardly seen used (frequency up to 100: 㝵, 給, 瘧, 祋) goes below
// every word and sentence, at a hundredth of its log score (under 150,000).
constexpr int kRareCharacterFrequency = 100;
constexpr int kRareCharacterScale = 100;
constexpr double kLogScale = 500000.0;
constexpr double kLogOffset = 10.0;
constexpr double kMaxLogScore = 14999999.0;
constexpr float kAbbreviationCredibility = -0.6931472f;  // ln(0.5)
// A completion (the word goes on beyond the typed letters) is read with Rime's ln(0.05): the
// path already carries ln(0.5) for the cut syllable, this adds the rest. Words at the
// dictionary's floor weight (the imported long tail) neither complete nor extend an input that
// uses an initial: 你看行不行 does not answer "nikanx" (x alone), while 别错过 still completes
// "biecuogu" and 公理会 "gonglihu", where the last syllable is only cut short.
constexpr float kCompletionExtraCredibility = -2.3025851f;  // ln(0.1)
constexpr int kMinCompletionFrequency = 100;
// Fuzzy pinyin matches: kFuzzyExtraCredibility (reading_penalty.h).

// Fuzzy pinyin: what the sentences of a composition path lose (kComposedScoreScale) for the fuzzy
// spellings it reads the input by.
int64_t fuzzy_path_penalty(const FuzzyPinyin& fuzzy, const std::string& input, const SegmentedPath& path) {
    double units = 0.0;
    size_t position = 0;
    for (size_t k = 0; k < path.syllables.size() && k < path.spelling_types.size() && k < path.input_lengths.size();
         ++k) {
        if (path.spelling_types[k] == kFuzzySpelling)
            units += fuzzy.syllable_units(input.substr(position, path.input_lengths[k]), path.syllables[k]);
        position += path.input_lengths[k];
    }
    return static_cast<int64_t>(kFuzzyComposerWeight * kComposedScoreScale * units);
}

enum class PathMatchTier {
    kNormal,
    kFuzzy,
    kAbbreviation,
    kMixed,
    kCompletion,
};

PathMatchTier classify_path(const SegmentedPath& path) {
    bool has_normal_or_fuzzy = false;
    bool has_fuzzy = false;
    bool has_abbreviation = false;
    bool has_completion = false;
    for (uint8_t type : path.spelling_types) {
        has_normal_or_fuzzy = has_normal_or_fuzzy || type <= kFuzzySpelling;
        has_fuzzy = has_fuzzy || type == kFuzzySpelling;
        has_abbreviation = has_abbreviation || type == kAbbreviation;
        has_completion = has_completion || type == kCompletionSpelling;
    }
    if (has_completion) {
        return PathMatchTier::kCompletion;
    }
    if (has_abbreviation) {
        return has_normal_or_fuzzy ? PathMatchTier::kMixed : PathMatchTier::kAbbreviation;
    }
    return has_fuzzy ? PathMatchTier::kFuzzy : PathMatchTier::kNormal;
}

// An initial typed before a full syllable ("wsyige": w, s, then yi, ge). Each initial expands
// to all its syllables, and the enumerated paths (kMaxPaths) hold only the most plausible
// combinations; such inputs are also looked up by their initials (lookup_mixed_by_initials).
bool has_initial_before_full_syllable(const SegmentedPath& path) {
    bool seen_abbreviation = false;
    for (uint8_t type : path.spelling_types) {
        if (type == kAbbreviation) {
            seen_abbreviation = true;
        } else if (seen_abbreviation && type <= kFuzzySpelling) {
            return true;
        }
    }
    return false;
}

bool path_uses_initial(const SegmentedPath& path) {
    return std::any_of(path.spelling_types.begin(), path.spelling_types.end(),
                       [](uint8_t type) { return type == kAbbreviation; });
}

bool path_uses_fuzzy(const SegmentedPath& path) {
    return std::any_of(path.spelling_types.begin(), path.spelling_types.end(),
                       [](uint8_t type) { return type == kFuzzySpelling; });
}

// Bit i set when syllable i is a 儿 typed as r (the erhua edge: "er" from one letter).
uint32_t erhua_mask(const SegmentedPath& path) {
    uint32_t mask = 0;
    for (size_t i = 0; i < path.syllables.size() && i < 32 && i < path.input_lengths.size(); ++i) {
        if (path.syllables[i] == "er" && path.input_lengths[i] == 1) {
            mask |= 1u << i;
        }
    }
    return mask;
}

// The syllable "er" typed as r is 儿 only (花儿, not 华尔 or 十二): drops the candidates whose
// character at an erhua position is another one.
void keep_erhua_characters(std::vector<Candidate>& candidates, uint32_t mask) {
    candidates.erase(
        std::remove_if(candidates.begin(), candidates.end(),
                       [&](const Candidate& candidate) {
                           const std::string& text = candidate.text;
                           size_t index = 0;
                           for (size_t pos = 0; pos < text.size() && index < 32;) {
                               const unsigned char lead = static_cast<unsigned char>(text[pos]);
                               const size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2
                                                     : lead < 0xF0 ? 3 : 4;
                               if ((mask & (1u << index)) &&
                                   text.compare(pos, length, "儿") != 0) {
                                   return true;
                               }
                               pos += length;
                               ++index;
                           }
                           return false;
                       }),
        candidates.end());
}

std::string initials_key(const SegmentedPath& path) {
    std::string key;
    for (const std::string& syllable : path.syllables) {
        if (syllable.empty()) return {};
        key.push_back(syllable[0]);
    }
    return key;
}

// One UTF-8 encoded character (up to four bytes).
bool is_single_character(const std::string& text) {
    if (text.empty() || text.size() > 4) return false;
    for (std::size_t i = 1; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) return false;
    }
    return true;
}

std::size_t candidate_syllable_count(const Candidate& candidate) {
    if (candidate.syllables.empty()) {
        return 0;
    }
    return 1 + static_cast<std::size_t>(
                   std::count(candidate.syllables.begin(), candidate.syllables.end(), ':'));
}

// False when the candidate is dropped (a floor-weight word reached through an initial).
bool rank_fallback_candidate(Candidate& candidate, PathMatchTier tier,
                             std::size_t query_syllable_count, float credibility,
                             bool input_reads_as_syllables, bool path_abbreviated,
                             bool path_fuzzy) {
    int base = kCompleteBase;
    if (candidate_syllable_count(candidate) != query_syllable_count) {
        base = kExtensionBase;
    } else if (tier == PathMatchTier::kCompletion ||
               (input_reads_as_syllables &&
                (tier == PathMatchTier::kAbbreviation || tier == PathMatchTier::kMixed))) {
        base = kCompletionBase;
    } else if (path_fuzzy && path_abbreviated) {
        // A word that needs both a fuzzy spelling and an initial to cover the input (李康勋 for
        // "nikanx" with n/l fuzzy) ranks with the longer words, after the sentences read as
        // typed (你看+下).
        base = kExtensionBase;
    }
    if (tier == PathMatchTier::kFuzzy) {
        credibility += kFuzzyExtraCredibility;
    }
    if (base != kCompleteBase && path_abbreviated &&
        candidate.source_frequency <= kMinCompletionFrequency) {
        return false;
    }
    if (tier == PathMatchTier::kCompletion) {
        credibility += kCompletionExtraCredibility;
    }
    const double frequency = static_cast<double>((std::max)(0, candidate.source_frequency));
    const double log_score = (std::min)(
        kMaxLogScore,
        (std::max)(0.0, std::round(kLogScale * (std::log(frequency + 1.0) + credibility +
                                                kLogOffset))));
    if (candidate.source_frequency <= kRareCharacterFrequency &&
        is_single_character(candidate.text)) {
        candidate.frequency = static_cast<int>(log_score) / kRareCharacterScale;
        return true;
    }
    candidate.frequency = base + static_cast<int>(log_score);
    return true;
}

// How credibly the span `typed` spells exactly these syllables, each in full or by its initial
// (z / zh): the span check of compose_typed_spans. Returns the credibility in thousandths of a
// natural log (0 = typed in full), or INT64_MIN when the span does not spell the word.
//   ln 0.5   for every initial, as the abbreviation spellings;
//   ln 0.05  more when the letters after the initial go on to spell the syllable in full
//            (看 read as "k" in "nikanx" although "kan" is typed): Rime's syllabifier drops such
//            abbreviation edges, as the typist meant the whole syllable;
//   ln 0.1   more for a single character read by its initial alone, the weakest reading
//            (维生素 + 把 for "wssb" must not outrank 晚上 + 上班);
//   0        for a final 儿 typed as r (花儿 "huar"), the erhua spelling.
// A letter unit (u of U盘): its one key, scored like an initial (ln 0.5); a letter word comes here
// only for the keys that spell it in full (letter_units.h).
int64_t typed_span_credibility(std::string_view typed, std::string_view syllables) {
    constexpr int64_t kInitial = -693;         // ln(0.5)
    constexpr int64_t kShadowedInitial = -2996;  // ln(0.05)
    constexpr int64_t kLoneInitial = -2303;    // ln(0.1)
    std::vector<std::string_view> parts;
    while (!syllables.empty()) {
        const std::size_t colon = syllables.find(':');
        parts.push_back(syllables.substr(0, colon));
        if (colon == std::string_view::npos) break;
        syllables.remove_prefix(colon + 1);
    }
    int64_t best = INT64_MIN;
    std::function<void(std::size_t, std::size_t, int64_t)> walk =
        [&](std::size_t i, std::size_t p, int64_t credibility) {
            if (i == parts.size() || p == typed.size()) {
                if (i == parts.size() && p == typed.size()) best = (std::max)(best, credibility);
                return;
            }
            const std::string_view s = parts[i];
            const std::string_view rest = typed.substr(p);
            if (is_letter_unit(s)) {
                if (rest[0] == s[0]) walk(i + 1, p + 1, credibility + kInitial);
                return;
            }
            const bool typed_in_full = rest.substr(0, s.size()) == s;
            if (typed_in_full) walk(i + 1, p + s.size(), credibility);
            if (i > 0 && i + 1 == parts.size() && s == "er" && !rest.empty() && rest[0] == 'r') {
                walk(i + 1, p + 1, credibility);
            }
            const bool retroflex =
                s.size() > 2 && s[1] == 'h' && (s[0] == 'z' || s[0] == 'c' || s[0] == 's');
            for (std::size_t length = 1; length <= (retroflex ? 2u : 1u); ++length) {
                if (length < s.size() && rest.substr(0, length) == s.substr(0, length)) {
                    walk(i + 1, p + length,
                         credibility + kInitial + (typed_in_full ? kShadowedInitial : 0));
                }
            }
        };
    walk(0, 0, 0);
    if (best != INT64_MIN && parts.size() == 1 && typed.size() < parts[0].size()) {
        best += kLoneInitial;
    }
    return best;
}

// Whether the input splits into whole syllables (normal or fuzzy spellings), as Rime's
// syllabifier decides to drop abbreviations.
bool reads_as_syllables(const std::string& input, const std::vector<SegmentedPath>& paths) {
    return std::any_of(paths.begin(), paths.end(), [&](const SegmentedPath& path) {
        return path_consumes_entire_input(input, path) &&
               std::all_of(path.spelling_types.begin(), path.spelling_types.end(),
                           [](uint8_t type) { return type <= kFuzzySpelling; });
    });
}

// Spelling credibility of reading `input` as these syllables, each in full or as its initial
// (z / zh): ln(0.5) per initial, as build_pinyin_topn.py key_quality. A letter unit (u of U盘) is
// scored like an initial.
float typed_credibility(const std::string& input, const std::string& syllables) {
    std::vector<std::string_view> parts;
    std::string_view rest(syllables);
    while (!rest.empty()) {
        const std::size_t colon = rest.find(':');
        parts.push_back(rest.substr(0, colon));
        if (colon == std::string_view::npos) break;
        rest.remove_prefix(colon + 1);
    }
    float best = -1e9f;
    std::function<void(std::size_t, std::size_t, float)> walk =
        [&](std::size_t i, std::size_t p, float credibility) {
            if (p == input.size() || i == parts.size()) {
                if (p == input.size() && i == parts.size()) best = (std::max)(best, credibility);
                return;
            }
            const std::string_view s = parts[i];
            const std::string_view typed(input.data() + p, input.size() - p);
            if (is_letter_unit(s)) {
                if (typed[0] == s[0]) walk(i + 1, p + 1, credibility + kAbbreviationCredibility);
                return;
            }
            if (typed.substr(0, s.size()) == s) walk(i + 1, p + s.size(), credibility);
            // Its initial: the first letter, or zh / ch / sh.
            const bool retroflex =
                s.size() > 2 && s[1] == 'h' && (s[0] == 'z' || s[0] == 'c' || s[0] == 's');
            for (std::size_t length = 1; length <= (retroflex ? 2u : 1u); ++length) {
                if (length < s.size() && typed.substr(0, length) == s.substr(0, length)) {
                    walk(i + 1, p + length, credibility + kAbbreviationCredibility);
                }
            }
        };
    walk(0, 0, 0.0f);
    return best < -1e8f ? 0.0f : best;
}

// Leading sentence for an input whose last syllable is unfinished (see translate()).
constexpr std::size_t kMinLeadingSentenceInput = 6;
constexpr std::size_t kMaxUnfinishedLetters = 4;
constexpr int kLeadingSentenceFetch = 4;

// Whether the syllables spell the input in full (ü typed as v allowed): the candidate covers
// exactly these letters, not a longer word they only start.
bool spells_input(const std::string& input, const std::string& syllables) {
    std::size_t position = 0;
    for (const char c : syllables) {
        if (c == ':') {
            continue;
        }
        if (position >= input.size() ||
            (input[position] != c && !(input[position] == 'v' && c == 'u'))) {
            return false;
        }
        ++position;
    }
    return position == input.size();
}

constexpr size_t kMaxTypedSpanSentences = 12;

// Long input (this many syllables) that no dictionary word covers: the context model chooses
// among the composed sentences (LayaRerank, laya.sentence_score_weight), so the composer offers
// it more of them: 8 sentences over up to 8 words per span of any frequency, not 5 over 3
// within a tenth of the most common (bench eval_long.py: the right phrase of 4-16 characters is
// among the first 8 for 63% of full-pinyin inputs, first for 42%).
constexpr size_t kWideSentenceSyllables = 4;
// The composition without the model when the model's composed too little (a key's budget).
constexpr uint32_t kFallbackCompositionMs = 30;
// Fewer sentences from the model than this: the composer's own follow them.
constexpr size_t kMinScoredSentences = 5;

struct CompositionPathSpec {
    size_t id_sequence_index = 0;
    size_t segmented_path_index = 0;
    CompositionPathKind kind = CompositionPathKind::kNormal;
    uint16_t rank = 0;
};

struct IndexedShuangpinPath {
    std::string key;
    PathMatchTier tier = PathMatchTier::kNormal;
    std::size_t syllable_count = 0;
    float credibility = 0.0f;
};

} // namespace

// Linear dedup helpers — cheaper than hash set for small collections (≤128)
static bool contains_text(const std::vector<Candidate>& items, const std::string& text) {
    for (auto& c : items)
        if (c.text == text) return true;
    return false;
}

static void merge_candidate_by_score(std::vector<Candidate>& items, Candidate candidate) {
    for (auto& item : items) {
        if (item.text == candidate.text) {
            if (candidate.frequency > item.frequency)
                item = std::move(candidate);
            return;
        }
    }
    items.push_back(std::move(candidate));
}

// Inserts before the first lower-scored item: the existing order (ties included) stays as it is.
static void insert_by_score(std::vector<Candidate>& items, Candidate candidate) {
    const auto position = std::find_if(items.begin(), items.end(), [&](const Candidate& item) {
        return item.frequency < candidate.frequency;
    });
    items.insert(position, std::move(candidate));
}

static void sort_candidates_by_score(std::vector<Candidate>& items) {
    std::sort(items.begin(), items.end(),
        [](const Candidate& a, const Candidate& b) {
            if (a.frequency != b.frequency) return a.frequency > b.frequency;
            if (a.text.size() != b.text.size()) return a.text.size() < b.text.size();
            return a.text < b.text;
        });
}

static_assert(kExtensionBase == candidate_tiers::kExtensionBase &&
                  kCompletionBase == candidate_tiers::kCompletionBase &&
                  kRareCharacterFrequency == candidate_tiers::kRareCharacterFrequency,
              "candidate_tiers.h reads the translator's tiers");

// Words longer than the input (半导体产业, 半导体激光器... for "bandaoti") are predictions: a page
// of them hides the shorter readings the typist may want (半岛, 半). Rime has no such cap, but its
// dictionary holds few long phrases; ours imports the long tail. So only the best few keep their
// places (candidate_tiers::kLeadingExtensionWords); the others go after every other entry but the rare
// characters, which go last of all (user, 2026-12-08: none is dropped, a short first page fills with
// them). The order within each part stays.
static void defer_extension_candidates(std::vector<Candidate>& candidates) {
    std::vector<Candidate> extensions;
    std::vector<Candidate> rare;
    int leading = 0;
    std::size_t kept = 0;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        Candidate& candidate = candidates[i];
        if (scores_as_extension(candidate)) {
            if (++leading > candidate_tiers::kLeadingExtensionWords) {
                extensions.push_back(std::move(candidate));
                continue;
            }
        } else if (is_rare_character(candidate)) {
            rare.push_back(std::move(candidate));
            continue;
        }
        if (kept != i) candidates[kept] = std::move(candidate);
        ++kept;
    }
    candidates.resize(kept);
    for (Candidate& candidate : extensions) candidates.push_back(std::move(candidate));
    for (Candidate& candidate : rare) candidates.push_back(std::move(candidate));
}

static void remove_oversized_candidates(std::vector<Candidate>& candidates) {
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                    [](const Candidate& candidate) {
                                        return !candidate_text_fits(candidate.text);
                                    }),
                     candidates.end());
}

static void remove_repeated_short_extensions(std::vector<Candidate>& candidates,
                                             const std::vector<Candidate>& composed) {
    candidates.erase(
        std::remove_if(
            candidates.begin(), candidates.end(),
            [&](const Candidate& candidate) {
                return std::any_of(composed.begin(), composed.end(), [&](const Candidate& exact) {
                    return candidate.text.size() > exact.text.size() &&
                           candidate.text.compare(0, exact.text.size(), exact.text) == 0;
                });
            }),
        candidates.end());
}

static bool contains_ids(const std::vector<std::vector<uint32_t>>& items,
                         const std::vector<uint32_t>& ids) {
    for (auto& v : items)
        if (v == ids) return true;
    return false;
}

void PinyinTranslator::set_dict(Dict* dict) {
    dict_ = dict;
    query_cache_.clear();
    aux_cache_.clear();
    aux_pool_cache_.clear();
    query_cache_sequence_ = 0;
}

void PinyinTranslator::bind_pinyin(std::shared_ptr<const PinyinResourceSet> resources,
                                   PinyinQueryPolicy policy) {
    if (pinyin_resources_ == resources &&
        pinyin_query_policy_.enable_fuzzy == policy.enable_fuzzy &&
        pinyin_query_policy_.fuzzy_groups == policy.fuzzy_groups &&
        pinyin_query_policy_.initials_only == policy.initials_only) {
        return;
    }
    pinyin_resources_ = std::move(resources);
    pinyin_query_policy_ = policy;
    query_cache_.clear();
    aux_cache_.clear();
    aux_pool_cache_.clear();
}

PinyinSchemeKind PinyinTranslator::pinyin_scheme() const {
    return pinyin_resources_ ? pinyin_resources_->kind() : PinyinSchemeKind::kFullPinyin;
}

void PinyinTranslator::set_sentence_composition_enabled(bool enabled) {
    if (bridge_) bridge_->set_sentence_composition_enabled(enabled);
    if (sentence_composition_enabled_ == enabled) {
        return;
    }
    sentence_composition_enabled_ = enabled;
    query_cache_.clear();
    aux_cache_.clear();
    aux_pool_cache_.clear();
}

void PinyinTranslator::set_candidate_learning_enabled(bool enabled) {
    if (bridge_) bridge_->set_candidate_learning_enabled(enabled);
    if (candidate_learning_enabled_ == enabled) {
        return;
    }
    candidate_learning_enabled_ = enabled;
    query_cache_.clear();
    aux_cache_.clear();
    aux_pool_cache_.clear();
}

bool PinyinTranslator::is_indexable_key(const std::string& pinyin) {
    if (pinyin.empty())
        return false;
    for (char c : pinyin) {
        if (c < 'a' || c > 'z')
            return false;
    }
    return true;
}

PinyinTranslator::IndexedFastResult PinyinTranslator::lookup_indexed_fast(
    const std::string& key, int limit, QueryTrace* trace) const {
    IndexedFastResult result;
    if (limit <= 0)
        return result;

    // 1. User dictionary indexes
    if (dict_) {
        QueryBudget ub;
        ub.max_user_scan = 64;  // tight budget for fast path
        UserLookupStats ustats;
        auto user_results = dict_->lookup_user_indexed(key, limit, ub, trace, &ustats);
        for (auto& c : user_results) {
            merge_candidate_by_score(result.candidates, std::move(c));
        }
    }

    // 2. Pre-built Top-N index
    if (short_cache_ && short_cache_->is_loaded()) {
        bool prefix_complete = false;
        const bool filter_disabled = dict_ && dict_->disabled_system_entry_count() != 0;
        const int cache_limit = filter_disabled && limit <= INT_MAX - kDisabledTopnOverfetch
                                    ? limit + kDisabledTopnOverfetch
                                    : limit;
        auto cached = short_cache_->lookup(key, cache_limit, trace, &prefix_complete);
        const bool posting_exhausted = cached.size() < static_cast<std::size_t>(cache_limit);
        if (filter_disabled) {
            dict_->filter_disabled_system_candidates(cached);
        }
        result.complete_index_hit =
            prefix_complete &&
            (posting_exhausted || cached.size() >= static_cast<std::size_t>(limit));
        for (auto& c : cached) {
            merge_candidate_by_score(result.candidates, std::move(c));
        }
    }

    // 3. The user's word lists, scored as the Top-N index scores its words; only those that can
    //    enter the `limit` best (the composer asks for every span of a sentence).
    if (dict_) {
        int min_score = INT_MIN;
        if (static_cast<int>(result.candidates.size()) >= limit) {
            std::vector<int> scores;
            scores.reserve(result.candidates.size());
            for (const auto& c : result.candidates) scores.push_back(c.frequency);
            std::nth_element(scores.begin(), scores.begin() + (limit - 1), scores.end(),
                             std::greater<int>());
            min_score = scores[static_cast<std::size_t>(limit - 1)];
        }
        for (auto& c : dict_->lookup_extension_key(key, limit, min_score)) {
            merge_candidate_by_score(result.candidates, std::move(c));
        }
    }

    if (candidate_learning_enabled_ && dict_) {
        dict_->apply_candidate_preferences(key, CandidateSource::kPinyin, result.candidates,
                                           limit);
    }
    sort_candidates_by_score(result.candidates);
    if ((int)result.candidates.size() > limit)
        result.candidates.resize(limit);
    if (dict_) {
        dict_->apply_manual_candidate_order(key, CandidateSource::kPinyin, result.candidates,
                                            limit);
    }
    result.hit = !result.candidates.empty();
    return result;
}

PinyinTranslator::QueryCacheVersions PinyinTranslator::query_cache_versions() const {
    QueryCacheVersions versions;
    if (dict_) {
        versions.user_dict = dict_->user_dict_version();
        versions.candidate_preference =
            candidate_learning_enabled_ ? dict_->candidate_preference_version() : 0;
        versions.manual_candidate_order = dict_->manual_candidate_order_version();
        versions.disabled_system_entry = dict_->disabled_system_entry_version();
        versions.fuzzy_picks = dict_->fuzzy_picks().version();
    }
    return versions;
}

bool PinyinTranslator::lookup_query_cache(const std::string& input, int page_index,
                                          int candidate_offset, int page_size,
                                          const QueryCacheVersions& versions,
                                          CandidatePage& page, QueryTrace* trace) {
    if (!dict_)
        return false;

    for (auto& entry : query_cache_) {
        if (entry.input == input &&
            entry.page_index == page_index &&
            entry.candidate_offset == candidate_offset &&
            entry.page_size == page_size &&
            entry.versions == versions) {
            entry.sequence = ++query_cache_sequence_;
            page = entry.page;
            if (trace) {
                trace->cache_hit = true;
                trace->exact_scan_count = 0;
                trace->prefix_scan_count = 0;
                trace->user_scan_count = 0;
                trace->syllable_path_count = 0;
                trace->live_path_count = 0;
                trace->composition_path_count = 0;
                trace->composition_repeated_short_path_count = 0;
                trace->span_query_count = 0;
                trace->span_entry_scan_count = 0;
                trace->composition_state_count = 0;
                trace->composed_candidate_count = 0;
                trace->composition_truncated = false;
                trace->composition_us = 0;
                trace->deadline_exceeded = false;
            }
            return true;
        }
    }
    return false;
}

void PinyinTranslator::store_query_cache(const std::string& input, int page_index,
                                         int candidate_offset, int page_size,
                                         const QueryCacheVersions& versions,
                                         const CandidatePage& page) {
    if (!dict_)
        return;

    const QueryCacheVersions current_versions = query_cache_versions();
    if (!(current_versions == versions)) return;
    for (auto& entry : query_cache_) {
        if (entry.input == input &&
            entry.page_index == page_index &&
            entry.candidate_offset == candidate_offset &&
            entry.page_size == page_size &&
            entry.versions == versions) {
            entry.page = page;
            entry.sequence = ++query_cache_sequence_;
            return;
        }
    }

    if (query_cache_.size() >= kMaxQueryCacheEntries) {
        size_t oldest = 0;
        for (size_t i = 1; i < query_cache_.size(); ++i) {
            if (query_cache_[i].sequence < query_cache_[oldest].sequence)
                oldest = i;
        }
        query_cache_.erase(query_cache_.begin() + oldest);
    }

    QueryCacheEntry entry;
    entry.input = input;
    entry.page_index = page_index;
    entry.candidate_offset = candidate_offset;
    entry.page_size = page_size;
    entry.versions = versions;
    entry.sequence = ++query_cache_sequence_;
    entry.page = page;
    query_cache_.push_back(std::move(entry));
}

// Fuzzy pinyin: a candidate that the typed letters reach only through a fuzzy spelling
// (zong -> 中) shows its correct pinyin after the text: "中 (zhong)".
SyllabifierOptions PinyinTranslator::fuzzy_options() const {
    SyllabifierOptions options;
    options.enable_fuzzy = pinyin_query_policy_.enable_fuzzy;
    options.fuzzy_groups = pinyin_query_policy_.fuzzy_groups;
    return options;
}

void PinyinTranslator::annotate_fuzzy_matches(const std::string& input,
                                              std::vector<CandidateEntry>& entries, int begin,
                                              int end) const {
    if (!pinyin_query_policy_.enable_fuzzy || !pinyin_resources_ ||
        pinyin_scheme() != PinyinSchemeKind::kFullPinyin) {
        return;
    }
    for (int index = begin; index < end; ++index) {
        Candidate& candidate = entries[index].candidate;
        const auto* action = std::get_if<TextSelectionAction>(&entries[index].selection);
        if (candidate.syllables.empty() || !entries[index].hint.empty() || !action ||
            action->consumed_input_bytes == 0 || action->consumed_input_bytes > input.size()) {
            continue;
        }
        const std::string typed = input.substr(0, action->consumed_input_bytes);
        if (!pinyin_resources_->matches_without_fuzzy(typed, candidate.syllables)) {
            // The entry hint is what the candidate window shows after the text.
            std::string pinyin = candidate.syllables;
            std::replace(pinyin.begin(), pinyin.end(), ':', ' ');
            entries[index].hint = pinyin;
            candidate.comment = std::move(pinyin);
        }
    }
}

// Words that spell the whole input in more syllables than the first candidate has characters
// (西安 for "xian", 提案 "tian", 饥饿 "jie", 企鹅 "qie") rank by frequency after every common
// character of the one-syllable reading: 西安 was 25th, after 先 现 显 线 ... As rime-ice's
// long_word_filter, the two most frequent go fourth, on the first page, where the context
// model sees them and may move them further. Only words typed in full (no initial, no fuzzy
// spelling), above the dictionary's floor weight; short inputs only, where a one-syllable
// reading can hide them. Applied after the ranking, so the Top-N index keeps its order, and
// after the user's manual order, below the words it pins (both paths alike).
constexpr std::size_t kLongWordPosition = 3;
constexpr std::size_t kMaxLongWords = 2;
constexpr std::size_t kMaxLongWordInput = 12;

void PinyinTranslator::promote_long_words(const std::string& pinyin,
                                          std::vector<Candidate>& sorted,
                                          const QueryBudget* budget) const {
    if (sorted.size() <= kLongWordPosition || !pinyin_resources_ ||
        pinyin_scheme() != PinyinSchemeKind::kFullPinyin || pinyin_query_policy_.initials_only ||
        pinyin.size() > kMaxLongWordInput || (budget && budget->deadline.expired())) {
        return;
    }
    const std::string& first = sorted.front().text;
    const std::size_t first_characters = static_cast<std::size_t>(
        std::count_if(first.begin(), first.end(),
                      [](char ch) { return (static_cast<unsigned char>(ch) & 0xC0) != 0x80; }));
    SyllabifierOptions options;
    options.collect_path_metadata = true;  // the spelling types
    const SegmentResult segmented = pinyin_resources_->segment(pinyin, nullptr, options);
    std::vector<Candidate> words;
    for (const SegmentedPath& path : segmented.paths) {
        if (path.syllables.size() <= first_characters || !path_consumes_entire_input(pinyin, path) ||
            !std::all_of(path.spelling_types.begin(), path.spelling_types.end(),
                         [](uint8_t type) { return type == kNormalSpelling; })) {
            continue;
        }
        std::vector<uint32_t> ids;
        for (const std::string& syllable : path.syllables) {
            ids.push_back(dict_->syllable_to_id(syllable));
        }
        if (std::find(ids.begin(), ids.end(), UINT32_MAX) != ids.end()) continue;
        for (Candidate& word : dict_->lookup_by_ids(ids, static_cast<int>(kMaxLongWords) + 2)) {
            if (candidate_syllable_count(word) != ids.size() ||
                word.source_frequency <= kMinCompletionFrequency ||
                !rank_fallback_candidate(word, PathMatchTier::kNormal, ids.size(), path.credibility,
                                         true, false, false)) {
                continue;
            }
            words.push_back(std::move(word));
        }
    }
    dict_->filter_disabled_system_candidates(words);
    std::stable_sort(words.begin(), words.end(), [](const Candidate& a, const Candidate& b) {
        return a.frequency > b.frequency;
    });
    const std::size_t pinned = static_cast<std::size_t>(
        std::find_if(sorted.begin(), sorted.end(), [](const Candidate& c) { return !c.pinned; }) -
        sorted.begin());
    std::size_t position = (std::max)(kLongWordPosition, pinned);
    std::size_t promoted = 0;
    for (Candidate& word : words) {
        if (promoted == kMaxLongWords) break;
        const auto found = std::find_if(sorted.begin(), sorted.end(), [&](const Candidate& c) {
            return c.text == word.text;
        });
        const std::size_t index = static_cast<std::size_t>(found - sorted.begin());
        if (index < position) continue;  // already on the first page, or promoted
        if (found != sorted.end()) {
            word = std::move(*found);
            sorted.erase(found);
        }
        sorted.insert(sorted.begin() + static_cast<std::ptrdiff_t>((std::min)(position, sorted.size())),
                      std::move(word));
        ++position;
        ++promoted;
    }
}

void PinyinTranslator::keep_initials_matches(const std::string& pinyin,
                                             std::vector<Candidate>& candidates) const {
    if (!pinyin_query_policy_.initials_only) {
        return;
    }
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                    [&](const Candidate& candidate) {
                                        return !pinyin_matches_initials(pinyin,
                                                                        candidate.syllables);
                                    }),
                     candidates.end());
}

CandidatePage PinyinTranslator::translate_page(const std::string& pinyin, int page_index,
                                               int page_size, QueryTrace* trace,
                                               const QueryBudget* budget, QueryScratch* scratch,
                                               int candidate_offset,
                                               bool require_runtime_paths,
                                               const PageOptions& options) {
    CandidatePage page;
    page.page_index = page_index;
    page.page_size = page_size;

    if (!dict_ || !dict_->is_open() || pinyin.empty())
        return page;

    int offset = candidate_offset >= 0 ? candidate_offset : page_index * page_size;
    page.page_offset = offset;
    // F1 aux state (translate_aux): two compositions, the model on the constrained one only.
    const bool aux_on = options.aux && options.aux->on();
    // Any aux call (the pool's, the full scan's, a code's) composes as the full scan does: even when
    // the words fill the page, and at least kAuxMinSentences asked for (translator.h).
    const bool aux_call = aux_on || options.aux_plain_out != nullptr;
    int fetch_limit = page_size;
    const int need = offset + fetch_limit + 1;
    const QueryCacheVersions cache_versions = query_cache_versions();
    // The shuangpin bridge's reading (required_bounds_): its whole letters by its syllables only,
    // so neither the cache nor the Top-N index.
    const bool bounded = !required_bounds_.empty() && required_bounds_.back() == pinyin.size();

    // With the context model in the composer (options.span_scorer) the page depends on the context:
    // neither served from the cache nor stored.
    if (!require_runtime_paths && !options.span_scorer && !bounded &&
        lookup_query_cache(pinyin, page_index, offset, page_size, cache_versions, page, trace)) {
        if (std::getenv("LAYA_TRACE")) std::fprintf(stderr, "[trace] %s: query cache, %zu candidates\n", pinyin.c_str(), page.candidates.size());
        return page;
    }

    IndexedFastResult fast;
    auto finish_complete_fast_path = [&]() {
        // A short Top-N list is not trusted even when marked complete: mixed keys such as
        // "zhongwe" can hold a single long phrase (中文歌曲) while the runtime lookup finds
        // 中文 / 中卫 / ... through terminal completion.
        if (require_runtime_paths || bounded || !fast.complete_index_hit ||
            static_cast<int>(fast.candidates.size()) < need) {
            return false;
        }
        auto& sorted = fast.candidates;
        defer_extension_candidates(sorted);
        promote_long_words(pinyin, sorted, budget);
        const int known_count = static_cast<int>(sorted.size());
        const int returned_end = (std::min)(offset + fetch_limit, known_count);
        page.extent = make_candidate_extent(known_count, returned_end, false);
        if (offset > 0 && offset < static_cast<int>(sorted.size())) {
            sorted.erase(sorted.begin(), sorted.begin() + offset);
        }
        if (static_cast<int>(sorted.size()) > fetch_limit) {
            sorted.resize(fetch_limit);
            if (trace) {
                trace->truncated = true;
                trace->page_truncated = true;
            }
        }
        page.candidates = std::move(sorted);
        for (auto& candidate : page.candidates) {
            candidate.source = CandidateSource::kPinyin;
        }
        if (!page.candidates.empty()) {
            page.highlighted = 0;
        }
        if (trace) {
            trace->cache_hit = true;
            trace->exact_scan_count = 0;
            trace->prefix_scan_count = 0;
            trace->deadline_exceeded = false;
        }
        return true;
    };

    // Full Pinyin keeps its existing zero-decode Top-N fast path.
    if (pinyin_scheme() == PinyinSchemeKind::kFullPinyin && is_indexable_key(pinyin)) {
        fast = lookup_indexed_fast(pinyin, need, trace);
        remove_oversized_candidates(fast.candidates);
        keep_initials_matches(pinyin, fast.candidates);
        if (finish_complete_fast_path()) {
            if (std::getenv("LAYA_TRACE")) std::fprintf(stderr, "[trace] %s: fast path, %zu candidates\n", pinyin.c_str(), page.candidates.size());
            return page;
        }
    }

    // Collect syllable ID sequences to try (use scratch if available)
    QueryScratch local_scratch;
    QueryScratch& scr = scratch ? *scratch : local_scratch;
    auto& id_sequences = scr.id_sequences;
    std::vector<PathMatchTier> path_tiers;
    std::vector<float> path_credibilities;
    std::vector<std::string> path_query_keys;
    std::vector<uint8_t> path_abbreviated;  // the path reads some syllable by its initial
    std::vector<uint8_t> path_fuzzy;        // the path reads some syllable by a fuzzy spelling
    std::vector<uint32_t> path_erhua;       // bit i: syllable i is a 儿 typed as r
    // The initials mode's aux calls: no longer word starting with the path's syllables can spell the
    // input (the path's syllables over a part of it, the word's other ones over the rest), and
    // keep_initials_matches drops every word that does not, so only the words of exactly the path's
    // syllables are looked up (Dict::lookup_by_ids exact_only: "y" reads no yi:* entry, some 20k).
    std::vector<uint8_t> path_exact_only;
    const bool initials_aux = aux_call && pinyin_query_policy_.initials_only;
    const auto longer_words_can_match = [&](const std::vector<std::string>& syllables) {
        std::string joined;
        for (const std::string& syllable : syllables) {
            if (!joined.empty()) joined += ':';
            joined += syllable;
        }
        const std::string_view typed(pinyin);
        for (size_t end = 1; end < typed.size(); ++end) {
            if (pinyin_matches_initials(typed.substr(0, end), joined)) return true;
        }
        return false;
    };

    // The syllable starting with `letter` whose tripled word, then doubled word, is the most
    // common in the dictionary ("h": 哈哈哈 90k beats 呵呵呵 100): the reading of a repeated
    // short code.
    auto best_repeated_reading = [&](char letter) -> std::string {
        std::string best;
        std::pair<int, int> best_score{-1, -1};
        const SegmentResult readings = pinyin_resources_->segment(std::string(1, letter));
        for (const SegmentedPath& path : readings.paths) {
            if (path.syllables.size() != 1) continue;
            const std::string& syllable = path.syllables.front();
            const auto tripled = dict_->lookup_by_syllables({syllable, syllable, syllable}, 1);
            const auto doubled = dict_->lookup_by_syllables({syllable, syllable}, 1);
            const std::pair<int, int> score{tripled.empty() ? 0 : tripled.front().frequency,
                                            doubled.empty() ? 0 : doubled.front().frequency};
            if (score > best_score) {
                best_score = score;
                best = syllable;
            }
        }
        return best;
    };

    auto add_path = [&](const std::vector<std::string>& syllables,
                        PathMatchTier tier, float credibility,
                        std::string query_key = {}, bool abbreviated = false,
                        bool fuzzy = false, uint32_t erhua = 0) -> size_t {
        if (syllables.empty()) return SIZE_MAX;
        std::vector<uint32_t> ids;
        for (auto& s : syllables) {
            uint32_t id = dict_->syllable_to_id(s);
            if (id == UINT32_MAX) return SIZE_MAX;
            ids.push_back(id);
        }
        id_sequences.push_back(std::move(ids));
        path_tiers.push_back(tier);
        path_credibilities.push_back(credibility);
        path_query_keys.push_back(std::move(query_key));
        path_abbreviated.push_back(abbreviated ? 1 : 0);
        path_fuzzy.push_back(fuzzy ? 1 : 0);
        path_erhua.push_back(erhua);
        path_exact_only.push_back(initials_aux && !longer_words_can_match(syllables) ? 1 : 0);
        return id_sequences.size() - 1;
    };

    // 1. Syllabifier for abbreviation expansion (reserve first)
    // Limit paths to avoid CPU cache thrashing on short inputs (e.g. single letter 's')
    // The syllabifier checks the deadline internally, so it does not need to be skipped.
    // The syllabifier reports the most plausible paths first; two initials after full pinyin
    // ("womenjd": j, d) have a few hundred readings, and the wanted one (jue:de) is not
    // always among the first 64.
    static constexpr size_t kMaxPaths = 128;
    // With the context model scoring the lattice (options.span_scorer), the readings of an
    // abbreviation are the model's to choose among: many more paths are composed.
    static constexpr size_t kScoredCompositionPaths = 64;
    static constexpr size_t kPlainCompositionPaths = 8;
    const size_t kMaxCompositionPaths = options.span_scorer ? kScoredCompositionPaths : kPlainCompositionPaths;
    static constexpr size_t kMaxIndexedShuangpinPaths = 8;
    auto rank_shuangpin_path = [&](const std::string& query_key,
                                   std::vector<Candidate>& candidates) {
        if (query_key.empty()) {
            return;
        }
        if (candidate_learning_enabled_) {
            dict_->apply_candidate_preferences(query_key, CandidateSource::kPinyin, candidates,
                                               need);
        }
        dict_->filter_disabled_system_candidates(candidates);
        for (auto& candidate : candidates) {
            candidate.input_code = query_key;
        }
    };
    bool deadline_hit = false;
    bool has_normal_composition_path = false;
    SegmentResult segment_result;
    std::vector<CompositionPathSpec> composition_specs;
    if (sentence_composition_enabled_) {
        composition_specs.reserve(kMaxCompositionPaths + 1);
    }
    if (pinyin_resources_) {
        // Check deadline before syllabifier (it can be slow on long inputs)
        if (budget && budget->deadline.expired()) {
            deadline_hit = true;
        } else {
            // Pass the deadline to the syllabifier for internal checks.
            SyllabifierOptions syllabifier;
            syllabifier.enable_fuzzy = pinyin_query_policy_.enable_fuzzy;
            syllabifier.fuzzy_groups = pinyin_query_policy_.fuzzy_groups;
            syllabifier.enable_terminal_completion =
                pinyin_scheme() == PinyinSchemeKind::kShuangpin;
            syllabifier.collect_path_metadata = true;
            segment_result = pinyin_resources_->segment(
                pinyin, budget ? &budget->deadline : nullptr, syllabifier);
            keep_letter_word_readings(*dict_, segment_result.paths);
            if (bounded) {
                // The shuangpin bridge's reading: only the paths with one syllable per token.
                auto& paths = segment_result.paths;
                paths.erase(std::remove_if(paths.begin(), paths.end(),
                                           [&](const SegmentedPath& path) {
                                               std::vector<std::size_t> ends;
                                               std::size_t end = 0;
                                               for (const auto length : path.input_lengths) ends.push_back(end += length);
                                               return ends != required_bounds_;
                                           }),
                            paths.end());
            }
            id_sequences.reserve(std::min(segment_result.paths.size(), kMaxPaths) + 1);
            path_tiers.reserve(std::min(segment_result.paths.size(), kMaxPaths) + 1);
            path_query_keys.reserve(std::min(segment_result.paths.size(), kMaxPaths) + 1);
            bool has_repeated_short_path = false;
            CompositionPathSpec repeated_short_spec;
            for (size_t i = 0; i < segment_result.paths.size() && i < kMaxPaths; ++i) {
                const auto& segmented_path = segment_result.paths[i];
                if (pinyin_scheme() == PinyinSchemeKind::kShuangpin &&
                    !path_consumes_entire_input(pinyin, segmented_path)) {
                    continue;
                }
                const size_t id_index = add_path(
                    segmented_path.syllables, classify_path(segmented_path),
                    segmented_path.credibility,
                    pinyin_scheme() == PinyinSchemeKind::kShuangpin
                        ? canonical_pinyin_key(segmented_path.syllables)
                        : std::string{},
                    path_uses_initial(segmented_path), path_uses_fuzzy(segmented_path),
                    erhua_mask(segmented_path));
                if (id_index == SIZE_MAX) {
                    continue;
                }

                if (sentence_composition_enabled_) {
                    const bool duplicate_composition_path = std::any_of(
                        composition_specs.begin(), composition_specs.end(),
                        [&](const auto& spec) {
                            return id_sequences[spec.id_sequence_index] ==
                                   id_sequences[id_index];
                        });
                    // The shuangpin bridge (required_bounds_ set, in every call it makes, its prefixes
                    // too) composes by the keys' own syllables only: fuzzy pinyin stays with full
                    // pinyin typed as such.
                    const bool normal_composition_path =
                        pinyin_scheme() == PinyinSchemeKind::kShuangpin
                            ? is_complete_normal_path(pinyin, segmented_path)
                            : is_normal_composition_path(pinyin, segmented_path) &&
                                  (required_bounds_.empty() || !path_uses_fuzzy(segmented_path));
                    if (normal_composition_path) {
                        has_normal_composition_path = true;
                        if (!duplicate_composition_path &&
                            composition_specs.size() < kMaxCompositionPaths) {
                            composition_specs.push_back({id_index, i,
                                                        CompositionPathKind::kNormal,
                                                        static_cast<uint16_t>(i)});
                        }
                    } else if (pinyin_scheme() == PinyinSchemeKind::kFullPinyin &&
                               !has_repeated_short_path &&
                               is_repeated_short_code_path(pinyin, segmented_path)) {
                        repeated_short_spec = {id_index, i,
                                               CompositionPathKind::kRepeatedShortCode,
                                               static_cast<uint16_t>(i)};
                        has_repeated_short_path = true;
                    }
                }
            }
            if (!has_normal_composition_path && has_repeated_short_path) {
                // The repeated letters read as the syllable whose reduplicated word is the most
                // common (哈哈哈, 哈哈 for h): "hhhh" is 哈哈哈哈, not 会会会会 although 会 is the
                // more common character and its path the first enumerated.
                const SegmentedPath& typed_path =
                    segment_result.paths[repeated_short_spec.segmented_path_index];
                size_t suffix_begin = typed_path.syllables.size();
                while (suffix_begin > 0 &&
                       typed_path.spelling_types[suffix_begin - 1] == kAbbreviation) {
                    --suffix_begin;
                }
                const std::string reading = best_repeated_reading(pinyin.back());
                if (!reading.empty() && suffix_begin < typed_path.syllables.size() &&
                    reading != typed_path.syllables[suffix_begin]) {
                    SegmentedPath path = typed_path;
                    for (size_t s = suffix_begin; s < path.syllables.size(); ++s) {
                        path.syllables[s] = reading;
                    }
                    const size_t id_index = add_path(path.syllables, classify_path(path),
                                                     path.credibility, {}, true,
                                                     path_uses_fuzzy(path));
                    if (id_index != SIZE_MAX) {
                        segment_result.paths.push_back(std::move(path));
                        const size_t path_index = segment_result.paths.size() - 1;
                        repeated_short_spec = {id_index, path_index,
                                               CompositionPathKind::kRepeatedShortCode,
                                               static_cast<uint16_t>(path_index)};
                    }
                }
                composition_specs.push_back(repeated_short_spec);
            }
            if (segment_result.deadline_exceeded) {
                deadline_hit = true;
                if (trace) {
                    trace->deadline_exceeded = true;
                    trace->truncated = true;
                }
            }
        }
    } else {
        id_sequences.reserve(2);
    }

    const bool input_is_syllables = reads_as_syllables(pinyin, segment_result.paths);

    if (pinyin_scheme() == PinyinSchemeKind::kShuangpin && !deadline_hit) {
        std::vector<IndexedShuangpinPath> indexed_paths;
        for (std::size_t index = 0;
             index < segment_result.paths.size() && index < kMaxPaths; ++index) {
            const auto& path = segment_result.paths[index];
            if (!path_consumes_entire_input(pinyin, path)) {
                continue;
            }
            const std::string key = canonical_pinyin_key(path.syllables);
            if (key.empty() || !is_indexable_key(key)) {
                continue;
            }
            const PathMatchTier tier = classify_path(path);
            const auto existing = std::find_if(
                indexed_paths.begin(), indexed_paths.end(),
                [&](const auto& item) { return item.key == key; });
            if (existing != indexed_paths.end()) {
                if (static_cast<int>(tier) < static_cast<int>(existing->tier)) {
                    existing->tier = tier;
                }
                existing->credibility = (std::max)(existing->credibility, path.credibility);
                continue;
            }
            indexed_paths.push_back({key, tier, path.syllables.size(), path.credibility});
            if (indexed_paths.size() >= kMaxIndexedShuangpinPaths) {
                break;
            }
        }
        for (const auto& path : indexed_paths) {
            IndexedFastResult path_fast = lookup_indexed_fast(path.key, need, trace);
            for (auto& candidate : path_fast.candidates) {
                candidate.input_code = path.key;
            }
            if (path.tier != PathMatchTier::kNormal) {
                path_fast.candidates.erase(
                    std::remove_if(path_fast.candidates.begin(), path_fast.candidates.end(),
                                   [&](Candidate& candidate) {
                                       return !rank_fallback_candidate(
                                           candidate, path.tier, path.syllable_count,
                                           path.credibility, input_is_syllables,
                                           path.tier == PathMatchTier::kAbbreviation ||
                                               path.tier == PathMatchTier::kMixed,
                                           false);
                                   }),
                    path_fast.candidates.end());
            }
            rank_shuangpin_path(path.key, path_fast.candidates);
            for (auto& candidate : path_fast.candidates) {
                merge_candidate_by_score(fast.candidates, std::move(candidate));
            }
            fast.hit = fast.hit || path_fast.hit;
            fast.complete_index_hit = indexed_paths.size() == 1 &&
                                      path.tier == PathMatchTier::kNormal &&
                                      path_fast.complete_index_hit;
        }
        if (indexed_paths.size() != 1) {
            fast.complete_index_hit = false;
        }
        remove_oversized_candidates(fast.candidates);
        sort_candidates_by_score(fast.candidates);
        if (static_cast<int>(fast.candidates.size()) > need) {
            fast.candidates.resize(need);
        }
        for (auto it = indexed_paths.rbegin(); it != indexed_paths.rend(); ++it) {
            dict_->apply_manual_candidate_order(it->key, CandidateSource::kPinyin,
                                                fast.candidates, need, it->key);
        }
        if (finish_complete_fast_path()) {
            return page;
        }
    }

    // 2. Normal segmentation (skip if deadline already hit)
    if (!deadline_hit && pinyin_scheme() == PinyinSchemeKind::kFullPinyin)
        add_path(segmentor_.segment_best(pinyin), PathMatchTier::kNormal, 0.0f);

    // If deadline hit, return empty page with trace flags
    if (deadline_hit) {
        if (trace) {
            trace->deadline_exceeded = true;
            trace->truncated = true;
        }
        page.extent.state = CandidateExtentState::kIndeterminate;
        page.extent.complete = false;
        return page;
    }

    // Filter: only keep paths that actually have dict entries
    auto& live_path_indices = scr.live_path_indices;
    live_path_indices.reserve(id_sequences.size());
    auto collect_live_paths = [&](size_t first_path) {
        for (size_t i = first_path; i < id_sequences.size(); ++i) {
            // Check deadline before each has_prefix (syllabifier may have consumed most of the budget)
            if (budget && budget->deadline.expired()) {
                deadline_hit = true;
                if (trace) {
                    trace->deadline_exceeded = true;
                    trace->truncated = true;
                }
                break;
            }
            if (dict_->has_prefix(id_sequences[i], trace))
                live_path_indices.push_back(i);
        }
    };
    collect_live_paths(0);

    // Terminal syllable completion ("ji" -> "jie", "buzhida" -> bu:zhi:dao) is always tried,
    // as the Top-N index completes every key it holds: the completed words rank in the
    // completion group, under the words the typed syllables spell in full (不知大) and above the
    // longer words (不知大体). The syllabifier only adds the paths that end in a completion.
    if (pinyin_resources_ && !deadline_hit && !pinyin_query_policy_.initials_only) {
        SyllabifierOptions completion_options;
        completion_options.enable_fuzzy = pinyin_query_policy_.enable_fuzzy;
        completion_options.fuzzy_groups = pinyin_query_policy_.fuzzy_groups;
        completion_options.enable_terminal_completion = true;
        completion_options.collect_path_metadata = true;
        auto completion_result = pinyin_resources_->segment(
            pinyin, budget ? &budget->deadline : nullptr, completion_options);
        keep_letter_word_readings(*dict_, completion_result.paths);
        if (completion_result.deadline_exceeded) {
            deadline_hit = true;
            if (trace) {
                trace->deadline_exceeded = true;
                trace->truncated = true;
            }
        } else {
            const size_t first_completion = id_sequences.size();
            id_sequences.reserve(first_completion +
                std::min(completion_result.paths.size(), kMaxPaths));
            for (size_t i = 0;
                 i < completion_result.paths.size() && i < kMaxPaths; ++i) {
                const auto& completion_path = completion_result.paths[i];
                if (pinyin_scheme() == PinyinSchemeKind::kShuangpin &&
                    !path_consumes_entire_input(pinyin, completion_path)) {
                    continue;
                }
                if (completion_path.spelling_types.empty() ||
                    completion_path.spelling_types.back() != kCompletionSpelling) {
                    continue;  // already enumerated without completion
                }
                add_path(completion_path.syllables, classify_path(completion_path),
                         completion_path.credibility,
                         pinyin_scheme() == PinyinSchemeKind::kShuangpin
                             ? canonical_pinyin_key(completion_path.syllables)
                             : std::string{},
                         path_uses_initial(completion_path), path_uses_fuzzy(completion_path),
                         erhua_mask(completion_path));
            }
            collect_live_paths(first_completion);
        }
    }

    // Record path counts after the optional completion fallback.
    if (trace)
        trace->syllable_path_count = (int)id_sequences.size();

    // Record live path count
    if (trace)
        trace->live_path_count = (int)live_path_indices.size();

    // Dedup and query — use TopKCollector to cap merged results.
    // Capacity = offset + fetch_limit + 1 (extra one to detect next page).
    // Dict-level TopK (max_results_before_merge) limits per-path candidates.
    size_t topk_cap = (size_t)(offset + fetch_limit + 1);
    TopKCollector merged(topk_cap, options.paging);

    // Seed the collector with fast-path candidates before fallback.
    if (fast.hit) {
        for (auto& c : fast.candidates) {
            if (!merged.contains(c.text)) {
                Candidate copy = c;
                merged.offer(std::move(copy));
            }
        }
    }

    // Track processed ID sequences for dedup (small N, linear scan is fine)
    std::vector<std::vector<uint32_t>> processed_ids;
    // The page left candidates out (options.aux_plain_out->cut): a lookup or the merge full, or cut below.
    bool aux_cut = false;

    std::chrono::steady_clock::time_point t_lookup_start, t_lookup_end;
    if (trace) t_lookup_start = std::chrono::steady_clock::now();

    for (size_t live_path_index : live_path_indices) {
        auto& ids = id_sequences[live_path_index];
        if (contains_ids(processed_ids, ids))
            continue;
        processed_ids.push_back(ids);
        // Check deadline before each lookup_by_ids
        if (budget && budget->deadline.expired()) {
            deadline_hit = true;
            if (trace) {
                trace->deadline_exceeded = true;
                trace->truncated = true;
            }
            break;
        }
        auto candidates = dict_->lookup_by_ids(ids, offset + fetch_limit + 1, trace, budget,
                                               path_exact_only[live_path_index] != 0);
        if (candidates.size() >= static_cast<size_t>(offset + fetch_limit + 1)) aux_cut = true;
        if (path_erhua[live_path_index] != 0) {
            keep_erhua_characters(candidates, path_erhua[live_path_index]);
        }
        candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                        [&](Candidate& c) {
                                            return !rank_fallback_candidate(
                                                c, path_tiers[live_path_index], ids.size(),
                                                path_credibilities[live_path_index],
                                                input_is_syllables,
                                                path_abbreviated[live_path_index] != 0,
                                                path_fuzzy[live_path_index] != 0);
                                        }),
                         candidates.end());
        if (pinyin_scheme() == PinyinSchemeKind::kShuangpin) {
            rank_shuangpin_path(path_query_keys[live_path_index], candidates);
        }
        // A word reached through several paths keeps its best rank (exact over fuzzy).
        for (auto& c : candidates) {
            merged.offer_unique(std::move(c));
        }
    }

    // Full pinyin mixed with initials typed first ("wsyige" -> 我是一个): the words under the
    // initials ("wsyg") whose syllables fit the input, full where typed in full.
    if (pinyin_scheme() == PinyinSchemeKind::kFullPinyin && !pinyin_query_policy_.initials_only &&
        !deadline_hit) {
        static constexpr size_t kMaxMixedKeys = 3;
        static constexpr int kMixedFetch = 64;
        std::vector<std::string> keys;
        for (size_t i = 0; i < segment_result.paths.size() && keys.size() < kMaxMixedKeys; ++i) {
            const auto& path = segment_result.paths[i];
            if (!path_consumes_entire_input(pinyin, path) ||
                !has_initial_before_full_syllable(path)) {
                continue;
            }
            std::string key = initials_key(path);
            if (key.size() < 2 || std::find(keys.begin(), keys.end(), key) != keys.end()) {
                continue;
            }
            keys.push_back(std::move(key));
        }
        for (const std::string& key : keys) {
            IndexedFastResult found = lookup_indexed_fast(key, kMixedFetch, nullptr);
            for (auto& candidate : found.candidates) {
                if (!pinyin_matches_mixed(pinyin, candidate.syllables)) {
                    continue;
                }
                if (!rank_fallback_candidate(candidate, PathMatchTier::kMixed, key.size(),
                                             typed_credibility(pinyin, candidate.syllables),
                                             input_is_syllables, true, false)) {
                    continue;
                }
                candidate.input_code = pinyin;
                merged.offer_unique(std::move(candidate));
            }
        }
    }

    if (trace) {
        t_lookup_end = std::chrono::steady_clock::now();
        trace->lookup_us = std::chrono::duration_cast<std::chrono::microseconds>(t_lookup_end - t_lookup_start).count();
    }

    // finish() sorts by frequency descending
    std::chrono::steady_clock::time_point t_merge_start;
    if (trace) t_merge_start = std::chrono::steady_clock::now();

    auto sorted = merged.finish();
    if (sorted.size() >= topk_cap) aux_cut = true;
    if (options.paging) {
        // The paging pool (issue #57): a total order, so its pools of any size list the same.
        std::sort(sorted.begin(), sorted.end(), [](const Candidate& a, const Candidate& b) {
            if (a.frequency != b.frequency) return a.frequency > b.frequency;
            if (a.text != b.text) return a.text < b.text;
            return a.syllables < b.syllables;
        });
    }
    if (trace) {
        trace->merge_us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - t_merge_start).count();
    }
    // A dictionary word covers the whole input (complete or by completion): sentences then go
    // below every word (covered_sentence_frequency). When the word is typed in full ("nihao")
    // no typed-span sentences are built either; a word reached through an initial ("womenjd" ->
    // 我们决定) still gets the typed-span sentences (我们觉得) after the words.
    const bool input_covered = std::any_of(sorted.begin(), sorted.end(), [](const Candidate& c) {
        return c.frequency >= kCompletionBase;
    });
    // A letter word does not count: its letter keys also read as initials (K歌 for "kge" keeps 看个
    // and the other typed-span sentences).
    const bool input_covered_in_full =
        std::any_of(sorted.begin(), sorted.end(), [&](const Candidate& c) {
            if (c.frequency < kCompletionBase || has_letter_unit(c.syllables)) {
                return false;
            }
            std::string spelled;
            for (const char ch : c.syllables) {
                if (ch != ':') spelled.push_back(ch);
            }
            return spelled == pinyin;
        });

    if (std::getenv("LAYA_TRACE"))
        std::fprintf(stderr, "[trace] %s: composition specs %zu, sorted %zu need %d, deadline expired %d\n", pinyin.c_str(),
                     composition_specs.size(), sorted.size(), need, budget && budget->deadline.expired() ? 1 : 0);
    if (sentence_composition_enabled_ && !composition_specs.empty() &&
        (sorted.size() < static_cast<size_t>(need) || aux_call || options.paging) &&
        !(budget && budget->deadline.expired())) {
        std::vector<CompositionPath> composition_paths;
        composition_paths.reserve(composition_specs.size());
        std::optional<FuzzyPinyin> fuzzy;
        if (pinyin_query_policy_.enable_fuzzy && pinyin_resources_ && pinyin_scheme() == PinyinSchemeKind::kFullPinyin)
            fuzzy.emplace(*pinyin_resources_, pinyin_query_policy_.fuzzy_groups, dict_->fuzzy_picks().units());
        for (const auto& spec : composition_specs) {
            if (spec.id_sequence_index >= id_sequences.size() ||
                spec.segmented_path_index >= segment_result.paths.size()) {
                continue;
            }
            CompositionPath path;
            path.ids = &id_sequences[spec.id_sequence_index];
            path.syllables = &segment_result.paths[spec.segmented_path_index].syllables;
            // Where the typist put apostrophes (ni'anzhao: no ambiguous joint at ni|an).
            path.input_lengths = &segment_result.paths[spec.segmented_path_index].input_lengths;
            if (!path_query_keys[spec.id_sequence_index].empty()) {
                path.input_code = &path_query_keys[spec.id_sequence_index];
            }
            path.kind = spec.kind;
            path.rank = spec.rank;
            if (fuzzy) path.penalty = fuzzy_path_penalty(*fuzzy, pinyin, segment_result.paths[spec.segmented_path_index]);
            composition_paths.push_back(path);
        }

        const auto composition_start = std::chrono::steady_clock::now();
        PinyinComposer composer(*dict_);
        CompositionLimits composition_limits;
        size_t longest_path = 0;
        for (const auto& path : composition_paths) {
            longest_path = (std::max)(longest_path, path.syllables->size());
        }
        // The context model's lattice (laya.continuation): the model reads the typed syllables
        // and scores the characters, so every homophone of a span is offered to it, not the
        // eight most common. Only when the most plausible reading (the first path) is long
        // enough: the model scores no shorter path, so a longer, less likely reading ("zhijieyong"
        // as zhi:ji:e:yong) would be the only one composed and 直接用 left out.
        SpanScorer* const model = options.span_scorer && !composition_paths.empty() &&
                                          composition_paths.front().syllables->size() >=
                                              options.span_scorer->min_syllables()
                                      ? options.span_scorer : nullptr;
        // F1 aux state: these sentences (the tail's) are composed without the model; the model
        // scores the constrained composition below (the matching block's) only.
        SpanScorer* scorer = aux_on ? nullptr : model;
        // ... and on the paths composed without the model (the first kPlainCompositionPaths), as
        // with the model off: the plain list pool's head composed the same sentences.
        std::vector<CompositionPath> aux_plain_paths;
        if (aux_on && composition_paths.size() > kPlainCompositionPaths) {
            aux_plain_paths.assign(composition_paths.begin(),
                                   composition_paths.begin() + kPlainCompositionPaths);
        }
        const std::vector<CompositionPath>& plain_paths =
            aux_plain_paths.empty() ? composition_paths : aux_plain_paths;
        size_t plain_longest = 0;
        for (const auto& path : plain_paths) {
            plain_longest = (std::max)(plain_longest, path.syllables->size());
        }
        const auto limits_for = [&](bool scored, size_t longest) {
            CompositionLimits limits;
            if ((!input_covered || scored) && longest >= kWideSentenceSyllables) {
                limits.max_candidates_per_range = 8;
                limits.homophone_ratio = 0;
                limits.max_sentences = 8;
                limits.sentence_cutoff = 1e9;  // the first 8, however far apart
                limits.max_range_queries = 512;
                limits.max_entry_scans = 16384;
                limits.max_span_candidates = 2048;
                limits.max_beam_width = 64;
                limits.max_nodes = 4096;
                limits.max_final_candidates = 64;
            }
            if (scored) {
                limits.max_normal_paths = kScoredCompositionPaths;
                limits.max_candidates_per_range = 64;
                limits.homophone_ratio = 0;
                limits.max_range_queries = 1024;
                limits.max_entry_scans = 65536;
                limits.max_span_candidates = 8192;
                limits.max_beam_width = 64;
                limits.max_nodes = 16384;
            }
            return limits;
        };
        composition_limits = limits_for(scorer != nullptr, plain_longest);
        CompositionStats composition_stats;
        const QueryDeadline no_deadline;
        const QueryDeadline& composition_deadline = budget ? budget->deadline : no_deadline;
        const size_t room = sorted.size() < static_cast<size_t>(need) ? static_cast<size_t>(need) - sorted.size() : 0;
        // The paging pool asks for as many as an aux call (the composer's max_sentences, whatever its size).
        const size_t requested_sentences = aux_call   ? (std::max)(room, kAuxMinSentences)
                                           : options.paging ? kAuxMinSentences
                                                     : room;
        std::vector<Candidate> composed;
        // The pool's sentences: the same paths and limits, and both asked for more than the composer
        // gives (kAuxMinSentences), so the same sentences.
        if (aux_on && options.aux_plain_in && options.aux_plain_in->valid &&
            options.aux_plain_in->requested >= kAuxMinSentences && requested_sentences >= kAuxMinSentences) {
            composed = options.aux_plain_in->sentences;  // the pool's (translate_aux)
            composition_stats.truncated = options.aux_plain_in->truncated;
        } else {
            if (aux_on) ++aux_work_.plain_compositions;
            composed = composer.compose(
                pinyin, plain_paths, requested_sentences,
                composition_deadline, composition_limits, composition_stats, scorer);
        }
        if (options.aux_plain_out) {  // the plain list pool's head (aux_pool): kept for the calls with a code
            options.aux_plain_out->ran = true;
            options.aux_plain_out->requested = requested_sentences;
            options.aux_plain_out->sentences = composed;
            options.aux_plain_out->truncated = composition_stats.truncated;
            options.aux_plain_out->valid = !composition_stats.deadline_exceeded;
        }
        if (scorer && composed.size() < kMinScoredSentences) {
            // The composer's own sentences, on a deadline of their own: instead of the model's
            // when it composed nothing (the readings it scores lead nowhere, a shorter one it
            // leaves out was the right split, or the model is still to run in the background),
            // so a long input never shows an empty page; after them when it composed only a
            // few, so the page still offers the other readings.
            const QueryDeadline fallback_deadline =
                budget && budget->deadline.enabled ? QueryDeadline::from_now(kFallbackCompositionMs)
                                                   : no_deadline;
            CompositionStats plain_stats;
            auto plain = composer.compose(pinyin, composition_paths,
                                          requested_sentences,
                                          fallback_deadline, limits_for(false, longest_path), plain_stats);
            if (composed.empty()) {
                scorer->discard();
                composition_limits = limits_for(false, longest_path);
                composition_stats = plain_stats;
                composed = std::move(plain);
            } else {
                // Their scores are on another scale (no model term): below the model's last.
                auto floor = composed.front().frequency;
                for (const auto& sentence : composed) floor = (std::min)(floor, sentence.frequency);
                for (auto& sentence : plain) {
                    if (contains_text(composed, sentence.text)) continue;
                    sentence.frequency = --floor;
                    composed.push_back(std::move(sentence));
                }
            }
            if (std::getenv("LAYA_TRACE")) {
                std::fprintf(stderr, "[trace] compose %s without the model: %zu sentences\n",
                             pinyin.c_str(), plain_stats.normal_path_count ? composed.size() : 0);
            }
        }
        if (std::getenv("LAYA_TRACE")) {
            std::fprintf(stderr, "[trace] compose %s: %zu paths offered, %u composed, %u edges, %u nodes, "
                         "%zu sentences, truncated %d deadline %d scorer %d\n", pinyin.c_str(),
                         composition_paths.size(), composition_stats.normal_path_count,
                         composition_stats.span_candidate_count, composition_stats.state_count,
                         composed.size(), composition_stats.truncated ? 1 : 0,
                         composition_stats.deadline_exceeded ? 1 : 0, scorer ? 1 : 0);
            for (size_t i = 0; i < composed.size() && i < 5; ++i)
                std::fprintf(stderr, "[trace]   %s %lld\n", composed[i].text.c_str(),
                             static_cast<long long>(composed[i].composed_score));
        }
        dict_->filter_disabled_system_candidates(composed);
        if (composition_stats.repeated_short_path_count > 0) {
            // Repeated-short composition consumes every key, so a legacy candidate that extends
            // an exact composed result contains text not covered by the input.
            remove_repeated_short_extensions(sorted, composed);
        }
        uint32_t appended_count = 0;
        for (auto& candidate : composed) {
            if (!contains_text(sorted, candidate.text)) {
                if (input_covered) {
                    candidate.frequency = covered_sentence_frequency(candidate.frequency);
                }
                insert_by_score(sorted, std::move(candidate));
                ++appended_count;
            }
        }
        if (aux_on && !options.aux->aux.empty()) {
            // F1: the sentences whose last character matches the code (pinyin_composer.h), the
            // model's when it composes; the plain composer may have cut them. Each replaces a
            // plain sentence of its text (a dictionary word stays).
            CompositionStats aux_stats;
            auto constrained = composer.compose(pinyin, composition_paths, requested_sentences,
                                                composition_deadline, limits_for(model != nullptr, longest_path),
                                                aux_stats, model, options.aux);
            if (model && constrained.size() < kMinScoredSentences) {
                // As above: the composer's own (constrained) sentences instead of none, after a few.
                const QueryDeadline fallback_deadline =
                    budget && budget->deadline.enabled ? QueryDeadline::from_now(kFallbackCompositionMs)
                                                       : no_deadline;
                CompositionStats plain_stats;
                auto plain = composer.compose(pinyin, composition_paths, requested_sentences,
                                              fallback_deadline, limits_for(false, longest_path), plain_stats,
                                              nullptr, options.aux);
                if (constrained.empty()) {
                    model->discard();
                    aux_stats = plain_stats;
                    constrained = std::move(plain);
                } else {
                    auto floor = constrained.front().frequency;
                    for (const auto& sentence : constrained) floor = (std::min)(floor, sentence.frequency);
                    for (auto& sentence : plain) {
                        if (contains_text(constrained, sentence.text)) continue;
                        sentence.frequency = --floor;
                        constrained.push_back(std::move(sentence));
                    }
                }
            }
            dict_->filter_disabled_system_candidates(constrained);
            for (auto& candidate : constrained) {
                const auto same = std::find_if(sorted.begin(), sorted.end(), [&](const Candidate& c) {
                    return c.text == candidate.text;
                });
                if (same != sorted.end()) {
                    if (same->origin != CandidateOrigin::kComposed) continue;
                    sorted.erase(same);
                }
                if (input_covered) {
                    candidate.frequency = covered_sentence_frequency(candidate.frequency);
                }
                insert_by_score(sorted, std::move(candidate));
                ++appended_count;
            }
            composition_stats.truncated = composition_stats.truncated || aux_stats.truncated;
            composition_stats.deadline_exceeded =
                composition_stats.deadline_exceeded || aux_stats.deadline_exceeded;
        }

        if (trace) {
            trace->composition_path_count = composition_stats.normal_path_count +
                                            composition_stats.repeated_short_path_count;
            trace->composition_repeated_short_path_count =
                composition_stats.repeated_short_path_count;
            trace->span_query_count = composition_stats.span_query_count;
            trace->span_entry_scan_count = composition_stats.span_entry_scan_count;
            trace->composition_state_count = composition_stats.state_count;
            trace->composed_candidate_count = appended_count;
            trace->composition_truncated = composition_stats.truncated;
            trace->composition_us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - composition_start).count();
            if (composition_stats.truncated) {
                trace->truncated = true;
            }
            if (composition_stats.deadline_exceeded) {
                trace->deadline_exceeded = true;
            }
        }
        if (composition_stats.deadline_exceeded) {
            deadline_hit = true;
        }
    }

    // Initials mixed into the input ("rangwolaibsmoxing", "zhegemx", "nikanx"): no syllable
    // path is typed in full, so the composer above has nothing to do. Build the sentences over
    // the typed letters instead, unless a dictionary word typed in full covers the input, as
    // Rime drops its sentence when a phrase spans the whole input; a word reached through an
    // initial (我们决定 for "womenjd") keeps them after every word.
    // A repeated letter at the end ("hhhh", "nihh") is the repeated short code the composer
    // above handles, one character per letter; spans would pair the letters into words
    // (呵呵 + 哈哈哈哈哈哈哈) instead.
    const bool repeated_trailing_letter =
        pinyin.size() >= 2 && pinyin[pinyin.size() - 1] == pinyin[pinyin.size() - 2];
    bool typed_span_composed = false;
    if (sentence_composition_enabled_ && pinyin_scheme() == PinyinSchemeKind::kFullPinyin &&
        !pinyin_query_policy_.initials_only && !has_normal_composition_path && !deadline_hit &&
        !repeated_trailing_letter && !input_covered_in_full && pinyin.size() >= 2 &&
        is_indexable_key(pinyin)) {
        const auto span_start = std::chrono::steady_clock::now();
        // The context model reads the letters as the most plausible segmentation types them
        // (f:chang ... p:b); a word then spans whole typed syllables.
        SpanScorer* typed_scorer = nullptr;
        std::vector<size_t> slot_offsets;
        if (options.span_scorer && !aux_on && !segment_result.paths.empty()) {
            const SegmentedPath& typed = segment_result.paths.front();
            CompositionPath typed_path;
            typed_path.syllables = &typed.syllables;
            if (typed.input_lengths.size() == typed.syllables.size() &&
                typed.syllables.size() >= options.span_scorer->min_syllables() &&
                options.span_scorer->prepare(typed_path, pinyin)) {
                size_t offset = 0;
                for (uint16_t length : typed.input_lengths) {
                    slot_offsets.push_back(offset);
                    offset += length;
                }
                slot_offsets.push_back(offset);
                if (offset == pinyin.size()) typed_scorer = options.span_scorer;
            }
        }
        auto sentences = compose_typed_spans(pinyin, kMaxTypedSpanSentences, budget, typed_scorer,
                                             typed_scorer ? &slot_offsets : nullptr);
        if (typed_scorer && sentences.size() < kMinScoredSentences) {
            // As for the syllable paths above: the plain sentences instead of none, after a few.
            auto plain = compose_typed_spans(pinyin, kMaxTypedSpanSentences, budget, nullptr, nullptr);
            if (sentences.empty()) {
                typed_scorer->discard();
                sentences = std::move(plain);
            } else {
                auto floor = sentences.front().frequency;
                for (const auto& sentence : sentences) floor = (std::min)(floor, sentence.frequency);
                for (auto& sentence : plain) {
                    if (contains_text(sentences, sentence.text)) continue;
                    sentence.frequency = --floor;
                    sentences.push_back(std::move(sentence));
                }
            }
        }
        if (std::getenv("LAYA_TRACE")) {
            std::fprintf(stderr, "[trace] typed spans %s: scorer %d, %zu sentences\n", pinyin.c_str(),
                         typed_scorer ? 1 : 0, sentences.size());
            for (size_t i = 0; i < sentences.size() && i < 5; ++i)
                std::fprintf(stderr, "[trace]   %s %lld\n", sentences[i].text.c_str(),
                             static_cast<long long>(sentences[i].composed_score));
        }
        dict_->filter_disabled_system_candidates(sentences);
        for (auto& candidate : sentences) {
            if (!contains_text(sorted, candidate.text)) {
                if (input_covered) {
                    candidate.frequency = covered_sentence_frequency(candidate.frequency);
                }
                insert_by_score(sorted, std::move(candidate));
                typed_span_composed = true;
            }
        }
        if (trace) {
            trace->composition_us += std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - span_start).count();
        }
    }
    if ((typed_span_composed || !composition_specs.empty()) &&
        static_cast<int>(sorted.size()) > need) {
        sorted.resize(need);
        aux_cut = true;
    }
    if (options.aux_plain_out) options.aux_plain_out->typed_spans = typed_span_composed;

    remove_oversized_candidates(sorted);

    // Learned words and the user's order are kept under the letters ("xi'an" as "xian").
    const std::string learned_key = without_separators(pinyin);
    if (pinyin_scheme() == PinyinSchemeKind::kFullPinyin && candidate_learning_enabled_) {
        dict_->apply_candidate_preferences(learned_key, CandidateSource::kPinyin, sorted, need);
    }
    // After the learned words and sentences too: initials mode keeps only what lines up.
    keep_initials_matches(pinyin, sorted);
    dict_->filter_disabled_system_candidates(sorted);
    defer_extension_candidates(sorted);
    // The user's order, then the longer words below it, as on the Top-N path.
    if (pinyin_scheme() == PinyinSchemeKind::kFullPinyin) {
        dict_->apply_manual_candidate_order(learned_key, CandidateSource::kPinyin, sorted, need);
        keep_separator_matches(pinyin, sorted);  // learned words under the letters alone
    } else {
        std::vector<std::string> query_keys;
        for (const auto& query_key : path_query_keys) {
            if (!query_key.empty() &&
                std::find(query_keys.begin(), query_keys.end(), query_key) == query_keys.end()) {
                query_keys.push_back(query_key);
            }
        }
        for (auto it = query_keys.rbegin(); it != query_keys.rend(); ++it) {
            dict_->apply_manual_candidate_order(*it, CandidateSource::kPinyin, sorted, need, *it);
        }
    }
    promote_long_words(pinyin, sorted, budget);

    const int known_count = static_cast<int>(sorted.size());
    const int returned_end = (std::min)(offset + fetch_limit, known_count);
    const bool collector_capacity_incomplete = budget &&
        budget->max_results_before_merge > 0 &&
        budget->max_results_before_merge < static_cast<uint32_t>(need) &&
        (!trace || trace->topk_truncated);
    const bool incomplete = deadline_hit ||
        (trace && (trace->deadline_exceeded || trace->scan_budget_truncated ||
                   trace->composition_truncated)) ||
        collector_capacity_incomplete;
    page.extent = make_candidate_extent(known_count, returned_end, incomplete);

    // Apply pagination
    if (offset >= (int)sorted.size()) {
        sorted.clear();
    } else if (offset > 0) {
        sorted.erase(sorted.begin(), sorted.begin() + offset);
    }
    if ((int)sorted.size() > fetch_limit) {
        sorted.resize(fetch_limit);
        aux_cut = true;
    }
    if (options.aux_plain_out) options.aux_plain_out->cut = aux_cut;

    page.candidates = std::move(sorted);
    for (auto& c : page.candidates)
        c.source = CandidateSource::kPinyin;
    if (!page.candidates.empty())
        page.highlighted = 0;

    // A page composed with the context model is for this context only.
    if (!require_runtime_paths && !bounded && page.extent.complete && !options.span_scorer) {
        store_query_cache(pinyin, page_index, offset, page_size, cache_versions, page);
    }

    return page;
}

// Sentences over the typed letters. Every span input[start, end) is looked up in the Top-N
// index (whose keys include initials and mixed spellings: "bs", "mx", "x", "rangwolai"); the
// words the span spells exactly, in full or by initials, become edges scored as the Poet does
// (composed_word_score, ln 0.5 per initial). A beam over the letter positions keeps the best
// sentences of two or more words; one word covering everything is a dictionary match already.
std::vector<Candidate> PinyinTranslator::compose_typed_spans(const std::string& input,
                                                             size_t max_results,
                                                             const QueryBudget* budget,
                                                             SpanScorer* scorer,
                                                             const std::vector<size_t>* slot_offsets) const {
    struct Edge {
        size_t end = 0;
        int64_t score = 0;
        int frequency = 0;
        const Candidate* word = nullptr;
    };
    struct State {
        int64_t score = 0;
        int frequency = 0;  // the weakest word
        uint16_t words = 0;
        uint32_t edge = UINT32_MAX;  // the last edge, in `edges`
        uint32_t parent = UINT32_MAX;  // the state before it, in `states`
    };
    static constexpr size_t kMaxSpanLetters = 14;
    // Words kept per span: the initials of a span ("bs") fit many words, and the context model
    // chooses among the sentences, so it sees more than the Poet's few homophones. With the
    // model scoring the words themselves (scorer), it sees every word the index has.
    const int span_fetch = scorer ? 64 : 32;
    const size_t max_words_per_span = scorer ? 64 : 12;
    const int max_single_character_tails = scorer ? 8 : 2;
    const size_t beam_width = scorer ? 32 : 16;
    const size_t max_words = scorer ? 24 : 6;
    static constexpr int64_t kSentenceWindow = 4605;  // ln(100): sentences this far behind the best

    const size_t n = input.size();
    // With the model: the slot a letter offset starts (SIZE_MAX between syllables).
    std::vector<size_t> slot_at(n + 1, SIZE_MAX);
    if (scorer && slot_offsets) {
        for (size_t i = 0; i < slot_offsets->size(); ++i) {
            if ((*slot_offsets)[i] <= n) slot_at[(*slot_offsets)[i]] = i;
        }
    }
    std::vector<std::vector<Candidate>> words_by_span;  // owns the words the edges point to
    std::vector<std::vector<Edge>> edges_from(n);
    for (size_t start = 0; start < n; ++start) {
        if (scorer && slot_at[start] == SIZE_MAX) continue;  // a word starts on a typed syllable
        for (size_t end = start + 1; end <= n && end - start <= kMaxSpanLetters; ++end) {
            if (start == 0 && end == n) continue;  // a single word: the dictionary's own match
            if (scorer && slot_at[end] == SIZE_MAX) continue;
            if (budget && budget->deadline.expired()) break;
            const std::string key = input.substr(start, end - start);
            IndexedFastResult found = lookup_indexed_fast(key, span_fetch, nullptr);
            if (found.candidates.empty()) continue;
            std::vector<Candidate> words;
            std::vector<Edge> span_edges;
            for (auto& candidate : found.candidates) {
                const int64_t credibility =
                    candidate.syllables.empty() ? INT64_MIN
                                                : typed_span_credibility(key, candidate.syllables);
                if (credibility == INT64_MIN) {
                    continue;
                }
                if (std::any_of(words.begin(), words.end(),
                                [&](const Candidate& w) { return w.text == candidate.text; })) {
                    continue;
                }
                Edge edge;
                edge.end = end;
                edge.frequency = candidate.source_frequency;
                edge.score = composed_word_score(candidate.source_frequency) + credibility;
                if (scorer && !scorer->sequential()) {
                    double ln_p = 0.0;
                    if (!scorer->score(candidate.text, slot_at[start], slot_at[end], ln_p)) {
                        continue;
                    }
                    edge.score = static_cast<int64_t>(std::llround(
                        ln_p * kComposedScoreScale + scorer->word_weight() * static_cast<double>(edge.score)));
                }
                words.push_back(std::move(candidate));
                span_edges.push_back(edge);
            }
            if (words.empty()) continue;
            std::vector<size_t> order(span_edges.size());
            std::iota(order.begin(), order.end(), size_t{0});
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                return span_edges[a].score > span_edges[b].score;
            });
            words_by_span.push_back(std::move(words));
            for (size_t i = 0; i < order.size() && i < max_words_per_span; ++i) {
                Edge edge = span_edges[order[i]];
                edge.word = &words_by_span.back()[order[i]];
                edges_from[start].push_back(edge);
            }
        }
    }

    if (scorer && scorer->sequential() && slot_offsets && !slot_offsets->empty()) {
        // A decoder model: the sentence is written a character (typed syllable) at a time over
        // the same words (sequential_compose), the words' own scores as the composer's.
        const size_t slot_count = slot_offsets->size() - 1;
        std::vector<std::vector<SequentialEdge>> by_slot(slot_count);
        std::vector<std::vector<const Edge*>> edge_at(slot_count);
        for (size_t start = 0; start < n; ++start) {
            if (slot_at[start] == SIZE_MAX || slot_at[start] >= slot_count) continue;
            for (const Edge& edge : edges_from[start]) {
                if (slot_at[edge.end] == SIZE_MAX) continue;
                by_slot[slot_at[start]].push_back(
                    {static_cast<uint16_t>(slot_at[edge.end]), edge.score, &edge.word->text});
                edge_at[slot_at[start]].push_back(&edge);
            }
        }
        QueryDeadline deadline = budget ? budget->deadline : QueryDeadline{};
        bool hit = false;
        const auto found = sequential_compose(slot_count, by_slot, nullptr, *scorer, max_results * 2,
                                              deadline, hit);
        std::vector<Candidate> results;
        int64_t best = 0;
        for (const auto& found_path : found) {
            if (found_path.edges.size() < 2) continue;
            if (results.empty()) best = found_path.score;
            else if (found_path.score < best - kSentenceWindow) break;
            Candidate candidate;
            int frequency = (std::numeric_limits<int>::max)();
            for (const auto& [slot, index] : found_path.edges) {
                const Edge* edge = edge_at[slot][index];
                candidate.text += edge->word->text;
                if (!candidate.syllables.empty()) candidate.syllables += ':';
                candidate.syllables += edge->word->syllables;
                frequency = (std::min)(frequency, edge->frequency);
            }
            if (std::any_of(results.begin(), results.end(),
                            [&](const Candidate& r) { return r.text == candidate.text; })) {
                continue;
            }
            candidate.code = input;
            candidate.input_code = input;
            candidate.origin = CandidateOrigin::kComposed;
            candidate.source = CandidateSource::kPinyin;
            candidate.source_frequency = frequency;
            candidate.frequency = sentence_frequency(found_path.score);
            candidate.composed_score = (std::min)(found_path.score, int64_t{-1});
            results.push_back(std::move(candidate));
            if (results.size() >= max_results) break;
        }
        return results;
    }

    std::vector<State> states;
    std::vector<std::vector<uint32_t>> beam(n + 1);  // states ending at each position
    states.push_back(State{});
    beam[0].push_back(0);
    std::vector<Edge> all_edges;
    for (size_t pos = 0; pos < n; ++pos) {
        if (beam[pos].empty()) continue;
        for (uint32_t state_index : beam[pos]) {
            const State from = states[state_index];
            if (from.words >= max_words) continue;
            for (const Edge& edge : edges_from[pos]) {
                State next;
                next.score = from.score + edge.score;
                next.frequency = from.words == 0 ? edge.frequency
                                                 : (std::min)(from.frequency, edge.frequency);
                next.words = static_cast<uint16_t>(from.words + 1);
                next.edge = static_cast<uint32_t>(all_edges.size());
                next.parent = state_index;
                all_edges.push_back(edge);
                states.push_back(next);
                beam[edge.end].push_back(static_cast<uint32_t>(states.size() - 1));
            }
        }
        // The next positions keep only their best states (fewer words first on a tie). States
        // that differ only in a final single character are the homophones of a lone initial
        // (我们将+的, 我们将+到, 我们将+大...): two per parent, so the other readings of the
        // input (我们+觉得) stay within the beam.
        for (size_t later = pos + 1; later <= n; ++later) {
            auto& bucket = beam[later];
            if (bucket.size() <= beam_width) continue;
            std::stable_sort(bucket.begin(), bucket.end(), [&](uint32_t a, uint32_t b) {
                if (states[a].score != states[b].score) return states[a].score > states[b].score;
                return states[a].words < states[b].words;
            });
            std::vector<uint32_t> kept;
            struct Tails {
                uint32_t parent;
                int single_characters = 0;
            };
            std::vector<Tails> tails_by_parent;
            for (uint32_t state_index : bucket) {
                if (kept.size() >= beam_width) break;
                const State& state = states[state_index];
                auto tails = std::find_if(tails_by_parent.begin(), tails_by_parent.end(),
                                          [&](const Tails& t) { return t.parent == state.parent; });
                if (tails == tails_by_parent.end()) {
                    tails_by_parent.push_back({state.parent});
                    tails = tails_by_parent.end() - 1;
                }
                if (all_edges[state.edge].word->text.size() <= 4) {  // one UTF-8 character
                    if (tails->single_characters >= max_single_character_tails) continue;
                    ++tails->single_characters;
                }
                kept.push_back(state_index);
            }
            bucket = std::move(kept);
        }
    }

    std::vector<uint32_t> finals;
    for (uint32_t state_index : beam[n]) {
        if (states[state_index].words >= 2) finals.push_back(state_index);
    }
    std::stable_sort(finals.begin(), finals.end(), [&](uint32_t a, uint32_t b) {
        if (states[a].score != states[b].score) return states[a].score > states[b].score;
        return states[a].words < states[b].words;
    });

    std::vector<Candidate> results;
    for (uint32_t state_index : finals) {
        if (results.size() >= max_results) break;
        const State& final_state = states[state_index];
        if (!results.empty() && final_state.score < states[finals.front()].score - kSentenceWindow) {
            break;
        }
        std::vector<const Candidate*> chain;
        for (uint32_t current = state_index; states[current].parent != UINT32_MAX;
             current = states[current].parent) {
            chain.push_back(all_edges[states[current].edge].word);
        }
        Candidate candidate;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            candidate.text += (*it)->text;
            if (!candidate.syllables.empty()) candidate.syllables += ':';
            candidate.syllables += (*it)->syllables;
        }
        if (std::any_of(results.begin(), results.end(),
                        [&](const Candidate& r) { return r.text == candidate.text; })) {
            continue;
        }
        candidate.code = input;
        candidate.input_code = input;
        candidate.origin = CandidateOrigin::kComposed;
        candidate.source = CandidateSource::kPinyin;
        candidate.source_frequency = final_state.frequency;
        candidate.frequency = sentence_frequency(final_state.score);
        candidate.composed_score = (std::min)(final_state.score, int64_t{-1});
        results.push_back(std::move(candidate));
    }
    return results;
}

// Keeps a fixed number of leading full-span choices (kLeadingFullSpanCandidateCount), then groups
// all partials before the lower-ranked full-span choices. The order is independent of page size.
// After them (user, 2026-12-08; defer_extension_candidates): the extension words past the first few,
// then the rare characters, whole-input ones first; none of these counts among the leading choices.
static void group_parts_after_leading_wholes(std::size_t input_size, std::vector<CandidateEntry>& merged) {
    const auto is_partial_entry = [&](const CandidateEntry& entry) {
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        return action && action->consumed_input_bytes < input_size;
    };
    std::vector<CandidateEntry> fulls;
    std::vector<CandidateEntry> partials;
    std::vector<CandidateEntry> extensions;
    std::vector<CandidateEntry> rare_fulls;
    std::vector<CandidateEntry> rare_partials;
    fulls.reserve(merged.size());
    partials.reserve(merged.size());
    int leading_extensions = 0;
    for (auto& entry : merged) {
        const bool partial = is_partial_entry(entry);
        if (!partial && scores_as_extension(entry.candidate) &&
            ++leading_extensions > candidate_tiers::kLeadingExtensionWords) {
            extensions.push_back(std::move(entry));
        } else if (is_rare_character(entry.candidate) && !scores_as_extension(entry.candidate)) {
            (partial ? rare_partials : rare_fulls).push_back(std::move(entry));
        } else {
            (partial ? partials : fulls).push_back(std::move(entry));
        }
    }
    const std::size_t leading_full_count = (std::min)(fulls.size(), kLeadingFullSpanCandidateCount);
    merged.clear();
    if (fulls.size() <= leading_full_count || partials.empty()) {
        // Wholes before parts, as appended (the unfinished sentence, a part, leads a list with no whole).
        for (auto& entry : fulls) merged.push_back(std::move(entry));
        for (auto& entry : partials) merged.push_back(std::move(entry));
    } else {
        for (std::size_t index = 0; index < leading_full_count; ++index) merged.push_back(std::move(fulls[index]));
        for (auto& partial : partials) merged.push_back(std::move(partial));
        for (std::size_t index = leading_full_count; index < fulls.size(); ++index) {
            merged.push_back(std::move(fulls[index]));
        }
    }
    for (auto& entry : extensions) merged.push_back(std::move(entry));
    for (auto& entry : rare_fulls) merged.push_back(std::move(entry));
    for (auto& entry : rare_partials) merged.push_back(std::move(entry));
}

bool PinyinTranslator::insert_unfinished_sentence(const TranslationRequest& request, std::size_t full_count,
                                                  std::vector<CandidateEntry>& merged) {
    if (full_count != 0 || !sentence_composition_enabled_ || pinyin_scheme() != PinyinSchemeKind::kFullPinyin ||
        pinyin_query_policy_.initials_only || request.input.size() < kMinLeadingSentenceInput) {
        return false;
    }
    for (std::size_t cut = 1;
         cut <= kMaxUnfinishedLetters && cut + kMinLeadingSentenceInput <= request.input.size() + 1; ++cut) {
        if (request.budget && request.budget->deadline.expired()) {
            break;
        }
        const std::string prefix = request.input.substr(0, request.input.size() - cut);
        PageOptions options;
        options.span_scorer = request.span_scorer;
        CandidatePage page =
            translate_page(prefix, 0, kLeadingSentenceFetch, nullptr, request.budget, nullptr, 0, false, options);
        const auto sentence =
            std::find_if(page.candidates.begin(), page.candidates.end(), [&](const Candidate& candidate) {
                return candidate_syllable_count(candidate) >= 2 && spells_input(prefix, candidate.syllables);
            });
        if (sentence != page.candidates.end()) {
            Candidate candidate = *sentence;
            candidate.source = CandidateSource::kPinyin;
            merged.insert(merged.begin(), make_text_candidate_entry(std::move(candidate), prefix.size()));
            return true;
        }
    }
    return false;
}

TranslationResult PinyinTranslator::translate(const TranslationRequest& request) {
    // Shuangpin + jianpin: keys typed alone read through full pinyin too (the bridge, below).
    const bool aux = request.aux.on();
    if (bridge_ && !aux && request.policy.allow_partial_selection &&
        pinyin_scheme() == PinyinSchemeKind::kShuangpin) {
        TranslationResult bridged;
        if (bridge_translate(request, bridged)) return bridged;
    }
    // Full pinyin that does not read as pinyin: the typo readings too (issue #64 step 1, pinyin_typo.h).
    TranslationResult corrected;
    if (typo_translate(request, corrected)) return corrected;
    TranslationResult result = translate_scheme(request);
    // Full pinyin that reads as typed: perhaps a correction for the 2nd place (step 2), searched only
    // after the list (its time never cuts the list's own work).
    add_typo_correction(request, result);
    return result;
}

TranslationResult PinyinTranslator::translate_scheme(const TranslationRequest& request) {
    TranslationResult result;
    if (!dict_ || !dict_->is_open() || request.input.empty() || request.page_size <= 0) {
        result.status = dict_ && dict_->is_open() ? TranslationStatus::kSuccess
                                                  : TranslationStatus::kFailed;
        return result;
    }
    if (std::getenv("LAYA_TRACE"))
        std::fprintf(stderr, "[trace] translate(%s) partial %d scorer %d page %d/%d\n", request.input.c_str(),
                     request.policy.allow_partial_selection ? 1 : 0, request.span_scorer ? 1 : 0, request.page_index,
                     request.page_size);

    // F1 auxiliary codes: the aux state has a list of its own.
    if (request.aux.on()) {
        return translate_aux(request);
    }
    if (request.paging > 0) {
        return translate_paging(request);
    }
    PageOptions options;
    options.span_scorer = request.span_scorer;

    if (!request.policy.allow_partial_selection) {
        const bool fuzzy_paths = pinyin_resources_ && pinyin_query_policy_.enable_fuzzy &&
                                 pinyin_resources_->has_fuzzy_path(request.input, fuzzy_options());
        CandidatePage page = translate_page(
            request.input, request.page_index, request.page_size, request.trace,
            request.budget, request.scratch, request.page_offset, fuzzy_paths, options);
        result = make_translation_result(std::move(page), request.input.size());
        annotate_fuzzy_matches(request.input, result.entries, 0,
                               static_cast<int>(result.entries.size()));
        const bool incomplete = (request.trace &&
                                (request.trace->deadline_exceeded ||
                                 request.trace->scan_budget_truncated ||
                                 request.trace->composition_truncated)) ||
                                !result.extent.complete;
        if (incomplete) {
            result.status = result.entries.empty() ? TranslationStatus::kFailed
                                                   : TranslationStatus::kStableDegraded;
        }
        return result;
    }

    QueryTrace local_trace;
    TranslationRequest effective_request = request;
    if (!effective_request.trace) {
        effective_request.trace = &local_trace;
    }
    effective_request.trace->deadline_exceeded = false;
    effective_request.trace->scan_budget_truncated = false;
    effective_request.trace->topk_truncated = false;
    effective_request.trace->composition_truncated = false;

    // Only the leading full-span group must be materialized before partial candidates. Fetching
    // enough trailing full-span entries for every possible partial up front spends the latency
    // budget on candidates ranked after the partial group.
    const int fetch_count = (std::max)(
        request.page_offset + request.page_size + 1,
        static_cast<int>(kLeadingFullSpanCandidateCount + 1));
    const bool require_runtime_paths =
        pinyin_resources_ && pinyin_query_policy_.enable_fuzzy &&
        pinyin_resources_->has_fuzzy_path(request.input, fuzzy_options());
    CandidatePage full = translate_page(request.input, 0, fetch_count, effective_request.trace,
                                        request.budget, request.scratch, 0,
                                        require_runtime_paths, options);
    if (std::getenv("LAYA_TRACE")) {
        std::fprintf(stderr, "[trace] translate %s: %zu full candidates\n", request.input.c_str(), full.candidates.size());
        for (size_t i = 0; i < full.candidates.size() && i < 5; ++i) {
            const Candidate& c = full.candidates[i];
            std::fprintf(stderr, "[trace]   %s origin %d source %d syllables %s code %s freq %d composed %lld\n", c.text.c_str(),
                         static_cast<int>(c.origin), static_cast<int>(c.source), c.syllables.c_str(), c.code.c_str(),
                         c.frequency, static_cast<long long>(c.composed_score));
        }
    }
    std::vector<CandidateEntry> merged;
    merged.reserve(full.candidates.size() + request.page_size);
    for (auto& candidate : full.candidates) {
        merged.push_back(make_text_candidate_entry(std::move(candidate), request.input.size()));
    }
    const bool full_query_incomplete = effective_request.trace->deadline_exceeded ||
                                       effective_request.trace->scan_budget_truncated ||
                                       effective_request.trace->composition_truncated ||
                                       !full.extent.complete;
    if (full_query_incomplete) {
        result.status = merged.empty() ? TranslationStatus::kFailed
                                       : TranslationStatus::kStableDegraded;
    }
    const std::size_t full_count = merged.size();
    if (pinyin_resources_) {
        append_pinyin_partial_candidates(*dict_, *pinyin_resources_, pinyin_query_policy_,
                                         effective_request,
                                         pinyin_scheme() == PinyinSchemeKind::kShuangpin,
                                         candidate_learning_enabled_, merged, result.status);
    }
    // A long input whose last syllable is still being typed ("...yizhengj") has no whole-input
    // candidate. Offer the sentence for the syllables typed so far first, as Microsoft Pinyin
    // does: taking it leaves the last letters to go on with.
    const bool unfinished_sentence = insert_unfinished_sentence(request, full_count, merged);
    // Issue #57 (later_pages.h): long pinyin, whose pages after the first list the parts of the
    // input. As the composer's wide limits (compose: whole-input sentences of kWideSentenceSyllables
    // or more, no dictionary word covering the input unless the model scores the lattice), read from
    // the list itself so a page served from the query cache says the same; or the sentence of the
    // syllables typed so far put first.
    {
        const std::size_t whole = request.input.size();
        bool long_sentences = false;
        bool covered = false;
        for (const CandidateEntry& entry : merged) {
            const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
            if (!action || action->consumed_input_bytes != whole) continue;
            if (entry.candidate.origin == CandidateOrigin::kComposed) {
                long_sentences = long_sentences ||
                                 candidate_syllable_count(entry.candidate) >= kWideSentenceSyllables;
            } else {
                covered = true;
            }
        }
        result.segment_pages =
            unfinished_sentence || (long_sentences && (!covered || request.span_scorer != nullptr));
    }
    const std::size_t added_partial_count = merged.size() - full_count;
    group_parts_after_leading_wholes(request.input.size(), merged);

    result.page_index = request.page_index;
    result.page_offset = request.page_offset;
    result.page_size = request.page_size;
    const int available = static_cast<int>(merged.size());
    const int page_begin = (std::min)(request.page_offset, available);
    const int page_end = (std::min)(page_begin + request.page_size, available);
    annotate_fuzzy_matches(request.input, merged, page_begin, page_end);
    const int begin = (std::min)(request.page_offset, available);
    const int end = (std::min)(begin + request.page_size, available);
    const int known_count = (std::max)(
        available, full.extent.known_count + static_cast<int>(added_partial_count));
    const bool incomplete = result.status != TranslationStatus::kSuccess ||
                            !full.extent.complete;
    result.extent = make_candidate_extent(known_count, end, incomplete);
    result.entries.assign(std::make_move_iterator(merged.begin() + begin),
                          std::make_move_iterator(merged.begin() + end));
    if (!result.entries.empty()) {
        result.highlighted = 0;
    }
    return result;
}

// The paging pool's scan budget (issue #57 §3.2b): no exact or user scan limit and no cap, so its
// candidates do not depend on its size; the prefix scan (extension words, and the initials mode's
// matches) the first page's, doubled `effort` times; the caller's deadline.
// The initials style's prefix scan finds real matches: its pool takes the most effort at once
// (the ordinary lists' largest budget, so it holds what they list, T3), one build however it is cut.
static constexpr uint32_t kInitialsPagingEffort = 5;
static QueryBudget paging_budget(const std::string& input, uint32_t effort, const QueryDeadline& deadline) {
    constexpr uint32_t kNoLimit = (std::numeric_limits<uint32_t>::max)();
    QueryBudget budget = make_budget(static_cast<int>(input.size()), 1);
    budget.max_exact_scan = kNoLimit;
    budget.max_user_scan = kNoLimit;
    budget.max_prefix_scan = scale_query_limit(budget.max_prefix_scan, effort);
    budget.max_results_before_merge = 0;
    budget.topk = 0;
    budget.deadline = deadline;
    return budget;
}

TranslationResult PinyinTranslator::translate_paging(const TranslationRequest& request) {
    QueryTrace local_trace;
    QueryTrace* trace = request.trace ? request.trace : &local_trace;
    trace->deadline_exceeded = false;
    trace->scan_budget_truncated = false;
    trace->topk_truncated = false;
    trace->composition_truncated = false;
    const std::string& input = request.input;
    const QueryBudget budget = paging_budget(input, pinyin_query_policy_.initials_only ? kInitialsPagingEffort : 0,
                                             request.budget ? request.budget->deadline : QueryDeadline{});
    TranslationRequest pool_request = request;
    pool_request.budget = &budget;
    pool_request.trace = trace;

    PageOptions options;
    options.span_scorer = request.span_scorer;
    options.paging = true;
    CandidatePage full = translate_page(input, 0, kPagingPoolMax, trace, &budget, request.scratch, 0, true, options);
    std::vector<CandidateEntry> merged;
    merged.reserve(full.candidates.size());
    for (auto& candidate : full.candidates) {
        merged.push_back(make_text_candidate_entry(std::move(candidate), input.size()));
    }
    const std::size_t full_count = merged.size();
    TranslationStatus status = TranslationStatus::kSuccess;
    if (pinyin_resources_) {
        append_pinyin_partial_candidates(*dict_, *pinyin_resources_, pinyin_query_policy_, pool_request,
                                         pinyin_scheme() == PinyinSchemeKind::kShuangpin,
                                         candidate_learning_enabled_, merged, status);
    }
    insert_unfinished_sentence(pool_request, full_count, merged);
    group_parts_after_leading_wholes(input.size(), merged);

    // Cut to request.paging whole-input entries (the parts all stay).
    TranslationResult result;
    const auto whole = [&](const CandidateEntry& entry) {
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        return !action || action->consumed_input_bytes >= input.size();
    };
    int wholes = 0;
    bool cut = false;
    result.entries.reserve(merged.size());
    for (CandidateEntry& entry : merged) {
        if (whole(entry) && ++wholes > request.paging) {
            cut = true;
            continue;
        }
        result.entries.push_back(std::move(entry));
    }
    annotate_fuzzy_matches(input, result.entries, 0, static_cast<int>(result.entries.size()));
    const bool deadline = trace->deadline_exceeded || budget.deadline.expired();
    const int size = static_cast<int>(result.entries.size());
    result.page_size = request.page_size;
    // More whole-input entries than the pool holds: kHasMore; the deadline: incomplete.
    result.extent = make_candidate_extent(size + (cut || wholes == request.paging ? 1 : 0), size, deadline);
    if (deadline) {
        result.status = result.entries.empty() ? TranslationStatus::kFailed : TranslationStatus::kStableDegraded;
    }
    if (!result.entries.empty()) result.highlighted = 0;
    return result;
}

// The scan budget of the pool's head (translate_page for `head` candidates): a page's of that size,
// however the caller scaled its own, so a page and the next one's query share the pool; the caller's
// deadline. The whole list's calls take aux_full_scan_budget.
static QueryBudget aux_head_budget(const std::string& input, int head, const QueryBudget& caller) {
    QueryBudget budget = make_budget(static_cast<int>(input.size()), head);
    budget.max_results_before_merge =
        (std::max)(budget.max_results_before_merge, static_cast<uint32_t>(head + 1));
    budget.deadline = caller.deadline;
    return budget;
}

// The scan budget of an aux call for the whole list (the full-scan pool, the constrained list): the
// full scan's (translate_aux_full_scan: no budget, so no scan limit and no cap), only the caller's
// deadline. An input-length budget would cut a reading's words (1 letter: 128 + 512 entries) that
// the full scan lists. The initials mode reads no prefix entry for the paths no longer word can
// spell the input by (translate_page, exact_only: "y", "jx"); the others ("zh": zhi:hui spells z h)
// keep the input length's prefix limit, and a scan cut there leaves the list incomplete (scan_cut:
// not cached, kStableDegraded) rather than reading every zhi:* word.
static QueryBudget aux_full_scan_budget(const std::string& input, const QueryBudget& caller,
                                        bool initials_only) {
    constexpr uint32_t kNoLimit = (std::numeric_limits<uint32_t>::max)();
    QueryBudget budget;
    budget.max_exact_scan = kNoLimit;
    budget.max_prefix_scan =
        initials_only ? make_budget(static_cast<int>(input.size()), 1).max_prefix_scan : kNoLimit;
    budget.max_results_before_merge = 0;  // no cap: the page's own limit
    budget.topk = 0;
    budget.max_user_scan = kNoLimit;
    budget.deadline = caller.deadline;
    return budget;
}

TranslationResult PinyinTranslator::translate_aux(const TranslationRequest& request) {
    const AuxConstraint& aux = request.aux;
    QueryTrace local_trace;
    QueryTrace* trace = request.trace ? request.trace : &local_trace;
    trace->deadline_exceeded = false;
    trace->scan_budget_truncated = false;
    trace->topk_truncated = false;
    trace->composition_truncated = false;
    bool from_cache = false;
    const AuxPool* pool = aux_pool(request.input, request.budget, trace, &from_cache);
    bool complete = pool->complete;
    // Letters typed and an input that composes (only a pool that is the whole list: a pool of
    // homophones reads the input as one syllable, which composes no sentence): the whole list
    // again, with the composer's sentences constrained to the code beside the plain ones
    // (translate_page with the code for as many candidates as the full scan; the plain sentences
    // from the pool), kept by the code when composed without the model. Otherwise the pool alone.
    const std::vector<Candidate>* head = &pool->head;
    std::vector<Candidate> constrained;
    if (!aux.aux.empty() && pool->whole && pool->plain.ran) {
        const std::uint64_t table_version = aux.table_version();
        AuxCacheEntry* cached = nullptr;
        if (!request.span_scorer) {
            for (auto& entry : aux_cache_) {
                if (entry.input == request.input && entry.aux == aux.aux && entry.scheme == aux.scheme &&
                    entry.mode == aux.mode && entry.table_version == table_version &&
                    entry.versions == pool->versions) {
                    cached = &entry;
                    break;
                }
            }
        }
        if (cached) {
            cached->sequence = ++aux_cache_sequence_;
            head = &cached->head;
        } else {
            from_cache = false;
            QueryBudget budget;
            if (request.budget) {
                budget = aux_full_scan_budget(request.input, *request.budget,
                                              pinyin_query_policy_.initials_only);
            }
            trace->scan_budget_truncated = false;
            PageOptions options;
            options.span_scorer = request.span_scorer;
            options.aux = &aux;
            options.aux_plain_in = &pool->plain;
            constrained = translate_page(request.input, 0, kAuxFullScanPool, trace,
                                         request.budget ? &budget : nullptr, request.scratch, 0, true, options)
                              .candidates;
            // A scan cut short (the initials mode's prefix limit, aux_full_scan_budget) leaves the
            // list incomplete, as a deadline does: not cached, kStableDegraded.
            complete = complete && !trace->deadline_exceeded && !trace->scan_budget_truncated;
            head = &constrained;
            if (!request.span_scorer && complete) {
                if (aux_cache_.size() >= kMaxAuxCacheEntries) {
                    auto oldest = std::min_element(aux_cache_.begin(), aux_cache_.end(),
                                                   [](const AuxCacheEntry& a, const AuxCacheEntry& b) {
                                                       return a.sequence < b.sequence;
                                                   });
                    aux_cache_.erase(oldest);
                }
                AuxCacheEntry entry;
                entry.input = request.input;
                entry.aux = aux.aux;
                entry.scheme = aux.scheme;
                entry.mode = aux.mode;
                entry.table_version = table_version;
                entry.versions = pool->versions;
                entry.sequence = ++aux_cache_sequence_;
                entry.head = constrained;
                aux_cache_.push_back(std::move(entry));
            }
        }
    }
    // The constrained list is the whole list (its pool has no rest).
    std::vector<const Candidate*> list;
    list.reserve(head->size() + pool->rest.size());
    for (const Candidate& candidate : *head) list.push_back(&candidate);
    if (head == &pool->head) {
        for (const Candidate& candidate : pool->rest) list.push_back(&candidate);
    }
    TranslationResult result = aux_page(request, list, complete);
    // The pool's bounds are by design (its head's scan budget and size): only a deadline leaves
    // the list incomplete.
    trace->truncated = !complete;
    trace->scan_budget_truncated = false;
    trace->topk_truncated = false;
    trace->page_truncated = false;
    trace->cache_hit = from_cache;
    return result;
}

TranslationResult PinyinTranslator::translate_aux_full_scan(const TranslationRequest& request) {
    if (!dict_ || !dict_->is_open() || request.input.empty() || request.page_size <= 0 ||
        !request.aux.active || !request.aux.table) {
        return {};
    }
    PageOptions options;
    options.span_scorer = request.span_scorer;
    options.aux = &request.aux;
    QueryTrace trace;
    CandidatePage page = translate_page(request.input, 0, kAuxFullScanPool, &trace, nullptr, nullptr, 0, true, options);
    std::vector<const Candidate*> list;
    list.reserve(page.candidates.size());
    for (const Candidate& candidate : page.candidates) list.push_back(&candidate);
    return aux_page(request, list, !trace.deadline_exceeded);
}

TranslationResult PinyinTranslator::aux_page(const TranslationRequest& request,
                                             std::vector<const Candidate*>& list,
                                             bool complete) const {
    const AuxConstraint& aux = request.aux;
    TranslationResult result;
    result.page_index = request.page_index;
    result.page_offset = request.page_offset;
    result.page_size = request.page_size;
    const std::size_t block = aux_partition(
        list, aux.table.get(), aux.aux, aux.scheme, aux.mode,
        [](const Candidate* candidate) -> const std::string& { return candidate->text; },
        AuxPartitionOrder::kByTier);
    const int available = static_cast<int>(list.size());
    const int begin = (std::min)(request.page_offset, available);
    const int end = (std::min)(begin + request.page_size, available);
    result.aux_block_size = (std::max)(0, (std::min)(static_cast<int>(block) - begin, end - begin));
    for (int index = begin; index < end; ++index) {
        result.entries.push_back(
            make_text_candidate_entry(*list[static_cast<std::size_t>(index)], request.input.size()));
    }
    annotate_fuzzy_matches(request.input, result.entries, 0, static_cast<int>(result.entries.size()));
    result.extent = make_candidate_extent(available, end, !complete);
    if (!complete) {
        result.status = result.entries.empty() ? TranslationStatus::kFailed
                                               : TranslationStatus::kStableDegraded;
    }
    if (!result.entries.empty()) {
        result.highlighted = 0;
    }
    return result;
}

const PinyinTranslator::AuxPool* PinyinTranslator::aux_pool(const std::string& input,
                                                            const QueryBudget* budget,
                                                            QueryTrace* trace, bool* from_cache) {
    const QueryCacheVersions versions = query_cache_versions();
    for (auto& pool : aux_pool_cache_) {
        if (pool.input == input && pool.versions == versions) {
            pool.sequence = ++aux_pool_sequence_;
            *from_cache = true;
            return &pool;
        }
    }
    *from_cache = false;
    ++aux_work_.pool_builds;
    QueryTrace local_trace;
    if (!trace) trace = &local_trace;
    AuxPool pool;
    pool.input = input;
    pool.versions = versions;
    // The ordinary list's first `size` candidates: no code, no model, the runtime paths (as the
    // full scan: neither the Top-N index nor the query cache); its plain sentences kept for the codes.
    // The head under a page's scan budget; the full-scan pool (kAuxFullScanPool) under the full
    // scan's. `scan_cut`: a dictionary scan stopped at its budget.
    bool scan_cut = false;
    const auto plain_page = [&](int size) {
        // No code, no model: the plain list.
        pool.plain = AuxPlainComposition{};
        PageOptions options;
        options.aux_plain_out = &pool.plain;
        QueryBudget page_budget;
        if (budget) {
            page_budget = size >= kAuxFullScanPool
                              ? aux_full_scan_budget(input, *budget, pinyin_query_policy_.initials_only)
                              : aux_head_budget(input, size, *budget);
        }
        const bool truncated_before = trace->scan_budget_truncated;
        trace->scan_budget_truncated = false;
        std::vector<Candidate> candidates =
            translate_page(input, 0, size, trace, budget ? &page_budget : nullptr, nullptr, 0, true, options)
                .candidates;
        scan_cut = trace->scan_budget_truncated;
        trace->scan_budget_truncated = truncated_before || scan_cut;
        return candidates;
    };
    pool.head = plain_page(kAuxPoolHead);
    // A head whose scan stopped at its budget left words out, however few it found: not the list.
    if (scan_cut) pool.plain.cut = true;
    // Nothing left out (a long input's few words and sentences): the head is the list. Else the
    // homophones of the one-syllable readings, or the full scan when they cannot stand for it.
    bool complete = !trace->deadline_exceeded;
    bool full_scan = false;
    if (complete && !pool.plain.cut) {
        pool.whole = true;
    } else if (complete) {
        const QueryDeadline no_deadline;
        switch (add_aux_homophones(input, budget ? budget->deadline : no_deadline, pool)) {
        case AuxRest::kCovered:
            break;
        case AuxRest::kUncovered:
            full_scan = true;
            break;
        case AuxRest::kDeadline:
            complete = false;
            break;
        }
    }
    if (full_scan) {
        ++aux_work_.full_scan_pools;
        pool.rest.clear();
        pool.head = plain_page(kAuxFullScanPool);
        pool.whole = true;
        // A scan cut short (the initials mode's prefix limit, aux_full_scan_budget): incomplete, as
        // after a deadline (not cached, kStableDegraded).
        complete = !trace->deadline_exceeded && !scan_cut;
    }
    pool.complete = complete;
    if (!pool.complete) {
        aux_pool_uncached_ = std::move(pool);
        return &aux_pool_uncached_;
    }
    if (aux_pool_cache_.size() >= kMaxAuxPoolEntries) {
        aux_pool_cache_.erase(std::min_element(aux_pool_cache_.begin(), aux_pool_cache_.end(),
                                               [](const AuxPool& a, const AuxPool& b) {
                                                   return a.sequence < b.sequence;
                                               }));
    }
    pool.sequence = ++aux_pool_sequence_;
    aux_pool_cache_.push_back(std::move(pool));
    return &aux_pool_cache_.back();
}

PinyinTranslator::AuxRest PinyinTranslator::add_aux_homophones(const std::string& input,
                                                               const QueryDeadline& deadline,
                                                               AuxPool& pool) {
    // Not for the homophones to stand for: the initials mode (keep_initials_matches drops words),
    // sentences (composed, or over the typed letters).
    if (!dict_ || !pinyin_resources_ || pinyin_query_policy_.initials_only || pool.plain.typed_spans ||
        !pool.plain.sentences.empty()) {
        return AuxRest::kUncovered;
    }
    static constexpr std::size_t kMaxReadings = 32;     // "x" and its completions
    static constexpr std::size_t kMaxPaths = 128;       // translate_page's
    static constexpr uint32_t kMaxHomophones = 2048;  // a reading's words ("yi": 822)
    const bool shuangpin = pinyin_scheme() == PinyinSchemeKind::kShuangpin;
    // The readings as translate_page reads the input: the paths it segments the input into, the
    // segmentor's best (full pinyin), then the paths that complete the last syllable.
    SyllabifierOptions options;
    options.enable_fuzzy = pinyin_query_policy_.enable_fuzzy;
    options.fuzzy_groups = pinyin_query_policy_.fuzzy_groups;
    options.enable_terminal_completion = shuangpin;
    options.collect_path_metadata = true;
    const QueryDeadline* segment_deadline = deadline.enabled ? &deadline : nullptr;
    SegmentResult typed = pinyin_resources_->segment(input, segment_deadline, options);
    keep_letter_word_readings(*dict_, typed.paths);
    options.enable_terminal_completion = true;
    SegmentResult completed = pinyin_resources_->segment(input, segment_deadline, options);
    keep_letter_word_readings(*dict_, completed.paths);
    if (typed.deadline_exceeded || completed.deadline_exceeded) return AuxRest::kDeadline;
    if (typed.paths.size() > kMaxPaths || completed.paths.size() > kMaxPaths) return AuxRest::kUncovered;
    const bool input_is_syllables = reads_as_syllables(input, typed.paths);
    std::vector<Candidate> words;
    std::vector<std::vector<uint32_t>> readings;
    // A reading's words, ranked as translate_page ranks the words of its path. kCovered: go on.
    const auto add_reading = [&](const std::vector<std::string>& syllables, PathMatchTier tier,
                                 float credibility, bool abbreviated, bool fuzzy, uint32_t erhua) {
        std::vector<uint32_t> ids;
        for (const std::string& syllable : syllables) ids.push_back(dict_->syllable_to_id(syllable));
        if (ids.empty() || std::find(ids.begin(), ids.end(), UINT32_MAX) != ids.end()) {
            return AuxRest::kCovered;  // no reading (translate_page's add_path drops it too)
        }
        // Two syllables or more: their longer words and sentences are the full scan's.
        if (ids.size() != 1) return AuxRest::kUncovered;
        if (contains_ids(readings, ids)) return AuxRest::kCovered;  // its first path's rank, as there
        if (readings.size() >= kMaxReadings) return AuxRest::kUncovered;
        readings.push_back(ids);
        SpanLookupLimits limits;
        limits.max_range_queries = 1;
        limits.max_entry_scans = kMaxHomophones;
        limits.max_results = kMaxHomophones;
        limits.max_candidates_per_range = kMaxHomophones;
        SpanLookupStats stats;
        std::vector<Candidate> found;
        dict_->lookup_exact_span(ids, 0, ids.size(), limits, deadline, found, stats);
        if (stats.deadline_exceeded) return AuxRest::kDeadline;
        if (found.size() >= kMaxHomophones || stats.truncated) return AuxRest::kUncovered;
        if (erhua != 0) keep_erhua_characters(found, erhua);
        const std::string key = shuangpin ? canonical_pinyin_key(syllables) : std::string();
        for (Candidate& word : found) {
            if (!rank_fallback_candidate(word, tier, ids.size(), credibility, input_is_syllables, abbreviated,
                                         fuzzy)) {
                continue;
            }
            word.source = CandidateSource::kPinyin;
            if (!key.empty()) word.input_code = key;
            words.push_back(std::move(word));
        }
        return AuxRest::kCovered;
    };
    const auto add_path = [&](const SegmentedPath& path) {
        if (!path_consumes_entire_input(input, path)) {
            // Shuangpin: translate_page reads no such path; full pinyin looks its words up too.
            return shuangpin ? AuxRest::kCovered : AuxRest::kUncovered;
        }
        return add_reading(path.syllables, classify_path(path), path.credibility, path_uses_initial(path),
                           path_uses_fuzzy(path), erhua_mask(path));
    };
    for (const SegmentedPath& path : typed.paths) {
        const AuxRest added = add_path(path);
        if (added != AuxRest::kCovered) return added;
    }
    if (!shuangpin) {
        const AuxRest added =
            add_reading(segmentor_.segment_best(input), PathMatchTier::kNormal, 0.0f, false, false, 0);
        if (added != AuxRest::kCovered) return added;
    }
    for (const SegmentedPath& path : completed.paths) {
        if (path.spelling_types.empty() || path.spelling_types.back() != kCompletionSpelling) {
            continue;  // read above without completion
        }
        const AuxRest added = add_path(path);
        if (added != AuxRest::kCovered) return added;
    }
    remove_oversized_candidates(words);
    dict_->filter_disabled_system_candidates(words);
    if (!shuangpin) keep_separator_matches(input, words);
    std::stable_sort(words.begin(), words.end(),
                     [](const Candidate& a, const Candidate& b) { return a.frequency > b.frequency; });
    std::unordered_set<std::string> seen;
    for (const Candidate& candidate : pool.head) seen.insert(candidate.text);
    for (Candidate& word : words) {
        if (seen.insert(word.text).second) pool.rest.push_back(std::move(word));
    }
    // The rare characters last, as the full list has them (defer_extension_candidates): a common character of a
    // low frequency (俩 read lia, 99: candidate_tiers.h is_common_character) comes before every rare one; the
    // head's rare ones (its end, the higher scores) before the rest's.
    if (!pool.rest.empty()) {
        std::vector<Candidate> rare;
        const auto take_rare = [&rare](std::vector<Candidate>& from) {
            const auto common_end = std::stable_partition(
                from.begin(), from.end(), [](const Candidate& c) { return !is_rare_character(c); });
            for (auto it = common_end; it != from.end(); ++it) rare.push_back(std::move(*it));
            from.erase(common_end, from.end());
        };
        take_rare(pool.head);
        take_rare(pool.rest);
        for (Candidate& candidate : rare) pool.rest.push_back(std::move(candidate));
    }
    return AuxRest::kCovered;
}

// ---- Shuangpin + jianpin: the full-pinyin bridge (user 2026-12-10) ----
//
// A shuangpin input with keys typed alone ("tigsbcw": ti, gs=gong, bc=bao, w alone) is also read
// as full pinyin: the pairs written as their syllables, the keys alone as the initials they stand
// for (v -> zh; a zero-initial syllable's key -> a, e, o), "tigongbaow".
//   1. shuangpin_bridge_readings: a few readings of the keys, best first.
//   2. bridge_translate: the scheme's own list; each reading by the full-pinyin translator, keeping
//      the candidates that spell the reading's tokens, mapped back onto the keys; all merged.

namespace {

// Up to this many keys an input is also read with every key alone (vg: 中国 beside 正). A longer
// input whose keys all pair up is not bridged.
constexpr std::size_t kBridgeAllInitialsMaxKeys = 6;
// Each reading is a full translation: at most kBridgeMaxReadings, fewer for a long input (about
// kBridgeReadingKeys keys translated in all, at least one reading).
constexpr std::size_t kBridgeMaxReadings = 6;
constexpr std::size_t kBridgeReadingKeys = 64;
// Segmentations listed before the best ones are picked, at most.
constexpr std::size_t kBridgeMaxSegmentations = 48;
// Spellings of one segmentation (a key alone for several initials, ABC's o: a e o), at most.
constexpr std::size_t kBridgeMaxSpellings = 3;
// The first reading also gives the parts (words for the first keys), up to this many keys.
constexpr std::size_t kBridgePartsMaxKeys = 24;
// Whole-input candidates taken from each reading for a first page. More when the keys pair: read
// as initials, s, c, z also give sh, ch, zh words (ds: 大事) that do not spell the keys and are
// dropped, so 12 can leave none of the keys' own (大赛, 打算).
constexpr int kBridgeFetch = 12;
constexpr int kBridgeFetchPaired = 30;
// When every key is in a pair (ziranma ty = ting) the bridge's only reading is every key alone (t y),
// and the scheme's syllables lead (issue #68): its first kBridgeSchemeFirst whole-input candidates,
// at most kBridgeInitialsWords of the initials' words (同意), the scheme's other whole-input
// candidates, then the initials' other words. The bridge gives no parts there: they were one key's
// characters (t: 他 天) flooding page 2.
constexpr std::size_t kBridgeSchemeFirst = 7;
constexpr std::size_t kBridgeInitialsWords = 3;

// The initial a syllable starts with: zh, ch, sh, else its first letter.
std::string_view bridge_initial_of(std::string_view syllable) {
    if (syllable.size() >= 2 && syllable[1] == 'h' &&
        (syllable[0] == 'z' || syllable[0] == 'c' || syllable[0] == 's')) {
        return syllable.substr(0, 2);
    }
    return syllable.substr(0, 1);
}

// The syllables a pair of keys spells in the scheme (normal spellings the dictionary knows).
std::vector<std::string> bridge_pair_syllables(const PinyinResourceSet& resources, const Dict& dict,
                                               std::string_view keys) {
    std::vector<std::string> syllables;
    for (const SpellingMatch& match : resources.prefix_search(keys, false, 0)) {
        if (match.input_key_len != 2 || match.type != kNormalSpelling ||
            dict.syllable_to_id(match.syllable) == UINT32_MAX ||
            std::find(syllables.begin(), syllables.end(), match.syllable) != syllables.end()) {
            continue;
        }
        syllables.push_back(match.syllable);
    }
    return syllables;
}

// How well two syllables side by side read as a word: ln(1 + frequency) of the commonest one.
double bridge_word_score(Dict& dict, const std::string& first, const std::string& second) {
    double best = 0.0;
    const std::vector<uint32_t> ids = {dict.syllable_to_id(first), dict.syllable_to_id(second)};
    for (const Candidate& word : dict.lookup_by_ids(ids, 1, nullptr, nullptr, true)) {
        best = (std::max)(best, std::log1p(static_cast<double>((std::max)(word.source_frequency, 0))));
    }
    return best;
}

std::size_t bridge_entry_consumed(const CandidateEntry& entry, std::size_t whole) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action ? action->consumed_input_bytes : whole;
}

// Maps a full-pinyin candidate of `reading` back onto the shuangpin keys; false when it does not
// spell the reading's tokens (the full-pinyin translator also reads xian as xi'an, cuts a pair).
// The model reads the letters typed (candidate.input_code, "tigongbaow"); learning keeps the
// syllables (the variants' input_code, "tigongbaowen") as the scheme's own candidates do.
bool bridge_map_back(const PinyinTranslator::ShuangpinBridgeReading& reading, CandidateEntry& entry) {
    auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    if (!action) return false;
    const auto token = std::find_if(reading.tokens.begin(), reading.tokens.end(), [&](const auto& t) {
        return t.fp_end == action->consumed_input_bytes;
    });
    if (token == reading.tokens.end()) return false;
    const std::size_t token_count = static_cast<std::size_t>(token - reading.tokens.begin()) + 1;
    if (!PinyinTranslator::shuangpin_bridge_spells(reading, token_count, entry.candidate.syllables)) return false;

    const std::string typed = reading.full.substr(0, action->consumed_input_bytes);
    std::string canonical = entry.candidate.syllables;
    canonical.erase(std::remove(canonical.begin(), canonical.end(), ':'), canonical.end());
    if (entry.candidate.code.empty() || entry.candidate.code == typed) entry.candidate.code = canonical;
    entry.candidate.input_code = typed;
    action->consumed_input_bytes = token->sp_end;
    action->preedit_boundaries.clear();
    for (auto& variant : action->variants) {
        variant.input_code = canonical;
        if (variant.code.empty() || variant.code == typed) variant.code = canonical;
    }
    return true;
}

}  // namespace

void PinyinTranslator::set_shuangpin_bridge(std::shared_ptr<const PinyinResourceSet> full,
                                            PinyinQueryPolicy policy) {
    bridge_.reset();
    bridge_key_initials_.clear();
    if (!full || full->kind() != PinyinSchemeKind::kFullPinyin || !dict_ || !pinyin_resources_ ||
        pinyin_resources_->kind() != PinyinSchemeKind::kShuangpin) {
        return;
    }
    // A key alone stands for the initials of the syllables its pairs spell.
    static constexpr std::string_view kKeys = "abcdefghijklmnopqrstuvwxyz;";
    for (const char first : kKeys) {
        for (const char second : kKeys) {
            const char keys[2] = {first, second};
            for (const std::string& syllable :
                 bridge_pair_syllables(*pinyin_resources_, *dict_, std::string_view(keys, 2))) {
                auto& initials = bridge_key_initials_[first];
                const std::string initial(bridge_initial_of(syllable));
                if (std::find(initials.begin(), initials.end(), initial) == initials.end()) {
                    initials.push_back(initial);
                }
            }
        }
    }
    bridge_ = std::make_unique<PinyinTranslator>();
    bridge_->set_dict(dict_);
    policy.initials_only = false;
    bridge_->bind_pinyin(std::move(full), policy);
    bridge_->set_short_cache(short_cache_);
    bridge_->set_sentence_composition_enabled(sentence_composition_enabled_);
    bridge_->set_candidate_learning_enabled(candidate_learning_enabled_);
    bridge_->set_typo_correction_enabled(false);  // its readings are the keys' own (initials)
}

std::vector<PinyinTranslator::ShuangpinBridgeReading> PinyinTranslator::shuangpin_bridge_readings(
    const std::string& input, int* min_singles) const {
    std::vector<ShuangpinBridgeReading> readings;
    if (min_singles) *min_singles = -1;
    if (!bridge_ || input.empty()) return readings;
    const std::size_t n = input.size();

    // What each key can be: the start of a pair (its syllables) or a key alone (its initials).
    std::vector<std::vector<std::string>> pair(n);
    std::vector<std::vector<std::string>> alone(n);
    // A key alone is also its letter (letter_units.h: xiaohe u is sh, and the u of U盘), when the
    // dictionary has that letter unit and the key is not already its own initial (b: B站 reads the
    // same). The one way a letter word gets into a shuangpin sentence (我用U盘 for "woysupj"): a letter
    // takes one key, so it stands only where a key alone stands, never cutting a pair in two (the
    // scheme's own sentences have whole syllables only, is_complete_normal_path). And it comes after
    // the initials: the same keys read as initials first (股市收盘, then 股市U盘, for "guuiupj", as 收盘
    // before U盘 for "upj"), and a reading with a letter only takes room the initials' readings leave
    // (they are spelled first, on their own, so a letter never takes one's place).
    std::vector<std::string> letter(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (i + 1 < n) {
            pair[i] = bridge_pair_syllables(*pinyin_resources_, *dict_, std::string_view(input).substr(i, 2));
        }
        const auto found = bridge_key_initials_.find(input[i]);
        if (found == bridge_key_initials_.end()) continue;
        alone[i] = found->second;
        const std::string key(1, input[i]);
        if (is_letter_unit(key) && dict_->syllable_to_id(key) != UINT32_MAX &&
            std::find(alone[i].begin(), alone[i].end(), key) == alone[i].end()) {
            letter[i] = key;
        }
    }

    // fewest[i]: the fewest keys alone in a reading of the keys from i on.
    constexpr int kNone = INT_MAX / 2;
    std::vector<int> fewest(n + 1, kNone);
    fewest[n] = 0;
    for (std::size_t i = n; i-- > 0;) {
        if (!pair[i].empty()) fewest[i] = fewest[i + 2];
        if (!alone[i].empty()) fewest[i] = (std::min)(fewest[i], fewest[i + 1] + 1);
    }
    if (fewest[0] >= kNone) return readings;
    if (min_singles) *min_singles = fewest[0];

    const auto has_letter = [](const ShuangpinBridgeReading& reading) {
        return std::any_of(reading.tokens.begin(), reading.tokens.end(),
                           [](const ShuangpinBridgeToken& token) { return token.letter; });
    };
    // A segmentation is its token ends: a token of two keys is a pair, of one key a key alone.
    // Spelled out: a pair by its first syllable, a key alone by each initial it stands for.
    // With `letters`, only the spellings with a key alone read as its letter (after its initials).
    const auto spell = [&](const std::vector<std::size_t>& ends, bool letters) {
        std::vector<ShuangpinBridgeReading> spelled(1);
        std::size_t begin = 0;
        for (const std::size_t end : ends) {
            const bool single = end - begin == 1;
            const bool with_letter = single && letters && !letter[begin].empty();
            const std::size_t options = single ? alone[begin].size() + (with_letter ? 1 : 0) : 1;
            std::vector<ShuangpinBridgeReading> next;
            for (const ShuangpinBridgeReading& reading : spelled) {
                for (std::size_t o = 0; o < options && next.size() < kBridgeMaxSpellings; ++o) {
                    ShuangpinBridgeReading longer = reading;
                    ShuangpinBridgeToken token;
                    token.single = single;
                    if (single) {
                        token.letter = o == alone[begin].size();
                        token.initial = token.letter ? letter[begin] : alone[begin][o];
                        longer.full += token.initial;
                    } else {
                        token.syllables = pair[begin];
                        longer.full += token.syllables.front();
                    }
                    token.sp_end = end;
                    token.fp_end = longer.full.size();
                    longer.tokens.push_back(std::move(token));
                    next.push_back(std::move(longer));
                }
            }
            spelled = std::move(next);
            begin = end;
        }
        for (ShuangpinBridgeReading& reading : spelled) {
            if (!letters || has_letter(reading)) readings.push_back(std::move(reading));
        }
    };

    if (fewest[0] > 0) {
        // The segmentations with the fewest keys alone (pairs tried first).
        std::vector<std::vector<std::size_t>> segmentations;
        std::vector<std::size_t> ends;
        std::function<void(std::size_t, int)> walk = [&](std::size_t i, int singles) {
            if (segmentations.size() >= kBridgeMaxSegmentations || singles + fewest[i] > fewest[0]) return;
            if (i == n) {
                segmentations.push_back(ends);
                return;
            }
            if (!pair[i].empty()) {
                ends.push_back(i + 2);
                walk(i + 2, singles);
                ends.pop_back();
            }
            if (!alone[i].empty()) {
                ends.push_back(i + 1);
                walk(i + 1, singles + 1);
                ends.pop_back();
            }
        };
        walk(0, 0);

        // Best first: the one whose neighbouring pairs read as the commonest words.
        std::vector<double> word(n, 0.0);  // the pair at i with the pair at i + 2
        for (std::size_t i = 0; i + 2 < n; ++i) {
            if (!pair[i].empty() && !pair[i + 2].empty()) {
                word[i] = bridge_word_score(*dict_, pair[i].front(), pair[i + 2].front());
            }
        }
        std::vector<std::pair<double, std::size_t>> ranked;  // score, segmentation
        for (std::size_t s = 0; s < segmentations.size(); ++s) {
            double score = 0.0;
            std::size_t begin = 0;
            for (std::size_t k = 0; k + 1 < segmentations[s].size(); ++k) {
                const std::size_t end = segmentations[s][k];
                if (end - begin == 2 && segmentations[s][k + 1] - end == 2) score += word[begin];
                begin = end;
            }
            ranked.emplace_back(score, s);
        }
        std::stable_sort(ranked.begin(), ranked.end(),
                         [](const auto& a, const auto& b) { return a.first > b.first; });

        // The initials' readings first, spelled on their own: the same as with no letter words. Then
        // the readings with a letter, in the room they leave. Spelled together, a letter could take a
        // spelling's place under kBridgeMaxSpellings from a key alone for several initials (microsoft
        // o: a e o, next to a u alone) and push an initials' reading out.
        const std::size_t most = std::clamp(kBridgeReadingKeys / n, std::size_t{1}, kBridgeMaxReadings);
        for (const bool letters : {false, true}) {
            for (const auto& scored : ranked) {
                if (readings.size() >= most) break;
                spell(segmentations[scored.second], letters);
            }
        }
        if (readings.size() > most) readings.resize(most);  // a key alone for several initials
    }
    // A short input: every key alone too (jianpin), unless that is the reading already.
    if (n <= kBridgeAllInitialsMaxKeys && fewest[0] < static_cast<int>(n) &&
        std::none_of(alone.begin(), alone.end(), [](const auto& initials) { return initials.empty(); })) {
        std::vector<std::size_t> ends(n);
        std::iota(ends.begin(), ends.end(), std::size_t{1});
        spell(ends, false);  // initials only: a word of letters alone (KTV) is the scheme's own
    }
    return readings;
}

bool PinyinTranslator::shuangpin_bridge_spells(const ShuangpinBridgeReading& reading, std::size_t token_count,
                                               const std::string& syllables) {
    if (token_count == 0 || token_count > reading.tokens.size() || syllables.empty()) return false;
    std::size_t begin = 0;
    for (std::size_t k = 0; k < token_count; ++k) {
        if (begin > syllables.size()) return false;
        std::size_t end = syllables.find(':', begin);
        if (end == std::string::npos) end = syllables.size();
        const std::string_view syllable(syllables.data() + begin, end - begin);
        begin = end + 1;
        const ShuangpinBridgeToken& token = reading.tokens[k];
        if (syllable.empty()) return false;
        if (token.single ? bridge_initial_of(syllable) != token.initial
                         : std::find(token.syllables.begin(), token.syllables.end(), syllable) ==
                               token.syllables.end()) {
            return false;
        }
    }
    return begin == syllables.size() + 1;  // no syllable left over
}

bool PinyinTranslator::bridge_translate(const TranslationRequest& request, TranslationResult& result) {
    int min_singles = -1;
    const std::vector<ShuangpinBridgeReading> readings = shuangpin_bridge_readings(request.input, &min_singles);
    if (readings.empty()) return false;
    const std::size_t whole = request.input.size();
    const bool paging = request.paging > 0;
    const bool keys_pair = min_singles == 0;  // every key in a pair: see kBridgeSchemeFirst

    // The scheme's own list (a first page: enough to merge from).
    TranslationRequest sp_request = request;
    if (!paging) {
        sp_request.page_index = 0;
        sp_request.page_offset = 0;
        sp_request.page_size = (std::max)(request.page_offset + request.page_size + 1, 30);
    }
    TranslationResult sp = translate_scheme(sp_request);
    bool more = !paging && candidate_extent_may_continue(sp.extent, static_cast<int>(sp.entries.size()));

    // Each reading by the full-pinyin translator, its candidates mapped back onto the keys: the
    // whole-input ones of each, the parts of the first.
    std::vector<std::vector<CandidateEntry>> wholes(readings.size());
    std::vector<CandidateEntry> parts;
    for (std::size_t r = 0; r < readings.size(); ++r) {
        const ShuangpinBridgeReading& reading = readings[r];
        TranslationRequest fp_request;
        fp_request.scheme = request.scheme;
        fp_request.input = reading.full;
        fp_request.page_size = paging ? request.page_size : keys_pair ? kBridgeFetchPaired : kBridgeFetch;
        fp_request.paging = request.paging;
        fp_request.policy = request.policy;
        fp_request.policy.allow_partial_selection = r == 0 && whole <= kBridgePartsMaxKeys && !keys_pair;
        fp_request.budget = request.budget;
        fp_request.span_scorer = request.span_scorer;
        for (const ShuangpinBridgeToken& token : reading.tokens) bridge_->required_bounds_.push_back(token.fp_end);
        TranslationResult fr = bridge_->translate(fp_request);
        bridge_->required_bounds_.clear();
        more = more || (!paging && candidate_extent_may_continue(fr.extent, static_cast<int>(fr.entries.size())));
        for (CandidateEntry& entry : fr.entries) {
            if (!bridge_map_back(reading, entry)) continue;
            if (bridge_entry_consumed(entry, whole) == whole) {
                wholes[r].push_back(std::move(entry));
            } else if (r == 0) {
                parts.push_back(std::move(entry));
            }
        }
    }

    // Merged: the readings' wholes in turn (each one's best first), the scheme's wholes; then the parts
    // (the scheme's, the bridge's). When the keys pair, the scheme's first wholes lead and only a few
    // of the bridge's come before the scheme's others (kBridgeSchemeFirst).
    std::vector<CandidateEntry> sp_wholes;
    std::vector<CandidateEntry> sp_parts;
    for (CandidateEntry& entry : sp.entries) {
        (bridge_entry_consumed(entry, whole) >= whole ? sp_wholes : sp_parts).push_back(std::move(entry));
    }
    std::vector<CandidateEntry*> bridge_wholes;
    for (std::size_t k = 0;; ++k) {
        bool any = false;
        for (auto& list : wholes) {
            if (k < list.size()) {
                any = true;
                bridge_wholes.push_back(&list[k]);
            }
        }
        if (!any) break;
    }
    std::vector<CandidateEntry> merged;
    std::unordered_set<std::string> seen_wholes;
    const auto add_whole = [&](CandidateEntry& entry) {
        if (!seen_wholes.insert(entry.candidate.text).second) return false;
        merged.push_back(std::move(entry));
        return true;
    };
    // A letter word the scheme reads whole (xiaohe "upj": U盘, the u key typed as the letter; "bvj":
    // B站) has every key typed in full (letter_units.h), as when the keys pair: the scheme's list
    // leads, so the word stays on the first page among the bridge's words (收盘, 本站). Words only: the
    // scheme composes no sentence with a letter (is_complete_normal_path); the bridge does, a letter
    // after the initials its key stands for (shuangpin_bridge_readings).
    const bool typed_in_full =
        keys_pair || std::any_of(sp_wholes.begin(), sp_wholes.end(), [](const CandidateEntry& entry) {
            return has_letter_unit(entry.candidate.syllables);
        });
    const std::size_t scheme_first = typed_in_full ? kBridgeSchemeFirst : 0;
    const std::size_t bridge_first = typed_in_full ? kBridgeInitialsWords : bridge_wholes.size();
    std::size_t s = 0;
    for (; s < sp_wholes.size() && s < scheme_first; ++s) add_whole(sp_wholes[s]);
    std::size_t b = 0;
    for (std::size_t added = 0; b < bridge_wholes.size() && added < bridge_first; ++b) {
        if (add_whole(*bridge_wholes[b])) ++added;
    }
    for (; s < sp_wholes.size(); ++s) add_whole(sp_wholes[s]);
    for (; b < bridge_wholes.size(); ++b) add_whole(*bridge_wholes[b]);
    std::unordered_set<std::string> seen_parts;
    for (auto* list : {&sp_parts, &parts}) {
        for (CandidateEntry& entry : *list) {
            const std::string key = entry.candidate.text + '\x1f' + std::to_string(bridge_entry_consumed(entry, whole));
            if (seen_parts.insert(key).second) merged.push_back(std::move(entry));
        }
    }
    group_parts_after_leading_wholes(whole, merged);

    result = TranslationResult();
    result.status = sp.status;
    if (result.status == TranslationStatus::kFailed && !merged.empty()) {
        result.status = TranslationStatus::kStableDegraded;
    }
    result.segment_pages = sp.segment_pages;
    result.page_size = request.page_size;
    if (paging) {
        // Cut to request.paging whole-input entries (the parts all stay), as translate_paging does.
        int count = 0;
        bool cut = false;
        for (CandidateEntry& entry : merged) {
            if (bridge_entry_consumed(entry, whole) >= whole && ++count > request.paging) {
                cut = true;
                continue;
            }
            result.entries.push_back(std::move(entry));
        }
        const int size = static_cast<int>(result.entries.size());
        const bool deadline = !sp.extent.complete || (request.budget && request.budget->deadline.expired());
        result.extent = make_candidate_extent(size + (cut || count == request.paging ? 1 : 0), size, deadline);
    } else {
        result.page_index = request.page_index;
        result.page_offset = request.page_offset;
        const int available = static_cast<int>(merged.size());
        const int begin = (std::min)(request.page_offset, available);
        const int end = (std::min)(begin + request.page_size, available);
        result.extent = make_candidate_extent((std::max)(available, more ? end + 1 : 0), end,
                                              result.status != TranslationStatus::kSuccess || !sp.extent.complete);
        result.entries.assign(std::make_move_iterator(merged.begin() + begin),
                              std::make_move_iterator(merged.begin() + end));
    }
    if (!result.entries.empty()) result.highlighted = 0;
    return true;
}

} // namespace cxxime
