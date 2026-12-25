// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The engine's part in 混输 (mixed_input.h): the words of a group, the sentence without the model, the user's words and
// learning.

#include <cxxime/engine.h>

#include <algorithm>
#include <cassert>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include <cxxime/commit_learning.h>
#include <cxxime/english_candidates.h>
#include <cxxime/english_learning.h>
#include <cxxime/told_words.h>
#include <cxxime/word_gap.h>

#include "later_pages.h"
#include "reading_match.h"

namespace cxxime {
namespace {

// The characters of a text that is all Chinese; 0 for any other.
std::size_t han_characters(const std::string& text) {
    std::size_t count = 0;
    for (std::size_t at = 0; at < text.size(); ++count) {
        if (!is_han(utf8_code_point_at(text, &at))) return 0;
    }
    return count;
}

// Pinyin's Chinese candidates: no phrases, emoji or English.
const TextSelectionAction* chinese(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    const bool pinyin = action != nullptr && entry.candidate.source == CandidateSource::kPinyin;
    return pinyin && han_characters(action->text) > 0 ? action : nullptr;
}

// 注音: empty when none was typed.
std::vector<std::uint8_t> tones_of(const MixedRun& run) {
    const bool none = std::all_of(run.tones.begin(), run.tones.end(), [](std::uint8_t tone) { return tone == 0; });
    return none ? std::vector<std::uint8_t>() : run.tones;
}

// The place in the run's keys where its first `count` syllables end.
std::size_t keys_end(const MixedRun& run, std::size_t count) {
    if (count == 0) return 0;
    if (count >= run.syllables) return run.keys.size();
    if (run.keys.find('\'') == std::string::npos) return run.keys.size() / run.syllables * count;  // 双拼
    std::size_t end = run.keys.find('\'');
    for (std::size_t i = 1; i < count; ++i) end = run.keys.find('\'', end + 1);
    return end;
}

// The syllables [first, last) of the run.
MixedRun part_of(const MixedRun& run, std::size_t first, std::size_t last) {
    MixedRun part;
    part.syllables = last - first;
    std::size_t begin = keys_end(run, first);
    if (begin < run.keys.size() && run.keys[begin] == '\'') ++begin;
    part.keys = run.keys.substr(begin, keys_end(run, last) - begin);
    if (!run.tones.empty()) {
        part.tones.assign(run.tones.begin() + static_cast<std::ptrdiff_t>(first),
                          run.tones.begin() + static_cast<std::ptrdiff_t>(last));
    }
    std::istringstream symbols(run.model_text);
    std::string syllable;
    for (std::size_t i = 0; i < last && symbols >> syllable; ++i) {
        if (i >= first) part.model_text += (part.model_text.empty() ? "" : " ") + syllable;
    }
    return part;
}

// Where whole syllables and initials (全拼: one letter, no vowel) meet, and the end of the run.
std::vector<std::size_t> initial_edges(const MixedRun& run) {
    std::vector<std::size_t> edges;
    if (run.keys.find('\'') != std::string::npos) {
        const auto initial = [&](std::size_t i) {
            const std::string keys = part_of(run, i, i + 1).keys;
            return keys.size() == 1 && std::string_view("aoe").find(keys[0]) == std::string_view::npos;
        };
        for (std::size_t i = 1; i < run.syllables; ++i) {
            if (initial(i) != initial(i - 1)) edges.push_back(i);
        }
    }
    edges.push_back(run.syllables);
    return edges;
}

}  // namespace

void Engine::read_mixed(const std::string& before, const std::function<void()>& read) {
    // What stands before the run is all the models read: the text before the caret is part of it.
    std::string history = std::exchange(laya_history_, before);
    const bool history_read = std::exchange(laya_history_read_, true);
    // Where nothing reads it all, the sentence goes on behind the word that reads its beginning.
    const bool partial = std::exchange(translation_policy_.allow_partial_selection, true);
    read();
    laya_history_ = std::move(history);
    laya_history_read_ = history_read;
    translation_policy_.allow_partial_selection = partial;
    // Nobody waits for the models' later answers: they are for the composition, and this is none.
    continuation_work_.reset();
    continuation_work_key_.clear();
    for (PluginPageMemory* plugin : {&rank_plugin_, &compose_plugin_}) {
        plugin->forget_work();
        plugin->forget_shown();
    }
}

TranslationResult Engine::translate_mixed(const MixedRun& run, const std::string& before, int paging) {
    assert(!context_.is_composing());
    CompositionState state;
    if (!runtime_ || run.syllables == 0 || !state.set_active_input(run.keys, run.keys.size())) return {};
    const std::vector<std::uint8_t> tones = tones_of(run);
    TranslationResult result;
    read_mixed(before, [&] {
        result = translate_run(state, tones, run.model_text, QueryDeadline::from_now(query_deadline_ms_), paging);
    });
    return result;
}

std::vector<CandidateEntry> Engine::mixed_words(const MixedRun& run, const std::string& before, std::size_t limit) {
    assert(!context_.is_composing());
    std::vector<CandidateEntry> words;
    if (!runtime_) return words;
    const std::vector<std::uint8_t> tones = tones_of(run);
    // A composition of the keys, for as long as its pages are read.
    Context composed;
    std::swap(context_, composed);
    if (context_.start_composition(CompositionScheme::kPinyin, run.keys, run.keys.size())) {
        read_mixed(before, [&] {
            zhuyin_span_tones_ = &tones;
            zhuyin_span_text_ = &run.model_text;
            list_current_composition(QueryDeadline::from_now(query_deadline_ms_));
            // The later pages are asked for by a key of their own: all of them, however long it takes.
            const int deadline = std::exchange(query_deadline_ms_, 0);
            words = read_candidates(0, static_cast<int>(limit), nullptr);
            query_deadline_ms_ = deadline;
            zhuyin_span_tones_ = nullptr;
            zhuyin_span_text_ = nullptr;
        });
        std::vector<std::string> hints = shown_hints(words);
        for (std::size_t i = 0; i < words.size(); ++i) words[i].hint = std::move(hints[i]);
    }
    std::swap(context_, composed);
    words.erase(std::remove_if(words.begin(), words.end(),
                               [](const CandidateEntry& word) {
                                   return !std::holds_alternative<TextSelectionAction>(word.selection);
                               }),
                words.end());
    // The letters each was typed with, for learn_mixed: no composition holds them.
    for (CandidateEntry& word : words) {
        TextSelectionAction& action = std::get<TextSelectionAction>(word.selection);
        for (CandidateCanonicalVariant& variant : action.variants) {
            if (variant.input_code.empty()) variant.input_code = run.keys.substr(0, action.consumed_input_bytes);
        }
    }
    return words;
}

std::vector<CandidateEntry> Engine::mixed_english_words(const std::string& word, const std::string& before) {
    assert(!context_.is_composing());
    std::vector<CandidateEntry> words;
    if (!runtime_) return words;
    // A composition of the word, as in English mode, for as long as its words are read.
    Context composed;
    std::swap(context_, composed);
    if (context_.start_composition(CompositionScheme::kInlineAscii, word, word.size())) {
        read_mixed(before, [&] { refresh_english_candidates(); });
        words.assign(english_entries_.begin() + 1, english_entries_.end());
        english_entries_.clear();
    }
    std::swap(context_, composed);
    return words;
}

std::string Engine::mixed_sentence(const MixedRun& run, const std::string& before, const QueryDeadline& soon) {
    constexpr std::size_t kShortPart = 6;  // syllables: the longest words, read in a few ms
    std::string sentence;
    // Adds what reads the beginning of the part and returns how many syllables that is.
    const auto read = [&](const MixedRun& part) -> std::size_t {
        for (const CandidateEntry& entry : translate_mixed(part, before + sentence, 0).entries) {
            const TextSelectionAction* action = chinese(entry);
            if (action == nullptr) continue;
            const std::size_t consumed = action->consumed_input_bytes;
            for (std::size_t count = 1; count <= part.syllables; ++count) {
                // The ' behind a syllable may be read with it.
                const std::size_t end = keys_end(part, count);
                if (consumed == end || (consumed == end + 1 && part.keys[end] == '\'')) {
                    sentence += action->text;
                    return count;
                }
            }
        }
        return 0;
    };
    // An initial in it may be of a word (nh: 你好); letters of a word nobody listed mostly make the whole unreadable:
    // then the syllables on both sides of the initials are read apart, words and all.
    const std::vector<std::size_t> edges = initial_edges(run);
    if (edges.size() > 1 && run.syllables <= kShortPart) {
        if (read(run) == run.syllables) return sentence;
        sentence.clear();
    }
    std::size_t first = 0;
    for (const std::size_t last : edges) {
        while (first < last) {
            std::size_t count = read(part_of(run, first, soon.expired() ? (std::min)(last, first + kShortPart) : last));
            if (count == 0 && last - first > 1) count = read(part_of(run, first, first + 1));
            if (count == 0) {  // nothing reads it: its keys
                sentence += part_of(run, first, first + 1).keys;
                count = 1;
            }
            first += count;
        }
    }
    return sentence;
}

std::vector<std::string> Engine::mixed_told_words(const MixedReading& reading, std::size_t own, std::size_t dictionary) {
    std::vector<std::string> words;
    if (!runtime_ || private_input_) return words;
    std::vector<ReadPlace> places;
    for (std::size_t i = 0; i < reading.units.size(); ++i) {
        const MixedUnit& unit = reading.units[i];
        // Inside one chunk; 注音's space is a tone.
        if (i > 0 && !zhuyin_ && unit.chunk != reading.units[i - 1].chunk) places.emplace_back();
        ReadPlace& place = places.emplace_back();
        if (unit.kind != MixedUnit::Kind::kSyllable) continue;
        place.push_back(unit.reading);
        if (!unit.standard.empty()) place.push_back(unit.standard);
    }
    const Dict& dict = runtime_->pinyin_dict();
    tell_own_words(dict, places, runtime_->config().candidate_learning, own, &words);
    tell_dictionary_words(dict, places, dictionary, &words);
    return words;
}

// Words nobody picked, as the candidate that ordinary typing would have committed: a word of the dictionary or the user's as
// itself, else a sentence put together.
std::optional<ConvertedSegment> Engine::mixed_segment(const MixedPart& part) {
    const PinyinResourceSet* resources = active_pinyin_resources();
    const PinyinQueryPolicy policy = runtime_->pinyin_query_policy();
    const TypedReadingOptions options{policy.enable_fuzzy, policy.fuzzy_groups};
    if (!resources || !TypedReadingMatcher(*resources, part.run.keys, options).matches(part.syllables)) return std::nullopt;
    const auto segment = [&](const TextSelectionAction& action) {
        ConvertedSegment made;
        made.text = part.text;
        made.raw_input = part.run.keys;
        made.variants = action.variants;
        made.primary_variant = action.primary_variant;
        return made;
    };
    constexpr std::ptrdiff_t kLongestWord = 8;  // syllables
    const std::ptrdiff_t syllables = 1 + std::count(part.syllables.begin(), part.syllables.end(), ':');
    for (const int words : {0, kPagingPoolAll}) {  // mostly one of the first page
        if (syllables > kLongestWord) break;
        for (const CandidateEntry& entry : translate_mixed(part.run, {}, words).entries) {
            const TextSelectionAction* action = chinese(entry);
            if (action != nullptr && action->text == part.text && action->consumed_input_bytes == part.run.keys.size()) {
                return segment(*action);
            }
        }
    }
    Candidate sentence;
    sentence.text = part.text;
    sentence.syllables = part.syllables;
    sentence.origin = CandidateOrigin::kComposed;
    if (syllables == 1) return std::nullopt;
    const CandidateEntry composed = make_text_candidate_entry(std::move(sentence), part.run.keys.size());
    return segment(std::get<TextSelectionAction>(composed.selection));
}

void Engine::learn_mixed(const std::vector<std::vector<MixedPart>>& runs) {
    last_learning_ = {};  // of the commit before this one: Backspace no longer takes it back
    if (!may_learn()) return;
    CommitLearningSession learned;
    for (const std::vector<MixedPart>& run : runs) {
        std::vector<ConvertedSegment> segments;
        bool whole = true;
        for (const MixedPart& part : run) {
            for (const CandidateEntry& entry : part.picked) {
                const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
                if (action == nullptr) continue;
                ConvertedSegment segment;
                segment.text = action->text;
                segment.variants = action->variants;
                segment.primary_variant = action->primary_variant;
                segments.push_back(std::move(segment));
            }
            if (!part.picked.empty()) continue;
            std::optional<ConvertedSegment> read = mixed_segment(part);
            whole = whole && read;
            if (read) segments.push_back(std::move(*read));
        }
        last_learning_ = {};
        learn(make_segments_learning_plan(segments, whole));
        // The last one first: a word learned twice is taken back twice.
        learned.receipts.insert(learned.receipts.begin(), std::make_move_iterator(last_learning_.receipts.rbegin()),
                                std::make_move_iterator(last_learning_.receipts.rend()));
    }
    learned.armed = !learned.receipts.empty();
    last_learning_ = std::move(learned);
}

void Engine::learn_mixed_english(const std::string& typed, const std::string& text) {
    if (!may_learn()) return;
    // Another spelling is learned when English mode offers it as a correction.
    english_corrections_shown_.clear();
    if (const auto lexicon = EnglishLexicon::shared(); lexicon && text != typed) {
        const Config& config = runtime_->config();
        const EnglishPool pool = build_english_pool(*lexicon, EnglishLearning::shared().get(), typed, config.english,
                                                    config.laya_candidate_count());
        for (const EnglishWord& word : pool.words) {
            if (word.corrected) english_corrections_shown_.push_back(word.text);
        }
    }
    learn_english_commit(typed, text);
}

}  // namespace cxxime
