// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "english_sentence_lane.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>

#include <cxxime/dict.h>
#include <cxxime/english_lexicon.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/pinyin_scheme.h>
#include <cxxime/query_budget.h>
#include <cxxime/word_gap.h>

#include "later_pages.h"

namespace cxxime {
namespace {

// The plain composer's word weight (pinyin_composer.h composed_word_score), in ln units.
constexpr double kLogTotalWeight = 18.420680743952367;  // ln(1e8)
constexpr double kWordPenalty = -13.815510557964274;    // ln(1e-6)
// The unfinished last syllable: its best character, as a word, times 0.05 (design §4.2).
constexpr double kUnfinishedPenalty = -2.995732273553991;  // ln(0.05)
constexpr std::size_t kMaxWordSyllables = 8;
constexpr std::size_t kMaxEnglishLetters = 40;
constexpr std::size_t kMaxUnfinishedLetters = 6;
// Rule J (user 2026-12-08, design §4.3): the reference may type a syllable as its initial (z, zh, ...), each initial
// costing this much (ln units); a word read with initials has at most kMaxAbbreviatedSyllables syllables.
constexpr double kInitialPenalty = -10.0;
constexpr std::size_t kMaxAbbreviatedSyllables = 4;
// Its caps, for the per-key time (the choice2 rows keep the decisions they have without caps): at most
// kMaxInitialsPerWord initials in one word; an initial reads only the kMaxInitialSyllables most common syllables it
// starts (the graph's syllable weight); and a letter is an initial only where no syllable of two or more letters
// typed in full starts (daxde: x and the d of "de" is not; the n, g, r single-letter syllables do not count).
constexpr std::size_t kMaxInitialsPerWord = 2;
constexpr std::size_t kMaxInitialSyllables = 8;
// Rule T (user 2026-12-08): with a complete reference, English leads only when Delta is more than this.
constexpr double kLeadMargin = 0.5;

double word_score(double frequency) {
    return std::log((std::max)(0.0, frequency) + 1.0) - kLogTotalWeight + kWordPenalty;
}

bool is_letter(char c) { return c >= 'a' && c <= 'z'; }

// Full pinyin: the letters of [position, position + length) are the syllable itself (ü as v), a trailing
// separator aside (pinyin_path_filter.cc typed_as_syllable).
bool typed_as_syllable(const std::string& input, std::size_t position, std::size_t length,
                       const std::string& syllable) {
    while (length > syllable.size() && input[position + length - 1] == '\'') --length;
    if (length != syllable.size()) return false;
    for (std::size_t i = 0; i < length; ++i) {
        const char typed = input[position + i];
        if (typed != syllable[i] && !(typed == 'v' && syllable[i] == 'u')) return false;
    }
    return true;
}

// Full pinyin: the letters of [position, position + length) are the initial of `syllable` (one consonant, or zh / ch /
// sh), a trailing separator aside; shuangpin: any abbreviation the scheme's table has.
bool typed_as_initial(const std::string& input, std::size_t position, std::size_t length, const std::string& syllable,
                      bool shuangpin) {
    if (shuangpin) return true;
    while (length > 1 && input[position + length - 1] == '\'') --length;
    if (length == 0 || length >= syllable.size() || syllable.compare(0, length, input, position, length) != 0) {
        return false;
    }
    const char first = input[position];
    if (length == 1) return is_letter(first) && first != 'a' && first != 'e' && first != 'o';
    return length == 2 && input[position + 1] == 'h' && (first == 'z' || first == 'c' || first == 's');
}

void keep_best(std::optional<double>& best, double score) {
    if (!best || score > *best) best = score;
}

struct Edge {
    std::size_t end = 0;
    double score = 0.0;
    std::string text;
    std::vector<std::size_t> cuts;  // a Chinese word's syllable ends inside it (absolute), for the preedit
};

struct Reading {
    double score = 0.0;
    std::string text;
    std::vector<std::size_t> boundaries;  // where each piece (syllable, English word) ends
    std::vector<std::pair<std::size_t, std::size_t>> english;
    std::size_t last_english = 0;
    bool has_chinese = false;
    bool unfinished = false;
};

// Keeps the best `limit` readings of distinct texts, best first.
void offer(std::vector<Reading>& list, Reading reading, std::size_t limit) {
    for (Reading& kept : list) {
        if (kept.text == reading.text) {
            if (reading.score > kept.score) kept = std::move(reading);
            std::stable_sort(list.begin(), list.end(),
                             [](const Reading& a, const Reading& b) { return a.score > b.score; });
            return;
        }
    }
    if (list.size() >= limit && !list.empty() && list.back().score >= reading.score) return;
    list.push_back(std::move(reading));
    std::stable_sort(list.begin(), list.end(), [](const Reading& a, const Reading& b) { return a.score > b.score; });
    if (list.size() > limit) list.resize(limit);
}

class Lane {
public:
    Lane(const std::string& input, const PinyinResourceSet& resources, const Dict& dict,
         const EnglishLexicon& lexicon, const EnglishLaneOptions& options)
        : input_(input), resources_(resources), dict_(dict), lexicon_(lexicon), options_(options),
          deadline_(QueryDeadline::from_now(options.deadline_ms)) {
        limits_.max_range_queries = 1u << 16;
        limits_.max_entry_scans = 1u << 20;
        limits_.max_results = 1u << 24;
        limits_.max_candidates_per_range = 1;
    }

