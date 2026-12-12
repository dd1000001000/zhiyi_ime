// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
// Issue #64: built-in pinyin typo correction (pinyin_typo.h has the design).

#include <cxxime/pinyin_typo.h>

#include <algorithm>
#include <array>
#include <climits>
#include <memory>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <cxxime/english_lexicon.h>
#include <cxxime/letter_units.h>
#include <cxxime/pinyin_composer.h>
#include <cxxime/query_budget.h>
#include <cxxime/reading_penalty.h>
#include <cxxime/translator.h>
#include <cxxime/typo_suppressions.h>

namespace cxxime {

namespace {

constexpr std::size_t kMaxSyllableLetters = 6;  // zhuang
constexpr int kNoReading = INT_MAX / 2;
constexpr std::size_t kNone = SIZE_MAX;
// Candidates taken from each reading (its whole-input ones and its parts).
constexpr int kTypoFetch = 12;
// The whole-syllable readings of a window the composer compares (as many as it composes for a page).
constexpr std::size_t kWindowReadings = 8;
// The window scores kept across keys (PinyinTranslator::typo_window_scores_).
constexpr std::size_t kMaxTypoWindowScores = 4096;

// The keys beside `key` on its QWERTY row (fcitx5 and Rime correct within the row only).
std::string_view row_neighbours(char key) {
    static constexpr std::string_view kRows[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
    for (const std::string_view row : kRows) {
        const std::size_t at = row.find(key);
        if (at == std::string_view::npos) continue;
        const std::size_t begin = at == 0 ? 0 : at - 1;
        const std::size_t end = (std::min)(at + 2, row.size());
        return row.substr(begin, end - begin);  // the key itself included; skipped by the callers
    }
    return {};
}

bool row_neighbours_of(char a, char b) {
    return a != b && row_neighbours(a).find(b) != std::string_view::npos;
}

// The table's one-letter spellings other than a, e and o do not count as syllables, as initials do
// not: i, u and v (no Chinese syllable), the consonants the dictionary reads as letters (F盘 "f"),
// and the rare interjections n (嗯) and m (呣). So "geshiu" (ge shi u) does not read as typed and is
// corrected to geshui, and "feiexia" is not put right as f:e:lie:xia with an l (the letter f, then e).
bool is_letter_reading(const std::string& syllable) {
    return syllable.size() == 1 && syllable != "a" && syllable != "e" && syllable != "o";
}

}  // namespace

// What the spelling table reads at each position of a few related strings (the input and its
// changed readings share most of their letters): the lengths of the whole syllables (normal and
// fuzzy spellings), of the initials (jianpin), and the syllables spelled as typed, longest first.
// Remembered by the letters that can matter, at most a syllable's, across keys (the translator
// keeps one: PinyinTranslator::typo_spellings_), at most kMaxSpellingWindows of them.
class TypoSpellings {
public:
    TypoSpellings(std::shared_ptr<const PinyinResourceSet> resources, const PinyinQueryPolicy& policy)
        : resources_(std::move(resources)), enable_fuzzy_(policy.enable_fuzzy), fuzzy_groups_(policy.fuzzy_groups) {}

    // Whether this memo reads the table and the fuzzy groups of a translation.
    bool reads(const std::shared_ptr<const PinyinResourceSet>& resources, const PinyinQueryPolicy& policy) const {
        return resources == resources_ && policy.enable_fuzzy == enable_fuzzy_ && policy.fuzzy_groups == fuzzy_groups_;
    }
    // Before a search: a full memo starts again.
    void trim() {
        if (memo_.size() + starts_memo_.size() <= kMaxSpellingWindows) return;
        memo_.clear();
        starts_memo_.clear();
    }

    struct Lengths {
        std::vector<std::size_t> whole;
        // Of those, the ones a change may read as: the letters are the syllable's own (or a fuzzy
        // spelling the user turned on), not one of the table's own corrections ("fagn" for fang).
        std::vector<std::size_t> meant;
        std::vector<std::size_t> initial;
        std::vector<std::pair<std::size_t, std::string>> spelled;  // normal spellings: (length, syllable)
    };

