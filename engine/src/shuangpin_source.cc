// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Shuangpin's own part of PinyinTranslator: where its candidates come from and the one rule they pass.
//   lookup_shuangpin_paths   the fast path: each path's key in the letter-keyed stores;
//   finish_shuangpin_path    what one path found (the fast path's or the dictionary's), kept to its reading;
//   translate_shuangpin      translate() for a shuangpin scheme: the scheme's list, merged with the
//                            full-pinyin bridge's (shuangpin_bridge.cc) when keys are typed alone;
//   shuangpin_scheme_list    the scheme's own list (translate_scheme), through the reading gate;
//   keep_spellable_readings  the reading gate.
//
// A path's key is its syllables with their bounds (ShuangpinKey: "zhu:qi" for xiaohe vu'qi). The
// dictionary is asked by syllables (Dict::lookup_by_ids), so its words read the path. The other stores
// (the Top-N index, the user's words and word lists, learned words, manual pins) are kept by the letters
// of the full pinyin ("zhuqi"), which also find the words full pinyin reads there: 竹签 zhu:qian (qi still
// being typed), 住起来 zhu:qi:lai, and for "fangan" 反感 fan:gan (the bounds elsewhere). A path keeps
// only its reading's (住起来 stays, a longer word of the same syllables), so the reading gate after
// the list rarely has anything left to drop.

#include <cxxime/translator.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <map>
#include <string_view>
#include <variant>

#include <cxxime/short_code_cache.h>

#include "pinyin_path_filter.h"
#include "pinyin_query_key.h"
#include "pinyin_translator_internal.h"
#include "reading_match.h"

namespace cxxime {

using namespace pinyin_internal;

namespace {

// Whole-input paths looked up on the fast path, at most.
constexpr std::size_t kMaxIndexedPaths = 8;
// A path asks the Top-N index for all it holds of its letters (64 a key, scripts/build_pinyin_topn.py):
// keeping its reading leaves fewer, and the fast path needs `need` of them.
constexpr int kIndexFetch = 64;

// Whether a candidate's `syllables` read `reading`: the same syllables, or more after them
// (zhu:qi:lai for "zhu:qi"; not zhu:qian). No syllables: nothing to check.
bool reads(std::string_view syllables, std::string_view reading) {
    if (syllables.empty()) return true;
    return syllables.size() >= reading.size() && syllables.compare(0, reading.size(), reading) == 0 &&
           (syllables.size() == reading.size() || syllables[reading.size()] == ':');
}

// The scheme's list is asked from its first candidate and longer than the page (at least this many):
// what the gate drops leaves the page full, and the bridge has enough of it to merge from.
constexpr int kSchemeListMin = 30;

std::size_t consumed_bytes(const CandidateEntry& entry, std::size_t whole) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action ? action->consumed_input_bytes : whole;
}

}  // namespace

ShuangpinKey pinyin_internal::shuangpin_key(const std::vector<std::string>& syllables) {
    ShuangpinKey key;
    for (const std::string& syllable : syllables) {
        if (!key.reading.empty()) key.reading += ':';
        key.reading += syllable;
    }
    key.letters = canonical_pinyin_key(syllables);
    return key;
}

void PinyinTranslator::finish_shuangpin_path(const std::string& reading, const std::string& letters,
                                             std::vector<Candidate>& candidates) const {
    if (letters.empty()) return;
    if (candidate_learning_enabled_) {
        // No cut to a page's worth here (the callers cut): the letters' other readings go below,
        // and a cut before that would leave too few of this reading; the fast path would then fall
        // back to the slow one, and learning on would order a page unlike learning off.
        dict_->apply_candidate_preferences(letters, CandidateSource::kPinyin, candidates,
                                           (std::numeric_limits<int>::max)());
    }
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                    [&](const Candidate& candidate) { return !reads(candidate.syllables, reading); }),
                     candidates.end());
    dict_->filter_disabled_system_candidates(candidates);
    for (auto& candidate : candidates) {
        candidate.input_code = letters;
    }
}