    EnglishLaneResult run() {
        EnglishLaneResult result;
        const std::size_t n = input_.size();
        policy_.enable_fuzzy = false;
        policy_.fuzzy_groups = 0;
        graph_ = resources_.syllable_graph(input_, policy_);

        // pure[i]: the best reading of input[0, i) without English; mixed[i]: the best ones with.
        std::vector<std::optional<Reading>> pure(n + 1);
        std::vector<std::vector<Reading>> mixed(n + 1);
        pure[0] = Reading{};
        const std::size_t keep = (std::max)(std::size_t{1}, options_.max_sentences);
        for (std::size_t i = 0; i < n; ++i) {
            if (!pure[i] && mixed[i].empty()) continue;
            if (deadline_.expired()) return timed_out();
            if (input_[i] == '\'') {
                // A separator: nothing to read, the readings go on after it (the piece before ends after it).
                auto past = [&](Reading r) {
                    if (!r.boundaries.empty() && r.boundaries.back() == i) r.boundaries.back() = i + 1;
                    return r;
                };
                if (pure[i] && (!pure[i + 1] || pure[i]->score > pure[i + 1]->score)) pure[i + 1] = past(*pure[i]);
                for (const Reading& r : mixed[i]) offer(mixed[i + 1], past(r), keep);
            }
            for (const Edge& edge : chinese_edges(i)) {
                if (pure[i]) {
                    const double score = pure[i]->score + edge.score;
                    if (!pure[edge.end] || score > pure[edge.end]->score) {
                        Reading next = *pure[i];
                        next.score = score;
                        append(next, edge.text, false);
                        next.boundaries.insert(next.boundaries.end(), edge.cuts.begin(), edge.cuts.end());
                        next.boundaries.push_back(edge.end);
                        next.has_chinese = true;
                        next.last_english = 0;
                        pure[edge.end] = std::move(next);
                    }
                }
                for (const Reading& r : mixed[i]) {
                    Reading next = r;
                    next.score += edge.score;
                    append(next, edge.text, false);
                    next.boundaries.insert(next.boundaries.end(), edge.cuts.begin(), edge.cuts.end());
                    next.boundaries.push_back(edge.end);
                    next.has_chinese = true;
                    next.last_english = 0;
                    offer(mixed[edge.end], std::move(next), keep);
                }
            }
            if (deadline_.expired()) return timed_out();
            for (const Edge& edge : english_edges(i)) {
                auto extend = [&](const Reading& r) {
                    Reading next = r;
                    next.score += edge.score;
                    append(next, edge.text, true);
                    next.boundaries.push_back(edge.end);
                    next.english.emplace_back(i, edge.end);
                    next.last_english = edge.end - i;
                    offer(mixed[edge.end], std::move(next), keep);
                };
                if (pure[i]) extend(*pure[i]);
                const std::vector<Reading> from = mixed[i];
                for (const Reading& r : from) extend(r);
            }
        }
        if (deadline_.expired()) return timed_out();

        // The whole input, or all but an unfinished last syllable.
        std::vector<Reading> sentences = mixed[n];
        std::optional<Reading> unfinished_pure;
        for (std::size_t j = (n > kMaxUnfinishedLetters ? n - kMaxUnfinishedLetters : 0); j < n; ++j) {
            if (!pure[j] && mixed[j].empty()) continue;
            const std::optional<Edge>& last = unfinished(j);
            if (!last) continue;
            auto finish = [&](const Reading& r) {
                Reading next = r;
                next.score += last->score;
                append(next, last->text, false);
                next.has_chinese = true;
                next.unfinished = true;
                next.last_english = 0;
                return next;
            };
            if (pure[j]) {
                Reading next = finish(*pure[j]);
                if (!unfinished_pure || next.score > unfinished_pure->score) unfinished_pure = std::move(next);
            }
            for (const Reading& r : mixed[j]) offer(sentences, finish(r), keep);
        }
        if (deadline_.expired()) return timed_out();

        if (pure[n]) {
            result.has_reference = true;
            result.reference = pure[n]->score;
        } else if (unfinished_pure) {
            result.has_reference = true;
            result.reference = unfinished_pure->score;
            result.mid_syllable = true;
        }
        // Rule J: the better of that and the best reading with initials (complete or ending in the unfinished
        // syllable), looked for only when there is a sentence to place. The mid-syllable state stays the full-syllable
        // reading's: a reading with initials only (no reading of whole syllables) is a complete reference. Out of time
        // it gives what it found (every reading it found is one).
        const std::optional<double> initials = sentences.empty() ? std::nullopt : best_with_initials();
        if (initials && (!result.has_reference || *initials > result.reference)) {
            result.has_reference = true;
            result.reference = *initials;
        }
        for (Reading& r : sentences) {
            EnglishLaneSentence sentence;
            sentence.text = std::move(r.text);
            sentence.score = r.score;
            for (const std::size_t at : r.boundaries) {
                if (at > 0 && at < n) sentence.boundaries.push_back(at);
            }
            sentence.english = std::move(r.english);
            sentence.last_english_letters = r.last_english;
            sentence.has_chinese = r.has_chinese;
            sentence.ends_unfinished = r.unfinished;
            result.sentences.push_back(std::move(sentence));
        }
        return result;
    }

private:
    // A piece after the reading's text (`english`: an English word), a space first where engine.auto_space
    // asks for one (word_gap.h). Before it is set the reading's last piece is English when last_english > 0.
    void append(Reading& reading, const std::string& text, bool english) const {
        if (options_.spaced &&
            word_gap(last_edge(reading.text, reading.last_english > 0), first_edge(text, english))) {
            reading.text += ' ';
        }
        reading.text += text;
    }

