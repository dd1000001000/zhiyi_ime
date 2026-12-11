// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
// Issue #64 step 1: built-in pinyin typo correction of inputs that do not read as pinyin
// (pinyin_typo.h has the design).

#include <cxxime/pinyin_typo.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <cxxime/english_lexicon.h>
#include <cxxime/query_budget.h>
#include <cxxime/translator.h>

namespace cxxime {

namespace {

constexpr std::size_t kMaxSyllableLetters = 6;  // zhuang
constexpr int kNoReading = INT_MAX;
// Candidates taken from each reading (its whole-input ones and its parts).
constexpr int kTypoFetch = 12;

// The keys beside `key` on its QWERTY row (fcitx5 and Rime correct within the row only).
std::string_view row_neighbours(char key) {
    static constexpr std::string_view kRows[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
    for (const std::string_view row : kRows) {
        const std::size_t at = row.find(key);
        if (at == std::string_view::npos) continue;
        const std::size_t begin = at == 0 ? 0 : at - 1;
        const std::size_t end = (std::min)(at + 2, row.size());
        return row.substr(begin, end - begin);  // the key itself included; skipped by the caller
    }
    return {};
}

// The table's one-letter spellings i, u and v are no Chinese syllable (the table has them as normal
// spellings): they do not count, so "geshiu" (ge shi u) does not read as typed and is corrected to
// geshui.
bool is_single_vowel(const std::string& syllable) {
    return syllable == "i" || syllable == "u" || syllable == "v";
}

// What the spelling table reads at each position of a few related strings (the input and its
// changed readings share most of their letters): the lengths of the whole syllables (normal and
// fuzzy spellings) and of the initials (jianpin) starting there. Remembered by the letters that
// can matter, at most a syllable's.
class Spellings {
public:
    Spellings(const PinyinResourceSet& resources, const PinyinQueryPolicy& policy)
        : resources_(resources), policy_(policy) {}

    struct Lengths {
        std::vector<std::size_t> whole;
        std::vector<std::size_t> initial;
    };

    const Lengths& at(const std::string& s, std::size_t i) {
        const std::string window = s.substr(i, kMaxSyllableLetters);
        auto found = memo_.find(window);
        if (found != memo_.end()) return found->second;
        Lengths lengths;
        for (const SpellingMatch& match :
             resources_.prefix_search(window, policy_.enable_fuzzy, policy_.fuzzy_groups)) {
            std::vector<std::size_t>* list = match.type <= kFuzzySpelling  ? &lengths.whole
                                             : match.type == kAbbreviation ? &lengths.initial
                                                                           : nullptr;
            const std::size_t length = match.input_key_len;
            if (list == &lengths.whole && is_single_vowel(match.syllable)) continue;
            if (!list || length == 0 || std::find(list->begin(), list->end(), length) != list->end()) continue;
            list->push_back(length);
        }
        return memo_.emplace(window, std::move(lengths)).first->second;
    }

    // Whether `tail` is the start of a syllable (one still being typed: "we" of wei).
    bool starts_syllable(std::string_view tail) const {
        if (tail.empty() || tail.size() > kMaxSyllableLetters) return false;
        for (const SpellingMatch& match :
             resources_.completion_search(tail, policy_.enable_fuzzy, policy_.fuzzy_groups)) {
            if (match.type <= kFuzzySpelling && !is_single_vowel(match.syllable)) return true;
        }
        return false;
    }

private:
    const PinyinResourceSet& resources_;
    const PinyinQueryPolicy& policy_;
    std::unordered_map<std::string, Lengths> memo_;
};

// The fewest syllables `s` reads as: whole syllables, then perhaps one still being typed that
// starts at `tail_from` or later; no syllable boundary at `no_cut` (0: none barred). kNoReading
// when it does not read so. `reach`: the farthest position the whole syllables reach.
int fewest_syllables(Spellings& spellings, const std::string& s, std::size_t tail_from,
                     std::size_t no_cut = 0, std::size_t* reach = nullptr) {
    const std::size_t n = s.size();
    std::vector<int> best(n + 1, kNoReading);
    best[0] = 0;
    int fewest = kNoReading;
    for (std::size_t i = 0; i <= n; ++i) {
        if (best[i] == kNoReading) continue;
        if (reach) *reach = i;
        if (i == n) {
            fewest = (std::min)(fewest, best[i]);
            break;
        }
        if (i >= tail_from && spellings.starts_syllable(std::string_view(s).substr(i))) {
            fewest = (std::min)(fewest, best[i] + 1);
        }
        for (const std::size_t length : spellings.at(s, i).whole) {
            const std::size_t end = i + length;
            if (end <= n && end != no_cut) best[end] = (std::min)(best[end], best[i] + 1);
        }
    }
    return fewest;
}

// Whether `s` reads as jianpin or mixed input: initials and whole syllables, perhaps a syllable
// still being typed at the end, where no initial is followed by a, e or o ("swang" s+wang, "gsij"
// g+si+j). An initial before a vowel is not how anyone types (w+e+o in "yinweo": "we" would be
// read together), so such a reading does not count.
bool reads_as_initials(Spellings& spellings, const std::string& s) {
    const std::size_t n = s.size();
    std::vector<bool> after_syllable(n + 1, false);
    std::vector<bool> after_initial(n + 1, false);
    after_syllable[0] = true;
    for (std::size_t i = 0; i <= n; ++i) {
        if (!after_syllable[i] && !after_initial[i]) continue;
        if (i == n) return true;
        const bool vowel = s[i] == 'a' || s[i] == 'e' || s[i] == 'o';
        if (vowel && !after_syllable[i]) continue;
        if (spellings.starts_syllable(std::string_view(s).substr(i))) return true;
        const Spellings::Lengths& lengths = spellings.at(s, i);
        for (const std::size_t length : lengths.whole) {
            if (i + length <= n) after_syllable[i + length] = true;
        }
        for (const std::size_t length : lengths.initial) {
            if (i + length <= n) after_initial[i + length] = true;
        }
    }
    return false;
}

bool is_lowercase_word(const std::string& s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

// A candidate of `reading` mapped back onto the keys (one for one): the keys it reads as other
// letters marked; the model reads, and learning keeps, the letters meant ("yinwei" for 因为 typed
// "yinweo"). False when it reads none of the changed keys (the list as typed has it) or only one
// of two swapped keys.
bool map_typo_candidate(const TypoReading& reading, CandidateEntry& entry) {
    auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    if (!action) return false;
    const std::size_t consumed = action->consumed_input_bytes;
    if (consumed <= reading.changed.front() || consumed < reading.changed.back() + 1) return false;
    const std::string letters = reading.letters.substr(0, consumed);
    action->corrected_keys = reading.changed;
    entry.candidate.input_code = letters;
    for (CandidateCanonicalVariant& variant : action->variants) variant.input_code = letters;
    return true;
}

bool consumes_whole(const CandidateEntry& entry, std::size_t whole) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return !action || action->consumed_input_bytes >= whole;
}

}  // namespace

std::vector<TypoReading> PinyinTranslator::typo_readings(const std::string& input) const {
    std::vector<TypoReading> readings;
    if (!typo_correction_ || !pinyin_resources_ || pinyin_resources_->kind() != PinyinSchemeKind::kFullPinyin ||
        pinyin_query_policy_.initials_only || input.size() < kTypoMinLetters || !is_lowercase_word(input)) {
        return readings;
    }
    Spellings spellings(*pinyin_resources_, pinyin_query_policy_);
    // Reads as typed (the last syllable may be unfinished: "yinwe" is still being typed).
    std::size_t stuck = 0;
    if (fewest_syllables(spellings, input, 0, 0, &stuck) != kNoReading) return readings;
    if (reads_as_initials(spellings, input)) return readings;
    // An English word, or the start of one.
    const auto english = EnglishLexicon::shared();
    if (english && english->has_prefix(input)) return readings;

    // One change at the stuck point or after it, never the first key; the letters then read as
    // whole syllables, a syllable still being typed only after the change. Best first: the fewest
    // syllables, then the change nearest the stuck point.
    struct Option {
        TypoReading reading;
        int syllables = 0;
        std::size_t distance = 0;
    };
    std::vector<Option> options;
    const auto consider = [&](std::string letters, std::vector<std::size_t> changed, std::size_t no_cut) {
        const int syllables = fewest_syllables(spellings, letters, changed.back() + 1, no_cut);
        if (syllables == kNoReading) return;
        std::size_t distance = SIZE_MAX;
        for (const std::size_t key : changed) distance = (std::min)(distance, key > stuck ? key - stuck : stuck - key);
        options.push_back({{std::move(letters), std::move(changed)}, syllables, distance});
    };
    const std::size_t n = input.size();
    for (std::size_t j = (std::max)(stuck, std::size_t{1}); j < n; ++j) {
        for (const char key : row_neighbours(input[j])) {
            if (key == input[j]) continue;
            std::string letters = input;
            letters[j] = key;
            consider(std::move(letters), {j}, 0);
        }
    }
    // Two keys of one syllable swapped (no syllable boundary between them), the second at the
    // stuck point or after it.
    for (std::size_t j = (std::max)(stuck, std::size_t{2}) - 1; j + 1 < n; ++j) {
        if (input[j] == input[j + 1]) continue;
        std::string letters = input;
        std::swap(letters[j], letters[j + 1]);
        consider(std::move(letters), {j, j + 1}, j + 1);
    }
    std::stable_sort(options.begin(), options.end(), [](const Option& a, const Option& b) {
        return a.syllables != b.syllables ? a.syllables < b.syllables : a.distance < b.distance;
    });
    for (Option& option : options) {
        if (readings.size() >= kTypoMaxReadings) break;
        readings.push_back(std::move(option.reading));
    }
    return readings;
}

bool PinyinTranslator::typo_translate(const TranslationRequest& request, TranslationResult& result) {
    // Not the aux state (its list keeps to the aux code).
    if (request.aux.active && request.aux.table) return false;
    const std::vector<TypoReading> readings = typo_readings(request.input);
    if (readings.empty()) return false;
    const std::size_t whole = request.input.size();
    const bool paging = request.paging > 0;  // the later pages' pool (later_pages.h)

    // The list as typed, from its start (enough to merge into); the pool as it is.
    TranslationRequest typed_request = request;
    if (!paging) {
        typed_request.page_index = 0;
        typed_request.page_offset = 0;
        typed_request.page_size = (std::max)(request.page_offset + request.page_size + 1, 30);
    }
    TranslationResult typed = translate_scheme(typed_request);
    const bool more = candidate_extent_may_continue(typed.extent, static_cast<int>(typed.entries.size()));

    // Each reading's candidates that read a changed key: its whole-input ones, its parts.
    std::vector<CandidateEntry> wholes;
    std::vector<CandidateEntry> parts;
    for (const TypoReading& reading : readings) {
        if (request.budget && request.budget->deadline.expired()) break;
        // No scratch: translate_page adds to its path lists, which the engine clears once a query (a
        // second translation on it would read the first one's paths). No trace or model either: those
        // are the list as typed's (a lattice model's own sentences of a reading would come back
        // unmarked); a reading's sentences are the dictionary composer's.
        TranslationRequest fixed;
        fixed.scheme = request.scheme;
        fixed.input = reading.letters;
        fixed.page_size = kTypoFetch;
        fixed.policy = request.policy;
        fixed.budget = request.budget;
        TranslationResult fr = translate_scheme(fixed);
        for (CandidateEntry& entry : fr.entries) {
            if (!map_typo_candidate(reading, entry)) continue;
            (consumes_whole(entry, whole) ? wholes : parts).push_back(std::move(entry));
        }
    }

    // Merged: the list as typed, its leading wholes first (kTypoTypedWholesFirst of them); the
    // readings' wholes right after those (a text the list has already is not added); the readings'
    // parts after the list's parts.
    std::vector<CandidateEntry> merged = std::move(typed.entries);
    const auto has_text = [&](const CandidateEntry& entry, bool whole_input) {
        return std::any_of(merged.begin(), merged.end(), [&](const CandidateEntry& other) {
            if (other.candidate.text != entry.candidate.text) return false;
            if (whole_input) return consumes_whole(other, whole);
            return same_selection_action(other.selection, entry.selection);
        });
    };
    std::size_t at = 0;
    while (at < merged.size() && at < kTypoTypedWholesFirst && consumes_whole(merged[at], whole)) ++at;
    for (CandidateEntry& entry : wholes) {
        if (has_text(entry, true)) continue;
        merged.insert(merged.begin() + static_cast<std::ptrdiff_t>(at++), std::move(entry));
    }
    while (at < merged.size() && consumes_whole(merged[at], whole)) ++at;
    while (at < merged.size() && !consumes_whole(merged[at], whole)) ++at;
    for (CandidateEntry& entry : parts) {
        if (has_text(entry, false)) continue;
        merged.insert(merged.begin() + static_cast<std::ptrdiff_t>(at++), std::move(entry));
    }

    result = TranslationResult();
    result.status = typed.status;
    result.segment_pages = typed.segment_pages;
    if (paging) {
        // The whole pool: the later pages leave out what the first page showed.
        const int size = static_cast<int>(merged.size());
        result.page_size = request.page_size;
        result.extent = make_candidate_extent(size + (typed.extent.state == CandidateExtentState::kHasMore ? 1 : 0),
                                              size, !typed.extent.complete);
        result.entries = std::move(merged);
        if (!result.entries.empty()) result.highlighted = 0;
        return true;
    }
    result.page_index = request.page_index;
    result.page_offset = request.page_offset;
    result.page_size = request.page_size;
    const int available = static_cast<int>(merged.size());
    const int begin = (std::min)(request.page_offset, available);
    const int end = (std::min)(begin + request.page_size, available);
    result.extent = make_candidate_extent((std::max)(available, more ? end + 1 : 0), end,
                                          result.status != TranslationStatus::kSuccess || !typed.extent.complete);
    result.entries.assign(std::make_move_iterator(merged.begin() + begin),
                          std::make_move_iterator(merged.begin() + end));
    if (!result.entries.empty()) result.highlighted = 0;
    return true;
}

}  // namespace cxxime