PinyinTranslator::IndexedFastResult PinyinTranslator::lookup_shuangpin_paths(
    const std::string& pinyin, const std::vector<SegmentedPath>& paths, std::size_t max_paths, int need,
    bool input_is_syllables, QueryTrace* trace) const {
    struct IndexedPath {
        ShuangpinKey key;
        PathMatchTier tier = PathMatchTier::kNormal;
        std::size_t syllable_count = 0;
        float credibility = 0.0f;
    };
    std::vector<IndexedPath> indexed;
    for (std::size_t index = 0; index < paths.size() && index < max_paths; ++index) {
        const SegmentedPath& path = paths[index];
        if (!path_consumes_entire_input(pinyin, path)) continue;
        ShuangpinKey key = shuangpin_key(path.syllables);
        if (key.letters.empty() || !is_indexable_key(key.letters)) continue;
        const PathMatchTier tier = classify_path(path);
        const auto existing = std::find_if(indexed.begin(), indexed.end(),
                                           [&](const IndexedPath& item) { return item.key.reading == key.reading; });
        if (existing != indexed.end()) {
            if (static_cast<int>(tier) < static_cast<int>(existing->tier)) existing->tier = tier;
            existing->credibility = (std::max)(existing->credibility, path.credibility);
            continue;
        }
        indexed.push_back({std::move(key), tier, path.syllables.size(), path.credibility});
        if (indexed.size() >= kMaxIndexedPaths) break;
    }

    IndexedFastResult fast;
    for (const IndexedPath& path : indexed) {
        IndexedFastResult found = lookup_indexed_fast(path.key.letters, (std::max)(need, kIndexFetch), trace);
        if (path.tier != PathMatchTier::kNormal) {
            found.candidates.erase(
                std::remove_if(found.candidates.begin(), found.candidates.end(),
                               [&](Candidate& candidate) {
                                   return !rank_fallback_candidate(
                                       candidate, path.tier, path.syllable_count, path.credibility,
                                       input_is_syllables,
                                       path.tier == PathMatchTier::kAbbreviation || path.tier == PathMatchTier::kMixed,
                                       false);
                               }),
                found.candidates.end());
        }
        finish_shuangpin_path(path.key.reading, path.key.letters, found.candidates);
        for (auto& candidate : found.candidates) {
            merge_candidate_by_score(fast.candidates, std::move(candidate));
        }
        fast.hit = fast.hit || found.hit;
        // One normal path: its reading's best are its Top-N list's best (asked for all of it).
        fast.complete_index_hit =
            indexed.size() == 1 && path.tier == PathMatchTier::kNormal && found.complete_index_hit;
    }
    remove_oversized_candidates(fast.candidates);
    sort_candidates_by_score(fast.candidates);
    if (static_cast<int>(fast.candidates.size()) > need) fast.candidates.resize(need);
    for (auto it = indexed.rbegin(); it != indexed.rend(); ++it) {
        dict_->apply_manual_candidate_order(it->key.letters, CandidateSource::kPinyin, fast.candidates, need,
                                            it->key.letters);
    }
    return fast;
}