    const Lengths& at(const std::string& s, std::size_t i) {
        const std::string window = s.substr(i, kMaxSyllableLetters);
        auto found = memo_.find(window);
        if (found != memo_.end()) return found->second;
        Lengths lengths;
        for (const SpellingMatch& match :
             resources_->prefix_search(window, enable_fuzzy_, fuzzy_groups_)) {
            const std::size_t length = match.input_key_len;
            if (length == 0) continue;
            if (match.type <= kFuzzySpelling) {
                if (is_letter_reading(match.syllable)) continue;
                if (std::find(lengths.whole.begin(), lengths.whole.end(), length) == lengths.whole.end()) {
                    lengths.whole.push_back(length);
                }
                if ((match.type == kFuzzySpelling || window.compare(0, length, match.syllable) == 0) &&
                    std::find(lengths.meant.begin(), lengths.meant.end(), length) == lengths.meant.end()) {
                    lengths.meant.push_back(length);
                }
                const std::pair<std::size_t, std::string> spelled{length, match.syllable};
                if (match.type == kNormalSpelling &&
                    std::find(lengths.spelled.begin(), lengths.spelled.end(), spelled) == lengths.spelled.end()) {
                    lengths.spelled.push_back(spelled);
                }
            } else if (match.type == kAbbreviation && !is_letter_unit(match.syllable) &&
                       std::find(lengths.initial.begin(), lengths.initial.end(), length) == lengths.initial.end()) {
                // Letter units (u of U盘) are letter words' keys, not pinyin initials: "geshiu" still
                // does not read as typed.
                lengths.initial.push_back(length);
            }
        }
        std::stable_sort(lengths.spelled.begin(), lengths.spelled.end(),
                         [](const auto& a, const auto& b) { return a.first > b.first; });
        return memo_.emplace(window, std::move(lengths)).first->second;
    }

    // Whether `tail` is the start of a syllable (one still being typed: "we" of wei).
    bool starts_syllable(std::string_view tail) {
        if (tail.empty() || tail.size() > kMaxSyllableLetters) return false;
        const std::string key(tail);
        auto found = starts_memo_.find(key);
        if (found != starts_memo_.end()) return found->second;
        bool starts = false;
        for (const SpellingMatch& match :
             resources_->completion_search(tail, enable_fuzzy_, fuzzy_groups_)) {
            if (match.type <= kFuzzySpelling && !is_letter_reading(match.syllable)) {
                starts = true;
                break;
            }
        }
        return starts_memo_.emplace(key, starts).first->second;
    }

private:
    static constexpr std::size_t kMaxSpellingWindows = 65536;
    const std::shared_ptr<const PinyinResourceSet> resources_;
    const bool enable_fuzzy_;
    const uint16_t fuzzy_groups_;
    std::unordered_map<std::string, Lengths> memo_;
    std::unordered_map<std::string, bool> starts_memo_;
};

namespace {

// The keys typed, read from both ends, so a change is checked near itself only: the fewest whole
// syllables reading keys [0, i) and the fewest syllables reading keys [i, n) (whole ones, then
// perhaps one still being typed), each with the cut it takes.
struct KeyReadings {
    static constexpr std::size_t kStillTyped = SIZE_MAX;
    std::vector<int> from_start;
    std::vector<std::size_t> prev;  // the cut before i on that reading
    std::vector<int> to_end;
    std::vector<std::size_t> next;  // the cut after i on that reading (kStillTyped: one syllable still being typed)
    std::size_t reach = 0;          // the farthest key the whole syllables from the start reach (step 1's stuck point)