    EnglishLaneResult timed_out() const {
        EnglishLaneResult result;
        result.deadline_hit = true;
        return result;
    }

    // The most common word of these syllables (frequency), or nothing; `prefix`: longer words exist. Kept for the
    // lane's other walks (the same syllables come again from other positions, above all in rule J's).
    std::optional<std::pair<int, std::string>> word(const std::vector<uint32_t>& ids, bool& prefix) {
        const std::string key(reinterpret_cast<const char*>(ids.data()), ids.size() * sizeof(uint32_t));
        if (const auto kept = words_.find(key); kept != words_.end()) {
            prefix = kept->second.first;
            return kept->second.second;
        }
        std::vector<Candidate> found;
        prefix = dict_.lookup_exact_span(ids, 0, ids.size(), limits_, deadline_, found, stats_);
        std::optional<std::pair<int, std::string>> best;
        for (const Candidate& candidate : found) {
            const int frequency = candidate.source_frequency > 0 ? candidate.source_frequency : candidate.frequency;
            if (!best || frequency > best->first) best.emplace(frequency, candidate.text);
        }
        words_.emplace(key, std::make_pair(prefix, best));
        return best;
    }

    // Dictionary words starting at `start`: syllables typed in full, in one or more steps of the graph (kept: rule
    // J reads them again).
    const std::vector<Edge>& chinese_edges(std::size_t start) {
        const auto kept = chinese_.find(start);
        if (kept != chinese_.end()) return kept->second;
        std::map<std::size_t, Edge> best;  // by end
        std::vector<uint32_t> ids;
        ends_.clear();
        // The input's graph has the positions its syllables reach from the start; after an English word the
        // syllables start again: the graph of the rest (kept for the other readings that end there).
        if (graph_.count(start)) {
            walk(graph_, 0, start, ids, best);
        } else {
            auto it = rest_graphs_.find(start);
            if (it == rest_graphs_.end()) {
                it = rest_graphs_.emplace(start, resources_.syllable_graph(input_.substr(start), policy_)).first;
            }
            walk(it->second, start, 0, ids, best);
        }
        std::vector<Edge>& out = chinese_[start];
        for (auto& [end, edge] : best) out.push_back(std::move(edge));
        return out;
    }

