// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/translator.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <functional>
#include <iterator>
#include <numeric>
#include <string>
#include <string_view>
#include <unordered_set>
#include <variant>
#include <vector>

#include <cxxime/letter_units.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/query_budget.h>

#include "pinyin_translator_internal.h"
#include "slot_aux.h"

namespace cxxime {

using namespace pinyin_internal;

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
    entry.candidate.shuangpin_bridge = true;
    for (std::uint16_t& end : entry.candidate.typed_ends) {
        const auto read = std::find_if(reading.tokens.begin(), reading.tokens.end(),
                                       [&](const auto& t) { return t.fp_end == end; });
        if (read != reading.tokens.end()) end = static_cast<std::uint16_t>(read->sp_end);
    }
    action->consumed_input_bytes = token->sp_end;
    action->preedit_boundaries.clear();
    for (auto& variant : action->variants) {
        variant.input_code = canonical;
        if (variant.code.empty() || variant.code == typed) variant.code = canonical;
    }
    return true;
}

// Issue #96: the aux codes inside the keys at the ends of the reading's letters; false when one is at no
// token's end (inside a pair).
bool bridge_slots(const PinyinTranslator::ShuangpinBridgeReading& reading, const SlotAuxConstraint& slots,
                  SlotAuxConstraint* letters) {
    *letters = slots;
    return std::all_of(letters->marks.begin(), letters->marks.end(), [&](SlotAux& mark) {
        const auto token = std::find_if(reading.tokens.begin(), reading.tokens.end(),
                                        [&](const auto& t) { return t.sp_end == mark.at; });
        if (token == reading.tokens.end()) return false;
        mark.at = token->fp_end;
        return true;
    });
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

std::vector<uint16_t> PinyinTranslator::character_ends(const std::string& input, const TextSelectionAction& action,
                                                       const Candidate& candidate,
                                                       const SlotAuxConstraint& slots) const {
    const std::size_t consumed = action.consumed_input_bytes;
    if (!candidate.typed_ends.empty() || !pinyin_resources_ || consumed > input.size()) return candidate.typed_ends;
    if (candidate.shuangpin_bridge) {
        for (const ShuangpinBridgeReading& reading : shuangpin_bridge_readings(input)) {
            std::vector<uint16_t> ends;
            for (const ShuangpinBridgeToken& token : reading.tokens) {
                if (token.sp_end <= consumed) ends.push_back(static_cast<uint16_t>(token.sp_end));
            }
            if (!ends.empty() && ends.back() == consumed &&
                shuangpin_bridge_spells(reading, ends.size(), candidate.syllables)) {
                return ends;
            }
        }
        return {};
    }
    // Keys read as others (issue #64) are as many: the syllables are those of the letters meant.
    const bool corrected = !action.corrected_keys.empty() && candidate.input_code.size() == consumed;
    const std::string letters = corrected ? candidate.input_code : input.substr(0, consumed);
    Candidate aligned = candidate;
    SlotAuxFilter(slots.codes_only(), letters, pinyin_resources_->syllable_graph(letters, pinyin_query_policy_)).align(aligned);
    return aligned.typed_ends;
}

bool PinyinTranslator::bridge_translate(const TranslationRequest& request, bool slots_error,
                                        TranslationResult& result) {
    int min_singles = -1;
    const std::vector<ShuangpinBridgeReading> readings = shuangpin_bridge_readings(request.input, &min_singles);
    if (readings.empty()) return false;
    const std::size_t whole = request.input.size();
    const bool paging = request.paging > 0;
    const bool keys_pair = min_singles == 0;  // every key in a pair: see kBridgeSchemeFirst

    // The scheme's own list, through the reading gate (from its first candidate: enough to merge from).
    TranslationResult sp = shuangpin_scheme_list(request);
    bool more = !paging && candidate_extent_may_continue(sp.extent, static_cast<int>(sp.entries.size()));

    // Each reading by the full-pinyin translator, its candidates mapped back onto the keys: the
    // whole-input ones of each, the parts of the first.
    std::vector<std::vector<CandidateEntry>> wholes(readings.size());
    std::vector<CandidateEntry> parts;
    // Issue #96: whether no reading, the scheme's or the bridge's, has a character for some code inside the keys.
    bool code_error = slots_error;
    for (std::size_t r = 0; r < readings.size(); ++r) {
        const ShuangpinBridgeReading& reading = readings[r];
        TranslationRequest fp_request;
        if (!bridge_slots(reading, request.slots, &fp_request.slots)) continue;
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
        code_error = code_error && fr.aux_error;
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
    group_parts_after_leading_wholes(whole, merged, leading_wholes(request));

    result = TranslationResult();
    result.status = sp.status;
    if (result.status == TranslationStatus::kFailed && !merged.empty()) {
        result.status = TranslationStatus::kStableDegraded;
    }
    result.segment_pages = sp.segment_pages;
    result.aux_error = code_error;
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
        const int end = pinyin_page_end(request, merged);
        result.extent = make_candidate_extent((std::max)(available, more ? end + 1 : 0), end,
                                              result.status != TranslationStatus::kSuccess || !sp.extent.complete);
        result.entries.assign(std::make_move_iterator(merged.begin() + begin),
                              std::make_move_iterator(merged.begin() + end));
    }
    if (!result.entries.empty()) result.highlighted = 0;
    return true;
}

}  // namespace cxxime