    bool reads() const { return to_end.front() != kNoReading; }
    // Whether one of the input's fewest-syllable readings has a cut at key t (none inside a syllable).
    bool fewest_cut(std::size_t t) const {
        return from_start[t] != kNoReading && from_start[t] + to_end[t] == to_end.front();
    }
};

KeyReadings read_keys(TypoSpellings& spellings, const std::string& s) {
    const std::size_t n = s.size();
    KeyReadings keys;
    keys.from_start.assign(n + 1, kNoReading);
    keys.prev.assign(n + 1, 0);
    keys.to_end.assign(n + 1, kNoReading);
    keys.next.assign(n + 1, n);
    keys.from_start[0] = 0;
    for (std::size_t i = 0; i <= n; ++i) {
        if (keys.from_start[i] == kNoReading) continue;
        keys.reach = i;
        if (i == n) break;
        for (const std::size_t length : spellings.at(s, i).whole) {
            const std::size_t end = i + length;
            if (end <= n && keys.from_start[i] + 1 < keys.from_start[end]) {
                keys.from_start[end] = keys.from_start[i] + 1;
                keys.prev[end] = i;
            }
        }
    }
    keys.to_end[n] = 0;
    for (std::size_t i = n; i-- > 0;) {
        for (const std::size_t length : spellings.at(s, i).whole) {
            const std::size_t end = i + length;
            if (end <= n && keys.to_end[end] != kNoReading && keys.to_end[end] + 1 < keys.to_end[i]) {
                keys.to_end[i] = keys.to_end[end] + 1;
                keys.next[i] = end;
            }
        }
        // Whole syllables first: the rest as one syllable still being typed only when that is fewer.
        if (1 < keys.to_end[i] && spellings.starts_syllable(std::string_view(s).substr(i))) {
            keys.to_end[i] = 1;
            keys.next[i] = KeyReadings::kStillTyped;
        }
    }
    return keys;
}

// Whether `s` reads as jianpin or mixed input: initials and whole syllables, perhaps a syllable
// still being typed at the end, where no initial is followed by a, e or o ("swang" s+wang, "gsij"
// g+si+j). An initial before a vowel is not how anyone types (w+e+o in "yinweo": "we" would be
// read together), so such a reading does not count.
bool reads_as_initials(TypoSpellings& spellings, const std::string& s) {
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
        const TypoSpellings::Lengths& lengths = spellings.at(s, i);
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

std::size_t typed_position(const TypoEdit& edit, std::size_t letters_position) {
    return static_cast<std::size_t>(static_cast<std::ptrdiff_t>(letters_position) + edit.delta);
}

// Every reading of `typed` with one change, never of its first key, each spelling once: the change's
// last key at `from` or after (step 1: the stuck point). The four kinds, at key j:
//   changed   j for its row neighbour                     change [j, j+1), key j
//   swapped   j and j+1 (two different keys)              change [j, j+2), keys j, j+1
//   taken out j: typed twice, or a row neighbour of the key before or after it
//                                                         change [j, j) (empty), key j
//   put in    a letter between j-1 and j (the readings below decide which letters spell)
//                                                         change [j, j+1), key j-1 (the one before the gap)
std::vector<TypoEdit> one_change_edits(const std::string& typed, std::size_t from) {
    const std::size_t n = typed.size();
    std::vector<TypoEdit> edits;
    std::unordered_set<std::string> seen{typed};
    const auto add = [&](std::string letters, std::size_t begin, std::size_t end, std::vector<std::size_t> keys) {
        if (!seen.insert(letters).second) return;
        TypoEdit edit;
        edit.delta = static_cast<int>(n) - static_cast<int>(letters.size());
        edit.letters = std::move(letters);
        edit.begin = begin;
        edit.end = end;
        edit.keys = std::move(keys);
        edits.push_back(std::move(edit));
    };
    for (std::size_t j = 1; j < n; ++j) {
        if (j + 1 < n && j + 1 >= from && typed[j] != typed[j + 1]) {
            std::string letters = typed;
            std::swap(letters[j], letters[j + 1]);
            add(std::move(letters), j, j + 2, {j, j + 1});
        }
        if (j < from) continue;
        for (const char key : row_neighbours(typed[j])) {
            if (key == typed[j]) continue;
            std::string letters = typed;
            letters[j] = key;
            add(std::move(letters), j, j + 1, {j});
        }
        const bool doubled = typed[j] == typed[j - 1] || row_neighbours_of(typed[j], typed[j - 1]) ||
                             (j + 1 < n && row_neighbours_of(typed[j], typed[j + 1]));
        if (doubled) add(typed.substr(0, j) + typed.substr(j + 1), j, j, {j});
        for (char key = 'a'; key <= 'z'; ++key) {
            add(typed.substr(0, j) + key + typed.substr(j), j, j + 1, {j - 1});
        }
    }
    return edits;
}

// The fewest-syllable reading of an edit's letters, found near the change only: the keys before it
// read as typed (a syllable over the change starts at most 5 keys before it), whole syllables over
// it with no cut inside it, the keys after it read as typed (a syllable still being typed only
// there). `cuts`: the syllables' bounds in the letters, from 0 to the end of the whole ones.
struct EditReading {
    int syllables = kNoReading;
    std::vector<std::size_t> cuts;
};

EditReading read_edit(TypoSpellings& spellings, const KeyReadings& keys, const TypoEdit& edit) {
    const std::string& s = edit.letters;
    const std::size_t m = s.size();
    const std::size_t b = edit.begin;
    const std::size_t e = edit.end;
    const std::size_t lo = b >= kMaxSyllableLetters - 1 ? b - (kMaxSyllableLetters - 1) : 0;
    // Cuts at [lo, b]: the keys before the change are the typed ones. At most kMaxSyllableLetters
    // places before the change and the change's own (two keys at most).
    std::array<int, kMaxSyllableLetters + 3> cost;
    std::array<std::size_t, kMaxSyllableLetters + 3> pred;  // kNone: the typed reading's (keys.prev)
    cost.fill(kNoReading);
    pred.fill(kNone);
    for (std::size_t p = lo; p <= b; ++p) cost[p - lo] = keys.from_start[p];
    EditReading reading;
    std::size_t best_cut = 0;     // the first cut at the change's end or after it
    std::size_t best_start = 0;   // the start of the syllable ending there (best_cut: none, a key taken out)
    const auto finish = [&](std::size_t start, std::size_t cut, int syllables) {
        const int rest = keys.to_end[typed_position(edit, cut)];
        if (rest == kNoReading || syllables + rest >= reading.syllables) return;
        reading.syllables = syllables + rest;
        best_cut = cut;
        best_start = start;
    };
    for (std::size_t p = lo; p <= e; ++p) {
        if (cost[p - lo] == kNoReading) continue;
        if (p >= e) {  // a key taken out right at a cut
            finish(p, p, cost[p - lo]);
            continue;
        }
        const TypoSpellings::Lengths& lengths = spellings.at(s, p);
        for (const std::size_t length : lengths.whole) {
            const std::size_t k = p + length;
            if (k > m || (k > b && k < e)) continue;  // past the end, or a cut inside the change
            // A syllable with changed letters in it is spelled as meant.
            if (k > b && std::find(lengths.meant.begin(), lengths.meant.end(), length) == lengths.meant.end()) continue;
            if (k >= e) {
                finish(p, k, cost[p - lo] + 1);
            } else if (cost[p - lo] + 1 < cost[k - lo]) {
                cost[k - lo] = cost[p - lo] + 1;
                pred[k - lo] = p;
            }
        }
    }
    if (reading.syllables == kNoReading) return reading;
    // The cuts: back to 0 (the local ones, then the typed prefix's), then on to the end (the typed
    // suffix's).
    std::vector<std::size_t> back{best_cut};
    std::size_t p = best_start;
    if (p != best_cut) back.push_back(p);
    while (pred[p - lo] != kNone) {
        p = pred[p - lo];
        back.push_back(p);
    }
    while (p > 0) {
        p = keys.prev[p];
        back.push_back(p);
    }
    reading.cuts.assign(back.rbegin(), back.rend());
    const std::size_t n = keys.to_end.size() - 1;
    for (std::size_t t = typed_position(edit, best_cut); t < n && keys.next[t] != KeyReadings::kStillTyped;) {
        t = keys.next[t];
        reading.cuts.push_back(static_cast<std::size_t>(static_cast<std::ptrdiff_t>(t) - edit.delta));
    }
    return reading;
}

// The letters around a change the composer compares (in the edit's letters): the syllables it
// touches and kTypoContextSyllables more on each side, not a syllable still being typed. The keys
// typed for them: [begin, end + delta).
struct Window {
    std::size_t begin = 0;
    std::size_t end = 0;
};

Window window_around(const std::vector<std::size_t>& cuts, const TypoEdit& edit) {
    const std::size_t whole_end = cuts.back();
    const std::size_t first_letter = (std::min)(edit.begin, whole_end - 1);
    const std::size_t last_letter = (std::max)(edit.end, first_letter + 1) - 1;
    const auto syllable_of = [&](std::size_t letter) {
        return static_cast<std::size_t>(std::upper_bound(cuts.begin(), cuts.end(), letter) - cuts.begin()) - 1;
    };
    const std::size_t syllables = cuts.size() - 1;
    std::size_t first = syllable_of(first_letter);
    std::size_t last = syllable_of(last_letter);
    first = first >= kTypoContextSyllables ? first - kTypoContextSyllables : 0;
    last = (std::min)(last + kTypoContextSyllables, syllables - 1);
    return {cuts[first], cuts[last + 1]};
}

// Every reading of `s` from `at` as whole syllables spelled as typed (no fuzzy spelling: two
// spellings of the same keys are compared), the fewest syllables first, at most kWindowReadings.
void spelled_readings(TypoSpellings& spellings, const std::string& s, std::size_t at, std::vector<std::string>& path,
                      std::vector<std::vector<std::string>>& out) {
    if (out.size() >= kWindowReadings) return;
    if (at == s.size()) {
        out.push_back(path);
        return;
    }
    for (const auto& [length, syllable] : spellings.at(s, at).spelled) {
        if (at + length > s.size()) continue;
        path.push_back(syllable);
        spelled_readings(spellings, s, at + length, path, out);
        path.pop_back();
    }
}

// The dictionary composer's score (ln) of `letters` read as whole syllables: the best of its best
// sentence and of the most common dictionary word spanning them, as LayaRerank weighs a reading
// (composed_reading_score: the composer leaves a one-word sentence out). None when the letters do
// not read so.
std::optional<double> compose_window(Dict& dict, TypoSpellings& spellings, const std::string& letters,
                                     const QueryDeadline& deadline) {
    std::vector<std::vector<std::string>> readings;
    std::vector<std::string> path;
    spelled_readings(spellings, letters, 0, path, readings);
    std::vector<std::vector<uint32_t>> ids;
    std::vector<const std::vector<std::string>*> spelled;
    ids.reserve(readings.size());
    for (const std::vector<std::string>& reading : readings) {
        std::vector<uint32_t> reading_ids;
        for (const std::string& syllable : reading) {
            const uint32_t id = dict.syllable_to_id(syllable);
            if (id == UINT32_MAX) break;
            reading_ids.push_back(id);
        }
        if (reading_ids.size() != reading.size()) continue;
        ids.push_back(std::move(reading_ids));
        spelled.push_back(&reading);
    }
    if (ids.empty()) return std::nullopt;
    std::optional<double> best;
    const auto take = [&](const std::optional<double>& score) {
        if (score && (!best || *score > *best)) best = score;
    };
    std::vector<CompositionPath> paths;
    for (std::size_t k = 0; k < ids.size(); ++k) {
        CompositionPath composition;
        composition.ids = &ids[k];
        composition.syllables = spelled[k];
        composition.rank = static_cast<uint16_t>(k);
        paths.push_back(composition);
        // The most common system word of the reading (lookup_by_syllables lists its raw frequency).
        for (Candidate& word : dict.lookup_by_syllables(*spelled[k], 3)) {
            if (word.origin != CandidateOrigin::kSystem) continue;
            word.source_frequency = word.frequency;
            take(composed_reading_score(word));
            break;
        }
    }
    CompositionStats stats;
    for (const Candidate& sentence :
         PinyinComposer(dict).compose(letters, paths, 1, deadline, CompositionLimits{}, stats)) {
        take(composed_reading_score(sentence));
    }
    return best;
}

// A candidate of an edit's reading mapped back onto the keys typed: it consumes the keys its letters
// stand for (one more for a key taken out, one fewer for one put in), the keys it reads as others
// marked; the model reads, and learning keeps, the letters meant ("yinwei" for 因为 typed "yinweo").
// False when it does not read the whole change (the list as typed has it), or does not read its
// letters as whole syllables (the last one may be still being typed when it reads to the end): the
// edit was found and scored as whole syllables (read_edit, compose_window), but its translation
// reads the letters as jianpin too, and such a candidate is not the reading that was scored
// (份额裂罅 f(en):e:lie:xia for "feiexia" with an l put in).
bool map_typo_candidate(const TypoEdit& edit, const PinyinResourceSet& pinyin, const PinyinQueryPolicy& policy,
                        CandidateEntry& entry) {
    auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    if (!action) return false;
    const std::size_t read = action->consumed_input_bytes;
    if (read == 0 || read < edit.end) return false;
    const std::string letters = edit.letters.substr(0, read);
    if (!pinyin.matches_in_full(letters, entry.candidate.syllables, policy.enable_fuzzy, policy.fuzzy_groups,
                                read == edit.letters.size())) {
        return false;
    }
    action->consumed_input_bytes = typed_position(edit, read);
    action->corrected_keys = edit.keys;
    entry.candidate.input_code = letters;
    for (CandidateCanonicalVariant& variant : action->variants) variant.input_code = letters;
    return true;
}

// The keys a candidate takes (SIZE_MAX: all, a candidate that is not a text selection).
std::size_t consumed_bytes(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action ? action->consumed_input_bytes : SIZE_MAX;
}

bool consumes_whole(const CandidateEntry& entry, std::size_t whole) { return consumed_bytes(entry) >= whole; }

}  // namespace

std::vector<TypoEdit> PinyinTranslator::typo_edits(const std::string& input, TypoStep step,
                                                   const QueryBudget* budget) {
    std::vector<TypoEdit> chosen;
    if (!typo_correction_ || !dict_ || !pinyin_resources_ ||
        pinyin_resources_->kind() != PinyinSchemeKind::kFullPinyin || pinyin_query_policy_.initials_only ||
        input.size() < kTypoMinLetters || !is_lowercase_word(input)) {
        return chosen;
    }
    // Committed as typed while a correction was shown: the user meant these keys.
    if (dict_->typo_suppressions().contains(input)) return chosen;
    if (!typo_spellings_ || !typo_spellings_->reads(pinyin_resources_, pinyin_query_policy_)) {
        typo_spellings_ = std::make_shared<TypoSpellings>(pinyin_resources_, pinyin_query_policy_);
    }
    typo_spellings_->trim();
    TypoSpellings& spellings = *typo_spellings_;
    const KeyReadings keys = read_keys(spellings, input);
    // Step 1 is for the keys that do not read as typed (the last syllable may be unfinished: "yinwe"
    // is still being typed), and not as jianpin or mixed input either; step 2 for those that do.
    if (keys.reads() != (step == TypoStep::kStep2)) return chosen;
    if (step == TypoStep::kStep1 && reads_as_initials(spellings, input)) return chosen;
    // An English word, or the start of one.
    const auto english = EnglishLexicon::shared();
    if (english && english->has_prefix(input)) return chosen;
    ++typo_work_.searches;

    const QueryDeadline deadline = budget ? budget->deadline : QueryDeadline{};
    const QueryCacheVersions versions = query_cache_versions();
    if (!(versions == typo_window_versions_)) {
        typo_window_scores_.clear();
        typo_window_versions_ = versions;
    }
    // The windows' scores: those of earlier keys remembered, at most kTypoNewWindows new ones.
    std::size_t new_windows = 0;
    bool capped = false;
    const auto window_score = [&](const std::string& letters) -> std::optional<double> {
        const auto found = typo_window_scores_.find(letters);
        if (found != typo_window_scores_.end()) {
            ++typo_work_.windows_remembered;
            return found->second;
        }
        if (new_windows >= kTypoNewWindows) {
            capped = true;
            return std::nullopt;
        }
        ++new_windows;
        ++typo_work_.windows_scored;
        const std::optional<double> score = compose_window(*dict_, spellings, letters, deadline);
        // A composition the deadline cut is no score: it may miss the best sentence, and the gate
        // would compare it as if it were whole.
        if (deadline.expired()) return std::nullopt;
        if (typo_window_scores_.size() >= kMaxTypoWindowScores) typo_window_scores_.clear();
        typo_window_scores_.emplace(letters, score);
        return score;
    };

    // Where the changes may be, and the point they are near: step 1 the stuck point, step 2 the end
    // (the keys just typed).
    const std::size_t anchor = step == TypoStep::kStep1 ? keys.reach : input.size();
    std::vector<TypoEdit> edits =
        one_change_edits(input, step == TypoStep::kStep1 ? (std::max)(keys.reach, std::size_t{1}) : 1);
    // Nearest the end first: those windows are new on this key, the ones before were scored on the
    // keys before (kTypoNewWindows).
    std::stable_sort(edits.begin(), edits.end(),
                     [](const TypoEdit& a, const TypoEdit& b) { return a.begin > b.begin; });
    struct Option {
        TypoEdit edit;
        double gain = 0.0;  // step 2: the window's score over the keys as typed (step 1: 0)
        int syllables = 0;
        std::size_t distance = 0;
        std::optional<double> score;  // the changed window's
    };
    std::vector<Option> options;
    for (TypoEdit& edit : edits) {
        if (deadline.expired()) break;
        const EditReading reading = read_edit(spellings, keys, edit);
        if (reading.syllables == kNoReading) continue;
        const Window window = window_around(reading.cuts, edit);
        // Step 2 compares the window with the same keys as typed, read as the input reads: they end at
        // a cut of its fewest-syllable reading, not inside a syllable typed. Else the gate weighs the
        // change against a reading nobody typed: "jituan" with an n put in (jituann, ji:tuan and n still
        // being typed) against ji:tu:a (集团内部 for 集团), "shierdian" with i and a swapped against
        // shi:er:dia (十二带你 for 十二点).
        if (step == TypoStep::kStep2 && !keys.fewest_cut(typed_position(edit, window.end))) continue;
        Option option;
        option.syllables = reading.syllables;
        option.score = window_score(edit.letters.substr(window.begin, window.end - window.begin));
        if (step == TypoStep::kStep2) {
            // The gate: the composer reads the window with the change far better than the same keys
            // as typed (none: not scored, or the keys do not read as whole syllables there).
            const std::optional<double> typed =
                option.score ? window_score(input.substr(window.begin, typed_position(edit, window.end) - window.begin))
                             : std::nullopt;
            if (!typed) continue;
            option.gain = *option.score - *typed;
            if (!(option.gain > typo_composer_weight_)) continue;
        }
        option.distance = SIZE_MAX;
        for (const std::size_t key : edit.keys) {
            option.distance = (std::min)(option.distance, key > anchor ? key - anchor : anchor - key);
        }
        option.edit = std::move(edit);
        options.push_back(std::move(option));
    }
    if (capped) ++typo_work_.capped_searches;
    // Best first: the larger gain, the fewer syllables, the keys as many as typed (a key changed or two
    // swapped, the commonest slips, before a key put in or taken out: "yinweo" is yin:wei before
    // yin:wo, the e taken out), the change nearer the anchor, the better window.
    std::stable_sort(options.begin(), options.end(), [](const Option& a, const Option& b) {
        if (a.gain != b.gain) return a.gain > b.gain;
        if (a.syllables != b.syllables) return a.syllables < b.syllables;
        if ((a.edit.delta == 0) != (b.edit.delta == 0)) return a.edit.delta == 0;
        if (a.distance != b.distance) return a.distance < b.distance;
        return a.score.value_or(-1e300) > b.score.value_or(-1e300);
    });
    // Step 2 translates one change (its sentence takes one place).
    const std::size_t wanted = step == TypoStep::kStep1 ? kTypoMaxReadings : 1;
    for (Option& option : options) {
        if (chosen.size() >= wanted) break;
        chosen.push_back(std::move(option.edit));
    }
    return chosen;
}

TranslationResult PinyinTranslator::translate_typo_letters(const TranslationRequest& request,
                                                          const std::string& letters) {
    // No scratch: translate_page adds to its path lists, which the engine clears once a query (a
    // second translation on it would read the first one's paths). No trace or model either: those
    // are the list as typed's (a lattice model's own sentences of a reading would come back
    // unmarked); a reading's sentences are the dictionary composer's.
    TranslationRequest fixed;
    fixed.scheme = request.scheme;
    fixed.input = letters;
    fixed.page_size = kTypoFetch;
    fixed.policy = request.policy;
    fixed.budget = request.budget;
    return translate_scheme(fixed);
}

bool PinyinTranslator::typo_translate(const TranslationRequest& request, TranslationResult& result) {
    // Not the aux state (its list keeps to the aux code).
    if (request.aux.on()) return false;
    const std::vector<TypoEdit> edits = typo_edits(request.input, TypoStep::kStep1, request.budget);
    if (edits.empty()) return false;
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
    // A letter word reads the whole input (U盘 for "upan", 我用U盘): the keys were meant that way,
    // nothing to correct. The caller translates the input as typed (kTypoTypedWholesFirst would keep
    // the word first anyway; this keeps the corrections off its page).
    if (std::any_of(typed.entries.begin(), typed.entries.end(), [&](const CandidateEntry& entry) {
            return consumes_whole(entry, whole) && has_letter_unit(entry.candidate.syllables);
        })) {
        return false;
    }
    const bool more = candidate_extent_may_continue(typed.extent, static_cast<int>(typed.entries.size()));

    // Each reading's candidates that read the change: its whole-input ones, its parts.
    std::vector<CandidateEntry> wholes;
    std::vector<CandidateEntry> parts;
    for (const TypoEdit& edit : edits) {
        if (request.budget && request.budget->deadline.expired()) break;
        TranslationResult fr = translate_typo_letters(request, edit.letters);
        for (CandidateEntry& entry : fr.entries) {
            if (!map_typo_candidate(edit, *pinyin_resources_, pinyin_query_policy_, entry)) continue;
            (consumes_whole(entry, whole) ? wholes : parts).push_back(std::move(entry));
        }
    }

    // Merged: the list as typed, its leading wholes first (kTypoTypedWholesFirst of them); the
    // readings' wholes right after those; the readings' parts after the list's parts. A text the
    // list has already for the same keys is not added.
    std::vector<CandidateEntry> merged = std::move(typed.entries);
    const auto has_text = [&](const CandidateEntry& entry) {
        return std::any_of(merged.begin(), merged.end(), [&](const CandidateEntry& other) {
            return other.candidate.text == entry.candidate.text && consumed_bytes(other) == consumed_bytes(entry);
        });
    };
    std::size_t at = 0;
    while (at < merged.size() && at < kTypoTypedWholesFirst && consumes_whole(merged[at], whole)) ++at;
    for (CandidateEntry& entry : wholes) {
        if (has_text(entry)) continue;
        merged.insert(merged.begin() + static_cast<std::ptrdiff_t>(at++), std::move(entry));
    }
    while (at < merged.size() && consumes_whole(merged[at], whole)) ++at;
    while (at < merged.size() && !consumes_whole(merged[at], whole)) ++at;
    for (CandidateEntry& entry : parts) {
        if (has_text(entry)) continue;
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

void PinyinTranslator::add_typo_correction(const TranslationRequest& request, TranslationResult& result) {
    // A first page with a list to stay behind (the later pages and the aux state have no fixed places).
    if (request.aux.on() || request.paging > 0 || request.page_index != 0 || request.page_offset != 0 ||
        result.entries.empty()) {
        return;
    }
    const std::vector<TypoEdit> edits = typo_edits(request.input, TypoStep::kStep2, request.budget);
    if (edits.empty() || (request.budget && request.budget->deadline.expired())) return;
    const TypoEdit& edit = edits.front();
    TranslationResult fr = translate_typo_letters(request, edit.letters);
    for (CandidateEntry& entry : fr.entries) {
        if (consumes_whole(entry, edit.letters.size()) &&
            map_typo_candidate(edit, *pinyin_resources_, pinyin_query_policy_, entry)) {
            SlotRequest slot;
            slot.entry = std::move(entry);
            slot.slot = kTypoCorrectionSlot;
            slot.priority = PlacementPriority::kTypoCorrection;
            slot.yields_to_ranked = true;  // never the first choice, never a ranked candidate's text again
            result.slot_requests.push_back(std::move(slot));
            ++typo_work_.corrections;
            return;
        }
    }
}

}  // namespace cxxime