    // `graph` reads input_[offset, ...): its positions are `offset` less than the input's.
    void walk(const SyllableGraph& graph, std::size_t offset, std::size_t position, std::vector<uint32_t>& ids,
              std::map<std::size_t, Edge>& best) {
        if (ids.size() >= kMaxWordSyllables || deadline_.expired()) return;
        const auto from = graph.find(position);
        if (from == graph.end()) return;
        for (const auto& [local_end, edges] : from->second) {
            const std::size_t end = local_end + offset;
            for (const SyllableEdge& edge : edges) {
                if (edge.type != kNormalSpelling) continue;
                if (!options_.shuangpin &&
                    !typed_as_syllable(input_, position + offset, local_end - position, edge.syllable)) {
                    continue;
                }
                const uint32_t id = dict_.syllable_to_id(edge.syllable);
                if (id == UINT32_MAX) continue;
                ids.push_back(id);
                ends_.push_back(end);
                bool prefix = false;
                const auto found = word(ids, prefix);
                if (found) {
                    const double score = word_score(found->first);
                    auto it = best.find(end);
                    if (it == best.end() || score > it->second.score) {
                        best[end] = Edge{end, score, found->second, std::vector<std::size_t>(ends_.begin(), ends_.end() - 1)};
                    }
                }
                if (prefix) walk(graph, offset, local_end, ids, best);
                ids.pop_back();
                ends_.pop_back();
            }
        }
    }

    // Rule J: the best score of the whole input without English, syllables typed as initials allowed, complete or
    // ending in the unfinished syllable; out of time, the best one found so far (nothing when none was).
    std::optional<double> best_with_initials() {
        const std::size_t n = input_.size();
        std::vector<std::optional<double>> best(n + 1);
        best[0] = 0.0;
        for (std::size_t i = 0; i < n && !deadline_.expired(); ++i) {
            if (!best[i]) continue;
            if (input_[i] == '\'') keep_best(best[i + 1], *best[i]);
            for (const Edge& edge : chinese_edges(i)) keep_best(best[edge.end], *best[i] + edge.score);
            for (const Edge& edge : abbreviated_edges(i)) keep_best(best[edge.end], *best[i] + edge.score);
        }
        std::optional<double> out = best[n];
        for (std::size_t j = (n > kMaxUnfinishedLetters ? n - kMaxUnfinishedLetters : 0); j < n; ++j) {
            if (!best[j]) continue;
            const std::optional<Edge>& last = unfinished(j);
            if (last) keep_best(out, *best[j] + last->score);
        }
        return out;
    }

    // Rule J, the reference only: dictionary words starting at `start` of at most kMaxAbbreviatedSyllables
    // syllables, at least one typed as its initial (kInitialPenalty each), the others in full.
    std::vector<Edge> abbreviated_edges(std::size_t start) {
        std::map<std::size_t, Edge> best;  // by end
        std::vector<uint32_t> ids;
        if (graph_.count(start)) {
            walk_abbreviated(graph_, 0, start, ids, 0, best);
        } else {
            auto it = rest_graphs_.find(start);
            if (it == rest_graphs_.end()) {
                it = rest_graphs_.emplace(start, resources_.syllable_graph(input_.substr(start), policy_)).first;
            }
            walk_abbreviated(it->second, start, 0, ids, 0, best);
        }
        std::vector<Edge> out;
        for (auto& [end, edge] : best) out.push_back(std::move(edge));
        return out;
    }

    // One step of a word read with initials: a syllable typed in full or as its initial, ending at `local_end`.
    struct Step {
        std::size_t local_end = 0;
        uint32_t id = 0;
        bool initial = false;
    };

    // The steps from `position` of `graph` (positions `offset` less than the input's), kept: the walks from other
    // starts come back to them.
    const std::vector<Step>& steps(const SyllableGraph& graph, std::size_t offset, std::size_t position) {
        const auto key = std::make_pair(offset, position);
        if (const auto kept = steps_.find(key); kept != steps_.end()) return kept->second;
        std::vector<Step>& out = steps_[key];
        const auto from = graph.find(position);
        if (from == graph.end()) return out;
        const std::size_t at = position + offset;
        bool full_start = false;  // a syllable of two or more letters typed in full starts here
        for (const auto& [local_end, edges] : from->second) {
            for (const SyllableEdge& edge : edges) {
                if (edge.type != kNormalSpelling) continue;
                if (!options_.shuangpin && !typed_as_syllable(input_, at, local_end - position, edge.syllable)) {
                    continue;
                }
                const uint32_t id = dict_.syllable_to_id(edge.syllable);
                if (id == UINT32_MAX) continue;
                out.push_back(Step{local_end, id, false});
                std::size_t letters = local_end - position;
                while (letters > 0 && input_[at + letters - 1] == '\'') --letters;
                if (letters >= 2) full_start = true;
            }
        }
        if (full_start) return out;
        for (const auto& [local_end, edges] : from->second) {
            std::vector<const SyllableEdge*> initials;
            for (const SyllableEdge& edge : edges) {
                // A letter unit (u of U盘) is no initial (letter_units.h).
                if (edge.type == kAbbreviation && !is_letter_unit(edge.syllable) &&
                    typed_as_initial(input_, at, local_end - position, edge.syllable, options_.shuangpin)) {
                    initials.push_back(&edge);
                }
            }
            std::stable_sort(initials.begin(), initials.end(),
                             [](const SyllableEdge* a, const SyllableEdge* b) { return a->weight > b->weight; });
            std::size_t taken = 0;
            for (const SyllableEdge* edge : initials) {
                if (taken == kMaxInitialSyllables) break;
                const uint32_t id = dict_.syllable_to_id(edge->syllable);
                if (id == UINT32_MAX) continue;
                out.push_back(Step{local_end, id, true});
                ++taken;
            }
        }
        return out;
    }