// THE shuangpin reading rule (PR #73 by ycbrd; user 2026-12-10: two keys are a finished syllable).
// Every candidate of the scheme's list reads syllables the keys typed can spell, by the scheme's
// spelling table (TypedReadingMatcher). Two keys are a whole syllable with fixed bounds, so the
// readings full pinyin's letters would also allow are not the keys': 竹签 zhu:qian for xiaohe vu'qi
// (the letters "zhuqi" still typing qian), 反感 fan:gan for fh'an (fang'an; "fangan" cut elsewhere),
// 西安 xi:an for xm (xian); nor a word learned or pinned under those letters (先 xian learned under
// "xi", 就 jiu as the part ji of ji'xu). What passes:
//   - a whole-input candidate whose reading the keys spell, the last key alone being the syllable
//     still typed (竹签 for vu'q) and a longer word going on past the keys (住起来 zhu:qi:lai, vu'qi);
//   - a part (a candidate for the first keys) whose reading those keys spell in full;
//   - fuzzy spellings of the groups that are on (chen's keys spell cheng with en_eng); a letter by its
//     own key (U盘 for upj); 儿 by the scheme's r after a syllable.
// A candidate with no reading has nothing to check. The bridge's candidates are merged after the gate
// (Candidate::shuangpin_bridge: read as full pinyin, keys alone as initials; shuangpin_bridge.cc keeps
// those that spell its reading's tokens).
// One place, the end of the scheme's list, so it covers every source of the list: the dictionary, the
// Top-N index, the user's words and word lists, the learned words and manual pins (one store for all
// methods, user 2026-12-12: a stored word shows where the keys typed can spell it), the parts, the aux
// lists. shuangpin_source asks those sources by the keys' syllables, so the gate rarely drops one.
std::size_t PinyinTranslator::keep_spellable_readings(const std::string& input,
                                                      std::vector<CandidateEntry>& entries,
                                                      std::size_t head) const {
    if (!pinyin_resources_ || input.empty()) return 0;
    TypedReadingOptions options;
    options.enable_fuzzy = pinyin_query_policy_.enable_fuzzy;
    options.fuzzy_groups = pinyin_query_policy_.fuzzy_groups;
    std::map<std::size_t, TypedReadingMatcher> matchers;  // by the keys a candidate consumes
    const auto spellable = [&](const CandidateEntry& entry) {
        const Candidate& candidate = entry.candidate;
        if (candidate.syllables.empty() || candidate.shuangpin_bridge) return true;
        const std::size_t consumed = (std::min)(consumed_bytes(entry, input.size()), input.size());
        auto matcher = matchers.find(consumed);
        if (matcher == matchers.end()) {
            TypedReadingOptions keys_options = options;
            keys_options.still_typing = consumed == input.size();  // a part's keys are typed in full
            matcher = matchers.emplace(consumed, TypedReadingMatcher(*pinyin_resources_, input.substr(0, consumed),
                                                                     keys_options))
                          .first;
        }
        return matcher->second.matches(candidate.syllables);
    };
    std::size_t dropped_in_head = 0;
    std::vector<CandidateEntry> kept;
    kept.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (spellable(entries[i])) {
            kept.push_back(std::move(entries[i]));
            continue;
        }
        if (i < head) ++dropped_in_head;
        if (std::getenv("LAYA_TRACE"))
            std::fprintf(stderr, "[trace] reading gate %s: drops %s (%s)\n", input.c_str(),
                         entries[i].candidate.text.c_str(), entries[i].candidate.syllables.c_str());
    }
    entries = std::move(kept);
    return dropped_in_head;
}

TranslationResult PinyinTranslator::shuangpin_scheme_list(const TranslationRequest& request) {
    TranslationRequest list_request = request;
    if (request.paging == 0) {
        list_request.page_index = 0;
        list_request.page_offset = 0;
        list_request.page_size = (std::max)(request.page_offset + request.page_size + 1, kSchemeListMin);
    }
    TranslationResult list = translate_scheme(list_request);
    const int before = static_cast<int>(list.entries.size());
    keep_spellable_readings(request.input, list.entries);
    const int after = static_cast<int>(list.entries.size());
    if (after != before) {
        list.extent = make_candidate_extent(list.extent.known_count - (before - after), after, !list.extent.complete);
        if (list.entries.empty()) list.highlighted = -1;
    }
    return list;
}

TranslationResult PinyinTranslator::translate_shuangpin(const TranslationRequest& request, bool slots_error) {
    // F1 aux state: its page as built (the matching block counted on it), gated in place. Its words
    // come from the same sources, so this rarely drops one (and then the page is one short).
    if (request.aux.on()) {
        TranslationResult page = translate_scheme(request);
        const std::size_t block = static_cast<std::size_t>((std::max)(page.aux_block_size, 0));
        page.aux_block_size -= static_cast<int>(keep_spellable_readings(request.input, page.entries, block));
        if (page.entries.empty()) page.highlighted = -1;
        return page;
    }
    // Shuangpin + jianpin: keys typed alone read through full pinyin too (the bridge).
    if (bridge_ && request.policy.allow_partial_selection) {
        TranslationResult bridged;
        if (bridge_translate(request, slots_error, bridged)) return bridged;
    }
    TranslationResult list = shuangpin_scheme_list(request);
    list.aux_error = slots_error;
    if (request.paging > 0) return list;  // the paging pool: a list, not a page

    // The page the request asks for.
    TranslationResult result = std::move(list);
    const int available = static_cast<int>(result.entries.size());
    const int begin = (std::min)(request.page_offset, available);
    const int end = pinyin_page_end(request, result.entries);
    result.entries.erase(result.entries.begin() + end, result.entries.end());
    result.entries.erase(result.entries.begin(), result.entries.begin() + begin);
    result.page_index = request.page_index;
    result.page_offset = request.page_offset;
    result.page_size = request.page_size;
    result.extent = make_candidate_extent(result.extent.known_count, end, !result.extent.complete);
    result.highlighted = result.entries.empty() ? -1 : 0;
    return result;
}

}  // namespace cxxime