    void walk_abbreviated(const SyllableGraph& graph, std::size_t offset, std::size_t position,
                          std::vector<uint32_t>& ids, std::size_t initials, std::map<std::size_t, Edge>& best) {
        if (ids.size() >= kMaxAbbreviatedSyllables || deadline_.expired()) return;
        for (const Step& step : steps(graph, offset, position)) {
            const std::size_t count = initials + (step.initial ? 1 : 0);
            if (count > kMaxInitialsPerWord) continue;
            const std::size_t end = step.local_end + offset;
            ids.push_back(step.id);
            bool prefix = false;
            const auto found = word(ids, prefix);
            if (found && count > 0) {
                const double score = word_score(found->first) + kInitialPenalty * static_cast<double>(count);
                auto it = best.find(end);
                if (it == best.end() || score > it->second.score) best[end] = Edge{end, score, found->second};
            }
            if (prefix) walk_abbreviated(graph, offset, step.local_end, ids, count, best);
            ids.pop_back();
        }
    }

    // English words starting at `start` (a-z only; never across ' or ;).
    std::vector<Edge> english_edges(std::size_t start) {
        std::vector<Edge> out;
        std::string key;
        for (std::size_t end = start + 1; end <= input_.size() && end - start <= kMaxEnglishLetters; ++end) {
            if (!is_letter(input_[end - 1])) break;
            key.push_back(input_[end - 1]);
            if (!lexicon_.has_prefix(key)) break;
            std::string text;
            int score = 0;
            if (!lexicon_.sentence_word(key, &text, &score, options_.spaced)) continue;
            // A word of frequency weight * 1e9 * 10^(Zipf - 9) against the dictionary's (design §4.2).
            const double frequency = options_.weight * std::pow(10.0, score / 100.0);
            out.push_back(Edge{end, word_score(frequency), std::move(text)});
        }
        return out;
    }

    // input[start, end) is the start of a syllable (not one in full): its best character, ln 0.05 lower (kept: rule
    // J reads it again).
    const std::optional<Edge>& unfinished(std::size_t start) {
        const auto kept = unfinished_.find(start);
        if (kept != unfinished_.end()) return kept->second;
        unfinished_[start] = find_unfinished(start);
        return unfinished_[start];
    }

    std::optional<Edge> find_unfinished(std::size_t start) {
        const std::size_t n = input_.size();
        const std::string letters = input_.substr(start);
        if (letters.empty() || !std::all_of(letters.begin(), letters.end(), is_letter)) return std::nullopt;
        if (options_.shuangpin && letters.size() != 1) return std::nullopt;
        std::optional<Edge> best;
        for (const SpellingMatch& match : resources_.completion_search(letters, false, 0)) {
            if (match.type != kNormalSpelling) continue;
            const uint32_t id = dict_.syllable_to_id(match.syllable);
            if (id == UINT32_MAX) continue;
            bool prefix = false;
            const auto found = word({id}, prefix);
            if (!found) continue;
            const double score = word_score(found->first) + kUnfinishedPenalty;
            if (!best || score > best->score) best = Edge{n, score, found->second};
        }
        return best;
    }

    const std::string& input_;
    const PinyinResourceSet& resources_;
    const Dict& dict_;
    const EnglishLexicon& lexicon_;
    const EnglishLaneOptions& options_;
    QueryDeadline deadline_;
    SpanLookupLimits limits_;
    SpanLookupStats stats_;
    PinyinQueryPolicy policy_;
    SyllableGraph graph_;
    std::map<std::size_t, SyllableGraph> rest_graphs_;
    std::vector<std::size_t> ends_;  // walk: the syllable ends of the word being looked up
    std::unordered_map<std::string, std::pair<bool, std::optional<std::pair<int, std::string>>>> words_;  // by ids
    std::map<std::size_t, std::vector<Edge>> chinese_;   // chinese_edges by start
    std::map<std::size_t, std::optional<Edge>> unfinished_;  // unfinished by start
    std::map<std::pair<std::size_t, std::size_t>, std::vector<Step>> steps_;  // steps by (offset, position)
};

}  // namespace

bool english_lane_input(const std::string& input, bool shuangpin) {
    if (input.empty() || !is_letter(input.front())) return false;
    return std::all_of(input.begin(), input.end(), [&](char c) {
        return is_letter(c) || (shuangpin ? c == ';' : c == '\'');
    });
}

EnglishLaneResult run_english_lane(const std::string& input, const PinyinResourceSet& resources, const Dict& dict,
                                   const EnglishLexicon& lexicon, const EnglishLaneOptions& options) {
    if (!english_lane_input(input, options.shuangpin)) return {};
    Lane lane(input, resources, dict, lexicon, options);
    return lane.run();
}

EnglishLanePlace english_lane_place(const EnglishLaneResult& lane, double margin) {
    if (lane.sentences.empty()) return EnglishLanePlace::kNone;
    const EnglishLaneSentence& first = lane.sentences.front();
    if (!lane.has_reference) return EnglishLanePlace::kFirst;
    const double delta = first.score - lane.reference;
    if (!lane.mid_syllable) {
        if (delta > kLeadMargin) return EnglishLanePlace::kFirst;
    } else if (delta > margin && !(first.last_english_letters >= 2 && first.last_english_letters <= 4)) {
        return EnglishLanePlace::kFirst;
    }
    if (delta >= -margin) return EnglishLanePlace::kSecond;
    return EnglishLanePlace::kLater;
}

namespace {

// `english_start` / `english_end`: the text starts / ends with an English word (engine.auto_space).
CandidateEntry lane_entry(const std::string& text, double score, const std::string& input, std::size_t consumed,
                          bool mixed, const std::vector<std::size_t>& boundaries, bool english_start,
                          bool english_end) {
    Candidate candidate;
    candidate.text = text;
    candidate.source = CandidateSource::kEnglish;
    candidate.origin = CandidateOrigin::kComposed;
    candidate.code = input.substr(0, consumed);
    candidate.input_code = candidate.code;
    candidate.composed_score = (std::min)(int64_t{-1}, static_cast<int64_t>(std::llround(score * 1000.0)));
    candidate.mixed_sentence = mixed;
    CandidateEntry entry = make_text_candidate_entry(std::move(candidate), consumed, input.substr(0, consumed));
    if (auto* action = std::get_if<TextSelectionAction>(&entry.selection)) {
        action->preedit_boundaries = boundaries;
        action->english_start = english_start;
        action->english_end = english_end;
    }
    return entry;
}

// Review v2 item 7: a sentence is English at an end where its first / last word is an English word (its Chinese
// words are not, whatever letters they hold).
CandidateEntry sentence_entry(const EnglishLaneSentence& sentence, const std::string& input) {
    const bool english_start = !sentence.english.empty() && sentence.english.front().first == 0;
    CandidateEntry entry = lane_entry(sentence.text, sentence.score, input, input.size(), sentence.has_chinese,
                                      sentence.boundaries, english_start, sentence.last_english_letters > 0);
    if (!sentence.has_chinese && sentence.english.size() == 1 && sentence.last_english_letters == input.size()) {
        mark_english_word(entry);
    }
    return entry;
}

}  // namespace

bool is_english_word(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action && action->variants.front().learning_target == LearningTarget::kEnglish;
}

void mark_english_word(CandidateEntry& entry) {
    std::get<TextSelectionAction>(entry.selection).variants.front().learning_target = LearningTarget::kEnglish;
}

void take_picked_word(EnglishLaneEntries& lane, const std::function<int(const CandidateEntry&)>& picked_slot) {
    const auto take = [&](CandidateEntry& entry, int slot, int learned_slot) {
        SlotRequest request;
        request.entry = std::move(entry);
        request.slot = slot;
        request.learned_slot = learned_slot;
        request.priority = PlacementPriority::kEnglish;
        lane.picked = std::move(request);
    };
    if (lane.first && is_english_word(*lane.first)) {
        const int slot = picked_slot(*lane.first);
        if (slot > 0 && slot <= lane.slot) {
            take(*lane.first, lane.slot, slot);
            lane.first.reset();
        }
        return;
    }
    const auto word = std::find_if(lane.later.begin(), lane.later.end(), is_english_word);
    if (word == lane.later.end()) return;
    if (const int slot = picked_slot(*word); slot > 0) {
        take(*word, std::numeric_limits<int>::max(), slot);  // without its picks it is on a later page
        lane.later.erase(word);
    }
}

bool same_words(const std::string& a, const std::string& b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    std::size_t i = 0;
    std::size_t j = 0;
    while (true) {
        while (i < a.size() && a[i] == ' ') ++i;
        while (j < b.size() && b[j] == ' ') ++j;
        if (i == a.size() || j == b.size()) return i == a.size() && j == b.size();
        if (lower(a[i]) != lower(b[j])) return false;
        ++i;
        ++j;
    }
}

EnglishLaneEntries english_lane_entries(const EnglishLaneResult& lane, const std::string& input,
                                        const Config::EnglishConfig& config, const EnglishLexicon& lexicon,
                                        bool whole_input_word, bool partial,
                                        const std::function<bool(const std::string&)>& taken, bool spaced) {
    EnglishLaneEntries out;
    std::vector<EnglishLaneSentence> sentences = lane.sentences;
    // Far below the reading without English it is only a way to cut the letters (kongji: Kong级), not what is meant.
    if (lane.has_reference) {
        const double least = lane.reference - config.sentence_later_margin;
        sentences.erase(std::remove_if(sentences.begin(), sentences.end(),
                                       [&](const EnglishLaneSentence& s) { return s.score < least; }),
                        sentences.end());
    }
    EnglishLanePlace place = english_lane_place(lane, config.sentence_progress_margin);
    if (whole_input_word) {
        sentences.erase(std::remove_if(sentences.begin(), sentences.end(),
                                       [](const EnglishLaneSentence& s) { return !s.has_chinese; }),
                        sentences.end());
        place = EnglishLanePlace::kLater;
    }
    if (sentences.empty()) return out;
    // Rule S (user 2026-12-08): a whole input of two letters read as one English word alone (no Chinese) is at most
    // second (hk: HK after 好看, by: by after 不要).
    if (place == EnglishLanePlace::kFirst && input.size() == 2 && is_letter(input[0]) && is_letter(input[1]) &&
        !sentences.front().has_chinese && sentences.front().english.size() == 1) {
        place = EnglishLanePlace::kSecond;
    }
    auto is_taken = [&](const std::string& text) { return taken && taken(text); };
    const EnglishLaneSentence& lead = sentences.front();
    const bool lead_free = !is_taken(lead.text);
    if (lead_free && (place == EnglishLanePlace::kFirst || place == EnglishLanePlace::kSecond)) {
        out.first = sentence_entry(lead, input);
        out.slot = place == EnglishLanePlace::kFirst ? 1 : (std::max)(1, config.sentence_ambiguous_position);
    } else if (lead_free) {
        out.later.push_back(sentence_entry(lead, input));
    }
    // The English word the first sentence starts with, alone: pick it and go on typing (a part, page 2).
    if (partial && !lead.english.empty() && lead.english.front().first == 0 &&
        lead.english.front().second < input.size()) {
        const std::size_t end = lead.english.front().second;
        std::string text;
        int score = 0;
        if (lexicon.sentence_word(input.substr(0, end), &text, &score, spaced) && !is_taken(text) &&
            !(out.first && out.first->candidate.text == text)) {
            out.later.push_back(lane_entry(text, lead.score, input, end, false, lead.boundaries, true, true));
        }
    }
    for (std::size_t i = 1; i < sentences.size(); ++i) {
        if (!is_taken(sentences[i].text)) {
            out.later.push_back(sentence_entry(sentences[i], input));
        }
    }
    return out;
}

std::optional<EnglishLaneEntries> english_lane_for_page(const std::string& input, const Config& config,
                                                        const PinyinResourceSet* resources, const Dict& dict,
                                                        bool partial, const TranslationResult& result,
                                                        const std::vector<SlotRequest>& requests,
                                                        const std::optional<EnglishLaneCorrection>& correction) {
    const Config::EnglishConfig& ec = config.english;
    if (!ec.mixed_in_sentence || !resources || !resources->has_spellings()) return std::nullopt;
    const bool shuangpin = resources->kind() == PinyinSchemeKind::kShuangpin;
    if (!english_lane_input(input, shuangpin)) return std::nullopt;
    const std::shared_ptr<const EnglishLexicon> lexicon = EnglishLexicon::shared();
    if (!lexicon) return std::nullopt;
    EnglishLaneOptions options;
    options.weight = ec.sentence_weight;
    options.max_sentences = static_cast<std::size_t>((std::max)(1, ec.sentence_max_paths));
    options.deadline_ms = static_cast<unsigned>((std::max)(1, ec.sentence_deadline_ms));
    options.shuangpin = shuangpin;
    options.spaced = config.mixed_spaced();
    EnglishLaneResult lane = run_english_lane(input, *resources, dict, *lexicon, options);
    if (lane.sentences.empty()) return std::nullopt;
    if (correction) {
        const EnglishLaneResult meant = run_english_lane(correction->letters, *resources, dict, *lexicon, options);
        const double reference = meant.reference - correction->price;
        if (meant.has_reference && (!lane.has_reference || reference > lane.reference)) {
            lane.has_reference = true;
            lane.reference = reference;
        }
    }
    const bool whole_input_word = std::any_of(requests.begin(), requests.end(), [](const SlotRequest& r) {
        return r.priority == PlacementPriority::kEnglish;
    });
    auto taken = [&](const std::string& text) {
        return std::any_of(result.entries.begin(), result.entries.end(),
                           [&](const CandidateEntry& e) { return same_words(e.candidate.text, text); }) ||
               std::any_of(requests.begin(), requests.end(),
                           [&](const SlotRequest& r) { return same_words(r.entry.candidate.text, text); });
    };
    return english_lane_entries(lane, input, ec, *lexicon, whole_input_word, partial, taken, options.spaced);
}

void place_with_english_lane(std::vector<SlotRequest> requests, EnglishLaneEntries lane, int limit,
                             TranslationResult& result) {
    std::string first_text;
    if (lane.first) {
        first_text = lane.first->candidate.text;
        SlotRequest request;
        request.entry = std::move(*lane.first);
        request.slot = lane.slot;
        request.priority = PlacementPriority::kEnglishSentence;
        requests.push_back(std::move(request));
    }
    const std::string picked_text = lane.picked ? lane.picked->entry.candidate.text : std::string();
    if (lane.picked) requests.push_back(std::move(*lane.picked));
    place_slot_requests(std::move(requests), result.entries, 0);
    keep_followers_with_their_word(result.entries, first_text);
    std::vector<CandidateEntry> aside;
    if (limit > 0 && static_cast<int>(result.entries.size()) > limit) {
        aside.assign(std::make_move_iterator(result.entries.begin() + limit),
                     std::make_move_iterator(result.entries.end()));
        result.entries.resize(static_cast<std::size_t>(limit));
    }
    for (CandidateEntry& entry : lane.later) aside.push_back(std::move(entry));
    if (!aside.empty()) {
        result.set_aside.insert(result.set_aside.begin(), std::make_move_iterator(aside.begin()),
                                std::make_move_iterator(aside.end()));
        const int shown = static_cast<int>(result.entries.size());
        result.extent = make_candidate_extent((std::max)(result.extent.known_count, shown + 1), shown,
                                              !result.extent.complete);
    }
    if (result.status == TranslationStatus::kFailed &&
        std::any_of(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& e) {
            return e.candidate.text == first_text || e.candidate.text == picked_text;
        })) {
        result.status = TranslationStatus::kStableDegraded;
    }
}

void keep_followers_with_their_word(std::vector<CandidateEntry>& entries, const std::string& text) {
    if (text.empty()) return;
    for (std::size_t i = 1; i < entries.size(); ++i) {
        if (entries[i].candidate.text != text || entries[i].candidate.source != CandidateSource::kEnglish) continue;
        // A follower right after it is one of the word before it (the sentence has none of its own).
        while (i + 1 < entries.size() && is_follower(entries[i + 1])) {
            std::swap(entries[i], entries[i + 1]);
            ++i;
        }
        return;
    }
}

SlotRequest english_lane_request(EnglishLaneEntries& lane) {
    SlotRequest request;
    if (lane.first) request.entry = std::move(*lane.first);
    lane.first.reset();
    request.slot = lane.slot;
    request.priority = PlacementPriority::kEnglishSentence;
    return request;
}

int set_aside_english_lane(std::vector<CandidateEntry> later, const std::string& text, int limit,
                           TranslationResult& result) {
    std::vector<CandidateEntry> aside;
    if (!text.empty() && limit > 0 && static_cast<int>(result.entries.size()) > limit) {
        for (auto it = result.entries.begin() + limit; it != result.entries.end(); ++it) {
            if (it->candidate.text == text && it->candidate.source == CandidateSource::kEnglish) {
                aside.push_back(std::move(*it));
                result.entries.erase(it);
                break;
            }
        }
    }
    for (CandidateEntry& entry : later) aside.push_back(std::move(entry));
    result.set_aside.insert(result.set_aside.begin(), std::make_move_iterator(aside.begin()),
                            std::make_move_iterator(aside.end()));
    return static_cast<int>(aside.size());
}

}  // namespace cxxime
